// ЫвакОС - Bluetooth и звук системы (см. sound.hpp).
#include "sound.hpp"
#include "../../audio/audio.hpp"
#include "../../audio/mixer.hpp"
#include "../../drivers/keyboard.hpp"
#include "../../lib/klog.hpp"
#include "../../lib/string.h"

namespace yvak::net::bt {
namespace {
constexpr int RING_MS = 700, START_MS = 120, LOW_MS = 70, HIGH_MS = 220;
constexpr u64 AHEAD_MS = 60, LATE_MS = 200, SILENCE_MS = 10000;
constexpr int MAX_PACKET = 1000;
}

void Sound::closeStream() { if (stream_ >= 0) audio::mixer::close(stream_); stream_ = -1; warm_ = false; }

void Sound::streamOpen(Music& m) {
    changed = true;
    if (m_ && m_ != &m) return;                              // второе устройство ждёт, пока уйдёт первое
    m_ = &m;
    dec_ = sbc::Decoder(); enc_ = sbc::Encoder();
    next_ = 0; heard_ = 0; quiet_ = true;
    klog::f("bluetooth: звук %s, %u Гц\n", m.role() == Music::Role::SEND ? "в наушники" : "с телефона", m.format().rate);
    if (m.role() == Music::Role::SEND) audio::setBluetooth(true);
}
void Sound::streamPlay(Music& m, bool on) {
    changed = true;
    if (&m != m_) return;
    next_ = 0;
    if (!on) closeStream();
}
void Sound::streamClosed(Music& m) {
    changed = true;
    if (&m != m_) return;
    m_ = nullptr;
    closeStream();
    audio::setBluetooth(false);
}

void Sound::streamData(Music& m, const u8* p, int n) {
    if (&m != m_) return;
    static i16 pcm[(sbc::MAX_SAMPLES + 1) * 2];
    sbc::Format f;
    while (n > 0) {
        const int k = dec_.decode(p, n, pcm, f);
        if (!k) return;
        p += k; n -= k;
        const int ch = f.channels();
        u32 cnt = (u32)f.samples();
        if (stream_ >= 0 && (rate_ != f.rate || channels_ != ch)) closeStream();
        if (stream_ < 0) {
            rate_ = f.rate; channels_ = ch;
            stream_ = audio::mixer::open("Телефон", rate_, ch, audio::mixer::CAT_MUSIC, rate_ * RING_MS / 1000);
            if (stream_ < 0) return;
            const int v = volume_; volume_ = -1; volume(m, v);
            audio::mixer::pause(stream_, true);
        }
        // Часы телефона идут чуть иначе. Копится лишнее - выбрасываем по отсчёту из кадра, мало - повторяем.
        const u32 have = audio::mixer::queued(stream_);
        if (!warm_ && have >= rate_ * START_MS / 1000) { warm_ = true; audio::mixer::pause(stream_, false); }
        if (warm_ && have > rate_ * HIGH_MS / 1000) --cnt;
        else if (warm_ && have < rate_ * LOW_MS / 1000) { for (int c = 0; c < ch; ++c) pcm[cnt * (u32)ch + (u32)c] = pcm[(cnt - 1) * (u32)ch + (u32)c]; ++cnt; }
        audio::mixer::write(stream_, pcm, cnt);
    }
}

void Sound::tick(u64 now) {
    if (!m_ || m_->role() != Music::Role::SEND || !m_->ready()) return;
    const sbc::Format& f = m_->format();
    int per = m_->frameRoom();
    if (per > 15) per = 15;
    if (per < 1) return;
    if (!next_) next_ = (now - AHEAD_MS) * f.rate;           // время в долях отсчёта: миллисекунды накопили бы ошибку
    if (now * f.rate > next_ + LATE_MS * f.rate) next_ = now * f.rate;
    static i16 pcm[sbc::MAX_SAMPLES * 2 * 15];
    static u8 out[MAX_PACKET];
    while (next_ <= now * f.rate) {
        const int frames = per * f.samples();
        audio::mixFor(audio::OUT_BT, pcm, (u32)frames);
        next_ += (u64)frames * 1000;
        bool loud = false;
        for (int i = 0; i < frames * 2 && !loud; ++i) loud = pcm[i] > 2 || pcm[i] < -2;
        if (loud) heard_ = now;
        const bool was = quiet_;
        quiet_ = !heard_ || now - heard_ > SILENCE_MS;
        if (was != quiet_) { m_->play(!quiet_); changed = true; }  // в тишине радио отдыхает
        if (!m_->playing()) continue;
        int n = 0;
        for (int k = 0; k < per; ++k) {
            i16* s = pcm + k * f.samples() * 2;
            if (f.channels() == 1) for (int i = 0; i < f.samples(); ++i) s[i] = (i16)((s[i * 2] + s[i * 2 + 1]) / 2);
            n += enc_.encode(s, f, out + n);
        }
        m_->sendFrames(out, n, per);
    }
}

void Sound::setOurs(const char* title, bool playing) { oursPlaying_ = playing; if (m_) m_->setOurs(title, playing); }
void Sound::track(Music&) { changed = true; }
void Sound::volume(Music& m, int v) {
    if (&m != m_ || v == volume_) return;
    volume_ = v;
    if (stream_ >= 0) audio::mixer::setVolume(stream_, (int)((i64)audio::mixer::UNITY * v * v / (127 * 127)));
    changed = true;
}

// Кнопки на наушниках становятся мультимедийными клавишами.
void Sound::key(Music&, u8 k) {
    u8 c = 0;
    switch (k) {
        case avrcp::PLAY:  if (!oursPlaying_) c = 0x22; break;
        case avrcp::PAUSE: if (oursPlaying_) c = 0x22; break;
        case avrcp::STOP: c = 0x24; break;
        case avrcp::NEXT: c = 0x19; break;
        case avrcp::PREV: c = 0x10; break;
        case avrcp::VOL_UP: c = 0x30; break;
        case avrcp::VOL_DOWN: c = 0x2E; break;
        case avrcp::MUTE: c = 0x20; break;
        default: break;
    }
    if (!c) return;
    const u8 down[keyboard::USB_MEDIA] = { c }, none[keyboard::USB_MEDIA] = {};
    u8 prev[keyboard::USB_MEDIA] = {};
    keyboard::usbMedia(down, prev);
    keyboard::usbMedia(none, prev);
}
}

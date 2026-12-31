// ЫвакОС - Диктофон: запись с входа звуковой карты в Opus (64 кбит/с), ЫвакЛейер или WAV
// (48 кГц, моно, 16 бит).
// Записи лежат в ~/Записи и открываются в Audias. Пока пишем, звук копится в памяти
// кусками по мегабайту, файл появляется по кнопке "Стоп".
#include "applist.hpp"
#include "desk.hpp"
#include "fileutil.hpp"
#include "../drivers/hda.hpp"
#include "../audio/mic.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../media/opusenc.hpp"
#include "ylpack.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace yvak::keyboard;

constexpr u32 RATE = 48000;
constexpr u32 CHUNK = 1u << 20;                 // байт в куске
constexpr int MAX_CHUNKS = 64;                  // 64 МиБ: почти 12 минут моно
constexpr u32 MAX_BYTES = CHUNK * MAX_CHUNKS;
constexpr int MAX_ITEMS = 40;
constexpr int ROW_H = 40;

void put16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
void put32(u8* p, u32 v) { put16(p, v); put16(p + 2, v >> 16); }

void timeStr(char* out, u32 s) {
    u32 m = s / 60; s %= 60;
    int k = 0;
    if (m >= 10) out[k++] = (char)('0' + m / 10 % 10);
    out[k++] = (char)('0' + m % 10);
    out[k++] = ':';
    out[k++] = (char)('0' + s / 10);
    out[k++] = (char)('0' + s % 10);
    out[k] = 0;
}

// Сборка строки без printf: текст и числа с ведущими нулями.
struct Str {
    char* b; int cap, n = 0;
    Str(char* buf, int c) : b(buf), cap(c) { b[0] = 0; }
    Str& add(const char* s) { while (*s && n < cap - 1) b[n++] = *s++; b[n] = 0; return *this; }
    Str& num(int v, int width = 1) {
        char t[12]; int k = 0;
        if (v < 0) v = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 11);
        while (k < width && k < 11) t[k++] = '0';
        while (k > 0 && n < cap - 1) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
};

fs::Node* recDir() { return userDir("Записи"); }

class Recorder : public Form {
public:
    u8* chunks[MAX_CHUNKS] = {};
    u32 bytes = 0;
    bool rec = false;
    int level = 0;          // 0..100, с плавным спадом
    char msg[120] = "";
    fs::Node* items[MAX_ITEMS] = {};
    int nitems = 0;
    int hot = -1;
    int micId = -1;
    i16 buf[4096 * 2];

    Recorder() : Form("Диктофон", 520, 560) {
        setTimer(20);
        refresh();
        if (!audio::mic::available())
            scopy(msg, hda::ready() ? "Микрофона нет: у карты нет входа, USB-микрофон не воткнут." : "Микрофона нет: воткните USB-микрофон.");
    }
    ~Recorder() override { stop(false); freeChunks(); }

    static void scopy(char* d, const char* s, int cap = 120) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void freeChunks() {
        for (auto& c : chunks) { if (c) heap::kfree(c); c = nullptr; }
        bytes = 0;
    }

    void refresh() {
        nitems = 0;
        fs::Node* d = recDir();
        if (!d) return;
        // Новые сверху: имена "запись_ГГГГ-ММ-ДД_ЧЧ-ММ-СС.wav" сортируются как время.
        for (fs::Node* n = d->firstChild; n && nitems < MAX_ITEMS; n = n->nextSibling)
            if (!n->isDir && (hasExt(n->name, ".wav") || hasExt(n->name, ".opus") || hasExt(n->name, ".ykl") || hasExt(n->name, ".ogg"))) items[nitems++] = n;
        for (int i = 1; i < nitems; ++i)
            for (int j = i; j > 0 && strcmp(items[j - 1]->name, items[j]->name) < 0; --j) {
                fs::Node* t = items[j]; items[j] = items[j - 1]; items[j - 1] = t;
            }
    }

    void start() {
        if (rec) return;
        // Общий микрофон системы (audio/mic): USB-микрофон, если есть, иначе вход карты.
        micId = audio::mic::open();
        if (micId < 0) { scopy(msg, "Запись не запустилась: микрофона нет."); invalidate(); return; }
        freeChunks();
        rec = true;
        msg[0] = 0;
        invalidate();
    }

    void append(const i16* mono, u32 frames) {
        for (u32 i = 0; i < frames && bytes + 2 <= MAX_BYTES; ++i) {
            i32 m = mono[i];
            u32 ci = bytes / CHUNK, off = bytes % CHUNK;
            if (!chunks[ci]) {
                chunks[ci] = static_cast<u8*>(heap::kmalloc(CHUNK));
                if (!chunks[ci]) { stop(true); scopy(msg, "Кончилась память, запись сохранена."); return; }
            }
            put16(chunks[ci] + off, (u32)(u16)(i16)m);
            bytes += 2;
        }
        if (bytes + 2 > MAX_BYTES && rec) { stop(true); scopy(msg, "Запись дошла до предела в 11 минут и сохранена."); }
    }

    void stop(bool save) {
        if (!rec) return;
        rec = false;
        // Остаток из буфера карты тоже в файл.
        for (;;) { u32 n = audio::mic::read(micId, buf, 4096); if (!n) break; append(buf, n); }
        audio::mic::close(micId);
        micId = -1;
        if (save && bytes) saveWav();
        freeChunks();
        refresh();
        invalidate();
    }

    // Формат записи: 0 WAV, 1 Opus, 2 ЫвакЛейер.
    static constexpr const char* FORMATS[3] = { "WAV", "Opus", "ЫвакЛейер" };
    int format() const { int f = cfgInt("rec.opus", 1); return f < 0 || f > 2 ? 1 : f; }

    void saveLayer(fs::Node* d, const char* base) {
        ChunkSink out;
        media::yl::Encoder e;
        i16 pair[1024];
        bool ok = e.begin(&out, RATE, 1, media::yl::QUALITY_USUAL, false, nullptr);
        for (u32 o = 0; ok && o < bytes; ) {
            const i16* from = reinterpret_cast<const i16*>(chunks[o / CHUNK] + o % CHUNK);
            u32 n = (bytes - o) / 2, left = (CHUNK - o % CHUNK) / 2;
            if (n > left) n = left;
            if (n > 512) n = 512;
            for (u32 i = 0; i < n; ++i) pair[i * 2] = pair[i * 2 + 1] = from[i];
            ok = e.feed(pair, (int)n);
            o += n * 2;
        }
        char folder[512], nm[80], t2[16];
        fs::pathOf(d, folder, sizeof folder);
        ok = ok && e.finish() && out.save(folder, base, ".ykl", nm, sizeof nm);
        timeStr(t2, bytes / 2 / RATE);
        if (ok) Str(msg, sizeof(msg)).add("Сохранено: ").add(nm).add(" (").add(t2).add(")");
        else scopy(msg, "Файл не записался.");
    }

    void saveOpus(fs::Node* d, const char* base) {
        media::OpusWriter w;
        if (!w.begin(1, 64000, false)) { scopy(msg, "Кодировщик Opus не запустился."); return; }
        for (u32 o = 0; o < bytes; o += CHUNK) {
            u32 n = bytes - o < CHUNK ? bytes - o : CHUNK;
            if (!w.push(reinterpret_cast<const i16*>(chunks[o / CHUNK]), n / 2)) break;
        }
        u32 size = 0;
        u8* out = w.finish() ? w.take(size) : nullptr;
        if (!out) { scopy(msg, "Не получилось сжать запись."); return; }
        char nm[80];
        fs::uniqueName(d, base, ".opus", nm, sizeof(nm));
        bool ok = writeAll(d, nm, reinterpret_cast<const char*>(out), (int)size);
        heap::kfree(out);
        char t2[16]; timeStr(t2, bytes / 2 / RATE);
        if (ok) Str(msg, sizeof(msg)).add("Сохранено: ").add(nm).add(" (").add(t2).add(")");
        else scopy(msg, "Файл не записался.");
    }

    void saveWav() {
        fs::Node* d = recDir();
        if (!d) { scopy(msg, "Нет папки ~/Записи."); return; }
        rtc::DateTime t = rtc::local();
        char base[64];
        Str(base, sizeof(base)).add("запись_").num(t.year, 4).add("-").num(t.month, 2).add("-").num(t.day, 2)
            .add("_").num(t.hour, 2).add("-").num(t.minute, 2).add("-").num(t.second, 2);
        if (format() == 1) { saveOpus(d, base); return; }
        if (format() == 2) { saveLayer(d, base); return; }
        u8* out = static_cast<u8*>(heap::kmalloc(bytes + 44));
        if (!out) { scopy(msg, "Не хватило памяти, чтобы сохранить."); return; }
        memcpy(out, "RIFF", 4); put32(out + 4, 36 + bytes); memcpy(out + 8, "WAVEfmt ", 8);
        put32(out + 16, 16); put16(out + 20, 1); put16(out + 22, 1);
        put32(out + 24, RATE); put32(out + 28, RATE * 2); put16(out + 32, 2); put16(out + 34, 16);
        memcpy(out + 36, "data", 4); put32(out + 40, bytes);
        for (u32 o = 0; o < bytes; o += CHUNK) {
            u32 n = bytes - o < CHUNK ? bytes - o : CHUNK;
            memcpy(out + 44 + o, chunks[o / CHUNK], n);
        }
        char nm[80];
        fs::uniqueName(d, base, ".wav", nm, sizeof(nm));
        bool ok = writeAll(d, nm, reinterpret_cast<const char*>(out), (int)(bytes + 44));
        heap::kfree(out);
        char t2[16]; timeStr(t2, bytes / 2 / RATE);
        if (ok) Str(msg, sizeof(msg)).add("Сохранено: ").add(nm).add(" (").add(t2).add(")");
        else scopy(msg, "Файл не записался.");
    }

    void onTimer() override {
        Form::onTimer();
        int peak = 0;
        if (rec) {
            for (;;) {
                u32 n = audio::mic::read(micId, buf, 4096);
                if (!n) break;
                append(buf, n);
                if (!rec) break;
            }
            peak = (int)audio::mic::peak();
        }
        // Шкала в децибелах: от -60 до 0 дБ, иначе тихий голос не видно.
        int lv = 0;
        if (peak > 32) {
            int db = 0; u32 v = 32767;
            while (v > (u32)peak && db < 60) { v = v * 891 / 1000; ++db; }   // -1 дБ за шаг
            lv = (60 - db) * 100 / 60;
        }
        int nl = lv > level ? lv : (level > 3 ? level - 3 : 0);
        if (nl != level || rec) { level = nl; invalidate(); }
    }

    Rect fmtRect() const { return Rect(clientW() - 106, 16, 90, 26); }
    Rect btnRect() const { return Rect(clientW() / 2 - 44, 70, 88, 88); }
    Rect listTop() const { return Rect(16, 250, clientW() - 32, clientH() - 266); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);

        char tm[16]; timeStr(tm, bytes / 2 / RATE);
        p.textIn(Rect(0, 14, clientW(), 44), rec ? tm : "Диктофон", F.title, t.text, AL_CENTER | AL_VCENTER);

        Rect b = btnRect();
        bool can = audio::mic::available();
        p.fillCircle(b.x + b.w / 2.f, b.y + b.h / 2.f, b.w / 2.f, can ? t.danger : t.border);
        p.strokeCircle(b.x + b.w / 2.f, b.y + b.h / 2.f, b.w / 2.f, 2, t.ink);
        if (rec) p.fillRound(Rect(b.x + 30, b.y + 30, 28, 28), 4, 0xFFFFFFFF);
        else p.iconCentered("mic-vocal", 36, b, 0xFFFFFFFF);

        Rect m(40, 176, clientW() - 80, 10);
        p.fillRound(m, 5, t.card);
        p.strokeRound(m, 5, 1, t.border);
        int w = (m.w - 4) * level / 100;
        if (w > 0) p.fillRound(Rect(m.x + 2, m.y + 2, w, m.h - 4), 3, level > 90 ? t.danger : level > 70 ? t.warning : t.success);

        const char* sub = msg[0] ? msg : rec ? "Идёт запись. Пробел или кнопка останавливают."
                          : can ? "Пробел или кнопка начинают запись." : "";
        p.textIn(Rect(16, 192, clientW() - 32, 22), sub, F.small, t.textDim, AL_CENTER | AL_VCENTER);
        if (can) {
            char in[80]; Str(in, sizeof(in)).add("Вход: ").add(audio::mic::name());
            p.textIn(Rect(16, 214, clientW() - 32, 20), in, F.caption, t.textFaint, AL_CENTER | AL_VCENTER);
        }

        Rect fr = fmtRect();
        p.fillRound(fr, 6, t.card);
        p.strokeRound(fr, 6, 1, t.border);
        p.textIn(fr, FORMATS[format()], F.small, t.text, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(fr.x - 70, fr.y, 64, fr.h), "Формат", F.caption, t.textDim, AL_RIGHT | AL_VCENTER);

        Rect L = listTop();
        p.text(L.x, L.y, "Записи", F.bodySemi, t.text);
        if (!nitems) {
            p.textIn(Rect(L.x, L.y + 28, L.w, ROW_H), "Здесь появятся записи из папки ~/Записи.", F.small, t.textDim, AL_LEFT | AL_VCENTER);
            return;
        }
        for (int i = 0; i < nitems; ++i) {
            Rect r(L.x, L.y + 28 + i * ROW_H, L.w, ROW_H - 4);
            if (r.bottom() > clientH()) break;
            p.fillRound(r, 6, i == hot ? t.hover : t.card);
            p.icon("play", 18, r.x + 12, r.y + (r.h - 18) / 2, t.accent);
            p.textIn(Rect(r.x + 40, r.y, r.w - 140, r.h), items[i]->name, F.small, t.text, AL_LEFT | AL_VCENTER);
            char d[16];
            if (hasExt(items[i]->name, ".wav")) timeStr(d, items[i]->size > 44 ? (u32)((items[i]->size - 44) / 2 / RATE) : 0);
            else Str(d, sizeof(d)).num((int)((items[i]->size + 1023) / 1024)).add(" КБ");
            p.textIn(Rect(r.right() - 96, r.y, 56, r.h), d, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            p.icon("trash-2", 18, r.right() - 30, r.y + (r.h - 18) / 2, t.textDim);
        }
    }

    int rowAt(int x, int y) const {
        Rect L = listTop();
        if (x < L.x || x >= L.right() || y < L.y + 28) return -1;
        int i = (y - L.y - 28) / ROW_H;
        return i < nitems ? i : -1;
    }

    void toggle() { if (rec) stop(true); else start(); }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE) { int h = rowAt(e.x, e.y); if (h != hot) { hot = h; invalidate(); } return; }
        if (e.type != MOUSE_DOWN) return;
        Rect b = btnRect();
        int dx = e.x - (b.x + b.w / 2), dy = e.y - (b.y + b.h / 2);
        if (dx * dx + dy * dy <= b.w * b.w / 4) { toggle(); return; }
        if (fmtRect().contains(e.x, e.y) && !rec) { setCfgInt("rec.opus", (format() + 1) % 3); invalidate(); return; }
        int i = rowAt(e.x, e.y);
        if (i < 0) return;
        Rect L = listTop();
        if (e.x > L.right() - 40) { moveToTrash(items[i]); refresh(); invalidate(); return; }
        char path[256]; fs::pathOf(items[i], path, sizeof(path));
        if (!audiasOpenFile(path) && launchAudias) launchAudias(path);
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == ' ' || e.key == K_ENTER) { toggle(); return true; }
        if (e.key == K_ESC && rec) { stop(false); scopy(msg, "Запись отменена."); return true; }
        return false;
    }
};
}

Window* launchRecorder(const char*) {
    Recorder* r = new Recorder();
    r->centerOn(nullptr);
    wm::add(r, true);
    return r;
}
}

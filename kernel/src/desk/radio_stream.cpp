// ЫвакОС - приём интернет-радио (см. radio_stream.hpp).
#include "radio_stream.hpp"
#include "radio_parse.hpp"
#include "../audio/audio.hpp"
#include "../audio/mixer.hpp"
#include "../lib/codepage.hpp"
#include "../lib/klog.hpp"
#include "../lib/lock.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../media/media.hpp"
#include "../media/resample.hpp"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/core.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk::radio {
namespace {
constexpr u64 RING = 512 << 10, KEEP = 160 << 10;    // KEEP - сколько прочитанного ещё держим
constexpr u64 PREBUFFER = 40 << 10;                  // около двух с половиной секунд на 128 кбит/с
constexpr u64 ENDLESS = 1ull << 40;                  // длины у эфира нет, декодеру нужна любая
constexpr u64 MIN_CHUNK = 4096;                      // длиннее кадра MP3 не бывает
constexpr int CHUNK = 1152, RECV = 8192, MAX_HOPS = 5;
constexpr int SILENCE_MS = 12000, RETRY_MS = 2500;
constexpr u32 STREAM_FRAMES = audio::RATE;           // секунда звука в микшере
constexpr u32 NOISE_RATE = 24000;

Lock g_lock;                    // просьба, название, ошибка
char g_url[256] = "";
char g_title[TITLE_CAP * 2] = "";
char g_err[96] = "";
volatile u32 g_gen = 0;         // меняется с каждой просьбой: потоки бросают старое
volatile bool g_on = false;
volatile State g_state = ST_OFF;
volatile int g_kbps = 0, g_noise = 0, g_whistle = 0;
bool g_started = false;

u8* g_ring = nullptr;
volatile u64 g_wr = 0, g_rd = 0;     // сколько принято и где читает декодер
volatile u32 g_ringGen = 0;          // какой просьбе принадлежит кольцо

void setError(u32 gen, const char* text) {
    Guard g(g_lock);
    if (gen != g_gen) return;
    int i = 0;
    for (; text[i] && i < (int)sizeof(g_err) - 1; ++i) g_err[i] = text[i];
    g_err[i] = 0;
    g_state = ST_ERROR;
}

void setTitle(u32 gen, const char* raw) {
    char t[TITLE_CAP * 2];
    int n = (int)strlen(raw);
    codepage::Encoding e = codepage::isUtf8((const u8*)raw, n) ? codepage::UTF8 : codepage::CP1251;
    n = codepage::toUtf8((const u8*)raw, n, e, t, sizeof(t) - 1);
    t[n] = 0;
    Guard g(g_lock);
    if (gen == g_gen) memcpy(g_title, t, (u64)n + 1);
}

// ------------------------------------------------------------------ связь

struct Link {
    int sock = -1;
    net::tls::Session* tls = nullptr;
    int recv(void* b, int cap, int ms) { return tls ? net::tls::read(tls, b, cap, ms) : net::tcpRecv(sock, b, cap, ms); }
    bool send(const char* s, int n) {
        while (n > 0) {
            int k = tls ? net::tls::write(tls, s, n) : net::tcpSend(sock, s, n);
            if (k <= 0) return false;
            s += k; n -= k;
        }
        return true;
    }
    void close() {
        if (tls) net::tls::close(tls);
        if (sock >= 0) net::tcpClose(sock);
        tls = nullptr; sock = -1;
    }
};

bool dial(Link& l, const net::http::Url& u, u32 gen) {
    u32 ip = 0;
    if (!net::online()) { setError(gen, "Нет сети. Проверьте кабель или Wi-Fi"); return false; }
    if (!net::resolve(u.host, ip)) { setError(gen, "Станция не нашлась в интернете"); return false; }
    l.sock = net::tcpConnect(ip, u.port);
    if (l.sock < 0) { setError(gen, "Станция не отвечает"); return false; }
    if (!u.secure) return true;
    char err[128];
    l.tls = net::tls::open(l.sock, u.host, err, sizeof(err));
    if (!l.tls) { l.close(); setError(gen, "Станция не приняла защищённое соединение"); return false; }
    return true;
}

// Соединиться и прочитать заголовок. Лишнее после него остаётся в buf.
bool openStation(Link& l, const char* url, u32 gen, Head& head, u8* buf, int& have) {
    char now[512];
    copyPart(now, sizeof(now), url, url + strlen(url));
    for (int hop = 0; hop < MAX_HOPS && gen == g_gen; ++hop) {
        net::http::Url* u = new net::http::Url();
        if (!u) return false;
        struct Free { net::http::Url* u; ~Free() { delete u; } } guard{ u };
        if (!net::http::parseUrl(now, *u)) { setError(gen, "Адрес станции записан с ошибкой"); return false; }
        if (!dial(l, *u, gen)) return false;
        // HTTP/1.0: ответ идёт сплошным потоком, без нарезки на куски.
        const char* part[] = { "GET ", u->path, " HTTP/1.0\r\nHost: ", u->host,
                               "\r\nUser-Agent: YvakOS\r\nAccept: audio/mpeg\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n" };
        bool ok = true;
        for (const char* s : part) ok = ok && l.send(s, (int)strlen(s));
        head = Head();
        char line[512]; int n = 0;
        bool done = false;
        have = 0;
        while (ok && !done && gen == g_gen) {
            int got = l.recv(buf, RECV, SILENCE_MS);
            if (got <= 0) { ok = false; break; }
            for (int i = 0; i < got; ++i) {
                char c = (char)buf[i];
                if (c != '\n') { if (c != '\r' && n < (int)sizeof(line) - 1) line[n++] = c; continue; }
                line[n] = 0;
                if (!n) { done = true; have = got - i - 1; memmove(buf, buf + i + 1, (u64)have); break; }
                parseHead(line, head);
                n = 0;
            }
        }
        if (!ok || !done) { l.close(); setError(gen, "Станция молчит"); return false; }
        if (head.status >= 300 && head.status < 400 && head.location[0]) {
            l.close();
            char next[2048];
            net::http::resolveUrl(now, head.location, next, sizeof(next));
            copyPart(now, sizeof(now), next, next + strlen(next));
            continue;
        }
        if (head.status != 200) { l.close(); setError(gen, "Станция не пускает: эфир закрыт или адрес сменился"); return false; }
        if (!head.mp3) { l.close(); setError(gen, "Станция вещает не в MP3, такой звук я пока не разбираю"); return false; }
        return true;
    }
    return false;
}

void toRing(const u8* p, int n, u32 gen) {
    while (n > 0 && gen == g_gen) {
        u64 used = g_wr - g_rd;
        if (used + KEEP >= RING) { sched::nap(10); continue; }      // декодер на паузе или отстал
        u64 at = g_wr % RING, k = RING - at < (u64)n ? RING - at : (u64)n;
        if (k > RING - KEEP - used) k = RING - KEEP - used;
        memcpy(g_ring + at, p, k);
        asm volatile("" ::: "memory");
        g_wr = g_wr + k;
        p += k; n -= (int)k;
    }
}

void waitGen(u32 gen, int ms) {
    for (int t = 0; t < ms && gen == g_gen; t += 50) sched::nap(50);
}

[[noreturn]] void netThread() {
    static u8 buf[RECV];
    static Demux demux;
    for (;;) {
        u32 gen = g_gen;
        if (!g_on) { sched::nap(30); continue; }
        char url[256];
        { Guard g(g_lock); memcpy(url, g_url, sizeof(url)); }
        Link link;
        Head head;
        int have = 0;
        if (openStation(link, url, gen, head, buf, have)) {
            klog::f("радио: %s, %d кбит/с, названия через %d байт\n", url, head.kbps, head.metaInt);
            { Guard g(g_lock); if (gen == g_gen) { g_kbps = head.kbps; g_state = ST_BUFFER; g_wr = 0; g_rd = 0; g_ringGen = gen; } }
            demux.reset(head.metaInt);
            auto sink = [&](const u8* p, int n) { toRing(p, n, gen); };
            for (int got = have; gen == g_gen;) {
                if (got > 0) demux.feed(buf, got, sink);
                if (demux.fresh) { demux.fresh = false; setTitle(gen, demux.title); }
                got = link.recv(buf, RECV, SILENCE_MS);
                if (got > 0) continue;
                setError(gen, "Связь со станцией пропала, ловлю снова");
                break;
            }
            link.close();
        }
        // Станция могла пропасть на минуту: пробую, пока её не выключат.
        waitGen(gen, RETRY_MS);
        { Guard g(g_lock); if (gen == g_gen && g_on) { g_gen = g_gen + 1; g_state = ST_CONNECT; } }
    }
}

// ------------------------------------------------------------------ звук

// Кольцо как файл бесконечной длины. Ждёт данных, но не дольше, чем нужна эта станция.
class RingSource : public media::Source {
public:
    // Начинаем с того места, где остановился прошлый декодер: начало уже затёрто.
    explicit RingSource(u32 gen) : gen_(gen), base_(g_rd) {}
    u64 size() override { return ENDLESS; }
    i64 readAt(u64 off, void* out, u64 len) override {
        if (off >= ENDLESS / 2) return 0;            // хвост файла с тегами: у эфира его нет
        off += base_;
        u64 need = len < MIN_CHUNK ? len : MIN_CHUNK;
        while (g_ringGen == gen_ && gen_ == g_gen && g_wr < off + need) sched::nap(4);
        if (g_ringGen != gen_ || gen_ != g_gen || off + RING < g_wr) return 0;
        u64 n = g_wr - off < len ? g_wr - off : len;
        u8* d = static_cast<u8*>(out);
        for (u64 done = 0; done < n;) {
            u64 at = (off + done) % RING, k = RING - at < n - done ? RING - at : n - done;
            memcpy(d + done, g_ring + at, k);
            done += k;
        }
        if (off + n > g_rd) g_rd = off + n;
        return (i64)n;
    }
private:
    u32 gen_;
    u64 base_;
};

i16 g_in[CHUNK * 2], g_out[(CHUNK * 8 + 8) * 2];
media::Resampler g_rs;

// Шум эфира: приглушённое шипение, редкий треск и свист биений рядом со станцией.
void pumpNoise(int& stream) {
    static u32 seed = 0x5EED;
    static i32 low = 0, level = 0, crack = 0;
    static float phase = 0;
    int want = g_noise * 256;
    if (!want && !level) {
        if (stream >= 0) { audio::mixer::close(stream); stream = -1; }
        return;
    }
    if (stream < 0 || !audio::mixer::alive(stream)) stream = audio::mixer::open("Эфир", NOISE_RATE, 1, audio::mixer::CAT_MUSIC, NOISE_RATE / 4);
    if (stream < 0) return;
    constexpr int BLOCK = 240;
    while (audio::mixer::queued(stream) < NOISE_RATE / 14) {
        i16 b[BLOCK];
        for (i16& s : b) {
            level += (want > level) - (want < level) + (want - level) / 512;
            seed = seed * 1664525u + 1013904223u;
            i32 white = (i32)(seed >> 16) - 32768;
            low += (white - low) / 4;
            if ((seed >> 8) % 9000 == 7) crack = white;
            crack = crack * 7 / 8;
            phase += (float)g_whistle * 6.2831853f / (float)NOISE_RATE;
            if (phase > 6.2831853f) phase -= 6.2831853f;
            i32 v = low / 5 + crack / 4 + (g_whistle > 0 ? (i32)(ui::sinf_(phase) * 1100.0f) : 0);
            s = (i16)(v * (level / 16) / 1600);
        }
        if (!audio::mixer::write(stream, b, BLOCK)) break;
        if (!want && level < 16) { level = 0; break; }
    }
}

[[noreturn]] void soundThread() {
    int stream = -1, hiss = -1;
    for (;;) {
        pumpNoise(hiss);
        u32 gen = g_gen;
        if (!g_on || g_ringGen != gen || g_wr < PREBUFFER) {
            if (stream >= 0) { audio::mixer::close(stream); stream = -1; }
            sched::nap(8);
            continue;
        }
        RingSource src(gen);
        media::Decoder* dec = media::open(&src, "эфир.mp3");
        if (!dec || !dec->rate) {
            delete dec;
            if (gen == g_gen) { setError(gen, "Не разобрал звук станции"); waitGen(gen, RETRY_MS); }
            continue;
        }
        if (stream < 0) stream = audio::mixer::open("Радиоточка", audio::RATE, 2, audio::mixer::CAT_MUSIC, STREAM_FRAMES);
        g_rs.reset(dec->rate);
        { Guard g(g_lock); if (gen == g_gen) { g_state = ST_PLAY; if (!g_kbps) g_kbps = (int)dec->kbps; } }
        while (gen == g_gen && g_ringGen == gen && stream >= 0) {
            pumpNoise(hiss);
            if (audio::mixer::space(stream) < (u32)g_rs.outFor(CHUNK)) { sched::nap(8); continue; }
            int n = dec->decode(g_in, CHUNK);
            if (n <= 0) break;
            int m = g_rs.process(g_in, n, g_out, (int)(sizeof(g_out) / 4));
            for (int at = 0; at < m && gen == g_gen;) {
                u32 w = audio::mixer::write(stream, g_out + at * 2, (u32)(m - at));
                at += (int)w;
                if (!w) sched::nap(4);
            }
        }
        delete dec;
    }
}

bool start() {
    if (g_started) return true;
    if (!g_ring && !(g_ring = static_cast<u8*>(ui::allocBytes(RING)))) return false;
    int a = sched::create(netThread, 128 * 1024), b = sched::create(soundThread, 128 * 1024);
    if (a < 0 || b < 0) return false;
    sched::setName(a, "Радио: связь");
    sched::setName(b, "Радио: звук");
    g_started = true;
    return true;
}
}

void tune(const char* url) {
    if (!start()) return;
    Guard g(g_lock);
    copyPart(g_url, sizeof(g_url), url, url + strlen(url));
    g_title[0] = 0; g_err[0] = 0;
    g_kbps = 0;
    g_state = ST_CONNECT;
    g_on = true;
    g_gen = g_gen + 1;
}

void off() {
    Guard g(g_lock);
    if (!g_on) return;
    g_on = false;
    g_title[0] = 0;
    g_state = ST_OFF;
    g_gen = g_gen + 1;
}

State state() { return g_state; }
const char* error() { return g_err; }
int kbps() { return g_kbps; }
int buffered() { u64 n = g_ringGen == g_gen ? g_wr - g_rd : 0; return n >= PREBUFFER ? 100 : (int)(n * 100 / PREBUFFER); }

int title(char* out, int cap) {
    Guard g(g_lock);
    int i = 0;
    for (; g_title[i] && i < cap - 1; ++i) out[i] = g_title[i];
    out[i] = 0;
    return i;
}

void noise(int level, int whistleHz) {
    if (level > 0 && !start()) return;
    g_whistle = whistleHz;
    g_noise = level;
}
}

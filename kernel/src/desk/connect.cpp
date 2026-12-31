// ЫвакОС - служба Ывак Connect (см. connect.hpp).
#include "connect.hpp"
#include "../profile.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../audio/audio.hpp"
#include "../audio/mic.hpp"
#include "../audio/mixer.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/camera.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../media/mp4live.hpp"
#include "../media/rec_plan.hpp"
#include "../net/link_proto.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/icons.hpp"
#include "../ui/locale.hpp"
#include "../apps/shell.hpp"

namespace yvak::desk::connect {
namespace mixer = audio::mixer;
using namespace link;
namespace {
constexpr int UNPROVEN = 2;                       // непроверенных соединений с одного адреса
constexpr int CONNS = 8, HELLO_MS = 3000, IO_MS = 15000, POLL_MS = 50, SILENT_MS = 40000;
constexpr u64 STACK = 512 * 1024;
constexpr u32 TX_CAP = MAX_BODY + 64;
constexpr u32 RING = 24000, SOUND_PART = 960, JITTER = 4800;      // полсекунды, 20 мс, 100 мс
constexpr int LIVE_FPS = 30, STILL_MS = 1000;
constexpr int CLIP_MAX = 200 * 1024, LIST_MAX = 256 * 1024, ICON = 48;
constexpr u64 FILE_IN_MEMORY = 256ull << 20;
constexpr u32 FILE_PIECE = 256 * 1024;
constexpr u32 BIG_PIECE = 1024 * 1024;
// Сколько ждёт отправки, прежде чем звук и кадры начнут пропускаться: сеть запнулась, и
// лучше потерять кусок, чем потом отставать на секунды.
constexpr u32 SOUND_BEHIND = 48000, VIDEO_BEHIND = 128 * 1024;   // 250 мс и около 130 мс

struct Known { u8 id[ID]; u8 key[KEY]; char name[64]; u32 seen; };

struct Conn {
    volatile int sock = -1;
    volatile bool ready = false;                  // ключ проверен
    volatile bool main = false;                   // назвалось: это пульт, а не подсобное соединение файла или экрана
    u8 id[ID] = {};
    char name[64] = {};
    Cipher rx, tx;
    u32 ip = 0;                                   // с кем говорим; до проверки ключа мест на адрес немного
    Mutex lock;                                   // запись в сокет и счётчик tx
    u8 *in = nullptr, *out = nullptr;
    u64 heard = 0;
    u32 clipSeen = 0, statusSeen = 0;
    volatile bool wantScreen = false, wantSound = false, wantMic = false;
    volatile int wantCam = -1;
    int sound = -1;                               // поток микшера: звук телефона
    int soundCh = 2;
    bool soundWait = false;
    // Файл с телефона
    fs::BigWrite big;
    bool taking = false, parts = false;
    char path[700] = {}, base[256] = {};
    u64 size = 0, done = 0;
    u8* mem = nullptr;
    u32 held = 0;
    media::LiveDecoder* dec = nullptr;
};

// ---- события для потока интерфейса ----
enum Act : u8 { A_MOVE, A_BUTTON, A_WHEEL, A_POINT, A_KEY, A_CHAR, A_LAUNCH, A_CLIP, A_VOLUME, A_POWER, A_NOTE, A_SCREEN, A_FILE };
struct Event { u8 what; i32 a, b; char* text; };
constexpr int EVENTS = 1024;
Event g_ev[EVENTS];
int g_evHead = 0, g_evCount = 0;
Mutex g_evLock;

Conn g_conn[CONNS];
Known g_known[MAX_PHONES];
int g_nknown = 0;
Mutex g_lock;                                     // g_known, ключ привязки
u8 g_self[ID] = {}, g_pairKey[KEY] = {};
volatile bool g_pairing = false, g_wantOpen = false, g_locked = true;
volatile int g_listen = -1;
volatile u32 g_version = 0, g_status = 1, g_clip = 0;
bool g_threads = false, g_loaded = false;
char g_owner[256] = "";
bool g_input = true, g_screen = true, g_files = true;
bool g_watch = false;                             // камера и микрофон: только с явного согласия

char* g_clipText = nullptr;                       // копия буфера для сетевых потоков
int g_clipLen = 0;
u32 g_clipSerial = 0;
Mutex g_clipLock;

// Поиск: ответ шлёт поток интерфейса, а не обработчик пакета.
volatile u32 g_probeIp = 0;
volatile u16 g_probePort = 0;

// ---- картинка телефону ----
struct Live {
    Surface shot;
    volatile bool full = false;
    media::rec::Pacer pace;
    volatile u32 asked = 0;                       // растёт с каждой просьбой показать экран
    u32 drawn = 0;
    u64 last = 0, start = 0;
    Point cursor;
    volatile u32 cursorAt = 0;
    Rect area;
} g_live;

// ---- картинка с телефона ----
Surface g_phone;
u32 g_phoneSeq = 0;
char g_phoneName[64] = "";
volatile bool g_phoneOn = false;
Mutex g_phoneLock;

u64 now() { u64 hz = pit::hz(); return hz ? pit::ticks() * 1000 / hz : 0; }
void bump() { g_version = g_version + 1; }
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
const char* leaf(const char* p) { const char* n = p; for (; *p; ++p) if (*p == '/') n = p + 1; return n; }
void cat(char* d, const char* s, int cap) { int n = (int)strlen(d); if (n < cap) scopy(d + n, s, cap - n); }
void catNum(char* d, u64 v, int cap) { char t[24]; int k = 23; t[k] = 0; do t[--k] = (char)('0' + v % 10); while (v /= 10); cat(d, t + k, cap); }

// Имя из сети: без управляющих знаков и не длиннее места.
void cleanName(char* d, const u8* s, int n, int cap) {
    int k = 0;
    for (int i = 0; i < n && k < cap - 1; ++i) if (s[i] >= ' ' && s[i] != 0x7F) d[k++] = (char)s[i];
    while (k && ((u8)d[k - 1] & 0xC0) == 0x80 && k == cap - 1) --k;
    d[k] = 0;
}

void post(u8 what, i32 a = 0, i32 b = 0, const u8* text = nullptr, u32 n = 0) {
    char* t = nullptr;
    if (text) {
        t = static_cast<char*>(allocBytes(n + 1));
        if (!t) return;
        memcpy(t, text, n);
        t[n] = 0;
    }
    MutexGuard g(g_evLock);
    if (g_evCount == EVENTS) { if (t) freeBytes(t); return; }
    g_ev[(g_evHead + g_evCount++) % EVENTS] = Event{ what, a, b, t };
}
bool take(Event& e) {
    MutexGuard g(g_evLock);
    if (!g_evCount) return false;
    e = g_ev[g_evHead];
    g_evHead = (g_evHead + 1) % EVENTS;
    --g_evCount;
    return true;
}

// ---- записи ----
bool sendAll(int s, const u8* p, u32 n) {
    while (n) {
        int k = net::tcpSend(s, p, (int)(n < 65536 ? n : 65536), IO_MS);
        if (k <= 0) return false;
        p += k; n -= (u32)k;
    }
    return true;
}
bool send(Conn& c, u8 what, const void* a = nullptr, u32 an = 0, const void* b = nullptr, u32 bn = 0) {
    if (!c.ready || an + bn + 1 > MAX_BODY) return false;
    MutexGuard g(c.lock);
    if (!c.ready || c.sock < 0) return false;
    c.out[4] = what;
    if (an) memcpy(c.out + 5, a, an);
    if (bn) memcpy(c.out + 5 + an, b, bn);
    u32 n = c.tx.seal(c.out, an + bn + 1);
    if (sendAll(c.sock, c.out, n)) return true;
    c.ready = false;
    return false;
}
u32 behind(const Conn& c) { u32 a, q, w, s; net::tcpDebug(c.sock, &a, &q, &w, &s); return q; }
bool sendText(Conn& c, u8 what, const char* s) { return send(c, what, s, (u32)strlen(s)); }

// 1 прочитано, 0 пока ничего нет, -1 конец. Начатое дочитываем до конца.
int recvAll(int s, u8* p, u32 n, bool mayWait, u64 limit = IO_MS) {
    u32 got = 0;
    u64 t0 = now();
    while (got < n) {
        int k = net::tcpRecv(s, p + got, (int)(n - got), POLL_MS);
        if (k == -2) {
            if (!got && mayWait) return 0;
            if (now() - t0 > limit || g_listen < 0) return -1;
            continue;
        }
        if (k <= 0) return -1;
        got += (u32)k;
    }
    return 1;
}
int receive(Conn& c, u32& len) {
    u8 head[4];
    int r = recvAll(c.sock, head, 4, true);
    if (r <= 0) return r;
    len = get32(head);
    if (!len || len > MAX_BODY) return -1;
    if (recvAll(c.sock, c.in, len + TAG, false) != 1 || !c.rx.open(head, c.in, len)) return -1;
    c.heard = now();
    return 1;
}

// ---- привязанные телефоны ----
fs::Node* storeDir() { return appDataDir("connect"); }
void saveKnown() {
    char* b = static_cast<char*>(allocBytes(MAX_PHONES * 220 + 64));
    if (!b) return;
    b[0] = 0;
    const int cap = MAX_PHONES * 220 + 64;
    char h[KEY * 2 + 1];
    hexOf(g_self, ID, h);
    cat(b, h, cap); cat(b, "\n", cap);
    for (int i = 0; i < g_nknown; ++i) {
        hexOf(g_known[i].id, ID, h); cat(b, h, cap); cat(b, " ", cap);
        hexOf(g_known[i].key, KEY, h); cat(b, h, cap); cat(b, " ", cap);
        catNum(b, g_known[i].seen, cap); cat(b, " ", cap); cat(b, g_known[i].name, cap); cat(b, "\n", cap);
    }
    if (fs::Node* d = storeDir()) {
        d->mode = 0700;
        writeAll(d, "phones", b, (int)strlen(b));
        if (fs::Node* f = fs::find(d, "phones")) f->mode = 0600;
    }
    for (int i = 0; b[i]; ++i) b[i] = 0;
    freeBytes(b);
}
void loadKnown() {
    g_nknown = 0;
    fs::Node* d = storeDir();
    fs::Node* f = d ? fs::find(d, "phones") : nullptr;
    char* s = f ? readAll(f, nullptr) : nullptr;
    bool self = s && unhex(s, ID, g_self) && s[ID * 2] == '\n';
    const char* p = self ? s + ID * 2 + 1 : "";
    while (*p && g_nknown < MAX_PHONES) {
        const char* e = p;
        while (*e && *e != '\n') ++e;
        Known k{};
        if (e - p > ID * 2 + KEY * 2 + 4 && unhex(p, ID, k.id) && unhex(p + ID * 2 + 1, KEY, k.key)) {
            const char* q = p + ID * 2 + KEY * 2 + 2;
            while (*q >= '0' && *q <= '9') k.seen = k.seen * 10 + (u32)(*q++ - '0');
            if (*q == ' ') ++q;
            cleanName(k.name, reinterpret_cast<const u8*>(q), (int)(e - q), sizeof(k.name));
            g_known[g_nknown++] = k;
        }
        p = *e ? e + 1 : e;
    }
    if (s) freeBytes(s);
    if (!self) net::tls::randomBytes(g_self, ID);
}

// ---- файлы ----
// Телефон видит только домашнюю папку. Проверка по узлам, а не по строке: ".." и ссылки не обманут.
fs::Node* allowed(const char* path) {
    fs::Node* home = homeDir();
    fs::Node* n = path[0] ? fs::lookup(path, home) : home;
    if (!home || !n || (n != home && !fs::isAncestor(home, n))) return nullptr;
    // Ключи, пароли и настройки системы лежат в .ывак: их не отдаём.
    for (fs::Node* p = n; p && p != home; p = p->parent) if (p->name[0] == '.') return nullptr;
    return fs::permits(n, fs::UID_USER, fs::M_R) ? n : nullptr;
}
void sendList(Conn& c, const char* path) {
    char* b = static_cast<char*>(allocBytes(LIST_MAX + 1024));
    if (!b) return;
    int n = 0;
    auto add = [&](const char* s) { while (*s && n < LIST_MAX) b[n++] = *s++; };
    {
        MutexGuard g(fs::treeLock());
        fs::Node* d = allowed(path);
        if (d && d->isDir) {
            char p[700], num[24];
            fs::pathOf(d, p, sizeof(p));
            add(p); add("\n");
            fs::list(d);
            for (fs::Node* f = d->firstChild; f && n < LIST_MAX - 600; f = f->nextSibling) {
                if (f->name[0] == '.' || (f->flags & fs::NF_HIDDEN)) continue;
                num[0] = 0;
                catNum(num, f->isDir ? 0 : fs::sizeOf(f), sizeof(num));
                add(f->isDir ? "d " : "f "); add(num); add(" "); add(f->name); add("\n");
            }
        }
    }
    send(c, M_LIST, b, (u32)n);
    freeBytes(b);
}
void giveFile(Conn& c, const char* path) {
    u64 size = 0;
    char name[256] = "", full[700];
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = allowed(path);
        if (f && !f->isDir) { size = fs::sizeOf(f); scopy(name, f->name, sizeof(name)); fs::pathOf(f, full, sizeof(full)); }
    }
    u8* buf = name[0] ? static_cast<u8*>(allocBytes(FILE_PIECE)) : nullptr;
    if (!buf) { sendText(c, M_RESULT, "Файл не нашёлся"); return; }
    u8 head[8];
    put64(head, size);
    bool ok = send(c, M_FILE, head, 8, name, (u32)strlen(name));
    for (u64 off = 0; ok && off < size;) {
        u32 n = size - off < FILE_PIECE ? (u32)(size - off) : FILE_PIECE;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* f = allowed(full);
            ok = f && !f->isDir && fs::readAt(f, off, buf, n) == (i64)n;
        }
        ok = ok && !g_locked && send(c, M_DATA, buf, n);
        off += n;
    }
    freeBytes(buf);
    send(c, M_END, ok ? "" : "x", ok ? 0 : 1);
}

void fileDrop(Conn& c) {
    if (!c.taking) return;
    if (c.parts) fs::bigAbort(c.big);
    if (c.mem) freeBytes(c.mem);
    c.mem = nullptr; c.taking = c.parts = false;
    MutexGuard g(fs::treeLock());
    if (fs::Node* f = fs::lookup(c.path, nullptr)) fs::remove(f);
}
bool fileBegin(Conn& c, const u8* p, u32 n) {
    fileDrop(c);
    if (n < 9) return false;
    char name[256], free[256];
    c.size = get64(p);
    cleanName(name, p + 8, (int)(n - 8), sizeof(name));
    c.done = c.held = 0;
    MutexGuard g(fs::treeLock());
    fs::Node* d = userDir("Загрузки");
    if (!d) return false;
    fs::downloadName(d, name[0] && name[0] != '.' && fs::validName(name) ? name : "Файл с телефона", free, sizeof(free));
    fs::Node* f = fs::createFile(d, free);
    if (!f) return false;
    fs::pathOf(f, c.path, sizeof(c.path));
    scopy(c.base, free, sizeof(c.base));
    c.taking = true;
    c.parts = c.size && (f->flags & fs::NF_EXTERNAL) && fs::bigBegin(f, c.size, c.big);
    if (!c.parts && c.size > FILE_IN_MEMORY) return false;
    c.mem = static_cast<u8*>(allocBytes(c.parts ? BIG_PIECE : c.size + 1));
    return c.mem != nullptr;
}
bool fileData(Conn& c, const u8* p, u32 n) {
    if (!c.taking || c.done + n > c.size) return false;
    while (n) {
        if (!c.parts) { memcpy(c.mem + c.done, p, n); c.done += n; return true; }
        u32 k = BIG_PIECE - c.held < n ? BIG_PIECE - c.held : n;
        memcpy(c.mem + c.held, p, k);
        c.held += k; c.done += k; p += k; n -= k;
        if (c.held == BIG_PIECE || c.done == c.size) {
            if (!fs::bigPart(c.big, c.done - c.held, c.mem, c.held)) return false;
            c.held = 0;
        }
    }
    return true;
}
bool fileEnd(Conn& c) {
    if (!c.taking || c.done != c.size) return false;
    bool ok;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(c.path, nullptr);
        ok = f && (c.parts ? fs::bigCommit(f, c.big) : !c.size || fs::write(f, reinterpret_cast<const char*>(c.mem), c.size, false));
    }
    if (!ok) return false;
    freeBytes(c.mem);
    c.mem = nullptr; c.taking = c.parts = false;
    post(A_FILE, 0, 0, reinterpret_cast<const u8*>(c.path), (u32)strlen(c.path));
    return true;
}

// ---- список программ со значками ----
void sendApps(Conn& c) {
    u8* b = static_cast<u8*>(allocBytes(600 + ICON * ICON * 4));
    if (!b) return;
    for (int i = 0; i < appCount(); ++i) {
        const AppInfo* a = appAt(i);
        const char* name = ui::locale::tr(a->name);
        u32 n = 0, idn = (u32)strlen(a->id), nn = (u32)strlen(name);
        if (idn > 255 || nn > 255) continue;
        b[n++] = (u8)idn; memcpy(b + n, a->id, idn); n += idn;
        b[n++] = (u8)nn; memcpy(b + n, name, nn); n += nn;
        const Image* img = icons::find(a->icon, ICON);
        int side = img && img->kind == 1 && img->w == img->h && img->w <= ICON ? img->w : 0;
        b[n++] = (u8)side;
        if (side) { memcpy(b + n, img->data, (u64)(side * side * 4)); n += (u32)(side * side * 4); }
        if (!send(c, M_APPS, b, n)) break;
    }
    send(c, M_APPS);
    freeBytes(b);
}

// ---- звук телефона ----
void phoneSound(Conn& c, const u8* p, u32 n) {
    if (c.sound < 0) return;
    u32 frames = n / (u32)(c.soundCh * 2);
    // Запас доиграл: сеть запиналась. Копим заново, иначе дальше звук идёт клочками.
    if (!c.soundWait && !mixer::queued(c.sound)) { mixer::pause(c.sound, true); c.soundWait = true; }
    mixer::write(c.sound, reinterpret_cast<const i16*>(p), frames);     // лишнее отбрасывается, задержка не растёт
    if (c.soundWait && mixer::queued(c.sound) >= JITTER) { mixer::pause(c.sound, false); c.soundWait = false; }
}
void phoneSoundOff(Conn& c) { if (c.sound >= 0) mixer::close(c.sound); c.sound = -1; }

void phoneVideo(Conn& c, const u8* p, u32 n) {
    static Surface next;                                                  // пишет один поток: картинка одна
    if (!c.dec || !g_phoneOn || n < 5) return;
    MutexGuard g(g_phoneLock);
    if (!c.dec->frame(p + 4, (int)(n - 4), next)) return;
    Surface t = g_phone; g_phone = next; next = t;
    ++g_phoneSeq;
}
void phoneVideoOff(Conn& c) {
    if (!c.dec) return;
    delete c.dec;
    c.dec = nullptr;
    g_phoneOn = false;
}

// ---- разбор ----
void sendStatus(Conn& c) {
    u8 b[8 + 64];
    b[0] = (u8)audio::volume();
    b[1] = (u8)((g_locked ? 1 : 0) | (g_input ? 2 : 0) | (g_screen ? 4 : 0) | (g_files ? 8 : 0) | (g_watch ? 16 : 0));
    put16(b + 2, (u32)g_live.area.w); put16(b + 4, (u32)g_live.area.h);
    send(c, M_STATUS, b, 6);
}
void sendClip(Conn& c) {
    MutexGuard g(g_clipLock);
    if (g_clipText) send(c, M_CLIP, g_clipText, (u32)g_clipLen);
}

bool handleInput(u8 what, const u8* p, u32 n) {
    switch (what) {
        case M_MOVE: if (n >= 4) post(A_MOVE, (i16)get16(p), (i16)get16(p + 2)); return true;
        case M_BUTTON: if (n >= 2 && p[0] >= 1 && p[0] <= 3) post(A_BUTTON, p[0], p[1] != 0); return true;
        case M_WHEEL: if (n >= 1) post(A_WHEEL, (i8)p[0]); return true;
        case M_POINT: if (n >= 4) post(A_POINT, (i32)get16(p), (i32)get16(p + 2)); return true;
        case M_KEY: if (n >= 3) post(A_KEY, (i32)get16(p), p[2] != 0); return true;
        case M_TEXT:
            for (u32 i = 0; i < n && i < 4096;) { u32 cp; i += (u32)utf8Decode(reinterpret_cast<const char*>(p) + i, (int)(n - i), cp); if (cp) post(A_CHAR, (i32)cp); }
            return true;
        default: return false;
    }
}
// Что можно, только когда человек уже вошёл: файлы, программы, буфер.
bool handleOpen(Conn& c, u8 what, const u8* p, u32 n) {
    char path[700];
    auto text = [&]() { cleanName(path, p, (int)(n < 699 ? n : 699), sizeof(path)); return path; };
    bool files = g_files && !g_locked;
    switch (what) {
        case M_APPS: if (!g_locked) sendApps(c); return true;
        case M_LAUNCH: if (!g_locked && g_input) post(A_LAUNCH, 0, 0, p, n < 64 ? n : 64); return true;
        case M_CLIP: if (!g_locked && g_input && n <= CLIP_MAX) post(A_CLIP, 0, 0, p, n); return true;
        case M_NOTE: if (!g_locked && n <= 1024) post(A_NOTE, 0, 0, p, n); return true;
        case M_LIST: if (files) sendList(c, text()); else sendText(c, M_RESULT, "Файлы закрыты"); return true;
        case M_GET: if (files) giveFile(c, text()); else sendText(c, M_RESULT, "Файлы закрыты"); return true;
        case M_FILE: if (!files || !fileBegin(c, p, n)) { fileDrop(c); sendText(c, M_RESULT, "Файл не принят"); } return true;
        case M_DATA: if (c.taking && !fileData(c, p, n)) { fileDrop(c); sendText(c, M_RESULT, "Файл не записался"); } return true;
        case M_END: if (!c.taking) return true; if (fileEnd(c)) send(c, M_RESULT); else { fileDrop(c); sendText(c, M_RESULT, "Файл не записался"); } return true;
        default: return false;
    }
}
// Камеры строками "номер имя", последней строкой микрофон, если он есть: "m имя".
void sendCams(Conn& c) {
    char t[camera::MAX * 80 + 160] = "", nm[64];
    for (int i = 0; i < camera::MAX; ++i)
        if (camera::name(i, nm, sizeof(nm))) { catNum(t, (u32)i, sizeof(t)); cat(t, " ", sizeof(t)); cat(t, nm, sizeof(t)); cat(t, "\n", sizeof(t)); }
    if (audio::mic::available()) { cat(t, "m ", sizeof(t)); cat(t, audio::mic::name(), sizeof(t)); cat(t, "\n", sizeof(t)); }
    sendText(c, M_CAMS, t);
}
void handle(Conn& c, u8 what, const u8* p, u32 n) {
    if (handleInput(what, p, g_input ? n : 0) || handleOpen(c, what, p, n)) return;
    switch (what) {
        case M_PING: send(c, M_PING); return;
        case M_INFO:
            cleanName(c.name, p, (int)n, sizeof(c.name));
            // Телефон вернулся, а прошлый пульт ещё числится живым: он занимал бы место до SILENT_MS.
            if (!c.main) for (Conn& o : g_conn) if (&o != &c && o.main && o.ready && same(o.id, c.id, ID)) o.ready = false;
            c.main = true;
            bump();
            return;
        case M_SCREEN_ON:
            if (!g_screen) return;
            for (Conn& o : g_conn) o.wantScreen = false;
            g_live.last = 0;
            g_live.asked = g_live.asked + 1;              // новый зритель начинает с ключевого кадра
            c.wantScreen = true;
            return;
        case M_SCREEN_OFF: c.wantScreen = false; return;
        case M_SOUND_ON: if (g_screen) { for (Conn& o : g_conn) o.wantSound = false; c.wantSound = true; } return;
        case M_SOUND_OFF: c.wantSound = false; return;
        case M_CAMS: if (g_watch) sendCams(c); return;
        case M_CAM_ON:
            if (!g_watch || n < 1 || p[0] >= camera::MAX) return;
            for (Conn& o : g_conn) o.wantCam = -1;
            c.wantCam = p[0];
            return;
        case M_CAM_OFF: c.wantCam = -1; return;
        case M_MIC_ON: if (g_watch) { for (Conn& o : g_conn) o.wantMic = false; c.wantMic = true; } return;
        case M_MIC_OFF: c.wantMic = false; return;
        case M_PSOUND_ON: {
            phoneSoundOff(c);
            u32 rate = n >= 5 ? get32(p) : 0;
            c.soundCh = n >= 5 && p[4] == 1 ? 1 : 2;
            if (rate < 8000 || rate > 96000) return;
            c.sound = mixer::open(c.name[0] ? c.name : "Телефон", rate, c.soundCh, mixer::CAT_MUSIC, rate / 2);
            if (c.sound >= 0) { mixer::pause(c.sound, true); c.soundWait = true; }
            return;
        }
        case M_PSOUND: phoneSound(c, p, n); return;
        case M_PSOUND_OFF: phoneSoundOff(c); return;
        case M_PSCREEN_ON:
            phoneVideoOff(c);
            // Тот же телефон переподключился: его прежний показ закрываем и ждём, пока освободит экран.
            for (Conn& o : g_conn) if (&o != &c && o.ready && o.dec && same(o.id, c.id, ID)) o.ready = false;
            for (int i = 0; i < 100 && g_phoneOn && !g_locked; ++i) sched::nap(10);
            if (g_locked || g_phoneOn) { sendText(c, M_RESULT, "Экран занят"); return; }
            c.dec = new media::LiveDecoder();
            if (!c.dec || !c.dec->open()) { phoneVideoOff(c); return; }
            scopy(g_phoneName, c.name, sizeof(g_phoneName));
            g_phoneOn = true;
            post(A_SCREEN);
            return;
        case M_PVIDEO: if (c.dec && !g_phoneOn) { send(c, M_PSCREEN_OFF); phoneVideoOff(c); } else phoneVideo(c, p, n); return;
        case M_PSCREEN_OFF: phoneVideoOff(c); return;
        case M_VOLUME: if (n >= 1 && g_input) post(A_VOLUME, p[0] > 100 ? 100 : p[0]); return;
        case M_POWER: if (n >= 1 && g_input) post(A_POWER, p[0]); return;
        default: return;
    }
}

// ---- соединение ----
bool homeAddress(u32 ip) {
    u8 a = (u8)(ip >> 24), b = (u8)(ip >> 16);
    return a == 10 || a == 127 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32) || (a == 169 && b == 254);
}
bool handshake(Conn& c) {
    u8 hello[HELLO], ans[ANSWER], want[MAC], mac[MAC], psk[KEY], rnd[48];
    if (recvAll(c.sock, hello, HELLO, false, HELLO_MS) != 1 || memcmp(hello, "YVC1", 4)) return false;
    bool pair = hello[4] == K_PAIR, found = false;
    {
        MutexGuard g(g_lock);
        if (pair && g_pairing) { memcpy(psk, g_pairKey, KEY); found = true; }
        for (int i = 0; !pair && i < g_nknown; ++i)
            if (same(g_known[i].id, hello + 5, ID)) { memcpy(psk, g_known[i].key, KEY); scopy(c.name, g_known[i].name, sizeof(c.name)); found = true; }
    }
    Keys k;
    net::tls::randomBytes(rnd, sizeof(rnd));
    if (!found) { ans[0] = 'Y'; ans[1] = 'V'; ans[2] = 'C'; ans[3] = '1'; ans[4] = R_UNKNOWN; sendAll(c.sock, ans, 5); return false; }
    bool ok = answer(hello, psk, rnd, ans, want, k) && sendAll(c.sock, ans, ANSWER) && recvAll(c.sock, mac, MAC, false, HELLO_MS) == 1 && same(mac, want, MAC);
    memset(rnd, 0, sizeof(rnd));
    if (!ok) { memset(psk, 0, KEY); klog::f("connect: ключ не подошёл\n"); return false; }
    memcpy(c.id, hello + 5, ID);
    memcpy(c.rx.key, k.toServer, KEY); memcpy(c.tx.key, k.toClient, KEY);
    c.rx.n = c.tx.n = 0;
    if (!pair) { c.ready = true; return true; }

    // Привязка: одноразовый ключ сгорает сразу, дальше у телефона свой постоянный.
    Known d{};
    {
        MutexGuard g(g_lock);
        if (!g_pairing || !same(psk, g_pairKey, KEY)) return false;
        g_pairing = false;
        memset(g_pairKey, 0, KEY);
        net::tls::randomBytes(d.id, ID);
        net::tls::randomBytes(d.key, KEY);
        scopy(d.name, "Телефон", sizeof(d.name));
        if (g_nknown == MAX_PHONES) { for (int i = 1; i < g_nknown; ++i) g_known[i - 1] = g_known[i]; --g_nknown; }
        g_known[g_nknown++] = d;
    }
    memcpy(c.id, d.id, ID);
    c.ready = true;
    u8 body[ID * 2 + KEY];
    memcpy(body, d.id, ID); memcpy(body + ID, d.key, KEY); memcpy(body + ID + KEY, g_self, ID);
    ok = send(c, M_PAIRED, body, sizeof(body), userLogin(), (u32)strlen(userLogin()));
    memset(&d, 0, sizeof(d)); memset(body, 0, sizeof(body)); memset(psk, 0, KEY);
    klog::f("connect: привязан новый телефон\n");
    post(A_NOTE, 1);
    return ok;
}
void closeConn(Conn& c) {
    c.ready = false;
    c.main = false;
    c.wantScreen = c.wantSound = c.wantMic = false;
    c.wantCam = -1;
    fileDrop(c); phoneSoundOff(c); phoneVideoOff(c);
    MutexGuard g(c.lock);
    if (c.sock >= 0) net::tcpClose(c.sock);
    c.sock = -1;
    memset(&c.rx, 0, sizeof(c.rx)); memset(&c.tx, 0, sizeof(c.tx));
    c.name[0] = 0;
    bump();
}
bool stillKnown(const Conn& c) {
    MutexGuard g(g_lock);
    for (int i = 0; i < g_nknown; ++i) if (same(g_known[i].id, c.id, ID)) return true;
    return false;
}
void serve(Conn& c) {
    if (!c.in) c.in = static_cast<u8*>(allocBytes(TX_CAP));
    if (!c.out) c.out = static_cast<u8*>(allocBytes(TX_CAP));
    if (!c.in || !c.out || !handshake(c)) return;
    c.heard = now();
    c.statusSeen = 0; c.clipSeen = g_clip;
    char host[64] = "ЫвакОС: ";
    cat(host, userLogin(), sizeof(host));
    sendText(c, M_INFO, host);
    bump();
    while (c.ready && g_listen >= 0) {
        u32 n = 0;
        int r = receive(c, n);
        const bool silent = now() - c.heard > (u64)SILENT_MS;
        if (r < 0 || silent || !stillKnown(c)) {
            if (c.main) klog::f("connect: телефон отключился: %s\n", silent ? "молчит" : r < 0 ? (net::tcpPoll(c.sock) & net::TCP_POLL_ERR ? net::lastError() : "закрыл соединение") : "отвязан");
            break;
        }
        if (r) handle(c, c.in[0], c.in + 1, n - 1);
        if (c.statusSeen != g_status) { c.statusSeen = g_status; sendStatus(c); }
        if (c.clipSeen != g_clip) { c.clipSeen = g_clip; if (!g_locked && g_input) sendClip(c); }
    }
}
[[noreturn]] void worker() {
    static volatile int next = 0;
    Conn& c = g_conn[__atomic_fetch_add(&next, 1, __ATOMIC_RELAXED)];
    for (;;) {
        int s = -1;
        u32 ip = 0;
        {
            MutexGuard g(g_lock);
            if (g_listen >= 0) s = net::tcpAccept(g_listen, &ip, nullptr);
        }
        if (s < 0) { sched::nap(g_listen >= 0 ? 30 : 300); continue; }
        int same = 0;
        {
            MutexGuard g(g_lock);
            for (const Conn& o : g_conn) if (o.sock >= 0 && !o.ready && o.ip == ip) ++same;
            c.ip = ip;
            c.sock = s;
        }
        if (homeAddress(ip) && same < UNPROVEN) serve(c);
        closeConn(c);
    }
}

// ---- экран и звук телефону ----
Conn* wanting(bool screen) { for (Conn& c : g_conn) if (c.ready && (screen ? c.wantScreen : c.wantSound)) return &c; return nullptr; }

[[noreturn]] void screenThread() {
    static media::LiveEncoder enc;
    Conn* was = nullptr;
    u32 cursorSeen = 0, asked = 0;
    media::rec::LiveRate rate;
    u64 stuck = 0;                                        // с какого времени сеть не берёт кадры
    bool told = false;
    for (;;) {
        Conn* c = wanting(true);
        if (!c) { if (was) enc.close(); was = nullptr; g_live.full = false; sched::nap(100); continue; }
        if (!g_live.full) {
            if (cursorSeen != g_live.cursorAt) {              // двигался только указатель
                cursorSeen = g_live.cursorAt;
                u8 h[8]; put32(h, 0); put16(h + 4, (u32)g_live.cursor.x); put16(h + 6, (u32)g_live.cursor.y);
                send(*c, M_VIDEO, h, 8);
            }
            sched::nap(4);
            continue;
        }
        if (behind(*c) > VIDEO_BEHIND) { if (!stuck) stuck = now(); sched::nap(4); continue; }
        if (rate.sent(now(), stuck ? now() - stuck : 0) && was) enc.setBitrate(rate.bits());
        stuck = 0;
        media::rec::FrameSize fs = media::rec::frameSize(g_live.shot.w, g_live.shot.h);
        if (c != was || asked != g_live.asked || enc.width() != fs.w || enc.height() != fs.h) {
            if (asked != g_live.asked) { rate = {}; told = false; }
            was = c; asked = g_live.asked;
            if (!enc.open(fs.w, fs.h, LIVE_FPS, rate.bits())) { c->wantScreen = false; g_live.full = false; continue; }
            u8 h[4]; put16(h, (u32)fs.w); put16(h + 2, (u32)fs.h);
            send(*c, M_VIDEO_HEAD, h, 4);
        }
        const u8* data = nullptr;
        u64 ms = now() - g_live.start;
        int n = enc.frame(g_live.shot, fs.step, ms, data);
        g_live.full = false;
        if (n < 0) { c->wantScreen = false; continue; }
        if (!n) continue;
        u8 h[8]; put32(h, (u32)ms); put16(h + 4, (u32)g_live.cursor.x); put16(h + 6, (u32)g_live.cursor.y);
        const u64 t0 = now();
        if (!send(*c, M_VIDEO, h, 8, data, (u32)n)) enc.forceKey();
        else if (!told) { told = true; klog::f("connect: экран %dx%d телефону, первый кадр %d КБ за %d мс\n", fs.w, fs.h, n / 1024, (int)(now() - t0)); }
    }
}
[[noreturn]] void soundThread() {
    static i16 ring[RING * 2], part[SOUND_PART * 2];
    bool open = false;
    for (;;) {
        Conn* c = wanting(false);
        if (!c) { if (open) { mixer::tapClose(1); open = false; } sched::nap(100); continue; }
        if (!open) { open = mixer::tapOpen(ring, RING, 1); if (!open) { sched::nap(200); continue; } }
        if (mixer::tapReady(1) < SOUND_PART) { sched::nap(5); continue; }
        u32 n = mixer::tapRead(part, SOUND_PART, 1);
        if (behind(*c) < SOUND_BEHIND) send(*c, M_SOUND, part, n * 4);
    }
}
// ---- камера и микрофон компьютера телефону ----
[[noreturn]] void camThread() {
    static u8* pic = nullptr;
    int view = -1, cam = -1;
    u32 seq = 0;
    for (;;) {
        Conn* c = nullptr;
        for (Conn& o : g_conn) if (o.ready && o.wantCam >= 0) c = &o;
        int want = c && g_watch ? c->wantCam : -1;
        if (want != cam) {
            camera::close(view);
            view = -1; cam = want; seq = 0;
            if (cam >= 0 && !pic) pic = static_cast<u8*>(allocBytes(MAX_BODY));
            if (cam >= 0 && pic) view = camera::open(cam);
        }
        if (!c || want < 0) { sched::nap(100); continue; }
        if (!camera::alive(view)) {
            camera::close(view);
            view = -1; cam = -1;
            c->wantCam = -1;
            send(*c, M_CAM_OFF);
            continue;
        }
        u32 n = camera::jpeg(view, pic, MAX_BODY - 1, seq);
        if (!n) { sched::nap(3); continue; }
        send(*c, M_CAM, pic, n);
    }
}
[[noreturn]] void micThread() {
    static i16 part[SOUND_PART];
    int id = -1;
    for (;;) {
        Conn* c = nullptr;
        for (Conn& o : g_conn) if (o.ready && o.wantMic) c = &o;
        if (!c || !g_watch) { if (id >= 0) { audio::mic::close(id); id = -1; } sched::nap(100); continue; }
        if (id < 0) { id = audio::mic::open(); if (id < 0) { c->wantMic = false; send(*c, M_MIC_OFF); continue; } }
        if (audio::mic::pending(id) < SOUND_PART) { sched::nap(5); continue; }
        u32 n = audio::mic::read(id, part, SOUND_PART);
        send(*c, M_MIC, part, n * 2);
    }
}
bool startThreads() {
    if (g_threads) return true;
    constexpr void (*OWN[])() = { screenThread, soundThread, camThread, micThread };
    for (int i = 0; i < CONNS + (int)(sizeof(OWN) / sizeof(OWN[0])); ++i) {
        int id = sched::create(i < CONNS ? worker : OWN[i - CONNS], i == CONNS ? 1024 * 1024 : STACK);
        if (id < 0) return false;
        sched::setName(id, "Ывак Connect");
    }
    g_threads = true;
    return true;
}

bool onProbe(u32 src, u32, u16 port, u16, const u8* d, int n) {
    if (!isProbe(d, n)) return false;
    if (homeAddress(src)) { g_probePort = port; g_probeIp = src; }
    return true;
}

void openPort(bool on) {
    if (on == (g_listen >= 0)) return;
    if (on && !startThreads()) return;
    MutexGuard g(g_lock);
    if (on) { g_listen = net::tcpListen(0, PORT, 4); if (g_listen >= 0) net::setUdpService(PORT, onProbe); }
    else { net::setUdpService(0, nullptr); net::tcpUnlisten(g_listen); g_listen = -1; }
    klog::f("connect: порт %s\n", g_listen >= 0 ? "открыт" : "закрыт");
    bump();
}

// ---- поток интерфейса ----
int g_buttons = 0, g_remX = 0, g_remY = 0;
void moveBy(int dx, int dy) {
    Point p = wm::cursorPos();
    // Как у мыши: быстрое движение идёт дальше.
    int far = iabs(dx) + iabs(dy), gain = 8 + (far > 24 ? 12 : far / 2);
    int nx = dx * gain + g_remX, ny = dy * gain + g_remY;
    g_remX = nx % 8; g_remY = ny % 8;
    wm::pointerInput(p.x + nx / 8, p.y + ny / 8, g_buttons, 0);
}
void typeChar(u32 cp) {
    KeyEvent e{ cp, (u16)(cp == '\n' ? keyboard::K_ENTER : cp == '\b' ? keyboard::K_BACKSPACE : cp < 128 ? cp : 0), 0, true };
    if (cp == '\n' || cp == '\b') e.cp = 0;
    wm::keyInput(e);
    e.down = false;
    wm::keyInput(e);
}
void power(int what) {
    if (what == 1) lock();
    else if (what == 2 && !g_locked) shutdown();
    else if (what == 3 && !g_locked) reboot();
}
void run(const Event& e) {
    Point p = wm::cursorPos();
    switch (e.what) {
        case A_MOVE: moveBy(e.a, e.b); break;
        case A_BUTTON: { int bit = e.a == 1 ? BTN_LEFT : e.a == 2 ? BTN_RIGHT : BTN_MIDDLE; g_buttons = e.b ? g_buttons | bit : g_buttons & ~bit; wm::pointerInput(p.x, p.y, g_buttons, 0); break; }
        case A_WHEEL: wm::pointerInput(p.x, p.y, g_buttons, e.a); break;
        case A_POINT: wm::pointerInput(g_live.area.x + e.a * g_live.area.w / 65536, g_live.area.y + e.b * g_live.area.h / 65536, g_buttons, 0); break;
        case A_KEY: keyboard::injectScancode((u8)(e.a & 0x7F), !e.b, e.a & 0x100); break;
        case A_CHAR: typeChar((u32)e.a); break;
        case A_LAUNCH: if (findApp(e.text)) launch(e.text); break;
        case A_CLIP: clipboard::set(e.text, (int)strlen(e.text)); g_clipSerial = clipboard::serial(); break;
        case A_VOLUME: audio::setVolume(e.a); break;
        case A_POWER: power(e.a); break;
        case A_NOTE:
            if (e.a == 1) { saveKnown(); notify("Ывак Connect", "Телефон привязан. Отвязать можно в окне Connect.", "smartphone", N_OK); break; }
            if (e.text) { char* t = e.text; while (*t && *t != '\n') ++t; if (*t) *t++ = 0; notify(e.text, t, "smartphone", N_INFO); }
            break;
        case A_SCREEN: launch("phonescreen"); break;
        case A_FILE: notify("Получен файл с телефона", leaf(e.text), "download", N_OK); break;
        default: break;
    }
    if (e.text) freeBytes(e.text);
}
void capture() {
    Rect at = wm::primaryArea();
    if (at.w != g_live.area.w || at.h != g_live.area.h || at.x != g_live.area.x) { g_live.area = at; g_status = g_status + 1; }
    if (!wanting(true)) return;
    Point p = wm::cursorPos();
    p.x -= at.x; p.y -= at.y;
    if (p.x != g_live.cursor.x || p.y != g_live.cursor.y) { g_live.cursor = p; g_live.cursorAt = g_live.cursorAt + 1; }
    u64 t = now();
    if (g_live.full || !g_live.pace.due(t)) return;
    u32 drawn = wm::flushes();
    if (g_live.last && drawn == g_live.drawn && t - g_live.last < (u64)STILL_MS) return;
    if (!wm::copyRegion(at, g_live.shot)) return;
    g_live.drawn = drawn; g_live.last = t;
    if (!g_live.start) g_live.start = t;
    asm volatile("" ::: "memory");
    g_live.full = true;
}
void watchClipboard() {
    if (clipboard::serial() == g_clipSerial || clipboard::secret()) return;
    g_clipSerial = clipboard::serial();
    int n = clipboard::length();
    if (n <= 0 || n > CLIP_MAX) return;
    char* t = static_cast<char*>(allocBytes((u64)n));
    if (!t) return;
    memcpy(t, clipboard::get(), (u64)n);
    MutexGuard g(g_clipLock);
    if (g_clipText) freeBytes(g_clipText);
    g_clipText = t; g_clipLen = n;
    g_clip = g_clip + 1;
}
void answerProbe() {
    u32 ip = g_probeIp;
    if (!ip) return;
    g_probeIp = 0;
    u8 b[4 + ID + 2 + 64];
    memcpy(b, "YVC!", 4);
    memcpy(b + 4, g_self, ID);
    put16(b + 4 + ID, PORT);
    char name[64] = "ЫвакОС";
    int n = (int)strlen(name);
    memcpy(b + 6 + ID, name, (u64)n);
    net::udpSendTo(ip, PORT, g_probePort, b, 6 + ID + n);
}
// Камеру или микрофон включили с телефона: сказать об этом сидящему за компьютером.
void tellWatching() {
    static bool cam = false, mic = false;
    bool c = watching(true), m = watching(false);
    if ((c && !cam) || (m && !mic)) notify("Ывак Connect", c && m ? "Телефон смотрит камеру и слушает микрофон" : c ? "Телефон смотрит камеру" : "Телефон слушает микрофон", c ? "video" : "mic-vocal", N_WARN);
    if (c != cam || m != mic) { cam = c; mic = m; }
    static u8 was = 0;
    if (const u8 b = busy(); b != was) { was = b; bump(); }
}
// Имена и время последней встречи: телефон называет себя уже после входа.
void keepNames() {
    bool changed = false;
    {
        MutexGuard g(g_lock);
        for (const Conn& c : g_conn)
            for (int i = 0; c.ready && i < g_nknown; ++i) {
                if (!same(g_known[i].id, c.id, ID)) continue;
                u32 t = fs::nowStamp();
                if (c.name[0] && strcmp(c.name, g_known[i].name)) { scopy(g_known[i].name, c.name, sizeof(g_known[i].name)); changed = true; }
                if (t > g_known[i].seen + 3600) { g_known[i].seen = t; changed = true; }
            }
    }
    if (changed) { saveKnown(); bump(); }
}
}

bool watching(bool cam) { for (const Conn& c : g_conn) if (c.ready && (cam ? c.wantCam >= 0 : c.wantMic)) return true; return false; }
namespace {
u8 busyOf(const Conn& c) {
    if (!c.ready) return 0;
    return (u8)((c.wantScreen ? SCREEN_OUT : 0) | (c.wantSound ? SOUND_OUT : 0) | (c.dec ? SCREEN_IN : 0) | (c.sound >= 0 ? SOUND_IN : 0) | (c.wantCam >= 0 ? CAM_OUT : 0) | (c.wantMic ? MIC_OUT : 0));
}
}
u8 busy() { u8 b = 0; for (const Conn& c : g_conn) b |= busyOf(c); return b; }
const char* busyText(u8 bit) {
    switch (bit) {
        case SCREEN_OUT: return "Телефон смотрит экран компьютера";
        case SOUND_OUT: return "Звук идёт из компьютера в телефон";
        case SCREEN_IN: return "Экран телефона виден на компьютере";
        case SOUND_IN: return "Звук идёт из телефона в компьютер";
        case CAM_OUT: return "Телефон смотрит камеру компьютера";
        case MIC_OUT: return "Телефон слушает микрофон компьютера";
        default: return "";
    }
}
const char* busyIcon(u8 bit) {
    switch (bit) {
        case SCREEN_OUT: return "monitor";
        case SOUND_OUT: case SOUND_IN: return "volume-2";
        case SCREEN_IN: return "smartphone";
        case CAM_OUT: return "video";
        default: return "mic-vocal";
    }
}
bool enabled() { return cfgInt("connect.on", 1) != 0 && profile::appAllowed("connect"); }
void setEnabled(bool on) { setCfgInt("connect.on", on); bump(); }
bool listening() { return g_listen >= 0; }
u32 version() { return g_version; }

void tick() {
    static u64 slow = 0;
    static int volume = -1;
    if (strcmp(g_owner, shell::userHome()) || !g_loaded) {     // вошёл другой человек: у него свои телефоны
        openPort(false);
        pairStop();
        MutexGuard g(g_lock);
        scopy(g_owner, shell::userHome(), sizeof(g_owner));
        loadKnown();
        g_loaded = true;
    }
    Event e;
    for (int i = 0; i < 256 && take(e); ++i) run(e);
    capture();
    if (now() - slow < 100) return;
    slow = now();
    bool lk = locked();
    if (lk != g_locked || audio::volume() != volume) { g_locked = lk; volume = audio::volume(); g_status = g_status + 1; }
    bool in = cfgInt("connect.input", 1), scr = cfgInt("connect.screen", 1), fl = cfgInt("connect.files", 1), wt = cfgInt("connect.watch", 0);
    if (in != g_input || scr != g_screen || fl != g_files || wt != g_watch) { g_input = in; g_screen = scr; g_files = fl; g_watch = wt; g_status = g_status + 1; }
    if (!g_screen) for (Conn& c : g_conn) c.wantScreen = c.wantSound = false;
    if (!g_watch) for (Conn& c : g_conn) { c.wantMic = false; c.wantCam = -1; }
    tellWatching();
    openPort(enabled() && (g_nknown || g_pairing));
    if (g_listen < 0) { if (g_buttons) { g_buttons = 0; } return; }
    if (g_buttons && !anyOnline()) { g_buttons = 0; Point p = wm::cursorPos(); wm::pointerInput(p.x, p.y, 0, 0); }   // телефон пропал с зажатой кнопкой
    watchClipboard();
    answerProbe();
    keepNames();
}

int phones(Phone* out, int max) {
    MutexGuard g(g_lock);
    int n = g_nknown < max ? g_nknown : max;
    for (int i = 0; i < n; ++i) {
        Phone& p = out[i];
        scopy(p.name, g_known[i].name, sizeof(p.name));
        memcpy(p.id, g_known[i].id, ID);
        p.seen = g_known[i].seen;
        p.online = false; p.busy = 0;
        for (const Conn& c : g_conn) if (c.ready && same(c.id, p.id, ID)) { p.online = true; p.busy |= busyOf(c); }
    }
    return n;
}
void forget(int i) {
    {
        MutexGuard g(g_lock);
        if (i < 0 || i >= g_nknown) return;
        for (int k = i + 1; k < g_nknown; ++k) g_known[k - 1] = g_known[k];
        memset(&g_known[--g_nknown], 0, sizeof(Known));
    }
    saveKnown();
    bump();
}

bool pairStart(char* out, int cap) {
    out[0] = 0;
    u32 ip = 0;
    for (int i = 0; i < net::ifCount(); ++i) {
        const net::Netif* f = net::ifAt(i);
        if (f && !f->down && f->link && f->ip && f != net::loopback() && homeAddress(f->ip)) { ip = f->ip; break; }
    }
    if (!ip) return false;
    MutexGuard g(g_lock);
    if (!g_pairing) net::tls::randomBytes(g_pairKey, KEY);
    g_pairing = true;
    scopy(out, "yvak://connect?h=", cap);
    for (int i = 3; i >= 0; --i) { catNum(out, ip >> (i * 8) & 255, cap); if (i) cat(out, ".", cap); }
    char h[KEY * 2 + 1];
    hexOf(g_pairKey, KEY, h);
    cat(out, "&k=", cap); cat(out, h, cap);
    memset(h, 0, sizeof(h));
    return true;
}
void pairStop() { MutexGuard g(g_lock); g_pairing = false; memset(g_pairKey, 0, KEY); }
bool pairing() { return g_pairing; }

bool anyOnline() { for (const Conn& c : g_conn) if (c.ready) return true; return false; }
bool sendFile(const char* path) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) return false;
    for (Conn& c : g_conn) if (c.ready && c.main) return sendText(c, M_GET, path);
    return false;
}

bool phoneScreen(Surface& out, u32& seq, char* name, int cap) {
    scopy(name, g_phoneName, cap);
    MutexGuard g(g_phoneLock);
    if (!g_phone.px || seq == g_phoneSeq) return false;
    if ((!out.px || out.w != g_phone.w || out.h != g_phone.h) && (out.release(), !out.alloc(g_phone.w, g_phone.h))) return false;
    for (int y = 0; y < out.h; ++y) memcpy(out.row(y), g_phone.row(y), (u64)out.w * 4);
    seq = g_phoneSeq;
    return true;
}
bool phoneScreenOn() { return g_phoneOn; }
void phoneScreenClose() { g_phoneOn = false; }
}

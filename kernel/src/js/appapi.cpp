// ЫвакОС - API приложений версии 2 (см. appapi.hpp).
//
// Всё долгое (сеть, TCP, TLS) делают два потока ядра, а JS получает результат в такте
// своего окна (api2Tick) через __app.resolve и __app.sock. Ни один вызов из JS не ждёт
// сеть: окно приложения не замирает.
#include "appapi.hpp"
#include "../ui/wm.hpp"
#include "../ui/image.hpp"
#include "../ui/widgets.hpp"
#include "../ui/dialogs.hpp"
#include "../desk/desk.hpp"
#include "../desk/fileutil.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/guest.hpp"
#include "../net/net.hpp"
#include "../net/http.hpp"
#include "../net/tls.hpp"
#include "../tg/crypto.hpp"
#include "../audio/mixer.hpp"
#include "../drivers/hwinfo.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../lib/lock.hpp"
#include "../lib/string.h"

namespace yvak::js {
using namespace yvak::ui;

namespace {
const char* const PERM_IDS[PERM_COUNT] = { "desk", "net", "files", "clipboard", "mic", "system" };
const char* const PERM_TITLES[PERM_COUNT] = {
    "Оформление системы: тема, панель, клавиши, раскладка окон",
    "Интернет: запросы к сайтам и соединения",
    "Все файлы, а не только своя папка",
    "Буфер обмена: чтение и запись",
    "Микрофон",
    "Сведения о системе и потоках",
};

constexpr int MAX_APPS = 16, MAX_IMGS = 48, MAX_STREAMS = 8, MAX_TONES = 8, MAX_CTR = 8, MAX_GRANTS = 16;
constexpr u32 SOCK_BUF = 256 * 1024;      // приём одного сокета, больше - ждём JS
constexpr u64 FETCH_MAX = 32ull << 20;
constexpr int PATH_CAP = 300;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int i = (int)strlen(d); for (int k = 0; s && s[k] && i < cap - 1; ++k) d[i++] = s[k]; d[i] = 0; }
char* dupStr(const char* s, u64 n) {
    char* r = static_cast<char*>(heap::kmalloc(n + 1));
    if (r) { memcpy(r, s, n); r[n] = 0; }
    return r;
}

struct Img { Surface s; bool used = false; };
struct Tone { i16* buf = nullptr; int mix = -1; };

struct State {
    bool used = false;
    void* app = nullptr;
    u32 perms = 0;
    int api = 1;
    AppHooks h{};
    Img imgs[MAX_IMGS];
    int streams[MAX_STREAMS];
    Tone tones[MAX_TONES];
    tg::AesCtr* ctr[MAX_CTR];
    char grants[MAX_GRANTS][PATH_CAP];
    int ngrants = 0;
    char data[PATH_CAP];       // своя папка данных: ~/.ывак/приложения/<имя>
};

bool under(const char* full, const char* dir) {
    int dl = (int)strlen(dir);
    return dl && !strncmp(full, dir, (u64)dl) && (full[dl] == '/' || !full[dl]);
}
State g_st[MAX_APPS];

State* stateOf(void* app) {
    for (State& s : g_st) if (s.used && s.app == app) return &s;
    return nullptr;
}
State* stateOf(JSContext* ctx) { return stateOf(JS_GetContextOpaque(ctx)); }

// ---- запросы и сокеты: общие с потоками сети ----

struct Req {
    void* app;
    int id;
    int state;            // 0 ждёт, 1 идёт, 2 готов
    bool orphan;
    char method[8];
    char* url;
    char* body;
    char* hdrs;
    int status;
    char type[128];
    char finalUrl[512];
    char err[160];
    u8* data;
    u64 len;
    Req* next;
};

enum SockState { S_NEW, S_CONNECTING, S_OPEN, S_CLOSING, S_CLOSED };
struct Sock {
    void* app;
    int id;
    SockState state;
    bool orphan, announced, reported;
    char host[256];
    u16 port;
    bool tls;
    int fd;
    net::tls::Session* ses;
    u8* tx; u32 txLen, txCap;
    u8* rx; u32 rxLen;
    char err[160];
    Sock* next;
};

Lock g_lk;
Req* g_reqs = nullptr;
Sock* g_socks = nullptr;
int g_fetchTid = -1, g_sockTid = -1;

void freeReq(Req* r) {
    if (r->url) heap::kfree(r->url);
    if (r->body) heap::kfree(r->body);
    if (r->hdrs) heap::kfree(r->hdrs);
    if (r->data) heap::kfree(r->data);
    heap::kfree(r);
}
void unlinkReq(Req* r) { Req** pp = &g_reqs; while (*pp && *pp != r) pp = &(*pp)->next; if (*pp) *pp = r->next; }
void freeSock(Sock* s) {
    if (s->tx) heap::kfree(s->tx);
    if (s->rx) heap::kfree(s->rx);
    heap::kfree(s);
}
void unlinkSock(Sock* s) { Sock** pp = &g_socks; while (*pp && *pp != s) pp = &(*pp)->next; if (*pp) *pp = s->next; }

void fetchWorker() {
    for (;;) {
        Req* r = nullptr;
        {
            Guard g(g_lk);
            for (Req* q = g_reqs; q; q = q->next) if (q->state == 0 && !q->orphan) { r = q; r->state = 1; break; }
        }
        if (!r) { sched::nap(5); continue; }
        net::http::Response resp;
        net::http::Options o;
        o.method = r->method;
        o.postData = r->body;
        o.headers = r->hdrs;
        o.maxBody = FETCH_MAX;
        bool ok = net::http::get(r->url, resp, o);
        Guard g(g_lk);
        r->status = ok ? resp.status : 0;
        scopy(r->type, resp.contentType, sizeof(r->type));
        scopy(r->finalUrl, resp.finalUrl[0] ? resp.finalUrl : r->url, sizeof(r->finalUrl));
        scopy(r->err, ok ? "" : (resp.error[0] ? resp.error : "сеть не ответила"), sizeof(r->err));
        r->data = resp.body; r->len = resp.len;
        resp.body = nullptr;
        r->state = 2;
        if (r->orphan) { unlinkReq(r); freeReq(r); }
    }
}

void sockClose(Sock* s);

// Соединение: имя, TCP, при надобности TLS. Долго, поэтому без блокировки.
void sockConnect(Sock* s) {
    u32 ip = 0;
    char err[160] = {};
    int fd = -1;
    net::tls::Session* ses = nullptr;
    if (!net::resolve(s->host, ip)) scopy(err, "имя не нашлось", sizeof(err));
    else if ((fd = net::tcpConnect(ip, s->port)) < 0) scopy(err, "не подключиться", sizeof(err));
    else if (s->tls && !(ses = net::tls::open(fd, s->host, err, sizeof(err)))) { net::tcpClose(fd); fd = -1; if (!err[0]) scopy(err, "TLS не договорился", sizeof(err)); }
    Guard g(g_lk);
    s->fd = fd; s->ses = ses;
    // Пока соединялись, приложение закрыло сокет или закрылось само.
    if (s->orphan) { sockClose(s); unlinkSock(s); freeSock(s); return; }
    if (fd < 0) { s->state = S_CLOSED; scopy(s->err, err, sizeof(s->err)); }
    else if (s->state == S_CONNECTING) s->state = S_OPEN;
}

void sockClose(Sock* s) {
    if (s->ses) { net::tls::close(s->ses); s->ses = nullptr; }
    if (s->fd >= 0) { net::tcpClose(s->fd); s->fd = -1; }
}

// Один проход по открытому сокету: отправить накопленное, забрать пришедшее.
bool sockService(Sock* s, u8* buf, int cap) {
    bool busy = false;
    u32 n = 0;
    {
        Guard g(g_lk);
        n = s->txLen < (u32)cap ? s->txLen : (u32)cap;
        memcpy(buf, s->tx, n);
        if (n) { memmove(s->tx, s->tx + n, s->txLen - n); s->txLen -= n; }
    }
    if (n) {
        busy = true;
        int w = s->ses ? net::tls::write(s->ses, buf, (int)n) : net::tcpSend(s->fd, buf, (int)n);
        if (w < 0) { Guard g(g_lk); s->state = S_CLOSED; scopy(s->err, "отправка не удалась", sizeof(s->err)); return true; }
    }
    u32 room;
    { Guard g(g_lk); room = SOCK_BUF - s->rxLen; }
    if (room < 4096) return busy;
    int want = (int)(room < (u32)cap ? room : (u32)cap);
    int r;
    if (s->ses) r = net::tcpAvailable(s->fd) > 0 ? net::tls::read(s->ses, buf, want, 0) : -2;
    else r = net::tcpRecv(s->fd, buf, want, 0);
    Guard g(g_lk);
    if (r > 0) {
        memcpy(s->rx + s->rxLen, buf, (u32)r);
        s->rxLen += (u32)r;
        busy = true;
    } else if (r == 0 || r == -1) {
        s->state = S_CLOSED;
        scopy(s->err, r == 0 ? "" : "соединение оборвалось", sizeof(s->err));
    }
    return busy;
}

void sockWorker() {
    static u8 buf[16384];
    for (;;) {
        Sock* todo[32];
        int n = 0;
        Sock* connect = nullptr;
        {
            Guard g(g_lk);
            for (Sock* s = g_socks, *nx; s; s = nx) {
                nx = s->next;
                if (s->orphan && (s->state == S_CLOSED || s->state == S_NEW)) { unlinkSock(s); sockClose(s); freeSock(s); continue; }
                if (s->state == S_NEW && !connect) { connect = s; s->state = S_CONNECTING; }
                else if ((s->state == S_OPEN || s->state == S_CLOSING) && n < 32) todo[n++] = s;
            }
        }
        if (connect) { sockConnect(connect); continue; }
        bool busy = false;
        for (int i = 0; i < n; ++i) {
            Sock* s = todo[i];
            if (s->state == S_CLOSING) {
                sockClose(s);
                Guard g(g_lk);
                s->state = S_CLOSED;
                if (s->orphan) { unlinkSock(s); freeSock(s); }
                continue;
            }
            busy |= sockService(s, buf, sizeof(buf));
        }
        if (!busy) sched::nap(2);
    }
}

void startWorker(int& tid, sched::Entry fn, const char* name) {
    if (tid >= 0) return;
    tid = sched::create(fn, 256 * 1024);
    if (tid >= 0) sched::setName(tid, name);
}

// ---- помощники JS ----

#define NATIVE(name) JSValue name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
#define ARG(i) (i < argc ? argv[i] : JS_UNDEFINED)

int i32(JSContext* ctx, JSValueConst v, int d = 0) { if (JS_IsUndefined(v)) return d; int r = d; JS_ToInt32(ctx, &r, v); return r; }
double num(JSContext* ctx, JSValueConst v, double d = 0) { if (JS_IsUndefined(v)) return d; double r = d; JS_ToFloat64(ctx, &r, v); return r; }
char* str(JSContext* ctx, JSValueConst v) {
    size_t n = 0;
    const char* s = JS_ToCStringLen(ctx, &n, v);
    if (!s) return nullptr;
    char* r = dupStr(s, n);
    JS_FreeCString(ctx, s);
    return r;
}

// Байты из Uint8Array, любого типизированного массива, ArrayBuffer или строки (UTF-8).
// Строку и копию отдаёт в owned, её надо освободить.
const u8* bytes(JSContext* ctx, JSValueConst v, u64& n, char*& owned) {
    owned = nullptr;
    n = 0;
    if (JS_IsString(v)) {
        size_t len = 0;
        const char* s = JS_ToCStringLen(ctx, &len, v);
        if (!s) return nullptr;
        owned = dupStr(s, len);
        JS_FreeCString(ctx, s);
        n = len;
        return reinterpret_cast<const u8*>(owned);
    }
    size_t size = 0;
    if (u8* p = JS_GetUint8Array(ctx, &size, v)) { n = size; return p; }
    JS_FreeValue(ctx, JS_GetException(ctx));
    size_t off = 0, len = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, v, &off, &len, &bpe);
    if (!JS_IsException(ab)) {
        u8* base = JS_GetArrayBuffer(ctx, &size, ab);
        JS_FreeValue(ctx, ab);
        if (base && off + len <= size) { n = len; return base + off; }
        return nullptr;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));
    if (u8* p = JS_GetArrayBuffer(ctx, &size, v)) { n = size; return p; }
    JS_FreeValue(ctx, JS_GetException(ctx));
    return nullptr;
}

JSValue newBytes(JSContext* ctx, const u8* p, u64 n) { return JS_NewUint8ArrayCopy(ctx, p, (size_t)n); }

JSValue throwErr(JSContext* ctx, const char* msg) { return JS_ThrowTypeError(ctx, "%s", msg); }
bool need(JSContext* ctx, State* st, u32 perm) {
    if (st && (st->perms & perm)) return true;
    for (int i = 0; i < PERM_COUNT; ++i)
        if (perm == (1u << i)) { JS_ThrowTypeError(ctx, "нужно право %s в app.ini (permissions=%s)", PERM_IDS[i], PERM_IDS[i]); break; }
    return false;
}

// Ответ на обещание из JS: __app.resolve(id, ok, value). value переходит сюда.
void resolve(State* st, int id, bool ok, JSValue v) {
    JSContext* ctx = st->h.context(st->app);
    JSValue argv[3] = { JS_NewInt32(ctx, id), JS_NewBool(ctx, ok), v };
    st->h.call(st->app, "resolve", 3, argv);
    JS_FreeValue(ctx, v);
}

// Путь из JS в полный, с проверкой права читать.
bool pathFor(JSContext* ctx, State* st, JSValueConst v, char* full, bool write) {
    char* p = str(ctx, v);
    if (!p) return false;
    st->h.fullPath(st->app, p, full, PATH_CAP);
    heap::kfree(p);
    return write ? api2MayWrite(st->app, full) : api2MayRead(st->app, full);
}

void grant(State* st, const char* full) {
    if (!full || !*full) return;
    int slot = st->ngrants < MAX_GRANTS ? st->ngrants++ : MAX_GRANTS - 1;
    scopy(st->grants[slot], full, PATH_CAP);
}

// ---- права, кодировки, файлы ----

NATIVE(nPerms) {
    State* st = stateOf(ctx);
    JSValue arr = JS_NewArray(ctx);
    u32 k = 0;
    for (int i = 0; st && i < PERM_COUNT; ++i) if (st->perms & (1u << i)) JS_SetPropertyUint32(ctx, arr, k++, JS_NewString(ctx, PERM_IDS[i]));
    return arr;
}
NATIVE(nApi) { State* st = stateOf(ctx); return JS_NewInt32(ctx, st ? st->api : 1); }
NATIVE(nDir) { State* st = stateOf(ctx); return JS_NewString(ctx, st ? st->h.dir(st->app) : ""); }
NATIVE(nData) {
    State* st = stateOf(ctx);
    if (!st) return JS_NewString(ctx, "");
    fs::mkdirs(st->data);
    return JS_NewString(ctx, st->data);
}
NATIVE(nUtf8) {
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(0), n, own);
    JSValue r = newBytes(ctx, p ? p : reinterpret_cast<const u8*>(""), p ? n : 0);
    if (own) heap::kfree(own);
    return r;
}
NATIVE(nText) {
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(0), n, own);
    JSValue r = JS_NewStringLen(ctx, p ? reinterpret_cast<const char*>(p) : "", p ? (size_t)n : 0);
    if (own) heap::kfree(own);
    return r;
}

NATIVE(nReadBytes) {
    State* st = stateOf(ctx);
    char full[PATH_CAP];
    if (!st || !pathFor(ctx, st, ARG(0), full, false)) return JS_NULL;
    fs::Node* n = fs::resolve(full, nullptr);
    if (!n || n->isDir) return JS_NULL;
    u64 len = 0;
    char* data = fs::readTemp(n, len);
    if (!data && len) return JS_NULL;
    JSValue r = newBytes(ctx, reinterpret_cast<const u8*>(data ? data : ""), len);
    if (data) heap::kfree(data);
    return r;
}
NATIVE(nWriteBytes) {
    State* st = stateOf(ctx);
    char full[PATH_CAP];
    if (!st || !pathFor(ctx, st, ARG(0), full, true)) return JS_FALSE;
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(1), n, own);
    bool ok = false;
    if (p) {
        fs::Node* node = fs::resolve(full, nullptr);
        if (!node) ok = fs::writePath(full, reinterpret_cast<const char*>(p), n) != nullptr;
        else ok = !node->isDir && fs::write(node, reinterpret_cast<const char*>(p), n, false);
    }
    if (own) heap::kfree(own);
    return JS_NewBool(ctx, ok);
}

// ---- картинки ----

int imgSlot(State* st) { for (int i = 0; i < MAX_IMGS; ++i) if (!st->imgs[i].used) return i; return -1; }
Img* img(State* st, int h) { return st && h >= 0 && h < MAX_IMGS && st->imgs[h].used ? &st->imgs[h] : nullptr; }
int adopt(State* st, Surface& s) {
    int h = imgSlot(st);
    if (h < 0) { s.release(); return -1; }
    st->imgs[h].s = s;
    st->imgs[h].used = true;
    s = Surface();
    return h;
}

inline u32 unpremulPx(u32 p) {
    u32 a = p >> 24;
    if (a == 0 || a == 255) return p;
    u32 r = ((p >> 16) & 255) * 255 / a, g = ((p >> 8) & 255) * 255 / a, b = (p & 255) * 255 / a;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

NATIVE(nImgLoad) {
    State* st = stateOf(ctx);
    char full[PATH_CAP];
    if (!st || !pathFor(ctx, st, ARG(0), full, false)) return JS_NewInt32(ctx, -1);
    fs::Node* n = fs::resolve(full, nullptr);
    if (!n || n->isDir) return JS_NewInt32(ctx, -1);
    u64 len = 0;
    char* data = fs::readTemp(n, len);
    if (!data) return JS_NewInt32(ctx, -1);
    Surface s;
    bool ok = decodeImage(reinterpret_cast<const u8*>(data), len, s);
    heap::kfree(data);
    return JS_NewInt32(ctx, ok ? adopt(st, s) : -1);
}
NATIVE(nImgNew) {
    State* st = stateOf(ctx);
    int w = iclamp(i32(ctx, ARG(0), 1), 1, 8192), h = iclamp(i32(ctx, ARG(1), 1), 1, 8192);
    Surface s;
    if (!st || !s.alloc(w, h)) return JS_NewInt32(ctx, -1);
    s.clear(premul((u32)num(ctx, ARG(2), 0)));
    return JS_NewInt32(ctx, adopt(st, s));
}
NATIVE(nImgSize) {
    Img* m = img(stateOf(ctx), i32(ctx, ARG(0), -1));
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, m ? m->s.w : 0));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, m ? m->s.h : 0));
    return a;
}
NATIVE(nImgFree) { if (Img* m = img(stateOf(ctx), i32(ctx, ARG(0), -1))) { m->s.release(); m->used = false; } return JS_UNDEFINED; }

// Новая картинка: поворот на 90/180/270, отражение, масштаб.
NATIVE(nImgTransform) {
    State* st = stateOf(ctx);
    Img* m = img(st, i32(ctx, ARG(0), -1));
    if (!m) return JS_NewInt32(ctx, -1);
    int op = i32(ctx, ARG(1));
    const Surface& a = m->s;
    Surface b;
    if (op == 3) {
        int w = iclamp(i32(ctx, ARG(2), a.w), 1, 8192), h = iclamp(i32(ctx, ARG(3), a.h), 1, 8192);
        if (!b.alloc(w, h)) return JS_NewInt32(ctx, -1);
        scaleInto(a, b, false);
        return JS_NewInt32(ctx, adopt(st, b));
    }
    int deg = ((i32(ctx, ARG(2)) % 360) + 360) % 360;
    bool turn = op == 0 && (deg == 90 || deg == 270);
    if (!b.alloc(turn ? a.h : a.w, turn ? a.w : a.h)) return JS_NewInt32(ctx, -1);
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            int sx = x, sy = y;
            if (op == 0) {
                if (deg == 90) { sx = y; sy = a.h - 1 - x; }
                else if (deg == 180) { sx = a.w - 1 - x; sy = a.h - 1 - y; }
                else if (deg == 270) { sx = a.w - 1 - y; sy = x; }
            } else if (op == 1) sx = a.w - 1 - x;
            else sy = a.h - 1 - y;
            b.row(y)[x] = a.row(sy)[sx];
        }
    return JS_NewInt32(ctx, adopt(st, b));
}

bool saveSurface(State* st, const Surface& s, const char* full) {
    (void)st;
    u64 n = 0;
    const char* dot = nullptr;
    for (const char* p = full; *p; ++p) if (*p == '.') dot = p;
    bool jpg = dot && ((dot[1] | 32) == 'j');
    u8* data = jpg ? encodeJpeg(s, 90, n) : encodePng(s, n);
    if (!data) return false;
    fs::Node* node = fs::resolve(full, nullptr);
    bool ok = node ? (!node->isDir && fs::write(node, reinterpret_cast<const char*>(data), n, false))
                   : fs::writePath(full, reinterpret_cast<const char*>(data), n) != nullptr;
    freeBytes(data);
    return ok;
}

NATIVE(nImgSave) {
    State* st = stateOf(ctx);
    Img* m = img(st, i32(ctx, ARG(0), -1));
    char full[PATH_CAP];
    if (!m || !pathFor(ctx, st, ARG(1), full, true)) return JS_FALSE;
    return JS_NewBool(ctx, saveSurface(st, m->s, full));
}

// Точки RGBA без премультипликации, построчно.
NATIVE(nImgPixels) {
    Img* m = img(stateOf(ctx), i32(ctx, ARG(0), -1));
    if (!m) return JS_NULL;
    u64 n = (u64)m->s.w * m->s.h * 4;
    u8* buf = static_cast<u8*>(heap::kmalloc(n ? n : 1));
    if (!buf) return JS_NULL;
    u64 k = 0;
    for (int y = 0; y < m->s.h; ++y)
        for (int x = 0; x < m->s.w; ++x) {
            u32 p = unpremulPx(m->s.row(y)[x]);
            buf[k++] = (u8)(p >> 16); buf[k++] = (u8)(p >> 8); buf[k++] = (u8)p; buf[k++] = (u8)(p >> 24);
        }
    JSValue r = newBytes(ctx, buf, n);
    heap::kfree(buf);
    return r;
}
NATIVE(nImgSetPixels) {
    Img* m = img(stateOf(ctx), i32(ctx, ARG(0), -1));
    if (!m) return JS_FALSE;
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(1), n, own);
    bool ok = p && n >= (u64)m->s.w * m->s.h * 4;
    if (ok) {
        u64 k = 0;
        for (int y = 0; y < m->s.h; ++y)
            for (int x = 0; x < m->s.w; ++x, k += 4)
                m->s.row(y)[x] = premul(((u32)p[k + 3] << 24) | ((u32)p[k] << 16) | ((u32)p[k + 1] << 8) | p[k + 2]);
    }
    if (own) heap::kfree(own);
    return JS_NewBool(ctx, ok);
}

NATIVE(nCanvasImage) {
    State* st = stateOf(ctx);
    if (!st) return JS_UNDEFINED;
    int ch = i32(ctx, ARG(0), -2);
    Surface* c = st->h.canvas(st->app, ch);
    Img* m = img(st, i32(ctx, ARG(1), -1));
    if (!c || !m) return JS_UNDEFINED;
    int x = i32(ctx, ARG(2)), y = i32(ctx, ARG(3));
    int w = i32(ctx, ARG(4), m->s.w), h = i32(ctx, ARG(5), m->s.h);
    Painter p(*c);
    if (w == m->s.w && h == m->s.h) p.blit(m->s, x, y);
    else p.blitScaled(m->s, Rect(x, y, w, h));
    st->h.canvasDirty(st->app, ch);
    return JS_UNDEFINED;
}
NATIVE(nCanvasToImage) {
    State* st = stateOf(ctx);
    Surface* c = st ? st->h.canvas(st->app, i32(ctx, ARG(0), -2)) : nullptr;
    Surface s;
    if (!c || !s.alloc(c->w, c->h)) return JS_NewInt32(ctx, -1);
    for (int y = 0; y < c->h; ++y) memcpy(s.row(y), c->row(y), (u64)c->w * 4);
    return JS_NewInt32(ctx, adopt(st, s));
}
NATIVE(nCanvasSave) {
    State* st = stateOf(ctx);
    Surface* c = st ? st->h.canvas(st->app, i32(ctx, ARG(0), -2)) : nullptr;
    char full[PATH_CAP];
    if (!c || !pathFor(ctx, st, ARG(1), full, true)) return JS_FALSE;
    return JS_NewBool(ctx, saveSurface(st, *c, full));
}


// ---- диалоги и меню ----

NATIVE(nDlgFile) {
    State* st = stateOf(ctx);
    if (!st) return JS_UNDEFINED;
    int id = i32(ctx, ARG(0));
    int mode = iclamp(i32(ctx, ARG(1)), 0, 2);
    char* title = str(ctx, ARG(2));
    char* dir = JS_IsString(ARG(3)) ? str(ctx, ARG(3)) : nullptr;
    char* name = JS_IsString(ARG(4)) ? str(ctx, ARG(4)) : nullptr;
    void* app = st->app;
    desk::fileDialog(st->h.window(app), mode, title ? title : "Файл", dir, name, [app, id](const char* path) {
        State* s = stateOf(app);
        if (!s) return;
        bool got = path && *path;
        // Выбранное человеком приложение может читать и писать даже без права files.
        if (got) grant(s, path);
        JSContext* c = s->h.context(app);
        resolve(s, id, true, got ? JS_NewString(c, path) : JS_NULL);
    });
    if (title) heap::kfree(title);
    if (dir) heap::kfree(dir);
    if (name) heap::kfree(name);
    return JS_UNDEFINED;
}

// Меню у курсора: пункты строками или {text, icon, disabled, checked}, "-" - черта.
NATIVE(nDlgMenu) {
    State* st = stateOf(ctx);
    if (!st || !st->h.window(st->app)) return JS_UNDEFINED;
    int id = i32(ctx, ARG(0));
    constexpr int MAX_ITEMS = 32;
    static char texts[MAX_ITEMS][64], iconsBuf[MAX_ITEMS][32];
    MenuItem items[MAX_ITEMS];
    u32 n = 0;
    JSValue len = JS_GetPropertyStr(ctx, ARG(1), "length");
    JS_ToUint32(ctx, &n, len);
    JS_FreeValue(ctx, len);
    if (n > MAX_ITEMS) n = MAX_ITEMS;
    for (u32 i = 0; i < n; ++i) {
        JSValue it = JS_GetPropertyUint32(ctx, ARG(1), i);
        JSValue t = JS_IsString(it) ? JS_DupValue(ctx, it) : JS_GetPropertyStr(ctx, it, "text");
        char* s = str(ctx, t);
        scopy(texts[i], s ? s : "", sizeof(texts[i]));
        if (s) heap::kfree(s);
        JS_FreeValue(ctx, t);
        iconsBuf[i][0] = 0;
        bool disabled = false, checked = false;
        if (JS_IsObject(it)) {
            JSValue ic = JS_GetPropertyStr(ctx, it, "icon");
            if (JS_IsString(ic)) { char* q = str(ctx, ic); scopy(iconsBuf[i], q, sizeof(iconsBuf[i])); if (q) heap::kfree(q); }
            JS_FreeValue(ctx, ic);
            JSValue d = JS_GetPropertyStr(ctx, it, "disabled"); disabled = JS_ToBool(ctx, d) > 0; JS_FreeValue(ctx, d);
            JSValue c = JS_GetPropertyStr(ctx, it, "checked"); checked = JS_ToBool(ctx, c) > 0; JS_FreeValue(ctx, c);
        }
        JS_FreeValue(ctx, it);
        bool sep = !strcmp(texts[i], "-");
        items[i] = MenuItem{ sep ? nullptr : texts[i], iconsBuf[i][0] ? iconsBuf[i] : nullptr, nullptr, (int)i, disabled, checked };
    }
    Point at = wm::cursorPos();
    if (!JS_IsUndefined(ARG(2))) {
        Window* w = st->h.window(st->app);
        Point o = w->toScreen(i32(ctx, ARG(2)), i32(ctx, ARG(3)));
        at = o;
    }
    void* app = st->app;
    showMenu(st->h.window(app), at.x, at.y, items, (int)n, [app, id](int pick) {
        if (State* s = stateOf(app)) resolve(s, id, true, JS_NewInt32(s->h.context(app), pick));
    });
    return JS_UNDEFINED;
}

NATIVE(nDlgMessage) {
    State* st = stateOf(ctx);
    if (!st) return JS_UNDEFINED;
    int id = i32(ctx, ARG(0));
    char* title = str(ctx, ARG(1)); char* text = str(ctx, ARG(2));
    char* buttons = JS_IsString(ARG(3)) ? str(ctx, ARG(3)) : nullptr;
    void* app = st->app;
    messageBox(st->h.window(app), title ? title : "", text ? text : "", buttons ? buttons : "ОК", DLG_QUESTION, [app, id](int pick) {
        if (State* s = stateOf(app)) resolve(s, id, true, JS_NewInt32(s->h.context(app), pick));
    });
    if (title) heap::kfree(title);
    if (text) heap::kfree(text);
    if (buttons) heap::kfree(buttons);
    return JS_UNDEFINED;
}

NATIVE(nDlgInput) {
    State* st = stateOf(ctx);
    if (!st) return JS_UNDEFINED;
    int id = i32(ctx, ARG(0));
    char* title = str(ctx, ARG(1)); char* prompt = str(ctx, ARG(2)); char* init = JS_IsString(ARG(3)) ? str(ctx, ARG(3)) : nullptr;
    void* app = st->app;
    inputBox(st->h.window(app), title ? title : "", prompt ? prompt : "", init ? init : "", [app, id](const char* v) {
        if (State* s = stateOf(app)) resolve(s, id, true, JS_NewString(s->h.context(app), v ? v : ""));
    });
    if (title) heap::kfree(title);
    if (prompt) heap::kfree(prompt);
    if (init) heap::kfree(init);
    return JS_UNDEFINED;
}

// ---- сеть ----

// Заголовки [[имя, значение], ...] в строки; служебные задаёт сам клиент.
char* headerLines(JSContext* ctx, JSValueConst arr) {
    if (!JS_IsArray(arr)) return nullptr;
    static const char* const DENY[] = { "host", "content-length", "connection", "transfer-encoding" };
    u32 n = 0;
    JSValue len = JS_GetPropertyStr(ctx, arr, "length"); JS_ToUint32(ctx, &n, len); JS_FreeValue(ctx, len);
    char buf[4096]; int k = 0;
    for (u32 i = 0; i < n && i < 32; ++i) {
        JSValue pair = JS_GetPropertyUint32(ctx, arr, i);
        JSValue kv = JS_GetPropertyUint32(ctx, pair, 0), vv = JS_GetPropertyUint32(ctx, pair, 1);
        const char* ks = JS_ToCString(ctx, kv); const char* vs = JS_ToCString(ctx, vv);
        bool bad = !ks || !vs || !*ks;
        for (const char* d : DENY) {
            if (bad) break;
            const char* a = ks; const char* b = d;
            while (*a && *b && ((*a | 32) == *b)) { ++a; ++b; }
            if (!*a && !*b) bad = true;
        }
        if (!bad) {
            for (const char* s = ks; *s && k < 4000; ++s) if (*s != '\r' && *s != '\n') buf[k++] = *s;
            if (k < 4000) { buf[k++] = ':'; buf[k++] = ' '; }
            for (const char* s = vs; *s && k < 4000; ++s) if (*s != '\r' && *s != '\n') buf[k++] = *s;
            if (k < 4090) { buf[k++] = '\r'; buf[k++] = '\n'; }
        }
        if (ks) JS_FreeCString(ctx, ks);
        if (vs) JS_FreeCString(ctx, vs);
        JS_FreeValue(ctx, kv); JS_FreeValue(ctx, vv); JS_FreeValue(ctx, pair);
    }
    return k ? dupStr(buf, (u64)k) : nullptr;
}

NATIVE(nFetch) {
    State* st = stateOf(ctx);
    if (!need(ctx, st, PERM_NET)) return JS_EXCEPTION;
    Req* r = static_cast<Req*>(heap::kmalloc(sizeof(Req)));
    if (!r) return throwErr(ctx, "мало памяти");
    memset(r, 0, sizeof(Req));
    r->app = st->app;
    r->id = i32(ctx, ARG(0));
    char* m = str(ctx, ARG(2));
    scopy(r->method, m && *m ? m : "GET", sizeof(r->method));
    if (m) heap::kfree(m);
    r->url = str(ctx, ARG(1));
    r->hdrs = headerLines(ctx, ARG(3));
    if (JS_IsString(ARG(4))) r->body = str(ctx, ARG(4));
    if (!r->url || (strncmp(r->url, "http://", 7) && strncmp(r->url, "https://", 8))) {
        freeReq(r);
        return throwErr(ctx, "fetch понимает только http:// и https://");
    }
    Guard g(g_lk);
    r->next = g_reqs; g_reqs = r;
    startWorker(g_fetchTid, fetchWorker, "Программы: сеть");
    return JS_UNDEFINED;
}

NATIVE(nSockOpen) {
    State* st = stateOf(ctx);
    if (!need(ctx, st, PERM_NET)) return JS_EXCEPTION;
    char* host = str(ctx, ARG(1));
    int port = i32(ctx, ARG(2));
    if (!host || !*host || port <= 0 || port > 65535) { if (host) heap::kfree(host); return throwErr(ctx, "net.connect(хост, порт)"); }
    Sock* s = static_cast<Sock*>(heap::kmalloc(sizeof(Sock)));
    u8* rx = static_cast<u8*>(heap::kmalloc(SOCK_BUF));
    if (!s || !rx) { if (s) heap::kfree(s); if (rx) heap::kfree(rx); heap::kfree(host); return throwErr(ctx, "мало памяти"); }
    memset(s, 0, sizeof(Sock));
    s->app = st->app; s->id = i32(ctx, ARG(0)); s->state = S_NEW; s->fd = -1;
    scopy(s->host, host, sizeof(s->host));
    heap::kfree(host);
    s->port = (u16)port; s->tls = JS_ToBool(ctx, ARG(3)) > 0;
    s->rx = rx;
    Guard g(g_lk);
    s->next = g_socks; g_socks = s;
    startWorker(g_sockTid, sockWorker, "Программы: сокеты");
    return JS_UNDEFINED;
}

Sock* sockOf(void* app, int id) {
    for (Sock* s = g_socks; s; s = s->next) if (s->app == app && s->id == id && !s->orphan) return s;
    return nullptr;
}

NATIVE(nSockSend) {
    State* st = stateOf(ctx);
    if (!st) return JS_FALSE;
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(1), n, own);
    bool ok = false;
    if (p) {
        Guard g(g_lk);
        Sock* s = sockOf(st->app, i32(ctx, ARG(0)));
        if (s && (s->state == S_NEW || s->state == S_CONNECTING || s->state == S_OPEN)) {
            if (s->txLen + n > s->txCap) {
                u32 cap = (u32)(s->txLen + n + 4096);
                u8* t = static_cast<u8*>(heap::kmalloc(cap));
                if (t) { if (s->tx) { memcpy(t, s->tx, s->txLen); heap::kfree(s->tx); } s->tx = t; s->txCap = cap; }
            }
            if (s->txLen + n <= s->txCap) { memcpy(s->tx + s->txLen, p, n); s->txLen += (u32)n; ok = true; }
        }
    }
    if (own) heap::kfree(own);
    return JS_NewBool(ctx, ok);
}

NATIVE(nSockClose) {
    State* st = stateOf(ctx);
    if (!st) return JS_UNDEFINED;
    Guard g(g_lk);
    Sock* s = sockOf(st->app, i32(ctx, ARG(0)));
    if (!s) return JS_UNDEFINED;
    s->orphan = true;
    if (s->state == S_OPEN) s->state = S_CLOSING;
    else if (s->state != S_CONNECTING) { unlinkSock(s); if (s->fd >= 0 || s->ses) sockClose(s); freeSock(s); }
    return JS_UNDEFINED;
}

// ---- шифрование ----

NATIVE(nHash) {
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(1), n, own);
    u8 out[32];
    bool sha1 = i32(ctx, ARG(0)) == 1;
    if (sha1) tg::sha1(out, p ? p : out, p ? n : 0); else tg::sha256(out, p ? p : out, p ? n : 0);
    if (own) heap::kfree(own);
    return newBytes(ctx, out, sha1 ? 20 : 32);
}

NATIVE(nHmac) {
    u64 kn = 0, dn = 0; char* ko = nullptr; char* dO = nullptr;
    const u8* k = bytes(ctx, ARG(0), kn, ko);
    const u8* d = bytes(ctx, ARG(1), dn, dO);
    u8 key[64] = {}, ipad[64], opad[64], inner[32], out[32];
    if (k && kn > 64) tg::sha256(key, k, kn); else if (k) memcpy(key, k, kn);
    for (int i = 0; i < 64; ++i) { ipad[i] = key[i] ^ 0x36; opad[i] = key[i] ^ 0x5C; }
    tg::Part a[2] = { { ipad, 64 }, { d ? d : key, d ? dn : 0 } };
    tg::sha256(inner, a, 2);
    tg::Part b[2] = { { opad, 64 }, { inner, 32 } };
    tg::sha256(out, b, 2);
    if (ko) heap::kfree(ko);
    if (dO) heap::kfree(dO);
    return newBytes(ctx, out, 32);
}

NATIVE(nRandom) {
    int n = iclamp(i32(ctx, ARG(0), 16), 0, 65536);
    u8* buf = static_cast<u8*>(heap::kmalloc((u64)n + 1));
    if (!buf) return JS_NULL;
    net::tls::randomBytes(buf, n);
    JSValue r = newBytes(ctx, buf, (u64)n);
    heap::kfree(buf);
    return r;
}

NATIVE(nAesIge) {
    u64 kn = 0, ivn = 0, dn = 0; char* o1 = nullptr; char* o2 = nullptr; char* o3 = nullptr;
    const u8* k = bytes(ctx, ARG(0), kn, o1);
    const u8* iv = bytes(ctx, ARG(1), ivn, o2);
    const u8* d = bytes(ctx, ARG(2), dn, o3);
    JSValue r = JS_NULL;
    if (k && iv && d && kn == 32 && ivn == 32 && dn % 16 == 0) {
        u8* out = static_cast<u8*>(heap::kmalloc(dn + 1));
        if (out) {
            if (JS_ToBool(ctx, ARG(3)) > 0) tg::aesIgeEncrypt(k, iv, d, out, dn); else tg::aesIgeDecrypt(k, iv, d, out, dn);
            r = newBytes(ctx, out, dn);
            heap::kfree(out);
        }
    }
    if (o1) heap::kfree(o1); if (o2) heap::kfree(o2); if (o3) heap::kfree(o3);
    return JS_IsNull(r) ? throwErr(ctx, "aesIge: ключ и iv по 32 байта, длина кратна 16") : r;
}

NATIVE(nCtrNew) {
    State* st = stateOf(ctx);
    u64 kn = 0, ivn = 0; char* o1 = nullptr; char* o2 = nullptr;
    const u8* k = bytes(ctx, ARG(0), kn, o1);
    const u8* iv = bytes(ctx, ARG(1), ivn, o2);
    int h = -1;
    if (st && k && iv && kn == 32 && ivn == 16)
        for (int i = 0; i < MAX_CTR; ++i) if (!st->ctr[i]) {
            st->ctr[i] = static_cast<tg::AesCtr*>(heap::kmalloc(sizeof(tg::AesCtr)));
            if (st->ctr[i]) { st->ctr[i]->init(k, iv); h = i; }
            break;
        }
    if (o1) heap::kfree(o1); if (o2) heap::kfree(o2);
    return h < 0 ? throwErr(ctx, "aesCtr: ключ 32 байта, iv 16") : JS_NewInt32(ctx, h);
}
NATIVE(nCtrRun) {
    State* st = stateOf(ctx);
    int h = i32(ctx, ARG(0), -1);
    if (!st || h < 0 || h >= MAX_CTR || !st->ctr[h]) return JS_NULL;
    u64 n = 0; char* own = nullptr;
    const u8* p = bytes(ctx, ARG(1), n, own);
    JSValue r = JS_NULL;
    if (p) {
        u8* out = static_cast<u8*>(heap::kmalloc(n + 1));
        if (out) { memcpy(out, p, n); st->ctr[h]->run(out, n); r = newBytes(ctx, out, n); heap::kfree(out); }
    }
    if (own) heap::kfree(own);
    return r;
}
NATIVE(nCtrFree) {
    State* st = stateOf(ctx);
    int h = i32(ctx, ARG(0), -1);
    if (st && h >= 0 && h < MAX_CTR && st->ctr[h]) { heap::kfree(st->ctr[h]); st->ctr[h] = nullptr; }
    return JS_UNDEFINED;
}

// Большие числа big endian: результат длиной с модуль.
NATIVE(nModPow) {
    u64 bn = 0, en = 0, mn = 0; char* o1 = nullptr; char* o2 = nullptr; char* o3 = nullptr;
    const u8* b = bytes(ctx, ARG(0), bn, o1);
    const u8* e = bytes(ctx, ARG(1), en, o2);
    const u8* m = bytes(ctx, ARG(2), mn, o3);
    JSValue r = JS_NULL;
    if (b && e && m && mn > 0 && mn <= 512) {
        u8 out[512];
        if (tg::modPow(out, b, (u32)bn, e, (u32)en, m, (u32)mn)) r = newBytes(ctx, out, mn);
    }
    if (o1) heap::kfree(o1); if (o2) heap::kfree(o2); if (o3) heap::kfree(o3);
    return r;
}

// ---- буфер обмена ----

NATIVE(nClipText) {
    if (!need(ctx, stateOf(ctx), PERM_CLIPBOARD)) return JS_EXCEPTION;
    const char* s = clipboard::get();
    return JS_NewStringLen(ctx, s ? s : "", s ? (size_t)clipboard::length() : 0);
}
NATIVE(nClipSetText) {
    if (!need(ctx, stateOf(ctx), PERM_CLIPBOARD)) return JS_EXCEPTION;
    size_t n = 0;
    const char* s = JS_ToCStringLen(ctx, &n, ARG(0));
    if (s) { clipboard::set(s, (int)n); JS_FreeCString(ctx, s); }
    return JS_UNDEFINED;
}
NATIVE(nClipImage) {
    State* st = stateOf(ctx);
    if (!need(ctx, st, PERM_CLIPBOARD)) return JS_EXCEPTION;
    const Surface* c = clipboard::image();
    Surface s;
    if (!c || !s.alloc(c->w, c->h)) return JS_NewInt32(ctx, -1);
    for (int y = 0; y < c->h; ++y) memcpy(s.row(y), c->row(y), (u64)c->w * 4);
    return JS_NewInt32(ctx, adopt(st, s));
}
NATIVE(nClipSetImage) {
    State* st = stateOf(ctx);
    if (!need(ctx, st, PERM_CLIPBOARD)) return JS_EXCEPTION;
    Img* m = img(st, i32(ctx, ARG(0), -1));
    Surface s;
    if (!m || !s.alloc(m->s.w, m->s.h)) return JS_FALSE;
    for (int y = 0; y < s.h; ++y) memcpy(s.row(y), m->s.row(y), (u64)s.w * 4);
    clipboard::setImage(s);
    return JS_TRUE;
}

// ---- звук ----

int category(JSContext* ctx, JSValueConst v) {
    char* s = str(ctx, v);
    int c = audio::mixer::CAT_GAME;
    if (s) {
        static const char* const NAMES[] = { "system", "music", "video", "voice", "game" };
        for (int i = 0; i < 5; ++i) if (!strcmp(s, NAMES[i])) c = i;
        heap::kfree(s);
    }
    return c;
}

NATIVE(nAudioOpen) {
    State* st = stateOf(ctx);
    if (!st) return JS_NewInt32(ctx, -1);
    int slot = -1;
    for (int i = 0; i < MAX_STREAMS; ++i) if (!audio::mixer::alive(st->streams[i])) { slot = i; break; }
    if (slot < 0) return throwErr(ctx, "у приложения уже 8 звуковых потоков");
    u32 rate = (u32)iclamp(i32(ctx, ARG(0), 48000), 8000, 192000);
    int ch = i32(ctx, ARG(1), 2) == 1 ? 1 : 2;
    char* name = str(ctx, ARG(3));
    // Без имени поток зовётся как приложение (последняя часть app.data): так его видно в микшере.
    const char* own = st->data;
    for (const char* c = st->data; *c; ++c) if (*c == '/') own = c + 1;
    int id = audio::mixer::open(name && *name ? name : own, rate, ch, (audio::mixer::Category)category(ctx, ARG(2)), rate / 2);
    if (name) heap::kfree(name);
    st->streams[slot] = id;
    return JS_NewInt32(ctx, id);
}
bool ownStream(State* st, int id) { for (int i = 0; st && i < MAX_STREAMS; ++i) if (st->streams[i] == id && id >= 0) return true; return false; }

// Отсчёты: Int16Array или обычный массив чисел от -1 до 1.
NATIVE(nAudioWrite) {
    State* st = stateOf(ctx);
    int id = i32(ctx, ARG(0), -1);
    if (!ownStream(st, id)) return JS_NewInt32(ctx, 0);
    size_t off = 0, len = 0, bpe = 0;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, ARG(1), &off, &len, &bpe);
    u32 frames = 0;
    if (!JS_IsException(ab) && bpe == 2) {
        size_t size = 0;
        u8* base = JS_GetArrayBuffer(ctx, &size, ab);
        if (base) {
            int chans = 2;
            audio::mixer::Info all[audio::mixer::MAX_STREAMS];
            int n = audio::mixer::list(all, audio::mixer::MAX_STREAMS);
            for (int i = 0; i < n; ++i) if (all[i].id == id) chans = all[i].channels;
            frames = audio::mixer::write(id, reinterpret_cast<const i16*>(base + off), (u32)(len / 2 / (u32)chans));
        }
        JS_FreeValue(ctx, ab);
    } else {
        JS_FreeValue(ctx, JS_GetException(ctx));
        if (!JS_IsException(ab)) JS_FreeValue(ctx, ab);
    }
    return JS_NewInt32(ctx, (int)frames);
}
NATIVE(nAudioInfo) {
    State* st = stateOf(ctx);
    int id = i32(ctx, ARG(0), -1);
    JSValue a = JS_NewArray(ctx);
    bool own = ownStream(st, id);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, own ? (int)audio::mixer::queued(id) : 0));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, own ? (int)audio::mixer::space(id) : 0));
    return a;
}
NATIVE(nAudioSet) {
    State* st = stateOf(ctx);
    int id = i32(ctx, ARG(0), -1);
    if (!ownStream(st, id)) return JS_UNDEFINED;
    double v = num(ctx, ARG(1), 1);
    audio::mixer::setVolume(id, (int)(v < 0 ? 0 : v > 4 ? 4 * audio::mixer::UNITY : v * audio::mixer::UNITY));
    audio::mixer::setPan(id, (int)(num(ctx, ARG(2), 0) * 100));
    audio::mixer::pause(id, JS_ToBool(ctx, ARG(3)) > 0);
    return JS_UNDEFINED;
}
NATIVE(nAudioClose) {
    State* st = stateOf(ctx);
    int id = i32(ctx, ARG(0), -1);
    if (!ownStream(st, id)) return JS_UNDEFINED;
    audio::mixer::close(id);
    for (int& s : st->streams) if (s == id) s = -1;
    return JS_UNDEFINED;
}

// Тон: синус с мягкими краями, без своего потока. Для игр и сигналов.
NATIVE(nAudioTone) {
    State* st = stateOf(ctx);
    if (!st) return JS_FALSE;
    double hz = num(ctx, ARG(0), 440), vol = num(ctx, ARG(2), 0.3);
    int ms = iclamp(i32(ctx, ARG(1), 150), 5, 5000);
    if (hz < 20 || hz > 20000) return JS_FALSE;
    int slot = -1;
    for (int i = 0; i < MAX_TONES; ++i) if (!audio::mixer::alive(st->tones[i].mix)) { if (st->tones[i].buf) { heap::kfree(st->tones[i].buf); st->tones[i].buf = nullptr; } if (slot < 0) slot = i; }
    if (slot < 0) return JS_FALSE;
    u32 rate = audio::mixer::OUT_RATE, n = rate * (u32)ms / 1000;
    i16* buf = static_cast<i16*>(heap::kmalloc((u64)n * 2 + 2));
    if (!buf) return JS_FALSE;
    // Синус без плавающей точки в ядре не нужен: таблица четверти волны из 256 точек.
    static i16 quarter[257];
    static bool ready = false;
    if (!ready) { for (int i = 0; i <= 256; ++i) { double x = 1.5707963267948966 * i / 256, t = x, s = x; for (int k = 1; k < 8; ++k) { t *= -x * x / ((2 * k) * (2 * k + 1)); s += t; } quarter[i] = (i16)(s * 32767); } ready = true; }
    u32 phase = 0, step = (u32)(hz * 4294967296.0 / rate);
    int amp = (int)((vol < 0 ? 0 : vol > 1 ? 1 : vol) * 32767);
    u32 edge = rate / 200;
    for (u32 i = 0; i < n; ++i, phase += step) {
        u32 q = phase >> 30, idx = (phase >> 22) & 255;
        int v = q == 0 ? quarter[idx] : q == 1 ? quarter[256 - idx] : q == 2 ? -quarter[idx] : -quarter[256 - idx];
        int env = i < edge ? (int)(i * 256 / edge) : n - i < edge ? (int)((n - i) * 256 / edge) : 256;
        buf[i] = (i16)(v * amp / 32767 * env / 256);
    }
    st->tones[slot].buf = buf;
    st->tones[slot].mix = audio::mixer::openSample("тон", buf, n, rate, 1, audio::mixer::CAT_GAME);
    return JS_NewBool(ctx, st->tones[slot].mix >= 0);
}

// ---- система ----

NATIVE(nSysInfo) {
    if (!need(ctx, stateOf(ctx), PERM_SYSTEM)) return JS_EXCEPTION;
    JSValue o = JS_NewObject(ctx);
    const hw::Cpu& c = hw::cpu();
    JS_SetPropertyStr(ctx, o, "cpu", JS_NewString(ctx, c.brand[0] ? c.brand : "x86-64"));
    JS_SetPropertyStr(ctx, o, "threads", JS_NewInt32(ctx, c.threads));
    JS_SetPropertyStr(ctx, o, "load", JS_NewInt32(ctx, hw::loadNow()));
    JS_SetPropertyStr(ctx, o, "memTotal", JS_NewFloat64(ctx, (double)pmm::totalBytes()));
    JS_SetPropertyStr(ctx, o, "memFree", JS_NewFloat64(ctx, (double)pmm::freeBytes()));
    JS_SetPropertyStr(ctx, o, "uptime", JS_NewFloat64(ctx, (double)(pit::ticks() * 1000 / (pit::hz() ? pit::hz() : 1000))));
    JS_SetPropertyStr(ctx, o, "kernelThreads", JS_NewInt32(ctx, sched::threadCount()));
    return o;
}

// ---- раскладка окон для приложений с правом desk ----

NATIVE(nWmPolicy) {
    State* st = stateOf(ctx);
    if (!JS_IsUndefined(ARG(0))) {
        if (!need(ctx, st, PERM_DESK)) return JS_EXCEPTION;
        char* s = str(ctx, ARG(0));
        if (s) { wm::setPolicy(wmpolicy::byId(s)); desk::setCfgInt("wm.policy", wm::policy()); heap::kfree(s); }
    }
    return JS_NewString(ctx, wmpolicy::id(wm::policy()));
}

const JSCFunctionListEntry API2[] = {
    JS_CFUNC_DEF("perms", 0, nPerms), JS_CFUNC_DEF("api", 0, nApi), JS_CFUNC_DEF("dir", 0, nDir), JS_CFUNC_DEF("data", 0, nData),
    JS_CFUNC_DEF("utf8", 1, nUtf8), JS_CFUNC_DEF("text", 1, nText),
    JS_CFUNC_DEF("readBytes", 1, nReadBytes), JS_CFUNC_DEF("writeBytes", 2, nWriteBytes),
    JS_CFUNC_DEF("imgLoad", 1, nImgLoad), JS_CFUNC_DEF("imgNew", 3, nImgNew), JS_CFUNC_DEF("imgSize", 1, nImgSize),
    JS_CFUNC_DEF("imgFree", 1, nImgFree), JS_CFUNC_DEF("imgTransform", 4, nImgTransform), JS_CFUNC_DEF("imgSave", 2, nImgSave),
    JS_CFUNC_DEF("imgPixels", 1, nImgPixels), JS_CFUNC_DEF("imgSetPixels", 2, nImgSetPixels),
    JS_CFUNC_DEF("canvasImage", 6, nCanvasImage), JS_CFUNC_DEF("canvasToImage", 1, nCanvasToImage), JS_CFUNC_DEF("canvasSave", 2, nCanvasSave),
    JS_CFUNC_DEF("dlgFile", 5, nDlgFile), JS_CFUNC_DEF("dlgMenu", 4, nDlgMenu), JS_CFUNC_DEF("dlgMessage", 4, nDlgMessage), JS_CFUNC_DEF("dlgInput", 4, nDlgInput),
    JS_CFUNC_DEF("fetch", 5, nFetch), JS_CFUNC_DEF("sockOpen", 4, nSockOpen), JS_CFUNC_DEF("sockSend", 2, nSockSend), JS_CFUNC_DEF("sockClose", 1, nSockClose),
    JS_CFUNC_DEF("hash", 2, nHash), JS_CFUNC_DEF("hmac", 2, nHmac), JS_CFUNC_DEF("random", 1, nRandom), JS_CFUNC_DEF("aesIge", 4, nAesIge),
    JS_CFUNC_DEF("ctrNew", 2, nCtrNew), JS_CFUNC_DEF("ctrRun", 2, nCtrRun), JS_CFUNC_DEF("ctrFree", 1, nCtrFree), JS_CFUNC_DEF("modPow", 3, nModPow),
    JS_CFUNC_DEF("clipText", 0, nClipText), JS_CFUNC_DEF("clipSetText", 1, nClipSetText), JS_CFUNC_DEF("clipImage", 0, nClipImage), JS_CFUNC_DEF("clipSetImage", 1, nClipSetImage),
    JS_CFUNC_DEF("audioOpen", 4, nAudioOpen), JS_CFUNC_DEF("audioWrite", 2, nAudioWrite), JS_CFUNC_DEF("audioInfo", 1, nAudioInfo),
    JS_CFUNC_DEF("audioSet", 4, nAudioSet), JS_CFUNC_DEF("audioClose", 1, nAudioClose), JS_CFUNC_DEF("audioTone", 3, nAudioTone),
    JS_CFUNC_DEF("sysInfo", 0, nSysInfo), JS_CFUNC_DEF("wmPolicy", 1, nWmPolicy),
};

// Ответ готового запроса в объект Response.
void deliverReq(State* st, Req* r) {
    JSContext* ctx = st->h.context(st->app);
    if (!r->status && r->err[0]) { resolve(st, r->id, false, JS_NewString(ctx, r->err)); return; }
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "status", JS_NewInt32(ctx, r->status));
    JS_SetPropertyStr(ctx, o, "type", JS_NewString(ctx, r->type));
    JS_SetPropertyStr(ctx, o, "url", JS_NewString(ctx, r->finalUrl));
    JS_SetPropertyStr(ctx, o, "body", newBytes(ctx, r->data ? r->data : reinterpret_cast<const u8*>(""), r->data ? r->len : 0));
    resolve(st, r->id, true, o);
}

void sockEvent(State* st, int id, const char* kind, JSValue data) {
    JSContext* ctx = st->h.context(st->app);
    JSValue argv[3] = { JS_NewInt32(ctx, id), JS_NewString(ctx, kind), data };
    st->h.call(st->app, "sock", 3, argv);
    for (JSValue& v : argv) JS_FreeValue(ctx, v);
}
}

// ---- снаружи ----

const char* permId(int i) { return i >= 0 && i < PERM_COUNT ? PERM_IDS[i] : ""; }
const char* permTitle(int i) { return i >= 0 && i < PERM_COUNT ? PERM_TITLES[i] : ""; }

u32 parsePermissions(const char* list) {
    u32 m = 0;
    for (const char* p = list; p && *p;) {
        while (*p == ' ' || *p == ',' || *p == ';' || *p == '\t') ++p;
        const char* s = p;
        while (*p && *p != ' ' && *p != ',' && *p != ';' && *p != '\t') ++p;
        int n = (int)(p - s);
        for (int i = 0; i < PERM_COUNT && n; ++i)
            if ((int)strlen(PERM_IDS[i]) == n && !strncmp(s, PERM_IDS[i], (u64)n)) m |= 1u << i;
    }
    return m;
}

void installApi2(JSContext* ctx, JSValue apiObj, void* app, u32 perms, int apiVersion, const AppHooks& hooks) {
    (void)apiObj;
    State* st = nullptr;
    for (State& s : g_st) if (!s.used) { st = &s; break; }
    if (!st) return;
    *st = State();
    st->used = true;
    st->app = app;
    st->perms = perms;
    st->api = apiVersion;
    st->h = hooks;
    for (int& s : st->streams) s = -1;
    // Папка данных по имени папки приложения: Таймер.yapp -> ~/.ывак/приложения/Таймер.
    fs::pathOf(desk::homeDir(), st->data, PATH_CAP);
    scat(st->data, "/.ывак/приложения/", PATH_CAP);
    const char* dir = hooks.dir(app);
    const char* base = dir;
    for (const char* c = dir; *c; ++c) if (*c == '/') base = c + 1;
    char nm[96]; scopy(nm, base, sizeof(nm));
    int nl = (int)strlen(nm);
    if (nl > 5 && !strcmp(nm + nl - 5, ".yapp")) nm[nl - 5] = 0;
    scat(st->data, nm[0] ? nm : "без имени", PATH_CAP);
    for (Tone& t : st->tones) t.mix = -1;
    JSValue b = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, b, API2, sizeof(API2) / sizeof(API2[0]));
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__a2", b);
    JS_FreeValue(ctx, g);
}

bool api2MayRead(void* app, const char* full) {
    // Ключи Телеграма не получает никто, как и в старом fs.read.
    for (const char* s = full; *s; ++s) if (!strncmp(s, "/.telegram", 10) && (s[10] == '/' || !s[10])) return false;
    State* st = stateOf(app);
    if (st && (under(full, st->h.dir(app)) || under(full, st->data))) return true;
    for (int i = 0; st && i < st->ngrants; ++i) if (!strcmp(st->grants[i], full)) return true;
    // Право files это файлы пользователя, а не ключи и настройки системы.
    if (!fs::guestMay(full, false)) return false;
    if (!st || st->api < 2 || (st->perms & PERM_FILES)) return true;
    // Системное только читать: значки, звуки, примеры.
    return !strncmp(full, "/usr/share/", 11);
}

bool api2MayWrite(void* app, const char* full) {
    State* st = stateOf(app);
    if (!st) return false;
    if (!st->h.mayWrite(app, full)) return false;
    if (under(full, st->h.dir(app)) || under(full, st->data)) return true;
    for (int i = 0; i < st->ngrants; ++i) if (!strcmp(st->grants[i], full)) return true;
    return (st->api < 2 || (st->perms & PERM_FILES)) && fs::guestMay(full, true);
}

void api2Tick(void* app) {
    State* st = stateOf(app);
    if (!st) return;
    // Готовые запросы.
    for (;;) {
        Req* done = nullptr;
        {
            Guard g(g_lk);
            for (Req* r = g_reqs; r; r = r->next) if (r->app == app && r->state == 2 && !r->orphan) { done = r; unlinkReq(r); break; }
        }
        if (!done) break;
        deliverReq(st, done);
        freeReq(done);
    }
    // Сокеты: открылся, пришло, закрылся.
    JSContext* ctx = st->h.context(app);
    for (int guard = 0; guard < 64; ++guard) {
        int id = -1; const char* kind = nullptr; JSValue data = JS_UNDEFINED;
        {
            Guard g(g_lk);
            for (Sock* s = g_socks; s && !kind; s = s->next) {
                if (s->app != app || s->orphan) continue;
                if (s->state == S_OPEN && !s->announced) { s->announced = true; id = s->id; kind = "open"; }
                else if (s->rxLen) { id = s->id; kind = "data"; data = newBytes(ctx, s->rx, s->rxLen); s->rxLen = 0; }
                else if (s->state == S_CLOSED && !s->reported) {
                    s->reported = true; id = s->id; kind = "close"; data = JS_NewString(ctx, s->err);
                    s->orphan = true;
                    unlinkSock(s);
                    sockClose(s);
                    freeSock(s);
                    break;
                }
            }
        }
        if (!kind) break;
        sockEvent(st, id, kind, data);
    }
}

void api2Forget(void* app) {
    State* st = stateOf(app);
    {
        Guard g(g_lk);
        for (Req* r = g_reqs, *next; r; r = next) {
            next = r->next;
            if (r->app != app) continue;
            if (r->state == 1) r->orphan = true;
            else { unlinkReq(r); freeReq(r); }
        }
        for (Sock* s = g_socks, *next; s; s = next) {
            next = s->next;
            if (s->app != app) continue;
            s->orphan = true;
            if (s->state == S_OPEN) s->state = S_CLOSING;
            else if (s->state != S_CONNECTING) { unlinkSock(s); sockClose(s); freeSock(s); }
        }
    }
    if (!st) return;
    for (Img& m : st->imgs) if (m.used) { m.s.release(); m.used = false; }
    for (int s : st->streams) if (s >= 0) audio::mixer::close(s);
    for (Tone& t : st->tones) { if (t.mix >= 0) audio::mixer::close(t.mix); if (t.buf) heap::kfree(t.buf); }
    for (tg::AesCtr*& c : st->ctr) if (c) { heap::kfree(c); c = nullptr; }
    st->used = false;
}
}

namespace yvak::js {
const char* const PRELUDE2 = R"JS(
'use strict';
(() => {
const B = __a2;
const pend = new Map();
let nextId = 1;
const wait = start => new Promise((res, rej) => { const id = nextId++; pend.set(id, { res, rej }); start(id); });
__app.resolve = (id, ok, v) => {
  const p = pend.get(id);
  if (!p) return;
  pend.delete(id);
  if (ok) p.res(v); else p.rej(new Error(String(v)));
};

globalThis.app = Object.freeze({ api: B.api(), permissions: B.perms(), has: p => B.perms().includes(p), dir: B.dir(), get data() { return B.data(); } });

class TextEncoder { encode(s = '') { return B.utf8(String(s)); } }
class TextDecoder { decode(b) { return b === undefined ? '' : B.text(b); } }
globalThis.TextEncoder = TextEncoder;
globalThis.TextDecoder = TextDecoder;

fs.readBytes = p => B.readBytes(String(p));
fs.writeBytes = (p, data) => B.writeBytes(String(p), data);

// Картинки.
class Img {
  constructor(h) { if (h < 0) throw new Error('картинка не открылась'); this._h = h; const [w, hh] = B.imgSize(h); this.width = w; this.height = hh; }
  rotate(deg) { return new Img(B.imgTransform(this._h, 0, deg | 0)); }
  flip(horizontal = true) { return new Img(B.imgTransform(this._h, horizontal ? 1 : 2, 0)); }
  scale(w, h) { return new Img(B.imgTransform(this._h, 3, w | 0, h | 0)); }
  save(path) { return B.imgSave(this._h, String(path)); }
  pixels() { return B.imgPixels(this._h); }
  setPixels(rgba) { return B.imgSetPixels(this._h, rgba); }
  free() { B.imgFree(this._h); this._h = -1; }
}
ui.loadImage = path => { const h = B.imgLoad(String(path)); return h < 0 ? null : new Img(h); };
ui.createImage = (w, h, color = 0) => new Img(B.imgNew(w | 0, h | 0, typeof color === 'number' ? color : 0));

// Холст: картинки, снимок, сохранение. Canvas и Win объявлены в первом прологе.
Canvas.prototype.image = function (img, x = 0, y = 0, w, h) { B.canvasImage(this._h, img._h, x, y, w === undefined ? img.width : w, h === undefined ? img.height : h); return this; };
Canvas.prototype.toImage = function () { return new Img(B.canvasToImage(this._h)); };
Canvas.prototype.save = function (path) { return B.canvasSave(this._h, String(path)); };

// Кадры: функция зовётся перед следующей перерисовкой, примерно 60 раз в секунду.
globalThis.requestAnimationFrame = fn => setTimeout(() => fn(A.now()), 16);
globalThis.cancelAnimationFrame = id => clearTimeout(id);

// Диалоги и меню. Все возвращают обещание.
ui.openFile = (o = {}) => wait(id => B.dlgFile(id, 0, o.title || 'Открыть', o.dir, undefined));
ui.saveFile = (o = {}) => wait(id => B.dlgFile(id, 1, o.title || 'Сохранить', o.dir, o.name));
ui.pickFolder = (o = {}) => wait(id => B.dlgFile(id, 2, o.title || 'Папка', o.dir, undefined));
ui.menu = (items, x, y) => wait(id => B.dlgMenu(id, items, x, y));
ui.message = (title, text, buttons = ['ОК']) => wait(id => B.dlgMessage(id, String(title), String(text), buttons.join('|')));
ui.confirm = (text, title = '') => ui.message(title, text, ['Да', 'Нет']).then(i => i === 0);
ui.prompt = (title, prompt = '', initial = '') => wait(id => B.dlgInput(id, String(title), String(prompt), String(initial)));

// Сеть: fetch как в браузере, только тело приходит сразу целиком.
class Response {
  constructor(o) { this.status = o.status; this.ok = o.status >= 200 && o.status < 300; this.url = o.url; this.type = o.type; this._b = o.body; }
  bytes() { return Promise.resolve(this._b); }
  arrayBuffer() { return Promise.resolve(this._b.buffer); }
  text() { return Promise.resolve(B.text(this._b)); }
  json() { return this.text().then(t => JSON.parse(t)); }
}
globalThis.fetch = (url, o = {}) => {
  const h = o.headers ? (Array.isArray(o.headers) ? o.headers : Object.entries(o.headers)) : [];
  const body = o.body === undefined ? undefined : typeof o.body === 'string' ? o.body : B.text(o.body);
  return wait(id => B.fetch(id, String(url), o.method || (body !== undefined ? 'POST' : 'GET'), h, body)).then(r => new Response(r));
};

// Сырые соединения TCP и TLS: net.connect(хост, порт, {tls}).
const socks = new Map();
class Socket {
  constructor(id) { this._id = id; this.open = false; this.onopen = null; this.ondata = null; this.onclose = null; }
  send(data) { return B.sockSend(this._id, data); }
  close() { B.sockClose(this._id); socks.delete(this._id); this.open = false; }
}
__app.sock = (id, kind, data) => {
  const s = socks.get(id);
  if (!s) return;
  if (kind === 'open') { s.open = true; s.onopen && s.onopen(); }
  else if (kind === 'data') { s.ondata && s.ondata(data); }
  else if (kind === 'close') { socks.delete(id); s.open = false; s.onclose && s.onclose(data || null); }
};
let nextSock = 1;
globalThis.net = {
  connect(host, port, o = {}) {
    const id = nextSock++;
    const s = new Socket(id);
    socks.set(id, s);
    B.sockOpen(id, String(host), port | 0, !!o.tls);
    return s;
  },
};

// Шифрование: всё на байтах (Uint8Array), строки берутся в UTF-8.
globalThis.crypto = {
  sha1: d => B.hash(1, d),
  sha256: d => B.hash(2, d),
  hmacSha256: (key, d) => B.hmac(key, d),
  randomBytes: n => B.random(n | 0),
  getRandomValues: a => { a.set(B.random(a.byteLength).subarray(0, a.length)); return a; },
  aesIgeEncrypt: (key, iv, d) => B.aesIge(key, iv, d, true),
  aesIgeDecrypt: (key, iv, d) => B.aesIge(key, iv, d, false),
  aesCtr(key, iv) { const h = B.ctrNew(key, iv); return { run: d => B.ctrRun(h, d), free: () => B.ctrFree(h) }; },
  modPow: (base, exp, mod) => B.modPow(base, exp, mod),
};

// Буфер обмена (право clipboard).
globalThis.clipboard = {
  readText: () => B.clipText(),
  writeText: s => B.clipSetText(String(s)),
  readImage: () => { const h = B.clipImage(); return h < 0 ? null : new Img(h); },
  writeImage: img => B.clipSetImage(img._h),
};

// Звук: свои потоки в общем микшере и короткие тоны.
class Stream {
  constructor(id) { this._id = id; this._vol = 1; this._pan = 0; this._paused = false; }
  write(samples) { return B.audioWrite(this._id, samples instanceof Int16Array ? samples : Int16Array.from(samples, v => Math.max(-32768, Math.min(32767, Math.round(v * 32767))))); }
  get queued() { return B.audioInfo(this._id)[0]; }
  get space() { return B.audioInfo(this._id)[1]; }
  get volume() { return this._vol; }
  set volume(v) { this._vol = +v; this._apply(); }
  get pan() { return this._pan; }
  set pan(v) { this._pan = Math.max(-1, Math.min(1, +v)); this._apply(); }
  get paused() { return this._paused; }
  set paused(v) { this._paused = !!v; this._apply(); }
  _apply() { B.audioSet(this._id, this._vol, this._pan, this._paused); }
  close() { B.audioClose(this._id); }
}
globalThis.audio = {
  rate: 48000,
  stream(o = {}) {
    const id = B.audioOpen(o.rate || 48000, o.channels || 2, o.category || 'game', o.name || '');
    if (id < 0) throw new Error('звуковой поток не открылся');
    return new Stream(id);
  },
  tone: (hz, ms = 150, volume = 0.3) => B.audioTone(+hz, ms | 0, +volume),
};

// Система (право system) и раскладка окон (право desk).
globalThis.system = { info: () => B.sysInfo() };
if (globalThis.desk) desk.wm = { get policy() { return B.wmPolicy(); }, set policy(v) { B.wmPolicy(String(v)); } };
else globalThis.desk = { wm: { get policy() { return B.wmPolicy(); }, set policy(v) { B.wmPolicy(String(v)); } } };
})();
)JS";
}

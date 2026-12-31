// ЫвакОС - раздача файлов на телефон (см. share_server.hpp).
#include "share_server.hpp"
#include "fileutil.hpp"
#include "share_http.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk::share {
namespace {
constexpr u16 PORT = 8088;
constexpr int PORT_TRIES = 12;
constexpr u64 PIECE = 1024 * 1024;               // bigPart ждёт куски одного размера
constexpr u64 MAX_IN_MEMORY = 256ull << 20;      // куда не пишется кусками
constexpr int HEAD_CAP = 16 * 1024, HEAD_MS = 8000, EMPTY_MS = 2000, IO_MS = 20000;

Mutex g_lock;
Entry g_files[MAX_FILES];
Got g_log[MAX_LOG];
int g_nfiles = 0, g_nlog = 0;
char g_inbox[400] = "", g_token[TOKEN_LEN + 1] = "", g_url[96] = "";
volatile int g_listen = -1;
volatile bool g_on = false, g_opened = false;
volatile u32 g_version = 0;
bool g_threads = false;

void bump() { g_version = g_version + 1; }
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void cat(char* d, const char* s, int cap) { int n = (int)strlen(d); if (n < cap) scopy(d + n, s, cap - n); }
void catNum(char* d, u64 v, int cap) { char t[24]; int k = 23; t[k] = 0; do t[--k] = (char)('0' + v % 10); while (v /= 10); cat(d, t + k, cap); }
const char* leaf(const char* p) { const char* n = p; for (; *p; ++p) if (*p == '/') n = p + 1; return n; }

bool sendAll(int s, const void* data, u64 n) {
    const char* p = static_cast<const char*>(data);
    while (n && g_on) {
        int k = net::tcpSend(s, p, (int)(n < 32768 ? n : 32768), IO_MS);
        if (k <= 0) return false;
        p += k; n -= (u64)k;
    }
    return !n;
}
bool head(int s, const char* status, const char* type, u64 len, const char* extra = "") {
    char h[1500] = "HTTP/1.1 ";
    cat(h, status, sizeof(h)); cat(h, "\r\nContent-Type: ", sizeof(h)); cat(h, type, sizeof(h));
    cat(h, "\r\nContent-Length: ", sizeof(h)); catNum(h, len, sizeof(h));
    cat(h, "\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n", sizeof(h));
    cat(h, extra, sizeof(h)); cat(h, "\r\n", sizeof(h));
    return sendAll(s, h, strlen(h));
}
void reply(int s, const char* status, const char* text) { if (head(s, status, "text/plain; charset=utf-8", strlen(text))) sendAll(s, text, strlen(text)); }

// Имена чужие: в страницу только с заменой разметки.
void catHtml(char* d, const char* s, int cap) {
    for (; *s; ++s) {
        char one[2] = { *s, 0 };
        cat(d, *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : *s == '\'' ? "&#39;" : one, cap);
    }
}

constexpr const char* PAGE_HEAD =
    "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>ЫвакОС</title><style>"
    "body{font:17px system-ui,sans-serif;margin:0;background:#f6efe2;color:#1b2436}main{max-width:560px;margin:auto;padding:20px}"
    "h1{font-size:24px;margin:8px 0 16px}h2{font-size:17px;margin:24px 0 8px}"
    "a.f,label.b{display:flex;justify-content:space-between;gap:12px;align-items:center;background:#fff;border:2px solid #1b2436;border-radius:10px;padding:14px;margin:8px 0;color:inherit;text-decoration:none;box-shadow:3px 3px 0 #1b2436}"
    "a.f span:first-child{overflow-wrap:anywhere}small{color:#6b7280;white-space:nowrap}label.b{background:#d8432f;color:#fff;justify-content:center;font-weight:600}"
    "input{display:none}progress{width:100%;height:10px}.p{margin:10px 0;overflow-wrap:anywhere}"
    "@media(prefers-color-scheme:dark){body{background:#161d2b;color:#eef}a.f{background:#232b3b;border-color:#55617a;box-shadow:none}}"
    "</style></head><body><main>";

void page(int s) {
    constexpr int CAP = 64 * 1024;
    char* h = static_cast<char*>(allocBytes(CAP));
    if (!h) { reply(s, "503 Busy", "busy"); return; }
    h[0] = 0;
    bool en = ui::locale::english;
    cat(h, PAGE_HEAD, CAP);
    cat(h, en ? "<h1>Files from the computer</h1>" : "<h1>Файлы с компьютера</h1>", CAP);
    {
        MutexGuard g(g_lock);
        for (int i = 0; i < g_nfiles; ++i) {
            char size[32];
            sizeText(g_files[i].size, size);
            cat(h, "<a class=f href='/", CAP); cat(h, g_token, CAP); cat(h, "/f/", CAP); catNum(h, (u64)i, CAP);
            cat(h, "'><span>", CAP); catHtml(h, leaf(g_files[i].path), CAP); cat(h, "</span><small>", CAP); cat(h, size, CAP); cat(h, "</small></a>", CAP);
        }
        if (!g_nfiles) cat(h, en ? "<p>Nothing is shared yet.</p>" : "<p>Пока ничего не выбрано.</p>", CAP);
    }
    cat(h, en ? "<h2>Send to the computer</h2><label class=b>Choose files<input id=i type=file multiple></label><div id=l></div>"
              : "<h2>Отправить на компьютер</h2><label class=b>Выбрать файлы<input id=i type=file multiple></label><div id=l></div>", CAP);
    cat(h, "<script>const T='/", CAP); cat(h, g_token, CAP);
    cat(h, en ? "',OK=' - sent',NO=' - failed';" : "',OK=' - отправлен',NO=' - не получилось';", CAP);
    cat(h, "i.onchange=async()=>{for(const f of [...i.files]){const d=document.createElement('div'),p=document.createElement('progress');d.className='p';d.textContent=f.name;d.append(p);l.prepend(d);"
           "const ok=await new Promise(r=>{const x=new XMLHttpRequest;x.open('POST',T+'/up?name='+encodeURIComponent(f.name));x.upload.onprogress=e=>{p.max=e.total||1;p.value=e.loaded};"
           "x.onload=()=>r(x.status==200);x.onerror=()=>r(false);x.send(f)});d.textContent=f.name+(ok?OK:NO)}i.value=''}</script></main></body></html>", CAP);
    if (head(s, "200 OK", "text/html; charset=utf-8", strlen(h))) sendAll(s, h, strlen(h));
    freeBytes(h);
    g_opened = true;
    bump();
}

void giveFile(int s, int i) {
    char path[512] = "";
    {
        MutexGuard g(g_lock);
        if (i >= 0 && i < g_nfiles) scopy(path, g_files[i].path, sizeof(path));
    }
    u64 size = 0;
    bool there = false;
    if (path[0]) {
        MutexGuard g(fs::treeLock());
        fs::Node* f = fs::lookup(path, nullptr);
        there = f && !f->isDir;
        if (there) size = fs::sizeOf(f);
    }
    char* buf = there ? static_cast<char*>(allocBytes(PIECE)) : nullptr;
    if (!buf) { reply(s, "404 Not Found", "404"); return; }
    char enc[900], extra[1100] = "Content-Disposition: attachment; filename*=UTF-8''";
    percentName(leaf(path), enc, sizeof(enc));
    cat(extra, enc, sizeof(extra)); cat(extra, "\r\n", sizeof(extra));
    // Свой тип только у приложений Android: по нему телефон предлагает установку.
    int pn = (int)strlen(path);
    bool apk = pn > 4 && !strcmp(path + pn - 4, ".apk");
    bool ok = head(s, "200 OK", apk ? "application/vnd.android.package-archive" : "application/octet-stream", size, extra);
    for (u64 off = 0; ok && off < size;) {
        u64 n = size - off < PIECE ? size - off : PIECE;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* f = fs::lookup(path, nullptr);
            ok = f && !f->isDir && fs::readAt(f, off, buf, n) == (i64)n;
        }
        ok = ok && sendAll(s, buf, n);
        off += n;
    }
    freeBytes(buf);
    if (!ok) return;
    MutexGuard g(g_lock);
    for (int k = 0; k < g_nfiles; ++k) if (!strcmp(g_files[k].path, path)) ++g_files[k].taken;
    bump();
}

int logStart(const char* name, u64 size) {
    MutexGuard g(g_lock);
    // Вытесняем самую старую законченную запись, идущие не трогаем.
    if (g_nlog == MAX_LOG) {
        int k = 0;
        while (k < g_nlog && g_log[k].state == 0) ++k;
        if (k == g_nlog) return -1;
        // Номера идущих передач сдвигать нельзя, поэтому пишем на место старой.
        g_log[k] = Got(); scopy(g_log[k].name, name, sizeof(g_log[k].name)); g_log[k].size = size;
        bump();
        return k;
    }
    Got& x = g_log[g_nlog];
    x = Got(); scopy(x.name, name, sizeof(x.name)); x.size = size;
    bump();
    return g_nlog++;
}
void logStep(int i, u64 done, int state) { if (i < 0) return; MutexGuard g(g_lock); g_log[i].done = done; g_log[i].state = state; bump(); }

// Тело запроса: сначала то, что пришло вместе с заголовками, потом из сети.
struct Body {
    int s;
    const char* extra;
    u64 left;
    bool read(char* out, u64 n) {
        while (n) {
            if (!g_on) return false;
            if (left) { u64 k = left < n ? left : n; memcpy(out, extra, k); extra += k; left -= k; out += k; n -= k; continue; }
            int k = net::tcpRecv(s, out, (int)(n < 65536 ? n : 65536), IO_MS);
            if (k <= 0) return false;
            out += k; n -= (u64)k;
        }
        return true;
    }
};

// Файл появляется под своим именем сразу, но при обрыве убирается.
bool takeFile(Body& in, const Request& r, char* path, int logAt) {
    fs::BigWrite big;
    bool parts = false;
    char dir[400];
    {
        MutexGuard g(g_lock);
        scopy(dir, g_inbox, sizeof(dir));
    }
    {
        MutexGuard g(fs::treeLock());
        fs::Node* d = fs::lookup(dir, nullptr);
        char name[256];
        if (!d || !d->isDir) return false;
        fs::downloadName(d, r.name[0] && fs::validName(r.name) ? r.name : "Файл", name, sizeof(name));
        fs::Node* f = fs::createFile(d, name);
        if (!f) return false;
        fs::pathOf(f, path, 700);
        parts = r.length > 0 && (f->flags & fs::NF_EXTERNAL) && fs::bigBegin(f, r.length, big);
    }
    if (!r.length) return true;
    if (!parts && r.length > MAX_IN_MEMORY) return false;
    char* buf = static_cast<char*>(allocBytes(parts ? PIECE : r.length));
    if (!buf) { if (parts) fs::bigAbort(big); return false; }
    bool ok = true;
    for (u64 off = 0; ok && off < r.length;) {
        u64 n = r.length - off < PIECE ? r.length - off : PIECE;
        char* at = parts ? buf : buf + off;
        ok = in.read(at, n) && (!parts || fs::bigPart(big, off, at, n));
        off += n;
        if (ok) logStep(logAt, off, 0);
    }
    MutexGuard g(fs::treeLock());
    fs::Node* f = ok ? fs::lookup(path, nullptr) : nullptr;
    if (parts) { if (f) ok = fs::bigCommit(f, big); else { ok = false; fs::bigAbort(big); } }
    else ok = f && fs::write(f, buf, r.length, false);
    freeBytes(buf);
    return ok;
}
void upload(int s, const Request& r, const char* extra, u64 have) {
    int at = logStart(r.name[0] ? r.name : "Файл", r.length);
    char path[700] = "";
    Body in{ s, extra, have < r.length ? have : r.length };
    bool ok = takeFile(in, r, path, at);
    if (!ok && path[0]) {
        MutexGuard g(fs::treeLock());
        if (fs::Node* f = fs::lookup(path, nullptr)) fs::remove(f);
    }
    logStep(at, ok ? r.length : 0, ok ? 1 : 2);
    reply(s, ok ? "200 OK" : "507 Insufficient Storage", ok ? "ok" : "no");
}

void serve(int s) {
    char* buf = static_cast<char*>(allocBytes(HEAD_CAP));
    if (!buf) return;
    int n = 0, end = 0;
    u64 hz = pit::hz() ? pit::hz() : 1000, from = pit::ticks();
    // Кто не прислал ни байта, место долго не занимает: браузеры открывают соединения про запас.
    while (!end && n < HEAD_CAP && g_on && (pit::ticks() - from) * 1000 / hz < (u64)(n ? HEAD_MS : EMPTY_MS)) {
        int k = net::tcpRecv(s, buf + n, HEAD_CAP - n, 500);
        if (k == -2) continue;              // пока молчит
        if (k <= 0) break;                  // закрыл или обрыв
        n += k;
        end = headEnd(buf, n);
    }
    if (end) {
        Request r = parse(buf, end, g_token);
        switch (r.what) {
            case W_PAGE: page(s); break;
            case W_FILE: giveFile(s, r.file); break;
            case W_UPLOAD: upload(s, r, buf + end, (u64)(n - end)); break;
            case W_STATE: reply(s, "200 OK", "ok"); break;
            default: reply(s, "404 Not Found", "404"); break;
        }
    }
    freeBytes(buf);
}

// Телефон держит несколько соединений разом, поэтому потоков несколько: молчащее соединение
// не должно задерживать скачивание.
[[noreturn]] void worker() {
    for (;;) {
        int s = -1;
        if (g_on) {
            MutexGuard g(g_lock);
            if (g_on && g_listen >= 0) s = net::tcpAccept(g_listen, nullptr, nullptr);
        }
        if (s < 0) { sched::nap(g_on ? 20 : 250); continue; }
        serve(s);
        net::tcpShutdownWrite(s);
        // Дать дойти хвосту: резкое закрытие обрывало последние килобайты.
        for (int i = 0; i < 100 && !(net::tcpPoll(s) & (net::TCP_POLL_HUP | net::TCP_POLL_ERR)); ++i) {
            char rest[512];
            if (net::tcpAvailable(s) > 0) { if (net::tcpRecv(s, rest, sizeof(rest), 10) <= 0) break; }
            else sched::nap(20);
        }
        net::tcpClose(s);
    }
}

u32 address() {
    u32 any = 0;
    for (int i = 0; i < net::ifCount(); ++i) {
        const net::Netif* f = net::ifAt(i);
        if (!f || f->down || !f->link || !f->ip || f == net::loopback()) continue;
        // Телефон ходит по адресам домашней сети, их и предпочитаем.
        u8 a = (u8)(f->ip >> 24), b = (u8)(f->ip >> 16);
        if ((a == 192 && b == 168) || a == 10 || (a == 172 && b >= 16 && b < 32)) return f->ip;
        any = f->ip;
    }
    return any;
}
}

bool running() { return g_on; }
u32 version() { return g_version; }
bool everOpened() { return g_opened; }

bool start(const char* inbox) {
    stop();
    u32 ip = address();
    if (!ip) return false;
    if (!g_threads) {
        for (int i = 0; i < WORKERS; ++i) {
            int id = sched::create(worker, 128 * 1024);
            if (id < 0) return false;
            sched::setName(id, "На телефон");
        }
        g_threads = true;
    }
    MutexGuard g(g_lock);
    int port = PORT;
    for (; port < PORT + PORT_TRIES; ++port) if ((g_listen = net::tcpListen(0, (u16)port, 8)) >= 0) break;
    if (g_listen < 0) return false;
    static const char ABC[] = "abcdefghijkmnpqrstuvwxyz23456789";     // ровно 32 знака
    u8 rnd[TOKEN_LEN];
    net::tls::randomBytes(rnd, TOKEN_LEN);
    for (int i = 0; i < TOKEN_LEN; ++i) g_token[i] = ABC[rnd[i] & 31];
    g_token[TOKEN_LEN] = 0;
    scopy(g_inbox, inbox, sizeof(g_inbox));
    scopy(g_url, "http://", sizeof(g_url));
    for (int i = 3; i >= 0; --i) { catNum(g_url, ip >> (i * 8) & 255, sizeof(g_url)); cat(g_url, i ? "." : ":", sizeof(g_url)); }
    catNum(g_url, (u64)port, sizeof(g_url)); cat(g_url, "/", sizeof(g_url)); cat(g_url, g_token, sizeof(g_url));
    g_nfiles = g_nlog = 0;
    g_opened = false;
    g_on = true;
    bump();
    klog::f("на телефон: сервер на порту %d\n", port);
    return true;
}
void stop() {
    if (!g_on) return;
    g_on = false;
    MutexGuard g(g_lock);
    if (g_listen >= 0) net::tcpUnlisten(g_listen);
    g_listen = -1;
    g_token[0] = g_url[0] = 0;
    klog::f("на телефон: сервер остановлен\n");
}
void url(char* out, int cap) { MutexGuard g(g_lock); scopy(out, g_url, cap); }

bool addFile(const char* path) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) return false;
    MutexGuard g(g_lock);
    for (int i = 0; i < g_nfiles; ++i) if (!strcmp(g_files[i].path, path)) return false;
    if (g_nfiles == MAX_FILES) return false;
    Entry& e = g_files[g_nfiles++];
    scopy(e.path, path, sizeof(e.path));
    e.size = fs::sizeOf(f); e.taken = 0;
    bump();
    return true;
}
void removeFile(int i) {
    MutexGuard g(g_lock);
    if (i < 0 || i >= g_nfiles) return;
    for (int k = i + 1; k < g_nfiles; ++k) g_files[k - 1] = g_files[k];
    --g_nfiles;
    bump();
}
int files(Entry* out, int max) { MutexGuard g(g_lock); int n = g_nfiles < max ? g_nfiles : max; for (int i = 0; i < n; ++i) out[i] = g_files[i]; return n; }
int received(Got* out, int max) { MutexGuard g(g_lock); int n = g_nlog < max ? g_nlog : max; for (int i = 0; i < n; ++i) out[i] = g_log[i]; return n; }
}

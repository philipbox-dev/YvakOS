// ЫвакОС - Python: поток MicroPython, вывод и ввод, окно с холстом, файлы.
// Интерпретатор в kernel/third_party/micropython, обвязка на C там же в port/.
// Файловая система и окна рассчитаны на поток рабочего стола, поэтому поток Python
// не трогает их сам: кладёт запрос (call) и ждёт, пока его выполнит pump().
#include "../lang/python.hpp"
#include "applist.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/guest.hpp"
#include "../lib/lock.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

extern "C" {
void yvak_py_init(void* heap, yvak::u64 heapSize, void* stackTop, yvak::u64 stackSize);
void yvak_py_deinit();
void yvak_py_set_path(const char* dir);
void yvak_py_set_argv(const char* name);
void yvak_py_interrupt();
int  yvak_py_exec_str(const char* src, yvak::u64 len, const char* name, int native);
int  yvak_py_exec_mpy(const unsigned char* data, yvak::u64 len, const char* name);
int  yvak_py_check(const char* src, yvak::u64 len, const char* name);
void yvak_py_set_debug(int on);
int  yvak_py_compile_mpy(const char* src, yvak::u64 len, const char* name, const char* outPath, int native);
}

namespace yvak::python {
namespace {
using namespace yvak::desk;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }

constexpr u64 HEAP_BYTES  = 32ull << 20;    // куча сборщика мусора
constexpr u64 STACK_BYTES = 1ull << 20;     // стек потока Python
constexpr u64 STACK_SLACK = 64 * 1024;      // запас под сам C-код до проверки глубины
constexpr int OUT_CAP = 64 * 1024;
constexpr int IN_CAP = 1024;

// --- общее состояние ---
Lock g_outLk;
char* g_out = nullptr;
int g_outHead = 0, g_outLen = 0;

Lock g_inLk;
char g_in[IN_CAP];
int g_inLen = 0, g_inPos = 0;
volatile bool g_inReady = false, g_waitInput = false;

volatile bool g_active = false, g_stopReq = false;
volatile int g_result = 0;
u8* g_heap = nullptr;
int g_tid = -1;

// --- отладка: точки останова и пауза на строке ---
constexpr int MAX_BP = 256;
constexpr int VARS_CAP = 3072;
Lock g_dbgLk;
int g_bp[MAX_BP];
int g_nbp = 0;
volatile bool g_paused = false;
volatile int g_pauseLine = 0;
volatile int g_dbgCmd = -1;
volatile int g_pauseSeq = 0;          // 0 дальше, 1 шаг
char g_vars[VARS_CAP];

// Задание для потока Python.
struct Job {
    char* src = nullptr;
    u64 len = 0;
    char name[96] = "";
    char dir[256] = "/";
    int mode = RUN;
};
Job g_job;
volatile bool g_jobReady = false;

// Однопоточный вызов в рабочем столе.
struct Call { void (*fn)(void*); void* arg; volatile int state; };
Call* volatile g_call = nullptr;

void deskCall(void (*fn)(void*), void* arg) {
    Call c{ fn, arg, 0 };
    g_call = &c;
    while (c.state != 2) sched::nap(1);
}

// --- вывод ---
void outPut(const char* s, u64 n) {
    while (n) {
        int room;
        {
            Guard g(g_outLk);
            room = OUT_CAP - g_outLen;
            int take = (int)(n < (u64)room ? n : (u64)room);
            for (int i = 0; i < take; ++i) g_out[(g_outHead + g_outLen + i) % OUT_CAP] = s[i];
            g_outLen += take;
            s += take; n -= (u64)take;
        }
        if (n) {
            // Вывод не успевают забирать: ждём, но не дольше, чем просят остановиться.
            if (g_stopReq) return;
            sched::nap(2);
        }
    }
}

// --- холст ---
struct TextOp { int x, y, size; u32 color; char s[120]; };
constexpr int MAX_TEXT = 256;
struct Ev { int kind, a, b; };
constexpr int MAX_EV = 256;

struct Canvas {
    u32* back = nullptr;
    u32* front = nullptr;
    int w = 0, h = 0;
    TextOp text[MAX_TEXT];
    int ntext = 0;
    Lock evLk;
    Ev ev[MAX_EV];
    int evHead = 0, evLen = 0;
    volatile int mx = 0, my = 0, mb = 0;
    volatile bool closed = false;
    char title[96] = "Python";
};
Canvas g_cv;

void pushEv(int k, int a, int b) {
    Guard g(g_cv.evLk);
    if (g_cv.evLen == MAX_EV) { g_cv.evHead = (g_cv.evHead + 1) % MAX_EV; --g_cv.evLen; }
    g_cv.ev[(g_cv.evHead + g_cv.evLen) % MAX_EV] = { k, a, b };
    ++g_cv.evLen;
}

void drawScaled(Painter& p, const u32* px, int w, int h, Rect area) {
    if (!px) return;
    int dw = area.w, dh = area.w * h / imax(1, w);
    if (dh > area.h) { dh = area.h; dw = area.h * w / imax(1, h); }
    Rect d(area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh);
    p.fill(area, rgb(0x000000));
    Painter::State st = p.save();
    p.clipRect(d);
    Surface& dst = p.surface();
    int k = dst.scale;
    Rect clip = p.clipLocal();
    clip = Rect(clip.x * k, clip.y * k, clip.w * k, clip.h * k);
    d = Rect(d.x * k, d.y * k, d.w * k, d.h * k);
    i64 sx = ((i64)w << 16) / imax(1, d.w), sy = ((i64)h << 16) / imax(1, d.h);
    for (int y = imax(d.y, clip.y); y < imin(d.bottom(), clip.bottom()); ++y) {
        int ry = (int)(((y - d.y) * sy) >> 16); if (ry >= h) ry = h - 1;
        const u32* srow = px + (i64)ry * w;
        u32* drow = dst.row(y + p.originY());
        for (int x = imax(d.x, clip.x); x < imin(d.right(), clip.right()); ++x) {
            int rx = (int)(((x - d.x) * sx) >> 16); if (rx >= w) rx = w - 1;
            drow[x + p.originX()] = srow[rx] | 0xFF000000u;
        }
    }
    p.restore(st);
}

class PyWin : public Window {
public:
    Rect area;
    bool fresh = false;
    PyWin(const char* t, int w, int h) : Window(t, w, h, WF_NORMAL) {
        setIcon("app-script");
        minW = 160; minH = 120;
        setTimer(16);
    }
    Color background() const override { return rgb(0x000000); }
    void paint(Painter& p) override {
        area = Rect(0, 0, clientW(), clientH());
        if (!g_cv.front) return;
        drawScaled(p, g_cv.front, g_cv.w, g_cv.h, area);
    }
    void toCanvas(int x, int y, int& cx, int& cy) {
        int dw = area.w, dh = area.w * g_cv.h / imax(1, g_cv.w);
        if (dh > area.h) { dh = area.h; dw = area.h * g_cv.w / imax(1, g_cv.h); }
        cx = (x - (area.w - dw) / 2) * g_cv.w / imax(1, dw);
        cy = (y - (area.h - dh) / 2) * g_cv.h / imax(1, dh);
    }
    void onMouse(const MouseEvent& e) override {
        int cx, cy; toCanvas(e.x, e.y, cx, cy);
        g_cv.mx = cx; g_cv.my = cy; g_cv.mb = (e.buttons & BTN_LEFT) ? 1 : 0;
        if (e.type == MOUSE_MOVE) pushEv(2, cx, cy);
        else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) pushEv(3, cx, cy);
        else if (e.type == MOUSE_UP && e.button == BTN_LEFT) pushEv(5, cx, cy);
    }
    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == keyboard::K_ESC && g_active) { stop(); return true; }
        pushEv(1, (int)keyboard::legacyCode({ e.cp, e.key, e.mods, 1 }), (int)e.cp);
        return true;
    }
    void onTimer() override { if (fresh) { fresh = false; invalidate(); } }
    bool onCloseRequest() override {
        g_cv.closed = true;
        pushEv(4, 0, 0);
        return true;
    }
};
PyWin* g_win = nullptr;

bool winAlive() {
    if (!g_win) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == g_win && !g_win->dead) return true;
    g_win = nullptr;
    return false;
}

struct OpenArgs { int w, h; bool ok; };
void doOpen(void* a) {
    OpenArgs& o = *(OpenArgs*)a;
    int w = iclamp(o.w, 16, 1920), h = iclamp(o.h, 16, 1200);
    if (g_cv.back) freeBytes(g_cv.back);
    if (g_cv.front) freeBytes(g_cv.front);
    g_cv.back = (u32*)allocBytes((u64)w * h * 4);
    g_cv.front = (u32*)allocBytes((u64)w * h * 4);
    if (!g_cv.back || !g_cv.front) { o.ok = false; return; }
    g_cv.w = w; g_cv.h = h; g_cv.ntext = 0; g_cv.closed = false;
    for (int i = 0; i < w * h; ++i) g_cv.back[i] = g_cv.front[i] = 0x101828;
    if (winAlive()) { g_win->setTitle(g_cv.title); g_win->setClientSize(w, h); wm::focus(g_win); }
    else {
        int k = 1; while (w / k > 1600 || h / k > 960) ++k;
        g_win = new PyWin(g_cv.title, w / k, h / k);
        g_win->centerOn(nullptr);
        wm::add(g_win, true);
    }
    o.ok = true;
}

void doShow(void*) {
    if (!g_cv.back) return;
    if (g_cv.ntext) {
        Surface s; s.px = g_cv.back; s.w = g_cv.w; s.h = g_cv.h; s.stride = g_cv.w;
        for (int i = 0; i < g_cv.w * g_cv.h; ++i) g_cv.back[i] |= 0xFF000000u;
        Painter p(s);
        const Fonts& F = fonts();
        for (int i = 0; i < g_cv.ntext; ++i) {
            const TextOp& t = g_cv.text[i];
            const Face* f = t.size >= 40 ? F.display : t.size >= 28 ? F.header : t.size >= 20 ? F.title : t.size >= 16 ? F.sub : t.size > 0 && t.size < 12 ? F.small : F.body;
            p.text(t.x, t.y, t.s, f, rgb(t.color));
        }
        for (int i = 0; i < g_cv.w * g_cv.h; ++i) g_cv.back[i] &= 0xFFFFFF;
        g_cv.ntext = 0;
    }
    memcpy(g_cv.front, g_cv.back, (u64)g_cv.w * g_cv.h * 4);
    if (winAlive()) g_win->fresh = true;
}

struct NoteArgs { const char* t; const char* s; };
void doNotify(void* a) { NoteArgs& n = *(NoteArgs*)a; notify(n.t, n.s, "app-script", N_INFO); }

// --- файлы: путь относительно папки программы ---
void absPath(const char* p, char* out, int cap) {
    if (p[0] == '/') { scopy(out, p, cap); return; }
    scopy(out, g_job.dir, cap);
    int l = (int)strlen(out);
    if (l && out[l - 1] != '/') scat(out, "/", cap);
    while (p[0] == '.' && p[1] == '/') p += 2;
    scat(out, p, cap);
}

// Своя папка открыта, только если это папка приложения. Скрипт в /etc или прямо в .ывак
// от этого прав не получает.
const char* ownDir() {
    const char* d = g_job.dir;
    for (const char* s = d; *s; ++s) if (!strncmp(s, "/приложения/", strlen("/приложения/"))) return d;
    return nullptr;
}
struct FileArgs { const char* path; int kind; char* data; u64 len; const void* in; bool ok; };
void doKind(void* a) {
    FileArgs& f = *(FileArgs*)a;
    fs::Node* n = fs::guestMay(f.path, false, ownDir()) ? fs::lookup(f.path, nullptr) : nullptr;
    f.kind = !n ? 0 : n->isDir ? 2 : 1;
}
void doLoad(void* a) {
    FileArgs& f = *(FileArgs*)a;
    f.data = nullptr;
    if (!fs::guestMay(f.path, false, ownDir())) return;
    fs::Node* n = fs::lookup(f.path, nullptr);
    if (!n || n->isDir || !fs::load(n)) return;
    u64 sz = fs::sizeOf(n);
    char* b = (char*)heap::kmalloc(sz + 1);
    if (!b) return;
    i64 got = n->data ? (i64)sz : fs::readAt(n, 0, b, sz);
    if (n->data) memcpy(b, n->data, sz);
    if (got < 0) { heap::kfree(b); return; }
    b[got] = 0;
    f.data = b; f.len = (u64)got;
}
void doSave(void* a) {
    FileArgs& f = *(FileArgs*)a;
    f.ok = fs::guestMay(f.path, true, ownDir()) && fs::writePath(f.path, (const char*)f.in, f.len) != nullptr;
}

// --- поток Python ---
void runJob() {
    u64 here = 0;
    void* top = &here;
    yvak_py_init(g_heap, HEAP_BYTES, top, STACK_BYTES - STACK_SLACK);
    yvak_py_set_path(g_job.dir);
    yvak_py_set_argv(g_job.name);
    int r;
    yvak_py_set_debug(g_job.mode == RUN_DEBUG);
    if (g_job.mode == RUN_MPY) r = yvak_py_exec_mpy((const unsigned char*)g_job.src, g_job.len, g_job.name);
    else r = yvak_py_exec_str(g_job.src, g_job.len, g_job.name, g_job.mode == RUN_NATIVE);
    // Холст рисовали, а показать забыли: последний кадр всё равно на экран.
    if (g_cv.back && winAlive() && !g_cv.closed) deskCall(doShow, nullptr);
    yvak_py_set_debug(0);
    g_paused = false;
    yvak_py_deinit();
    g_result = (g_stopReq && r == 0) ? 2 : r;
}

[[noreturn]] void thread() {
    for (;;) {
        if (!g_jobReady) { sched::nap(5); continue; }
        g_jobReady = false;
        runJob();
        heap::kfree(g_job.src);
        g_job.src = nullptr;
        g_waitInput = false;
        g_active = false;
    }
}

bool ensure() {
    if (!g_out) g_out = (char*)heap::kmalloc(OUT_CAP);
    if (!g_heap) g_heap = (u8*)heap::kmalloc(HEAP_BYTES);
    if (!g_out || !g_heap) return false;
    if (g_tid < 0) {
        g_tid = sched::create(thread, STACK_BYTES);
        if (g_tid < 0) return false;
        sched::setName(g_tid, "Python");
    }
    return true;
}

// Проверка и сборка идут прямо в потоке рабочего стола: программа в это время не идёт,
// а стек для сборщика мусора - текущий.
Out g_syncOut = nullptr;
}  // namespace

bool start(const char* src, u64 len, const char* name, const char* dir, int mode) {
    if (g_active || !ensure()) return false;
    char* copy = (char*)heap::kmalloc(len + 1);
    if (!copy) return false;
    memcpy(copy, src, len); copy[len] = 0;
    g_job.src = copy; g_job.len = len; g_job.mode = mode;
    scopy(g_job.name, name && name[0] ? name : "main.py", sizeof(g_job.name));
    scopy(g_job.dir, dir && dir[0] ? dir : "/", sizeof(g_job.dir));
    { Guard g(g_inLk); g_inLen = g_inPos = 0; g_inReady = false; }
    { Guard g(g_cv.evLk); g_cv.evLen = 0; }
    g_cv.ntext = 0;
    g_stopReq = false;
    g_result = 0;
    g_active = true;
    g_jobReady = true;
    return true;
}

bool active() { return g_active; }

void setBreakpoints(const int* lines, int n) {
    Guard g(g_dbgLk);
    g_nbp = 0;
    for (int i = 0; i < n && g_nbp < MAX_BP; ++i) g_bp[g_nbp++] = lines[i];
}
bool paused(int* line) {
    if (!g_active || !g_paused) return false;
    if (line) *line = g_pauseLine;
    return true;
}
void pausedVars(char* out, int cap) { Guard g(g_dbgLk); scopy(out, g_vars, cap); }
int pauseCount() { return g_pauseSeq; }
void debugContinue() { g_dbgCmd = 0; }
void debugStep() { g_dbgCmd = 1; }
bool waitingInput() { return g_active && g_waitInput; }
int lastResult() { return g_result; }

void provideInput(const char* line) {
    Guard g(g_inLk);
    int n = 0;
    while (line[n] && n < IN_CAP - 2) { g_in[n] = line[n]; ++n; }
    g_in[n++] = '\n';
    g_inLen = n; g_inPos = 0; g_inReady = true;
}

void stop() {
    if (!g_active) return;
    g_stopReq = true;
    yvak_py_interrupt();
}

void drain(void (*out)(const char*, int)) {
    char buf[1024];
    for (;;) {
        int n;
        {
            Guard g(g_outLk);
            n = g_outLen < (int)sizeof(buf) ? g_outLen : (int)sizeof(buf);
            for (int i = 0; i < n; ++i) buf[i] = g_out[(g_outHead + i) % OUT_CAP];
            g_outHead = (g_outHead + n) % OUT_CAP;
            g_outLen -= n;
        }
        if (!n) return;
        // Не резать букву UTF-8 между кусками: хвост остаётся до следующего раза.
        out(buf, n);
    }
}

void pump() {
    Call* c = g_call;
    if (c && c->state == 0) {
        c->state = 1;
        g_call = nullptr;
        c->fn(c->arg);
        c->state = 2;
    }
}

namespace {
bool syncRun(const char* src, u64 len, const char* name, Out out, const char* outPath, bool native) {
    if (g_active || !ensure()) { if (out) out("Python занят другой программой.\n"); return false; }
    g_syncOut = out;
    u64 here = 0;
    // Стек рабочего стола: от этой точки и глубже. Запас меньше, чем у своего потока.
    yvak_py_init(g_heap, HEAP_BYTES, &here, 192 * 1024);
    int r = outPath ? yvak_py_compile_mpy(src, len, name, outPath, native) : yvak_py_check(src, len, name);
    yvak_py_deinit();
    g_syncOut = nullptr;
    return r == 0;
}
}

bool check(const char* src, u64 len, const char* name, Out out) { return syncRun(src, len, name, out, nullptr, false); }
bool compile(const char* src, u64 len, const char* name, const char* outPath, bool native, Out out) {
    return syncRun(src, len, name, out, outPath, native);
}
}  // namespace yvak::python

// --- функции для порта на C ---
using namespace yvak;
using namespace yvak::python;

extern "C" {
void yvak_py_out(const char* s, u64 n) {
    if (g_syncOut) {
        // Проверка в потоке рабочего стола: строка в вывод IDE сразу.
        char b[256];
        while (n) { u64 k = n < sizeof(b) - 1 ? n : sizeof(b) - 1; memcpy(b, s, k); b[k] = 0; g_syncOut(b); s += k; n -= k; }
        return;
    }
    outPut(s, n);
}

int yvak_py_debug_is_break(int line) {
    Guard g(g_dbgLk);
    for (int i = 0; i < g_nbp; ++i) if (g_bp[i] == line) return 1;
    return 0;
}

// Поток Python стоит здесь, пока IDE не скажет "дальше", "шаг" или не остановит.
int yvak_py_debug_pause(int line, const char* vars) {
    { Guard g(g_dbgLk); scopy(g_vars, vars, VARS_CAP); }
    g_dbgCmd = -1;
    g_pauseLine = line;
    g_pauseSeq = g_pauseSeq + 1;
    g_paused = true;
    while (g_dbgCmd < 0 && !g_stopReq) sched::nap(10);
    g_paused = false;
    return g_stopReq ? 2 : g_dbgCmd;
}

int yvak_py_getchar() {
    for (;;) {
        {
            Guard g(g_inLk);
            if (g_inReady && g_inPos < g_inLen) {
                char c = g_in[g_inPos++];
                if (g_inPos >= g_inLen) g_inReady = false;
                g_waitInput = false;
                return (u8)c;
            }
        }
        if (g_stopReq || !g_active) { g_waitInput = false; return -1; }
        g_waitInput = true;
        sched::nap(10);
    }
}

void yvak_py_sleep_ms(unsigned ms) { if (!g_stopReq) sched::nap(ms ? ms : 1); }
unsigned long long yvak_py_ticks_us() {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    return pit::ticks() * 1000000ull / hz;
}
long long yvak_py_unix_time() { return (long long)rtc::epoch(); }
unsigned yvak_py_seed() { return (unsigned)(pit::ticks() * 2654435761u) ^ (unsigned)rtc::epoch(); }

int yvak_py_file_kind(const char* path) {
    char p[256]; absPath(path, p, sizeof(p));
    FileArgs f{}; f.path = p;
    if (g_syncOut) doKind(&f); else deskCall(doKind, &f);
    return f.kind;
}
char* yvak_py_file_load(const char* path, u64* len) {
    char p[256]; absPath(path, p, sizeof(p));
    FileArgs f{}; f.path = p;
    if (g_syncOut) doLoad(&f); else deskCall(doLoad, &f);
    *len = f.len;
    return f.data;
}
void yvak_py_file_free(char* p) { heap::kfree(p); }
int yvak_py_file_save(const char* path, const void* data, u64 len) {
    char p[256]; absPath(path, p, sizeof(p));
    FileArgs f{}; f.path = p; f.in = data; f.len = len;
    if (g_syncOut) doSave(&f); else deskCall(doSave, &f);
    return f.ok ? 1 : 0;
}
void yvak_py_fatal(const char* why) {
    outPut(why, strlen(why));
    outPut("\n", 1);
    g_result = 1;
    g_active = false;
    for (;;) sched::nap(1000);
}

int yvak_py_win_open(int w, int h, const char* title) {
    scopy(g_cv.title, title, sizeof(g_cv.title));
    OpenArgs o{ w, h, false };
    deskCall(doOpen, &o);
    return o.ok;
}
void yvak_py_win_clear(unsigned c) {
    if (!g_cv.back) return;
    for (int i = 0; i < g_cv.w * g_cv.h; ++i) g_cv.back[i] = c & 0xFFFFFF;
    g_cv.ntext = 0;
}
static inline void px(int x, int y, unsigned c) {
    if (!g_cv.back || x < 0 || y < 0 || x >= g_cv.w || y >= g_cv.h) return;
    g_cv.back[y * g_cv.w + x] = c & 0xFFFFFF;
}
void yvak_py_win_pixel(int x, int y, unsigned c) { px(x, y, c); }
void yvak_py_win_rect(int x, int y, int w, int h, unsigned c) {
    if (!g_cv.back) return;
    for (int j = imax(0, y); j < imin(g_cv.h, y + h); ++j)
        for (int i = imax(0, x); i < imin(g_cv.w, x + w); ++i) g_cv.back[j * g_cv.w + i] = c & 0xFFFFFF;
}
void yvak_py_win_line(int x0, int y0, int x1, int y1, unsigned c) {
    int dx = x1 - x0, dy = y1 - y0, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1, err = (ax > ay ? ax : -ay) / 2;
    for (int guard = 0; guard < 20000; ++guard) {
        px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err;
        if (e2 > -ax) { err -= ay; x0 += sx; }
        if (e2 < ay) { err += ax; y0 += sy; }
    }
}
void yvak_py_win_circle(int cx, int cy, int r, unsigned c, int fill) {
    if (r < 0) return;
    if (fill) {
        for (int y = -r; y <= r; ++y) {
            int w = 0; while ((w + 1) * (w + 1) + y * y <= r * r) ++w;
            yvak_py_win_rect(cx - w, cy + y, 2 * w + 1, 1, c);
        }
        return;
    }
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        px(cx + x, cy + y, c); px(cx - x, cy + y, c); px(cx + x, cy - y, c); px(cx - x, cy - y, c);
        px(cx + y, cy + x, c); px(cx - y, cy + x, c); px(cx + y, cy - x, c); px(cx - y, cy - x, c);
        ++y;
        if (e < 0) e += 2 * y + 1; else { --x; e += 2 * (y - x) + 1; }
    }
}
void yvak_py_win_text(int x, int y, const char* s, unsigned c, int size) {
    if (!g_cv.back || g_cv.ntext >= MAX_TEXT) return;
    TextOp& t = g_cv.text[g_cv.ntext++];
    t.x = x; t.y = y; t.size = size; t.color = c & 0xFFFFFF;
    scopy(t.s, s, sizeof(t.s));
}
int yvak_py_win_show() {
    if (!g_cv.back) return 1;
    if (g_cv.closed) return 0;
    deskCall(doShow, nullptr);
    // Кадр не чаще 60 раз в секунду: игровой цикл без sleep не грузит ядро зря.
    sched::nap(16);
    return g_cv.closed ? 0 : 1;
}
int yvak_py_win_poll(int* k, int* a, int* b) {
    Guard g(g_cv.evLk);
    if (!g_cv.evLen) return 0;
    Ev e = g_cv.ev[g_cv.evHead];
    g_cv.evHead = (g_cv.evHead + 1) % MAX_EV; --g_cv.evLen;
    *k = e.kind; *a = e.a; *b = e.b;
    return 1;
}
void yvak_py_win_size(int* w, int* h) { *w = g_cv.w; *h = g_cv.h; }
int yvak_py_win_mouse(int* x, int* y) { *x = g_cv.mx; *y = g_cv.my; return g_cv.mb; }
void yvak_py_notify(const char* t, const char* s) { NoteArgs n{ t, s }; deskCall(doNotify, &n); }

// Память под машинный код: 4 МБ один раз, с них снят NX.
void* yvak_py_exec_arena(u64* size) {
    constexpr u64 ARENA = 4ull << 20;
    static u8* arena = nullptr;
    if (!arena) {
        u8* raw = (u8*)heap::kmalloc(ARENA + 4096);
        if (!raw) { *size = 0; return nullptr; }
        u8* a = (u8*)(((u64)raw + 4095) & ~4095ull);
        if (!vmm::makeExecutable(a, ARENA)) { heap::kfree(raw); *size = 0; return nullptr; }
        arena = a;
    }
    *size = ARENA;
    return arena;
}

// Нет в libc ядра.
double nearbyint(double x) {
    const double big = 4503599627370496.0;   // 2^52: дальше дробной части нет
    if (!(x < big && x > -big)) return x;
    volatile double t = x >= 0 ? x + big : x - big;
    return x >= 0 ? t - big : t + big;
}
}

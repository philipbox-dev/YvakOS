// ЫвакОС - реализация командного шелла.
#include "../drivers/layouts.hpp"
#include "../desk/settings_keys.hpp"
#include "../version.hpp"
#include "shell.hpp"
#include "term.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/nvidia.hpp"
#include "../drivers/nvidia_fifo.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/mount.hpp"
#include "../mem/pmm.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../update/update.hpp"
#include "../sched/sched.hpp"
#include "program.hpp"
#include "process.hpp"
#include "virus.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"
#include "../lang/script.hpp"
#include "../lang/cc.hpp"
#include "../gui/gui.hpp"
#include "../audio/audio.hpp"
#include "../framebuffer.hpp"
#include "../audio/mixer.hpp"
#include "../drivers/hda.hpp"
#include "../ai/service.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/pci.hpp"
#include "../desk/api.hpp"
#include "../desk/desk.hpp"
#include "../desk/applist.hpp"
#include "../desk/backups.hpp"
#include "../desk/versions.hpp"
#include "../desk/ssh_client.hpp"
#include "../desk/sshd.hpp"
#include "../net/bt/service.hpp"
#include "../desk/fileutil.hpp"
#include "../desk/settings_pages.hpp"
#include "../desk/themes.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../drivers/touch.hpp"
#include "../lib/regex.hpp"
#include "../lib/klog.hpp"
#include "../ui/appguard.hpp"
#include "../profile.hpp"
#include "../tg/netlog.hpp"
#include "../tg/io.hpp"
#include "../fs/journal.hpp"
#include "../vpn/vpn.hpp"
#include "../net/net.hpp"
#include "../net/ntp.hpp"
#include "../net/http.hpp"
#include "../net/iwlwifi.hpp"
#include "../net/wificard.hpp"
#include "../net/wifi.hpp"
#include "../js/engine.hpp"

#include "../ui/wm.hpp"
#include "../lang/python.hpp"
#include "../lx/store.hpp"
#include "../lx/lx.hpp"
#include "../mem/meminfo.hpp"
#include "../fs/procfs.hpp"
#include "../fs/part.hpp"
#include "../drivers/board.hpp"
#include "../lib/unzip.hpp"
#include "../lib/zstd.hpp"
#include "../lib/untar.hpp"
#include "../doc/office.hpp"
#include "../ui/zipwrite.hpp"
#include "../net/tls.hpp"
extern "C" {
#include "bearssl_hash.h"
}
namespace yvak::desk { void setCfgInt(const char* key, int value); void cfgReload(); }
namespace yvak::ui::wm { void setPerfLog(bool on); const char* backendName(); }

namespace yvak::shell {
using namespace yvak;

void writeAccounts();
void saveAvatarFile();

bool isSlowLine(const char* line);
namespace {
constexpr u64 SB_CAP = 65536;
constexpr int IN_MAX = 256;

char g_sb[SB_CAP + 1];
u64  g_sbLen = 0;

u32  g_in[IN_MAX];
int  g_inLen = 0;

char g_prompt[128];
fs::Node* g_cwd = nullptr;
bool g_scriptActive = false;

volatile bool g_cancel = false;
// timeout: когда прервать идущую команду (в тиках, 0 - не надо).
volatile u64 g_alarmAt = 0;
volatile bool g_alarmHit = false;
volatile bool g_jobActive = false;
volatile bool g_jobPending = false;
int g_jobTid = -1;
bool g_root = false;
bool g_rootShell = false;

char g_login[32]    = "гость";
char g_fullname[64] = "Гость";
char g_avatar[64]   = "(^_^)";

const char* avatarFace() { return g_avatar[0] == '(' || g_avatar[0] == '[' ? g_avatar : ""; }
char g_home[96]     = "/";

int utf8enc(u32 cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

void sbAppend(const char* s, u64 len) {
    if (len >= SB_CAP) { s += (len - SB_CAP / 2); len = SB_CAP / 2; }
    if (g_sbLen + len > SB_CAP) {
        u64 drop = (g_sbLen + len) - SB_CAP;
        if (drop > g_sbLen) drop = g_sbLen;
        for (u64 i = drop; i < g_sbLen; ++i) g_sb[i - drop] = g_sb[i];
        g_sbLen -= drop;
    }
    for (u64 i = 0; i < len; ++i) g_sb[g_sbLen++] = s[i];
    g_sb[g_sbLen] = 0;
}
void sbStr(const char* s) { u64 n = 0; while (s[n]) ++n; sbAppend(s, n); }
// Приглашение в историю с цветом: после перерисовки оно остаётся цвета акцента.
void sbPrompt(const char* prompt) {
    char m[2] = { term::COLOR_MARK, (char)('0' + term::C_ACCENT) };
    sbAppend(m, 2); sbStr(prompt);
    m[1] = '0'; sbAppend(m, 2);
}

struct Sink { char* d = nullptr; u64 n = 0, cap = 0; bool null = false; Remote* tee = nullptr; bool err = false; };   // tee: сразу по сети
Sink* g_out = nullptr;
Remote* volatile g_remote = nullptr;              // команда по сети: выполняется сейчас, вывод уходит туда
Sink* g_err = nullptr;
bool  g_errLine = false;
int   g_status = 0;
int   g_lastStatus = 0;
bool  g_exitReq = false;
int   g_depth = 0;

void sinkAdd(Sink* k, const char* s, u64 n) {
    if (k->null || !n) return;
    if (k->tee) { k->tee->out(k->tee->ctx, s, n, k->err); return; }
    if (k->n + n + 1 > k->cap) {
        u64 nc = k->cap ? k->cap * 2 : 4096;
        while (nc < k->n + n + 1) nc *= 2;
        char* nb = (char*)heap::kmalloc(nc);
        if (!nb) return;
        for (u64 i = 0; i < k->n; ++i) nb[i] = k->d[i];
        if (k->d) heap::kfree(k->d);
        k->d = nb; k->cap = nc;
    }
    for (u64 i = 0; i < n; ++i) k->d[k->n++] = s[i];
    k->d[k->n] = 0;
}
void sinkFree(Sink& k) { if (k.d) heap::kfree(k.d); k.d = nullptr; k.n = k.cap = 0; }

bool g_prMuted = false;

void pr(const char* s) {
    if (g_prMuted) return;
    u64 n = 0; while (s[n]) ++n;
    if (g_errLine) {
        if (!g_status) g_status = 1;
        if (g_err) sinkAdd(g_err, s, n); else { term::print(s); sbStr(s); }
        for (u64 i = 0; i < n; ++i) if (s[i] == '\n') { g_errLine = false; break; }
        return;
    }
    if (g_out) { sinkAdd(g_out, s, n); return; }
    term::print(s); sbStr(s);
}

// Цвет вывода. В историю (g_sb) уходит метка: при перерисовке из истории цвета
// вернутся. В файл и в конвейер меток не пишем, там чистый текст.
void setCol(u8 c) {
    term::setColor(c);
    if (g_prMuted || (g_errLine ? g_err != nullptr : g_out != nullptr)) return;
    char m[2] = { term::COLOR_MARK, (char)('0' + c) };
    sbAppend(m, 2);
}

void prc(u8 color, const char* s) {
    if (color == term::C_ERROR) g_errLine = true;
    u8 old = term::color(); setCol(color); pr(s); setCol(old);
}

void updatePrompt() {
    char path[100];
    fs::pathOf(g_cwd, path, sizeof(path));
    int i = 0;
    for (const char* s = g_rootShell ? "root" : g_login; *s && i < 30; ++s) g_prompt[i++] = *s;
    g_prompt[i++] = ':';
    for (const char* s = path; *s && i < 120; ++s) g_prompt[i++] = *s;
    g_prompt[i++] = g_rootShell ? '#' : '>'; g_prompt[i++] = ' '; g_prompt[i] = 0;
}

void printPrompt() {
    updatePrompt();
}

constexpr int HIST = 64;
char g_hist[HIST][IN_MAX * 2];
int  g_histN = 0, g_histPos = -1;

char g_line[IN_MAX * 4 + 1];
char* g_argvStore[33];
char** g_argv = g_argvStore;
int g_argc = 0;

void tokenize(char* p) {
    g_argc = 0;
    char* out = p;
    while (*p && g_argc < 32) {
        while (*p == ' ') ++p;
        if (!*p) break;
        g_argv[g_argc++] = out;
        bool q = false;
        while (*p && (q || *p != ' ')) {
            if (*p == '"') { q = !q; ++p; continue; }
            *out++ = *p++;
        }
        if (*p) ++p;
        *out++ = 0;
    }
}

void parse() {
    int li = 0;
    for (int i = 0; i < g_inLen; ++i) li += utf8enc(g_in[i], g_line + li);
    g_line[li] = 0;
}

int streq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == 0 && *b == 0;
}

void prU64(u64 v) {
    char b[21]; int i = 20; b[i--] = 0;
    if (v == 0) b[i--] = '0';
    while (v) { b[i--] = '0' + (v % 10); v /= 10; }
    pr(&b[i + 1]);
}

void prSize(u64 n) {
    if (n >= 1024ull * 1024) { prU64(n / (1024ull * 1024)); pr(" МиБ"); }
    else if (n >= 1024)      { prU64(n / 1024); pr(" КиБ"); }
    else                     { prU64(n); pr(" б"); }
}

void joinArgs(int from, char* out, int max) {
    int o = 0;
    for (int a = from; a < g_argc; ++a) {
        if (a > from && o < max - 1) out[o++] = ' ';
        for (char* s = g_argv[a]; *s && o < max - 1; ++s) out[o++] = *s;
    }
    out[o] = 0;
}

void langOut(const char* s) { pr(s); }

char* readSrc(fs::Node* f) {
    char* buf = static_cast<char*>(heap::kmalloc(f->size + 1));
    if (!buf) return nullptr;
    for (u64 i = 0; i < f->size; ++i) buf[i] = f->data[i];
    buf[f->size] = 0;
    return buf;
}

void cmdScript(int mode) {
    if (g_argc < 2) { pr("укажите файл .ys\n"); return; }
    fs::Node* f = fs::resolve(g_argv[1], g_cwd);
    if (!f || f->isDir) { pr("файл не найден: "); pr(g_argv[1]); pr("\n"); return; }
    char* src = readSrc(f);
    if (!src) { pr("нет памяти\n"); return; }
    {
        char dir[192];
        fs::pathOf(f->parent ? f->parent : fs::root(), dir, sizeof(dir));
        lang::setBaseDir(dir);
    }
    if (mode == 0)      lang::check(src, langOut);
    else if (mode == 1) lang::compileInfo(src, langOut);
    else {
        char dir[192];
        fs::pathOf(f->parent ? f->parent : fs::root(), dir, sizeof(dir));
        lang::setBaseDir(dir);
        g_scriptActive = true; gui::runScript(src, 1);
    }
    heap::kfree(src);
}

// python [-n] [-b] файл: запуск .py или .mpy, -n машинный код x86-64, -b собрать .mpy.
// Идёт в потоке команды терминала: Ctrl+C останавливает, input() читает строку терминала.
void pyOut(const char* s, int n) { char b[260]; while (n > 0) { int k = n < 256 ? n : 256; for (int i = 0; i < k; ++i) b[i] = s[i]; b[k] = 0; pr(b); s += k; n -= k; } }
bool endsWithN(const char* s, const char* e) { u64 a = strlen(s), b = strlen(e); return a >= b && !strcmp(s + a - b, e); }

void cmdPython() {
    bool native = false, build = false;
    const char* file = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (a[0] == '-') { for (int k = 1; a[k]; ++k) { if (a[k] == 'n') native = true; else if (a[k] == 'b') build = true; } }
        else file = a;
    }
    if (!file) {
        pr("python [-n] [-b] файл.py | файл.mpy\n");
        pr("  -n  функции в машинный код x86-64\n  -b  собрать в .mpy рядом (с -n: машинный код)\n");
        return;
    }
    fs::Node* f = fs::resolve(file, g_cwd);
    if (!f || f->isDir || !fs::load(f) || !f->data) { pr("файл не найден: "); pr(file); pr("\n"); return; }
    char full[256], dir[256];
    fs::pathOf(f, full, sizeof(full));
    fs::pathOf(f->parent ? f->parent : fs::root(), dir, sizeof(dir));
    bool mpy = endsWithN(f->name, ".mpy");
    if (build) {
        if (mpy) { pr("это уже .mpy\n"); return; }
        char out[256]; { int q = 0; for (; full[q] && q < 255; ++q) out[q] = full[q]; out[q] = 0; }
        u64 l = strlen(out);
        if (endsWithN(out, ".py")) out[l - 3] = 0;
        u64 ol = strlen(out); if (ol + 5 < sizeof(out)) { out[ol] = '.'; out[ol + 1] = 'm'; out[ol + 2] = 'p'; out[ol + 3] = 'y'; out[ol + 4] = 0; }
        if (python::compile(f->data, f->size, f->name, out, native, langOut)) { pr(native ? "собрано (машинный код x86-64): " : "собрано (байт-код): "); pr(out); pr("\n"); }
        return;
    }
    if (!python::start(f->data, f->size, f->name, dir, mpy ? python::RUN_MPY : native ? python::RUN_NATIVE : python::RUN)) {
        pr("Python занят другой программой\n");
        return;
    }
    bool stopped = false;
    while (python::active()) {
        python::drain(pyOut);
        if (g_cancel && !stopped) { python::stop(); stopped = true; }
        sched::nap(10);
    }
    python::drain(pyOut);
}

// touchsim tap x y | swipe x0 y0 x1 y1 | pinch x y: касания без сенсорной панели (стенд).
// Начинаются через 3 секунды - успеть переключиться на нужное окно. Координаты в точках экрана.
struct TouchSim { int kind, x0, y0, x1, y1; };
TouchSim g_sim;
volatile bool g_simBusy = false;

void simContact(u8 id, bool down, int x, int y) {
    touch::Contact c;
    c.dev = 200; c.id = id; c.down = down;
    int w = yvak::ui::wm::screenW(), h = yvak::ui::wm::screenH();
    c.x = (u16)((i64)(x < 0 ? 0 : x) * 65535 / (w > 1 ? w - 1 : 1));
    c.y = (u16)((i64)(y < 0 ? 0 : y) * 65535 / (h > 1 ? h - 1 : 1));
    touch::pushContact(c);
}

void runTouchSim(const TouchSim& s) {
    constexpr int STEPS = 20;
    if (s.kind == 0) {
        simContact(1, true, s.x0, s.y0);
        sched::nap(60);
        simContact(1, false, s.x0, s.y0);
    } else if (s.kind == 1) {
        for (int i = 0; i <= STEPS; ++i) {
            simContact(1, true, s.x0 + (s.x1 - s.x0) * i / STEPS, s.y0 + (s.y1 - s.y0) * i / STEPS);
            sched::nap(16);
        }
        simContact(1, false, s.x1, s.y1);
    } else {
        // Два пальца расходятся от точки: увеличение.
        for (int i = 0; i <= STEPS; ++i) {
            int d = 40 + i * 8;
            simContact(1, true, s.x0 - d, s.y0);
            simContact(2, true, s.x0 + d, s.y0);
            sched::nap(16);
        }
        simContact(1, false, s.x0 - 200, s.y0);
        simContact(2, false, s.x0 + 200, s.y0);
    }
}

// Поток один на всё время работы (потоки ядра не завершаются): ждёт задания.
[[noreturn]] void touchSimThread() {
    for (;;) {
        if (g_simBusy) {
            sched::nap(3000);
            runTouchSim(g_sim);
            g_simBusy = false;
        }
        sched::nap(50);
    }
}

void cmdTouchSim() {
    auto num = [](const char* t) { int v = 0; while (*t >= '0' && *t <= '9') v = v * 10 + (*t++ - '0'); return v; };
    TouchSim s{};
    if (g_argc == 4 && streq(g_argv[1], "tap")) s = { 0, num(g_argv[2]), num(g_argv[3]), 0, 0 };
    else if (g_argc == 6 && streq(g_argv[1], "swipe")) s = { 1, num(g_argv[2]), num(g_argv[3]), num(g_argv[4]), num(g_argv[5]) };
    else if (g_argc == 4 && streq(g_argv[1], "pinch")) s = { 2, num(g_argv[2]), num(g_argv[3]), 0, 0 };
    else { pr("touchsim tap x y | swipe x0 y0 x1 y1 | pinch x y\n"); return; }
    if (g_simBusy) { pr("касания ещё идут\n"); return; }
    touch::setPresent();
    touch::wantContacts();
    static bool started = false;
    if (!started) {
        if (sched::create(touchSimThread, 16 * 1024) < 0) { pr("поток не завёлся\n"); return; }
        started = true;
    }
    g_sim = s;
    g_simBusy = true;
    pr("касания через 3 секунды\n");
}

// launch файл.bin: программа, собранная где угодно (docs/abi.md). false - файла нет.
bool launchFile(const char* path) {
    constexpr u64 MAX_IMAGE = 64ull << 20;
    fs::Node* f = fs::resolve(path, g_cwd);
    if (!f || f->isDir) return false;
    int l = (int)strlen(f->name);
    if (l < 5 || strcmp(f->name + l - 4, ".bin")) { pr("launch: нужен файл .bin (docs/abi.md)\n"); return true; }
    u64 size = fs::sizeOf(f);
    if (!size || size > MAX_IMAGE) { pr("launch: файл пуст или больше 64 МБ\n"); return true; }
    u8* bin = static_cast<u8*>(heap::kmalloc(size));
    if (!bin) { pr("launch: мало памяти\n"); return true; }
    u64 got = 0;
    while (got < size) {
        i64 r = fs::readAt(f, got, bin + got, size - got);
        if (r <= 0) break;
        got += (u64)r;
    }
    if (got < size || process::launch(f->name, bin, size, true) < 0) {
        pr(got < size ? "launch: файл не прочитался\n" : "launch: нет свободных слотов\n");
        heap::kfree(bin);
    }
    return true;
}

// update [install|back|файл.iso]: обновление системы словами, без окна.
void cmdUpdate() {
    if (const char* why = update::refuse()) { pr(why); pr("\n"); return; }
    if (g_argc == 2 && streq(g_argv[1], "back")) {
        pr(update::rollback() ? "прошлая версия станет первой, перезагрузитесь\n" : "прошлой версии на диске нет\n");
        return;
    }
    bool put = g_argc == 2 && streq(g_argv[1], "install");
    if (put) update::install();
    else if (g_argc == 2) {
        fs::Node* f = fs::resolve(g_argv[1], g_cwd);
        if (!f || f->isDir) { pr("файл не найден: "); pr(g_argv[1]); pr("\n"); return; }
        char full[512];
        fs::pathOf(f, full, sizeof(full));
        update::checkFile(full);
    }
    else update::check();
    int last = -1;
    for (;;) {
        // Esc отпускает терминал. Начатое доделает служба, его видно в окне "Обновление".
        if (g_cancel) return;
        update::Status s = update::status();
        if (s.phase == update::P_FAILED) { pr("не вышло: "); pr(s.error); pr("\n"); return; }
        if (s.phase == update::P_LATEST) { pr("стоит последняя версия, " YVAK_VERSION "\n"); return; }
        if (s.phase == update::P_READY) { pr("готово, перезагрузитесь: reboot\n"); return; }
        if (s.phase == update::P_FOUND) {
            pr("есть "); pr(s.version); pr(s.fromFile ? ", скопировать " : ", скачать "); prU64(s.need >> 20); pr(" МиБ. Поставить: update install\n");
            if (!s.trusted) pr("Подписи Ывак Inc. у этого образа нет: ставьте, только если знаете, откуда он.\n");
            return;
        }
        if (s.phase == update::P_IDLE) { pr("сначала проверьте: update или update файл.iso\n"); return; }
        int pct = s.total ? (int)(s.done * 100 / s.total) : 0;
        if (s.phase == update::P_WORKING && s.stage[0] && pct / 10 != last) { last = pct / 10; pr(s.stage); pr(" "); prU64((u64)pct); pr(" %\n"); }
        sched::nap(200);
    }
}

// linux программа [аргументы]: программа Linux x86-64 (ELF, пока статическая).
void cmdLinux() {
    if (g_argc == 2 && streq(g_argv[1], "debug")) {
        lx::startDebugLog();
        pr("задачи Linux - в журнал ядра раз в 15 секунд\n");
        return;
    }
    // linux cache [drop]: кэш файлов программ; drop отдаёт всё, чем сейчас никто не пользуется.
    if (g_argc >= 2 && streq(g_argv[1], "cache")) {
        if (g_argc >= 3 && streq(g_argv[2], "drop")) {
            u64 got = lx::fileCacheTrim(~0ull);
            pr("отдано: "); prU64(got >> 20); pr(" МиБ\n");
        }
        pr("кэш файлов программ Linux: "); prU64(lx::fileCacheBytes() >> 20); pr(" МиБ\n");
        return;
    }
    // Программы из окна "Программы Linux": те же действия словами.
    if (g_argc >= 2 && streq(g_argv[1], "list")) {
        lxstore::App a;
        lxstore::refresh();
        for (int i = 0; lxstore::at(i, a); ++i) {
            pr(a.have[0] ? "* " : "  "); pr(a.id);
            for (int k = (int)strlen(a.id); k < 12; ++k) pr(" ");
            pr(a.name); pr(" "); pr(a.version); pr("\n");
        }
        if (!lxstore::count()) pr("каталог загружается, повторите через пару секунд\n");
        return;
    }
    if (g_argc >= 2 && streq(g_argv[1], "install")) {
        if (g_argc == 2) { lxstore::installRoot(); pr("ставлю слой Linux, ход видно в окне \"Программы Linux\"\n"); return; }
        for (int i = 2; i < g_argc; ++i) {
            lxstore::App a;
            if (!lxstore::find(g_argv[i], a)) { pr("нет такой программы: "); pr(g_argv[i]); pr("\n"); continue; }
            lxstore::install(g_argv[i]);
            pr("ставлю "); pr(a.name); pr("\n");
        }
        return;
    }
    if (g_argc == 3 && streq(g_argv[1], "open")) { desk::launchLayerApp(g_argv[2]); return; }
    if (g_argc == 2 && streq(g_argv[1], "stop")) { lx::killAll(); pr("программы Linux закрыты\n"); return; }
    if (g_argc == 3 && streq(g_argv[1], "remove")) { lxstore::remove(g_argv[2]); return; }
    if (g_argc == 2 && streq(g_argv[1], "oops")) {
        lx::armOops();
        pr("следующий системный вызов программы Linux вызовет ошибку в ядре; программа должна остановиться\n");
        return;
    }
    if (g_argc >= 3 && streq(g_argv[1], "trace")) {
        int n = 0;
        for (const char* d = g_argc > 3 ? g_argv[3] : "3000"; *d >= '0' && *d <= '9'; ++d) n = n * 10 + (*d - '0');
        lx::traceCalls(g_argv[2], n);
        pr("вызовы программы - в журнал ядра\n");
        return;
    }
    if (g_argc == 2 && streq(g_argv[1], "ps")) {
        static char buf[8192];
        lx::listTasks(buf, sizeof(buf));
        pr(buf[0] ? buf : "программ Linux нет\n");
        return;
    }
    int first = 1;
    const char* root = "";
    if (g_argc > 2 && streq(g_argv[1], "-r")) { root = g_argv[2]; first = 3; }
    if (g_argc <= first) {
        pr("linux [-r корень] программа [аргументы] - запустить программу Linux x86-64\n");
        pr("linux list | install [имя] | open имя | remove имя | stop - программы из каталога\n");
        pr("  -r  папка с корнем Linux (например, распакованный Alpine): там свои /bin и /lib\n");
        return;
    }
    char err[160] = {}, cwd[256] = "/", rootFull[256] = "";
    if (*root) {
        fs::Node* rn = fs::resolve(root, g_cwd);
        if (!rn || !rn->isDir) { pr("linux: нет папки "); pr(root); pr("\n"); return; }
        fs::pathOf(rn, rootFull, sizeof(rootFull));
    } else if (g_cwd) fs::pathOf(g_cwd, cwd, sizeof(cwd));
    int pid = lx::spawn(rootFull, g_argv[first], cwd, g_argc - first, g_argv + first, err, sizeof(err));
    if (pid < 0) { pr("linux: "); pr(err); pr("\n"); return; }
    lx::setForeground(pid);
    char buf[512];
    bool stopped = false;
    for (;;) {
        int n = lx::readOutput(pid, buf, sizeof(buf) - 1);
        if (n > 0) { buf[n] = 0; pr(buf); continue; }
        if (!lx::running(pid)) break;
        if (g_cancel && !stopped) { lx::kill(pid); stopped = true; }
        sched::nap(10);
    }
    lx::setForeground(0);
    int code = lx::exitCode(pid);
    lx::reap(pid);
    if (code) { char t[48] = "[код выхода "; int k = (int)strlen(t); char d[12]; int m = 0; int v = code; do { d[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) t[k++] = d[--m]; t[k++] = ']'; t[k++] = '\n'; t[k] = 0; pr(t); }
}

void strcpyN(char* d, const char* s, int max) { int i = 0; for (; s[i] && i < max - 1; ++i) d[i] = s[i]; d[i] = 0; }

void trimTo(char* d, const char* s, int max) {
    while (*s == ' ') ++s;
    int n = 0; while (s[n]) ++n;
    while (n > 0 && s[n - 1] == ' ') --n;
    int i = 0; for (; i < n && i < max - 1; ++i) d[i] = s[i]; d[i] = 0;
}

void firstTokenSafe(char* d, const char* s, int max) {
    while (*s == ' ') ++s;
    // '/' и ':' сломали бы путь и /etc/passwd, а ".." и "linux" - чужие папки в /home.
    int i = 0; for (; s[i] && s[i] != ' ' && i < max - 1; ++i) d[i] = s[i] == '/' || s[i] == ':' || (u8)s[i] < 32 || (!i && s[i] == '.') ? '_' : s[i];
    d[i] = 0;
    if (streq(d, "linux") && max > 6) { d[5] = '_'; d[6] = 0; }
}

void onboardApply() {
    fs::Node* homeRoot = fs::resolve("/home", nullptr);
    fs::Node* ud = nullptr;
    if (homeRoot) { ud = fs::mkdir(homeRoot, g_login); if (!ud) ud = fs::find(homeRoot, g_login); }

    strcpyN(g_home, "/home/", sizeof(g_home));
    { int l = 0; while (g_home[l]) ++l; strcpyN(g_home + l, g_login, sizeof(g_home) - l); }

    if (ud) {
        ud->mode = 0750;
        fs::chownTree(ud, fs::UID_USER, fs::UID_USER);
        fs::migrateLegacy(ud);
        g_cwd = ud;
    }
    writeAccounts();
    saveAvatarFile();
    fs::sync();
}

void cmdLs() {
    bool all = false;
    const char* pathArg = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-a")) all = true;
        else pathArg = g_argv[i];
    }
    fs::Node* d = pathArg ? fs::resolve(pathArg, g_cwd) : g_cwd;
    if (!d) { pr("ls: нет такого пути\n"); return; }
    if (!d->isDir) { pr(d->name); pr("\n"); return; }
    fs::list(d);
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (!all && c->name[0] == '.') continue;
        pr(c->name);
        if (c->isDir) pr("/");
        else { pr("  ("); prU64(c->size); pr(" б)"); }
        pr("\n");
    }
}

void cmdCat() {
    if (g_argc < 2) { pr("cat: укажите файл\n"); return; }
    fs::Node* f = fs::resolve(g_argv[1], g_cwd);
    if (!f || f->isDir) { pr("cat: нет такого файла\n"); return; }
    if (f->data) { term::printN(f->data, (int)f->size); sbAppend(f->data, f->size); }
    if (f->size == 0 || f->data[f->size - 1] != '\n') pr("\n");
}

void cmdTop() {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    u64 all = 0;
    for (int i = 0; i < sched::threadCount(); ++i) {
        sched::ThreadInfo ti;
        if (sched::info(i, &ti)) all += ti.ticks;
    }
    pr("id  вес  ЦП   время   имя\n");
    for (int i = 0; i < sched::threadCount(); ++i) {
        sched::ThreadInfo ti;
        if (!sched::info(i, &ti)) continue;
        const char* name = ti.name && ti.name[0] ? ti.name : "(без имени)";
        int slot = process::slotOfOwner(ti.owner);
        if (slot >= 0 && process::slotRunning(slot)) name = process::slotName(slot);
        u64 pct = all ? (ti.ticks * 100) / all : 0;
        u64 secTenths = ti.ticks * 10 / hz;
        if (i < 10) pr(" ");
        prU64((u64)i); pr("    ");
        prU64((u64)ti.weight); pr("  ");
        if (pct < 10) pr(" ");
        prU64(pct); pr("%  ");
        prU64(secTenths / 10); pr("."); prU64(secTenths % 10); pr("с  ");
        pr(name);
        if (i == sched::current()) pr("  *");
        pr("\n");
    }
    pr("потоков: "); prU64((u64)sched::threadCount());
    pr(" / "); prU64((u64)sched::maxThreads());
    pr("   текущий: "); prU64((u64)sched::current()); pr("\n");
}

void cmdDf() {
    fs::Stats st;
    fs::stats(&st);
    pr("Файловая система (дерево в ОЗУ, не Unix-том):\n");
    pr("  файлов: "); prU64(st.files);
    pr("  каталогов: "); prU64(st.dirs); pr("\n");
    pr("  занято в дереве: "); prSize(st.bytes); pr("\n");
    pr("  куча ядра: "); prSize(heap::usedBytes());
    pr(" / "); prSize(heap::totalBytes()); pr("\n");
    pr("ОЗУ: "); prSize(meminfo::used());
    pr(" занято, "); prSize(meminfo::cache()); pr(" кэш, "); prSize(pmm::freeBytes());
    pr(" свободно из "); prSize(pmm::totalBytes()); pr("\n");

    pr("Снимок на диск (YVKF): ");
    prSize(st.persistBytes); pr(" / "); prSize(st.persistCap);
    if (st.persistCap) {
        u64 pct = st.persistBytes * 100 / st.persistCap;
        if (pct > 100) pct = 100;
        pr("  ("); prU64(pct); pr("%)\n");
    } else pr("\n");
    if (st.persistBytes > st.persistCap)
        pr("  снимок не влезет в 1 МиБ - save откажет, пока не удалить мелкие файлы.\n");

    pr("Раздел YVAK: ");
    if (!fs::mounted()) {
        pr("не смонтирован");
        if (blk::present()) pr(" (диск есть, GPT-раздел YVAK не найден)\n");
        else pr(" (блочного устройства нет)\n");
        pr("  В QEMU диск даёт `make run`; флешка - `make run-usbdisk`.\n");
    } else {
        pr("смонтирован, "); prSize(st.partBytes); pr("\n");
        pr("  контроллер: "); pr(blk::kind()); pr("\n");
    }
}

void cmdDu() {
    const char* path = g_argc > 1 ? g_argv[1] : ".";
    fs::Node* n = fs::resolve(path, g_cwd);
    if (!n) { pr("du: нет такого пути\n"); return; }
    u64 bytes = fs::subtreeBytes(n);
    prSize(bytes); pr("\t");
    if (n == fs::root()) pr("/");
    else pr(n->name);
    if (n->isDir && n != fs::root()) pr("/");
    pr("\n");
}

#include "shell_ext.inc"

void runCommandAs();
void runCommand() {
    int was = fs::creator();
    fs::setCreator(curUid());
    runCommandAs();
    fs::setCreator(was);
}

void runCommandAs() {
    if (g_argc == 0) return;
    const char* c = g_argv[0];
    if (!g_root && !g_rootShell && needsRoot()) return;
    if (streq(c, "sudo")) { sudoInline(); return; }
    if (streq(c, "whoami") && (g_root || g_rootShell)) { pr("root\n"); return; }
    if (streq(c, "cd") && g_argc == 1) { fs::Node* h = fs::resolve(g_home, nullptr); if (h && h->isDir) g_cwd = h; return; }
    if (extCommand(c)) return;

    if (streq(c, "help")) {
        pr("Команды ЫвакОС:\n");
        pr("  help            - это сообщение\n");
        pr("  разум [вопрос]  - окно языковой модели\n");
        pr("  ls [путь]       - список каталога\n");
        pr("  cd <путь>       - сменить каталог\n");
        pr("  pwd             - текущий путь\n");
        pr("  cat <файл>      - показать файл\n");
        pr("  mkdir <имя>     - создать каталог\n");
        pr("  touch <имя>     - создать файл\n");
        pr("  write <ф> <текст> - записать текст в файл\n");
        pr("  append <ф> <текст> - дописать в файл\n");
        pr("  rm <имя>        - удалить\n");
        pr("  echo <текст>    - вывести текст\n");
        pr("  clear           - очистить экран\n");
        pr("  mem / free     - память (ОЗУ и куча)\n");
        pr("  df             - занятое место: дерево ФС, снимок, раздел\n");
        pr("  du [путь]      - размер файла или каталога\n");
        pr("  whoami          - текущий пользователь\n");
        pr("  ps / top       - потоки и доля процессора\n");
        pr("  uptime          - время работы\n");
        pr("  launch [имя]    - запустить встроенную программу (кольцо 3)\n");
        pr("  progs           - список установленных программ\n");
        pr("  check <ф.ys>    - проверить синтаксис Ыскрипта\n");
        pr("  build <ф.ys>    - скомпилировать в байткод\n");
        pr("  run <ф.ys>      - запустить программу на Ыскрипте\n");
        pr("  ide [ф.ys]      - открыть ЫвакIDE (редактор)\n");
        pr("  файлы           - файловый менеджер\n");
        pr("  диспетчер       - диспетчер задач\n");
        pr("  настройки       - настройки (тема, масштаб, обои)\n");
        pr("  disk            - состояние диска\n");
        pr("  usb             - найденные USB HID устройства\n");
        pr("  save / load     - сохранить/загрузить ФС на диск\n");
        pr("  crash [ud|de|pf] - намеренно уронить ядро (экран паники)\n");
        pr("  звук [0..8]     - состояние звука / проиграть системный звук\n");
        pr("  (Ctrl+E         - меню 'Пуск' с клавиатуры)\n");
        pr("  bench [N]       - замер скорости отрисовки (N перерисовок)\n");
        pr("  dmesg [файл]    - журнал ядра, с именем файла - сохранить в него\n  ver             - версия\n");
    } else if (streq(c, "ver") || streq(c, "about")) {
        // Тут с весны висело "0.4": номер теперь один на всю систему, в version.hpp.
        pr(YVAK_VERSION_FULL " (c) Ывак Inc.\n");
        pr("x86-64, long mode. philipbox · Ывак Inc.\n");
    } else if (streq(c, "clear")) {
        g_sbLen = 0; g_sb[0] = 0;
        term::clear();
    } else if (streq(c, "ls")) {
        cmdLs();
    } else if (streq(c, "pwd")) {
        char p[100]; fs::pathOf(g_cwd, p, sizeof(p)); pr(p); pr("\n");
    } else if (streq(c, "cd")) {
        if (g_argc < 2) { g_cwd = fs::root(); return; }
        fs::Node* d = fs::resolve(g_argv[1], g_cwd);
        if (!d || !d->isDir) { prc(term::C_ERROR, "cd: "); prc(term::C_ERROR, g_argv[1]); prc(term::C_ERROR, ": Нет такого каталога\n"); }
        else if (!fs::permits(d, curUid(), fs::M_X)) { prc(term::C_ERROR, "cd: "); prc(term::C_ERROR, g_argv[1]); prc(term::C_ERROR, ": Отказано в доступе\n"); }
        else g_cwd = d;
    } else if (streq(c, "cat")) {
        cmdCat();
    } else if (streq(c, "mkdir")) {
        if (g_argc < 2) { pr("mkdir: укажите имя\n"); return; }
        if (!fs::mkdir(g_cwd, g_argv[1])) pr("mkdir: ошибка (уже есть?)\n");
    } else if (streq(c, "touch")) {
        if (g_argc < 2) { pr("touch: укажите имя\n"); return; }
        if (!fs::createFile(g_cwd, g_argv[1])) pr("touch: ошибка\n");
    } else if (streq(c, "write") || streq(c, "append")) {
        if (g_argc < 3) { pr("write: <файл> <текст>\n"); return; }
        fs::Node* f = fs::createFile(g_cwd, g_argv[1]);
        if (!f) { pr("write: не файл\n"); return; }
        char text[IN_MAX * 4]; joinArgs(2, text, sizeof(text));
        u64 n = 0; while (text[n]) ++n;
        text[n++] = '\n';
        fs::write(f, text, n, streq(c, "append"));
    } else if (streq(c, "rm")) {
        if (g_argc < 2) { pr("rm: укажите имя\n"); return; }
        fs::Node* t = fs::resolve(g_argv[1], g_cwd);
        if (!t) pr("rm: нет такого\n");
        else if (!fs::remove(t)) pr("rm: нельзя удалить\n");
    } else if (streq(c, "echo")) {
        char text[IN_MAX * 4]; joinArgs(1, text, sizeof(text));
        pr(text); pr("\n");
    } else if (streq(c, "mem") || streq(c, "free")) {
        pr("ОЗУ всего:   "); prU64(pmm::totalBytes() / (1024 * 1024)); pr(" МиБ\n");
        pr("ОЗУ свободно: "); prU64(pmm::freeBytes() / (1024 * 1024)); pr(" МиБ\n");
        pr("ОЗУ занято:   "); prU64(meminfo::used() / (1024 * 1024)); pr(" МиБ (без кэша)\n");
        pr("Кэш:          "); prU64(meminfo::cache() / (1024 * 1024)); pr(" МиБ, из них файлы программ Linux ");
        prU64(lx::fileCacheBytes() / (1024 * 1024)); pr(" МиБ - отдаётся сам, когда памяти мало\n");
        pr("Куча:  "); prU64(heap::usedBytes() / 1024); pr(" / ");
        prU64(heap::totalBytes() / 1024); pr(" КиБ\n");
        pr("Место на диске: команда df\n");
    } else if (streq(c, "ps") || streq(c, "top")) {
        cmdTop();
    } else if (streq(c, "zvuk") || streq(c, "звук")) {
        if (g_argc < 2) {
            pr("Звук: "); pr(audio::deviceName());
            pr(audio::ready() ? " - работает\n" : " - нет вывода (играет пищалка)\n");
            pr("Громкость: "); prU64((u64)audio::volume()); pr("%\n");
            if (xhci::audioPresent()) {
                pr("USB: "); pr(xhci::audioName()); pr(", "); prU64(xhci::audioRate()); pr(" Гц, каналов ");
                prU64((u64)xhci::audioChannels()); pr(", пакетов "); prU64(xhci::audioPackets());
                pr(", недоливов "); prU64(xhci::audioUnderruns()); pr(", ошибок "); prU64(xhci::audioErrors());
                pr(audio::output() == audio::OUT_USB ? " (выбран)\n" : " (не выбран: звук usb)\n");
            }
            pr("Проверить: звук 0..17, звук потоки, звук задержка [мс], звук отладка, звук usb, звук hda\n");
            static const char* ev[audio::SND_COUNT] = { "старт","вход","клик","окно-открыть","окно-закрыть",
                                        "ошибка","готово","уведомление","выключение","внимание",
                                        "устройство","устройство ушло","корзина","снимок",
                                        "стекло","вода","огонь","взрыв" };
            for (int i = 0; i < audio::SND_COUNT; ++i) {
                pr("  "); prU64((u64)i); pr(" "); pr(ev[i]);
                pr(audio::fromFile((audio::Event)i) ? " - файл " : " - синтез ");
                prU64((u64)audio::lengthMs((audio::Event)i)); pr(" мс\n");
            }
        } else if (streq(g_argv[1], "потоки") || streq(g_argv[1], "streams")) {
            namespace mx = yvak::audio::mixer;
            mx::Info info[mx::MAX_STREAMS];
            int n = mx::list(info, mx::MAX_STREAMS);
            pr("Микшер: 48 кГц стерео, общая громкость "); prU64((u64)mx::master() * 100 / mx::UNITY);
            pr("%, лимитер срабатывал на "); prU64(mx::limited()); pr(" кадрах\n");
            if (!n) pr("  потоков нет\n");
            for (int i = 0; i < n; ++i) {
                const mx::Info& f = info[i];
                pr("  "); pr(f.name); pr(" ["); pr(mx::categoryName(f.cat)); pr("] ");
                prU64(f.rate); pr(f.channels == 1 ? " Гц моно" : " Гц стерео");
                pr(", громкость "); prU64((u64)f.volume * 100 / mx::UNITY); pr("%");
                if (f.pan) { pr(", панорама "); if (f.pan < 0) { pr("-"); prU64((u64)-f.pan); } else prU64((u64)f.pan); }
                if (!f.sample) { pr(", в очереди "); prU64((u64)f.queued * 1000 / f.rate); pr(" мс"); }
                if (f.paused) pr(", пауза");
                if (f.underruns) { pr(", недоливов "); prU64(f.underruns); }
                pr(", пик "); prU64((u64)f.peak); pr("\n");
            }
        } else if (streq(g_argv[1], "задержка") || streq(g_argv[1], "latency")) {
            if (g_argc > 2) {
                u32 ms = 0; for (const char* q = g_argv[2]; *q >= '0' && *q <= '9'; ++q) ms = ms * 10 + (u32)(*q - '0');
                hda::setLatencyMs(ms);
            }
            pr("Задержка вывода: "); prU64(hda::latencyMs()); pr(" мс");
            pr(", недоливов: "); prU64(hda::underruns());
            pr(audio::ready() ? "\n" : " (звуковой карты нет)\n");
            pr("Запас растёт сам по 5 мс, если поток не успевает. Насовсем: Настройки, Микшер\n");
        } else if (streq(g_argv[1], "usb") || streq(g_argv[1], "hda")) {
            bool usb = streq(g_argv[1], "usb");
            if (usb && !xhci::audioPresent()) pr("USB-звука нет: гарнитура не подключена или это UAC2 (см. usb лог)\n");
            else { audio::setOutput(usb ? audio::OUT_USB : audio::OUT_HDA); pr("Вывод: "); pr(audio::deviceName()); pr("\n"); audio::play(audio::SND_NOTIFY); }
        } else if (streq(g_argv[1], "отладка") || streq(g_argv[1], "dbg")) {
            static const char* dn[16] = { "GCTL","STATESTS","CORBCTL","RIRBCTL","CORBWP",
                                          "CORBRP","RIRBWP","codec+1","widgets","LPIB",
                                          "SDCTL","RIRB[1]","GCAP","writePos","peak","fills" };
            for (int i = 0; i < 16; ++i) { pr("  "); pr(dn[i]); pr("="); prU64((u64)hda::dbg(i)); pr("\n"); }
        } else {
            int n = 0; for (const char* q = g_argv[1]; *q >= '0' && *q <= '9'; ++q) n = n * 10 + (*q - '0');
            if (n < 0 || n >= audio::SND_COUNT) { pr("нет такого звука\n"); }
            else { audio::play((audio::Event)n); pr("сыграно\n"); }
        }
    } else if (streq(c, "разум") || streq(c, "ai")) {
        using namespace yvak::ai;
        if (g_argc > 1 && streq(g_argv[1], "стоп")) {
            service::stop();
            pr("Останавливаю модель.\n");
        } else if (g_argc > 1 && streq(g_argv[1], "инфо")) {
            u32 la = 0, dm = 0, hd = 0, vc = 0;
            switch (service::state()) {
            case service::ST_ABSENT:
                pr("Модели нет в образе.\n");
                pr("Положи файл в models/model.ykm и пересобери:\n");
                pr("  python3 tools/model2ykm.py модель.gguf models/model.ykm\n");
                break;
            case service::ST_UNLOADED:
                pr("Модель в памяти, но не разобрана: ");
                prU64(service::weightBytes() / 1048576); pr(" МБ весов.\n");
                break;
            case service::ST_LOADING:
                pr("Разбираем модель: "); prU64((u64)service::progressPercent());
                pr("%  "); pr(service::progressPhase()); pr("\n");
                break;
            default:
                service::describe(la, dm, hd, vc);
                pr("Слоёв: ");     prU64(la);
                pr("  d_model: "); prU64(dm);
                pr("  голов: ");   prU64(hd);
                pr("  словарь: "); prU64(vc); pr("\n");
                pr("Веса: ");      prU64(service::weightBytes() / 1048576); pr(" МБ");
                pr("  рабочая память: "); prU64(service::runtimeBytes() / 1048576); pr(" МБ\n");
                pr("Контекст: ");  prU64(service::ctxUsed());
                pr("/");           prU64(service::ctxSize()); pr(" токенов");
                pr("  чатов: ");   prU64((u64)service::chatCount()); pr("\n");
                pr("Токенов сгенерировано: "); prU64(service::tokensDone());
                pr("  последний: "); prU64(service::msPerToken()); pr(" мс\n");
                break;
            }
        } else {
            gui::launchRazum();
            if (service::state() == service::ST_UNLOADED) service::requestLoad();
            if (g_argc > 1) {
                char prompt[512];
                joinArgs(1, prompt, sizeof(prompt));
                if (!service::ask(prompt)) { pr("Не сейчас: "); pr(service::error()); pr("\n"); }
                else pr("Вопрос отправлен, ответ появится в окне \"Разум\".\n");
            } else {
                pr("Открыл окно \"Разум\".\n");
            }
        }
    } else if (streq(c, "bench")) {
        int n = 60;
        if (g_argc > 1) { n = 0; for (const char* q = g_argv[1]; *q >= '0' && *q <= '9'; ++q) n = n * 10 + (*q - '0'); }
        if (n < 1) n = 60;
        u64 hz = pit::hz() ? pit::hz() : 100;
        u64 ticks = gui::benchRedraw(n);
        u64 ms = ticks * 1000 / hz;
        pr("Перерисовок: "); prU64((u64)n);
        pr("  время: "); prU64(ms); pr(" мс");
        pr("  на кадр: "); prU64(n ? ms * 10 / (u64)n : 0); pr(" дес. мс\n");
        pr("Рисует: "); pr(yvak::ui::wm::backendName()); pr("\n");
        benchSplitLine(n);
        if (ms) { pr("Выходит примерно "); prU64((u64)n * 1000 / ms); pr(" кадров/с\n"); }
        else pr("Быстрее, чем тикает таймер (<10 мс на всё) - увеличь N.\n");
    } else if (streq(c, "uptime")) {
        pr("Аптайм: "); prU64(pit::ticks() / (pit::hz() ? pit::hz() : 100)); pr(" с\n");
        pr("Перерисовок экрана: "); prU64((u64)gui::redrawsPerSec()); pr(" /с\n");
    } else if (streq(c, "launch")) {
        const char* pname = (g_argc > 1) ? g_argv[1] : "demo";
        const program::Prog* p = program::find(pname);
        if (!p && launchFile(pname)) return;
        if (!p) {
            pr("run: программа не найдена: "); pr(pname); pr("\n");
            pr("Доступные: ");
            for (int i = 0; i < program::count(); ++i) { pr(program::get(i)->name); pr(" "); }
            pr("\n");
        } else {
            int slot = process::launch(p->name, p->data, p->size);
            if (slot < 0) pr("run: нет свободных слотов (запущено максимум программ)\n");
            else { pr("Запуск '"); pr(pname); pr("' в кольце 3 (окно открыто)...\n"); }
        }
    } else if (streq(c, "whoami")) {
        pr(g_login); pr(" ("); pr(g_fullname); pr(") "); pr(avatarFace());
        pr("  дом: "); pr(g_home); pr("\n");
    } else if (streq(c, "progs")) {
        pr("Установленные программы:\n");
        for (int i = 0; i < program::count(); ++i) { pr("  "); pr(program::get(i)->name); pr("\n"); }
    } else if (streq(c, "check")) {
        cmdScript(0);
    } else if (streq(c, "build")) {
        cmdScript(1);
    } else if (streq(c, "run")) {
        cmdScript(2);
    } else if (streq(c, "python") || streq(c, "py") || streq(c, "питон")) {
        cmdPython();
    } else if (streq(c, "linux")) {
        cmdLinux();
    } else if (streq(c, "update") || streq(c, "обновление")) {
        cmdUpdate();
    } else if (streq(c, "oops")) {
        // Проверка защиты стола: окно в фокусе упадёт при следующей отрисовке.
        if (g_argc == 2 && (streq(g_argv[1], "окно") || streq(g_argv[1], "window"))) {
            ui::appguard::armOops();
            pr("окно в фокусе упадёт при следующей отрисовке; должно закрыться только оно\n");
        } else pr("oops окно - уронить окно в фокусе (проверка, что система живёт)\n");
    } else if (streq(c, "cfg")) {
        // cfg ключ - показать настройку, cfg ключ значение - поменять (то же, что в Настройках).
        if (g_argc < 2) pr("cfg ключ [значение]\n");
        // Пароли меняются в Настройках или через passwd, хэши в терминал не выводим.
        else if (!strncmp(g_argv[1], "pass", 4) && !g_root) pr("cfg: пароли только через passwd или sudo cfg\n");
        else if (g_argc > 2 && !strncmp(g_argv[1], "admin.", 6) && !g_root) pr("cfg: это меняет только администратор, sudo cfg\n");
        else if (g_argc == 2) { pr(desk::cfg(g_argv[1], "(нет)")); pr("\n"); }
        else { desk::setCfg(g_argv[1], g_argv[2]); desk::applyOff(); desk::applyLookSettings(); pr(streq(g_argv[1], "admin.off") ? "ok, меню программ сменится после перезагрузки\n" : "ok\n"); }
    } else if (streq(c, "claude")) {
        if (!desk::launchClaudeCode(g_argc - 1, g_argv + 1)) pr("claude: окно не открылось (подробности в уведомлении)\n");
    } else if (streq(c, "lxterm")) {
        // Программа из корня Linux в отдельном окне с настоящим терминалом.
        const char* path = g_argc > 1 ? g_argv[1] : "/bin/bash";
        const char* argv[16];
        int argc = 0;
        argv[argc++] = path;
        for (int i = 2; i < g_argc && argc < 15; ++i) argv[argc++] = g_argv[i];
        argv[argc] = nullptr;
        if (!desk::launchLinuxTerminal(path, argc, argv, "Терминал Linux")) pr("lxterm: окно не открылось (подробности в уведомлении)\n");
    } else if (streq(c, "open") || streq(c, "открыть")) {
        // Открыть как двойным щелчком в Файлах: папку .yapp - запуском приложения.
        fs::Node* f = g_argc > 1 ? fs::resolve(g_argv[1], g_cwd) : nullptr;
        if (!f) pr("open: нет такого файла\n");
        else if (!desk::openFile(f)) pr("open: не открылось\n");
    } else if (streq(c, "touchsim")) {
        cmdTouchSim();
    } else if (streq(c, "иде") || streq(c, "ide")) {
        if (g_argc > 1) {
            fs::Node* f = fs::resolve(g_argv[1], g_cwd);
            if (f && !f->isDir) {
                char* s = readSrc(f);
                if (s) {
                    char full[256]; fs::pathOf(f, full, sizeof(full));
                    gui::launchIDE(full, s, (int)f->size);
                    int nlen = 0; while (f->name[nlen]) ++nlen;
                    bool isC = nlen >= 2 && f->name[nlen-2] == '.' && f->name[nlen-1] == 'c';
                    gui::ideSetLang(isC ? 1 : 0);
                    heap::kfree(s);
                }
            }
            else { pr("иде: файл не найден\n"); }
        } else {
            gui::launchIDE(nullptr, "", 0);
        }
        pr("ЫвакIDE открыт.\n");
    } else if ((streq(c, "cc") || streq(c, "си")) && g_argc > 1) {
        fs::Node* f = fs::resolve(g_argv[1], g_cwd);
        if (!f || f->isDir) { pr("ЫвакCC: нет такого файла\n"); return; }
        if (!f->data && f->ext) fs::load(f);
        if (!f->data) { pr("ЫвакCC: не прочитать файл\n"); return; }
        char* src = static_cast<char*>(heap::kmalloc(f->size + 1));
        if (!src) { pr("ЫвакCC: мало памяти\n"); return; }
        for (u64 i = 0; i < f->size; ++i) src[i] = f->data[i];
        src[f->size] = 0;
        u8* bin = nullptr; u64 binSize = 0;
        bool ok = cc::compile(src, &bin, &binSize, [](const char* m) { pr(m); pr("\n"); });
        heap::kfree(src);
        if (!ok) { pr("ЫвакCC: ошибка компиляции\n"); return; }
        pr("ЫвакCC: скомпилировано, байт: "); prU64(binSize); pr("\n");
        char nm[32]; int k = 0;
        for (const char* q = f->name; *q && *q != '.' && k < 31; ++q) nm[k++] = *q;
        nm[k] = 0;
        if (process::launch(nm[0] ? nm : "cc", bin, binSize) < 0) pr("ЫвакCC: нет свободных слотов\n");
    } else if (streq(c, "cc") || streq(c, "си")) {
        static const char* prog =
            "func main() {\n"
            "    clear(0x202020);\n"
            "    int i = 0;\n"
            "    while (i < 4) {\n"
            "        int s = square(i + 1);\n"
            "        int w = add(s, 10);\n"
            "        rect(20 + i * 70, 60, w, 40, 0xFFAA00);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    text(20, 20, \"Functions work!\", 0xFFFFFF);\n"
            "    flush();\n"
            "    int j = 0;\n"
            "    while (j < 300) {\n"
            "        wait();\n"
            "        j = j + 1;\n"
            "    }\n"
            "    exit();\n"
            "}\n"
            "func add(int a, int b) {\n"
            "    return a + b;\n"
            "}\n"
            "func square(int x) {\n"
            "    return x * x;\n"
            "}\n";
        u8* bin = nullptr; u64 binSize = 0;
        if (cc::compile(prog, &bin, &binSize, [](const char* m) { pr(m); pr("\n"); })) {
            pr("ЫвакCC: скомпилировано, байт: "); prU64(binSize); pr("\n");
            int slot = process::launch("cc-test", bin, binSize);
            if (slot < 0) { pr("ЫвакCC: нет свободных слотов\n"); }
            else {
                u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks();
                while (pit::ticks() - t0 < hz / 7 + 1) asm volatile("pause");
                pr("running="); pr(process::slotRunning(slot) ? "1" : "0"); pr("\n");
            }
        } else {
            pr("ЫвакCC: ошибка компиляции\n");
        }
    } else if (streq(c, "сенсор-настройки") || streq(c, "touchset")) {
        pr(deskapi::launch("settings", "touch") ? "Открыл Настройки, Сенсорный экран (Tab - по кнопкам, Пробел - нажать)\n"
                                                 : "Настройки не открылись\n");
    } else if (streq(c, "сенсор") || streq(c, "touchdiag")) {
        // Проверка сенсора одной командой: на панели без мыши до Настроек не добраться.
        pr(deskapi::launch("touchdiag") ? "Открыл Проверку сенсора (S - отчёт на флешку, K - калибровка, Esc - закрыть)\n"
                                         : "Проверка сенсора не открылась\n");
    } else if (streq(c, "клавиши") || streq(c, "keydiag")) {
        pr(deskapi::launch("keydiag") ? "Открыл Проверку клавиш (C - очистить, Esc - закрыть)\n"
                                       : "Проверка клавиш не открылась\n");
    } else if ((streq(c, "app") || streq(c, "прог")) && g_argc >= 2) {
        // Любая программа стола по имени из реестра: app files, app settings, app board...
        pr(deskapi::launch(g_argv[1], g_argc >= 3 ? g_argv[2] : nullptr) ? "открыто\n" : "нет такой программы (имена: Пуск, или apps.cpp)\n");
    } else if (streq(c, "файлы") || streq(c, "files")) {
        gui::launchFiles(); pr("Файловый менеджер открыт.\n");
    } else if (streq(c, "диспетчер") || streq(c, "taskmgr") || streq(c, "tasks")) {
        gui::launchTasks(); pr("Диспетчер задач открыт.\n");
    } else if (streq(c, "телеграм") || streq(c, "telegram")) {
        deskapi::launch("telegram");
    } else if (streq(c, "настройки") || streq(c, "settings")) {
        gui::launchSettings(); pr("Открыл Настройки, обои там же.\n");
    } else if (streq(c, "оно") && g_argc > 1 && streq(g_argv[1], "пробудись-ЫВАК-666")) {
        if (fs::resolve("/etc/.ы/да", g_cwd)) virus::unleash();
        else { pr(c); pr(": неизвестная команда (help)\n"); }
    } else if (streq(c, "crash")) {
        const char* k = (g_argc > 1) ? g_argv[1] : "ud";
        if (streq(k, "de")) {
            volatile int z = 0, x = 1; x = x / z; (void)x;
        } else if (streq(k, "pf")) {
            volatile int* p = (volatile int*)0; *p = 0xDEAD;
        } else {
            asm volatile("ud2");
        }
    } else if (streq(c, "usb")) {
        // usb         - сводка на одну страницу (её и фотографировать);
        // usb лог     - весь журнал xHCI в Редакторе: там листается PageUp/PageDown;
        // usb сводка  - та же сводка в Редакторе;
        // usb текст   - журнал прямо в терминал (Shift+PageUp листает назад).
        static char sum[12288];
        xhci::summary(sum, sizeof(sum));
        const char* how = g_argc >= 2 ? g_argv[1] : "";
        auto saveTmp = [](const char* name, const char* text) -> bool {
            fs::Node* dir = fs::mkdirs("/tmp");
            if (!dir) return false;
            fs::Node* f = fs::resolve(name, dir);
            if (!f) f = fs::createFile(dir, name);
            if (!f || f->isDir) return false;
            return fs::write(f, text, strlen(text), false);
        };
        if (streq(how, "лог") || streq(how, "log") || streq(how, "сводка") || streq(how, "sum")) {
            bool isLog = streq(how, "лог") || streq(how, "log");
            const char* name = isLog ? "usb-журнал.txt" : "usb-сводка.txt";
            static char full[96];
            {
                int n = 0;
                for (const char* t = "/tmp/"; *t; ++t) full[n++] = *t;
                for (const char* t = name; *t && n < 95; ++t) full[n++] = *t;
                full[n] = 0;
            }
            if (isLog) {
                // Сводка сверху, журнал под ней: в Редакторе Ctrl+End прыгает в конец.
                fs::Node* dir = fs::mkdirs("/tmp");
                fs::Node* f = dir ? fs::resolve(name, dir) : nullptr;
                if (dir && !f) f = fs::createFile(dir, name);
                bool ok = f && !f->isDir && fs::write(f, sum, strlen(sum), false);
                const char* sep = "\n--- журнал xHCI ---\n";
                if (ok) ok = fs::write(f, sep, strlen(sep), true) && fs::write(f, xhci::dbgText(), strlen(xhci::dbgText()), true);
                if (!ok) { pr("usb: не записать "); pr(full); pr("\n"); return; }
            } else if (!saveTmp(name, sum)) { pr("usb: не записать "); pr(full); pr("\n"); return; }
            if (deskapi::launch("notepad", full)) { pr("Открыл в Редакторе: "); pr(full); pr("\n"); }
            else { pr("Записал "); pr(full); pr(" (Редактор не открылся)\n"); }
            return;
        }
        pr(sum);
        {
            static char u2[2048];
            if (usb2::summary(u2, sizeof(u2))) pr(u2);
        }
        for (int i = 0; i < xhci::usbMaxDisks(); ++i) if (xhci::usbDiskAt(i)) {
            pr("  - накопитель "); pr(xhci::usbDiskVendor(i)); pr(" "); pr(xhci::usbDiskProduct(i));
            pr(", "); prU64(xhci::usbDiskBlocks(i) / 2048); pr(" МБ\n");
        }
        if (streq(how, "текст") || streq(how, "text")) { pr("--- журнал xHCI ---\n"); pr(xhci::dbgText()); pr("\n"); }
        else pr("Журнал целиком: usb лог (откроется в Редакторе), сводка в Редакторе: usb сводка\n");
    } else if (streq(c, "dmesg") || streq(c, "журнал")) {
        const char* t = klog::text();
        if (g_argc > 1) {
            // dmesg <файл> - сложить журнал в файл, чтобы его можно было
            // унести на другую машину.
            fs::Node* f = fs::resolve(g_argv[1], g_cwd);
            if (!f) {
                fs::Node* dir = g_cwd;
                f = fs::createFile(dir, g_argv[1]);
            }
            if (!f || f->isDir) { pr("dmesg: не создать файл\n"); return; }
            fs::write(f, t, strlen(t), false);
            fs::sync();
            pr("Журнал записан: "); pr(g_argv[1]); pr("\n");
        } else {
            pr(t);
            pr("\nЦеликом в файл: dmesg журнал.txt\n");
        }
    } else if (streq(c, "df") || streq(c, "место")) {
        cmdDf();
    } else if (streq(c, "du")) {
        cmdDu();
    } else if (streq(c, "disk")) {
        pr("Диск (blk): "); pr(blk::kind());
        pr(fs::diskPresent() ? " - обнаружен\n" : " - не обнаружен\n");
        pr("Раздел YVAK: "); pr(fs::mounted() ? "смонтирован\n" : "не смонтирован\n");
        if (!fs::mounted()) {
            if (fs::diskPresent())
                pr("Диск виден, но раздела с именем YVAK в GPT нет.\n");
            else
                pr("Блочного устройства нет. В QEMU: make run (AHCI-диск) или make run-usbdisk.\n");
        }
        cmdDf();
    } else if (streq(c, "save")) {
        if (!fs::diskPresent())      pr("Сохранение НЕ удалось: блочного устройства нет (ни AHCI/ATA, ни USB-накопитель).\n");
        else if (!fs::mounted())     pr("Сохранение НЕ удалось: раздел YVAK не смонтирован (не найден на видимом диске).\n");
        else if (fs::saveToDisk())   pr("Файловая система сохранена на раздел YVAK.\n");
        else                         pr("Сохранение НЕ удалось: ошибка записи или не влезло (лимит образа 1 МиБ).\n");
    } else if (streq(c, "load")) {
        pr(fs::loadFromDisk() ? "Файловая система загружена с диска.\n"
                              : "Загрузка не удалась (нет образа/диска).\n");
    } else if (const program::Prog* p = program::find(c)) {
        // Программа кольца 3 по имени (tetris), как launch tetris.
        if (process::launch(p->name, p->data, p->size) < 0) pr("нет свободных слотов (запущено максимум программ)\n");
    } else {
        prc(term::C_ERROR, c); prc(term::C_ERROR, ": неизвестная команда (help)\n");
        g_status = 127;
    }
}

#include "shell_exec.inc"
}

int splitFields(char* line, char** f, int max) {
    int n = 1; f[0] = line;
    for (char* p = line; *p && n < max; ++p) if (*p == ':') { *p = 0; f[n++] = p + 1; }
    return n;
}

bool readUserLine(char* buf, int cap, char** f, int& nf) {
    fs::Node* pw = fs::resolve("/etc/passwd", nullptr);
    if (!pw || pw->isDir || !pw->data || pw->size == 0) return false;
    u64 n = pw->size < (u64)cap - 1 ? pw->size : (u64)cap - 1;
    for (u64 i = 0; i < n; ++i) buf[i] = pw->data[i];
    buf[n] = 0;
    for (char* line = buf; *line;) {
        char* e = line; while (*e && *e != '\n') ++e;
        char* next = *e ? e + 1 : e;
        *e = 0;
        for (char* q = line; *q; ++q) if (*q == '\r') *q = 0;
        nf = splitFields(line, f, 8);
        if (nf >= 7 && streq(f[2], "1000")) return true;
        if (nf == 4 && f[0][0]) return true;
        line = next;
    }
    return false;
}

void avatarPath(char* out, int cap) {
    strcpyN(out, "/var/lib/AccountsService/users/", cap);
    int l = 0; while (out[l]) ++l;
    strcpyN(out + l, g_login, cap - l);
}

void saveAvatarFile() {
    char p[128]; avatarPath(p, sizeof(p));
    // RealName - чтобы у каждого пользователя на экране входа было своё имя.
    char t[200]; int k = 0;
    for (const char* c = "[User]\nIcon="; *c; ++c) t[k++] = *c;
    for (const char* c = g_avatar; *c && k < 120; ++c) t[k++] = *c;
    for (const char* c = "\nRealName="; *c; ++c) t[k++] = *c;
    for (const char* c = g_fullname; *c && k < 196; ++c) t[k++] = *c;
    t[k++] = '\n';
    int was = fs::creator(); fs::setCreator(0);
    if (fs::Node* f = fs::writePath(p, t, (u64)k)) f->mode = 0600;
    fs::setCreator(was);
}

void writeAccounts() {
    char buf[512]; int o = 0;
    auto add = [&](const char* s2) { for (int i = 0; s2[i] && o < (int)sizeof(buf) - 1; ++i) buf[o++] = s2[i]; };
    add("root:x:0:0:root:/root:/bin/ysh\n");
    add(g_login); add(":x:1000:1000:"); add(g_fullname); add(":"); add(g_home); add(":/bin/ysh\n");
    int was = fs::creator(); fs::setCreator(0);
    fs::writePath("/etc/passwd", buf, (u64)o);
    o = 0;
    add("root:x:0:\nsudo:x:27:"); add(g_login); add("\naudio:x:29:"); add(g_login);
    add("\nvideo:x:44:"); add(g_login); add("\nusers:x:100:"); add(g_login); add("\n");
    add(g_login); add(":x:1000:\n");
    fs::writePath("/etc/group", buf, (u64)o);
    fs::setCreator(was);
}

// Аватар лежит в /var/lib/AccountsService/users/<логин>, у каждого пользователя свой.
void loadAvatarFile() {
    g_avatar[0] = 0;
    char p[128]; avatarPath(p, sizeof(p));
    fs::Node* av = fs::resolve(p, nullptr);
    if (!av || !av->data) return;
    char t[256]; u64 n = av->size < 255 ? av->size : 255;
    memcpy(t, av->data, n); t[n] = 0;
    auto field = [&](const char* key, char* out, int cap) {
        int kl = (int)strlen(key);
        for (char* c = t; *c; ++c) {
            if ((c != t && c[-1] != '\n') || strncmp(c, key, (u64)kl)) continue;
            c += kl; int k = 0;
            while (c[k] && c[k] != '\n' && k < cap - 1) { out[k] = c[k]; ++k; }
            out[k] = 0;
            return;
        }
    };
    field("Icon=", g_avatar, sizeof(g_avatar));
    char real[64] = "";
    field("RealName=", real, sizeof(real));
    if (real[0]) strcpyN(g_fullname, real, sizeof(g_fullname));
}

void lockOtherHomes();

bool loadUser() {
    char buf[1024]; char* f[8]; int nf = 0;
    if (!readUserLine(buf, sizeof(buf), f, nf)) return false;
    bool legacy = nf == 4;
    strcpyN(g_login, f[0], sizeof(g_login));
    if (legacy) {
        strcpyN(g_fullname, f[1], sizeof(g_fullname));
        strcpyN(g_avatar, f[2], sizeof(g_avatar));
        if (f[3][0]) strcpyN(g_home, f[3], sizeof(g_home));
    } else {
        strcpyN(g_fullname, f[4], sizeof(g_fullname));
        for (char* c = g_fullname; *c; ++c) if (*c == ',') { *c = 0; break; }
        if (f[5][0]) strcpyN(g_home, f[5], sizeof(g_home));
        loadAvatarFile();
    }
    fs::Node* home = fs::resolve(g_home, nullptr);
    if (home && home->isDir) {
        if (fs::Node* old = fs::find(home, "аватар.txt")) fs::remove(old);
        if (home->uid != fs::UID_USER) fs::chownTree(home, fs::UID_USER, fs::UID_USER);
        fs::migrateLegacy(home);
    }
    if (legacy) { writeAccounts(); saveAvatarFile(); }
    lockOtherHomes();
    desk::cfgReload();                 // теперь известен дом: свои настройки из него
    return true;
}

// Смена логина: папка на разделе данных едет целиком, вместе с Телеграмом и прошивками.
// Аватар лежит под старым логином, его перекладываю сам.
bool renameUser(const char* from, const char* to) {
    if (!loadUser() || !streq(g_login, from)) return false;
    fs::Node* home = fs::resolve(g_home, nullptr);
    if (home && !fs::rename(home, to)) {
        klog::f("пользователь: папка %s не переименовалась, логин оставляю\n", g_home);
        return false;
    }
    char oldAvatar[128];
    avatarPath(oldAvatar, sizeof(oldAvatar));
    strcpyN(g_login, to, sizeof(g_login));
    strcpyN(g_fullname, to, sizeof(g_fullname));
    strcpyN(g_home, "/home/", sizeof(g_home));
    { int l = 0; while (g_home[l]) ++l; strcpyN(g_home + l, to, sizeof(g_home) - l); }
    writeAccounts();
    if (g_avatar[0]) saveAvatarFile();
    if (fs::Node* old = fs::resolve(oldAvatar, nullptr)) fs::remove(old);
    return true;
}

// Кто может войти: папки в /home. "linux" - корень Debian для Ывакса, не человек.
bool isUserDir(const fs::Node* n) {
    if (!n->isDir || n->name[0] == '.' || !n->name[0]) return false;
    static const char* const NOT_USERS[] = { "linux", "lost+found", "root", nullptr };
    for (int i = 0; NOT_USERS[i]; ++i) if (streq(n->name, NOT_USERS[i])) return false;
    return strlen(n->name) < (u64)USER_LOGIN_MAX;
}

int listUsers(char (*out)[USER_LOGIN_MAX], int max) {
    int n = 0;
    // Текущий всегда первым: даже если его папки почему-то нет.
    if (g_login[0] && n < max) strcpyN(out[n++], g_login, USER_LOGIN_MAX);
    fs::Node* home = fs::resolve("/home", nullptr);
    for (fs::Node* c = home && home->isDir ? home->firstChild : nullptr; c && n < max; c = c->nextSibling)
        if (isUserDir(c) && !streq(c->name, g_login)) strcpyN(out[n++], c->name, USER_LOGIN_MAX);
    return n;
}

// Вошедший всегда работает как uid 1000, поэтому чужие дома отдаю другому владельцу
// и закрываю: Файлы и cd туда не пустят. Права на exFAT не хранятся, так что это
// делается заново при каждой загрузке и смене пользователя.
void lockOtherHomes() {
    fs::Node* home = fs::resolve("/home", nullptr);
    for (fs::Node* c = home && home->isDir ? home->firstChild : nullptr; c; c = c->nextSibling) {
        if (!isUserDir(c)) continue;
        if (streq(c->name, g_login)) { c->uid = c->gid = fs::UID_USER; c->mode = 0750; }
        else { c->uid = c->gid = fs::UID_NEIGHBOUR; c->mode = 0700; }
    }
}

// Сменить пользователя до входа: домашняя папка, имя, аватар и /etc/passwd. Рабочий
// стол сам перечитает значки, когда увидит другую домашнюю папку.
bool switchUser(const char* login) {
    if (!login || !login[0] || streq(login, g_login)) return login && login[0];
    fs::Node* homeRoot = fs::resolve("/home", nullptr);
    fs::Node* ud = homeRoot ? fs::find(homeRoot, login) : nullptr;
    if (!ud || !isUserDir(ud)) {
        klog::f("пользователь: папки /home/%s нет, остаюсь %s\n", login, g_login);
        return false;
    }
    // Права прежнего не переходят новому: sudo снова спросит пароль, root-шелл закрыт.
    g_sudoUntil = 0; g_rootShell = false; g_root = false;
    saveAvatarFile();                                  // уносим имя и аватар прежнего
    strcpyN(g_login, login, sizeof(g_login));
    strcpyN(g_fullname, login, sizeof(g_fullname));
    loadAvatarFile();                                  // RealName, если он уже входил
    strcpyN(g_home, "/home/", sizeof(g_home));
    { int l = 0; while (g_home[l]) ++l; strcpyN(g_home + l, login, sizeof(g_home) - l); }
    if (ud->uid != fs::UID_USER) fs::chownTree(ud, fs::UID_USER, fs::UID_USER);
    fs::migrateLegacy(ud);
    g_cwd = ud;
    writeAccounts();
    saveAvatarFile();
    lockOtherHomes();
    desk::cfgReload();
    updatePrompt();
    fs::sync();
    klog::f("пользователь: вход как %s (%s)\n", g_login, g_fullname);
    return true;
}

void init() {
    g_cwd = fs::root();
    g_sbLen = 0; g_sb[0] = 0;
    g_inLen = 0;
    if (loadUser()) {
        fs::Node* h = fs::resolve(g_home, nullptr);
        if (h && h->isDir) g_cwd = h;
        sbStr("ЫвакОС - терминал. С возвращением, ");
        sbStr(g_fullname); if (avatarFace()[0]) { sbStr(" "); sbStr(avatarFace()); } sbStr("!\n");
        sbStr("Введите help.\n\n");
    } else {
        sbStr("ЫвакОС - терминал.\n");
        sbStr("Введите help.\n\n");
    }
    updatePrompt();
}

int  g_inCur = 0;

void setInputUtf8(const char* s) {
    g_inLen = 0;
    const u8* p = (const u8*)s;
    while (*p && g_inLen < IN_MAX) {
        u32 cp; int n = 1;
        if (p[0] < 0x80) cp = p[0];
        else if ((p[0] >> 5) == 6) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); n = 2; }
        else if ((p[0] >> 4) == 14) { cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3; }
        else { cp = '?'; n = 1; }
        g_in[g_inLen++] = cp;
        p += n;
    }
    g_inCur = g_inLen;
}

void inputUtf8(char* out, int cap) {
    int li = 0;
    for (int i = 0; i < g_inLen && li < cap - 4; ++i) li += utf8enc(g_in[i], out + li);
    out[li] = 0;
}

void complete() {
    int ws = g_inCur;
    while (ws > 0 && g_in[ws - 1] != ' ') --ws;
    char word[IN_MAX * 4]; int wl = 0;
    for (int i = ws; i < g_inCur; ++i) wl += utf8enc(g_in[i], word + wl);
    word[wl] = 0;

    fs::Node* dir = g_cwd;
    const char* base = word;
    char dirPart[IN_MAX * 4];
    int slash = -1;
    for (int i = 0; i < wl; ++i) if (word[i] == '/') slash = i;
    if (slash >= 0) {
        for (int i = 0; i <= slash; ++i) dirPart[i] = word[i];
        dirPart[slash + 1] = 0;
        dir = fs::resolve(slash == 0 ? "/" : dirPart, g_cwd);
        base = word + slash + 1;
        if (!dir || !dir->isDir) return;
    }
    int bl = 0; while (base[bl]) ++bl;
    // Имена и вторые имена команд из общей таблицы плюс те, что живут вне её.
    static const char* const EXTRA[] = { "python", "linux", "lxterm", "claude", "cfg", "load", "ver" };
    constexpr int NEXTRA = (int)(sizeof(EXTRA) / sizeof(EXTRA[0]));
    auto cmdName = [&](int i) -> const char* { return i < NEXTRA ? EXTRA[i] : (i - NEXTRA) % 2 ? commandAlias((i - NEXTRA) / 2) : commandName((i - NEXTRA) / 2); };
    const int ncmd = NEXTRA + commandTotal() * 2;
    char found[96]; int nfound = 0; char common[96]; common[0] = 0;
    auto consider = [&](const char* name, bool isDir) {
        int i = 0;
        while (i < bl && name[i] == base[i]) ++i;
        if (i < bl) return;
        ++nfound;
        int k = 0;
        for (; name[k] && k < 90; ++k) found[k] = name[k];
        if (isDir) found[k++] = '/';
        found[k] = 0;
        if (nfound == 1) { for (int j = 0; j <= k; ++j) common[j] = found[j]; }
        else { int j = 0; while (common[j] && common[j] == found[j]) ++j; common[j] = 0; }
    };
    if (ws == 0 && slash < 0) for (int i = 0; i < ncmd; ++i) { if (const char* c = cmdName(i)) consider(c, false); }
    else if (fs::list(dir)) for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) if (!(c->flags & fs::NF_HIDDEN)) consider(c->name, c->isDir);
    if (!nfound) return;
    int cl = 0; while (common[cl]) ++cl;
    if (cl <= bl) {
        if (nfound > 1) {
            char line[IN_MAX * 4]; inputUtf8(line, sizeof(line));
            sbPrompt(g_prompt); sbStr(line); sbStr("\n");
            term::setColor(term::C_ACCENT); term::print(g_prompt); term::setColor(0);
            term::print(line); term::print("\n");
            if (ws == 0 && slash < 0) { for (int i = 0; i < ncmd; ++i) { const char* c = cmdName(i); int j = 0; while (c && j < bl && c[j] == base[j]) ++j; if (c && j == bl) { pr(c); pr("  "); } } }
            else for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
                int j = 0; while (j < bl && c->name[j] == base[j]) ++j;
                if (j == bl && !(c->flags & fs::NF_HIDDEN)) { if (c->isDir) prc(term::C_INFO, c->name); else pr(c->name); pr(c->isDir ? "/  " : "  "); }
            }
            pr("\n");
        }
        return;
    }

    const u8* p = (const u8*)(common + bl);
    while (*p && g_inLen < IN_MAX) {
        u32 cp; int n = 1;
        if (p[0] < 0x80) cp = p[0];
        else if ((p[0] >> 5) == 6) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); n = 2; }
        else { cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3; }
        for (int i = g_inLen; i > g_inCur; --i) g_in[i] = g_in[i - 1];
        g_in[g_inCur++] = cp; ++g_inLen;
        p += n;
    }
    if (nfound == 1 && common[cl - 1] != '/' && g_inLen < IN_MAX && g_inCur == g_inLen) { g_in[g_inLen++] = ' '; g_inCur = g_inLen; }
}

enum { ASK_NONE, ASK_SUDO, ASK_OLD, ASK_NEW, ASK_NEW2 };
int  g_ask = ASK_NONE;
char g_askPrompt[96];
char g_pending[IN_MAX * 4];
char g_newPass[IN_MAX * 4];
int  g_sudoFails = 0;

void ask(int mode, const char* q) { g_ask = mode; strcpyN(g_askPrompt, q, sizeof(g_askPrompt)); }

void wipe(char* s, int n) { for (int i = 0; i < n; ++i) s[i] = 0; }

void runAsRoot(const char* line) {
    setInputUtf8(line);
    bool was = g_root; g_root = true;
    execute();
    g_root = was;
}

void enterRootShell() {
    g_rootShell = true;
    prc(term::C_DIM, "root-шелл: системные каталоги открыты. Выход - exit.\n");
}

void sudoGranted() {
    sudoTouch(); g_sudoFails = 0;
    if (!g_pending[0]) enterRootShell();
    else if (!streq(g_pending, "-v")) runAsRoot(g_pending);
}

void answer(const char* pw) {
    int m = g_ask; g_ask = ASK_NONE;
    switch (m) {
        case ASK_SUDO:
            if (deskapi::checkPassword(pw)) { sudoGranted(); break; }
            if (++g_sudoFails < 3) { prc(term::C_ERROR, "Неверный пароль, попробуйте ещё раз.\n"); ask(ASK_SUDO, g_askPrompt); }
            else { prc(term::C_ERROR, "sudo: 3 неверные попытки ввода пароля\n"); g_sudoFails = 0; }
            break;
        case ASK_OLD:
            if (deskapi::checkPassword(pw)) ask(ASK_NEW, "Новый пароль: ");
            else prc(term::C_ERROR, "passwd: неверный пароль, ничего не изменено\n");
            break;
        case ASK_NEW:
            strcpyN(g_newPass, pw, sizeof(g_newPass));
            ask(ASK_NEW2, "Повторите новый пароль: ");
            break;
        case ASK_NEW2:
            if (!streq(g_newPass, pw)) prc(term::C_ERROR, "passwd: пароли не совпадают, ничего не изменено\n");
            else {
                deskapi::setPassword(g_newPass);
                g_sudoUntil = 0;
                pr(g_newPass[0] ? "passwd: пароль изменён (он же - для входа и sudo)\n"
                                : "passwd: пароль убран, вход и sudo - без пароля\n");
            }
            wipe(g_newPass, sizeof(g_newPass));
            break;
        default: break;
    }
}

void askSudo(const char* cmd) {
    // Без пароля sudo пускал любого. Пока пользователь на компьютере один, так и было
    // задумано, но с соседями это ключ от чужих папок.
    char us[USERS_MAX][USER_LOGIN_MAX];
    bool many = listUsers(us, USERS_MAX) > 1;
    // Свой пароль есть у каждого, а администратор один: кто завёл компьютер.
    if (many && !desk::isPrimaryUser()) {
        prc(term::C_ERROR, "sudo: права администратора только у первого пользователя компьютера\n");
        return;
    }
    if (!deskapi::passwordSet() && many) {
        prc(term::C_ERROR, "sudo: на компьютере несколько пользователей, сначала поставьте себе пароль (passwd)\n");
        return;
    }
    strcpyN(g_pending, cmd, sizeof(g_pending));
    if (sudoFresh()) { sudoGranted(); return; }
    char q[96]; int k = 0;
    for (const char* c = "[sudo] пароль для "; *c; ++c) q[k++] = *c;
    for (const char* c = g_login; *c && k < 80; ++c) q[k++] = *c;
    q[k++] = ':'; q[k++] = ' '; q[k] = 0;
    ask(ASK_SUDO, q);
}

bool sessionCommand(const char* line) {
    while (*line == ' ') ++line;
    auto word = [&](const char* w) -> const char* {
        int n = 0; while (w[n]) ++n;
        if (strncmp(line, w, n) != 0 || (line[n] && line[n] != ' ')) return nullptr;
        const char* r = line + n; while (*r == ' ') ++r; return r;
    };
    const char* r;
    if ((r = word("sudo"))) {
        if (!*r) { pr("sudo <команда> - выполнить с правами администратора\n  sudo -s - root-шелл, sudo -v - ввести пароль заранее, sudo -k - забыть пароль\n"); return true; }
        if (streq(r, "-k")) { g_sudoUntil = 0; pr("sudo: пароль забыт, в следующий раз спрошу\n"); return true; }
        if (streq(r, "-s") || streq(r, "-i") || streq(r, "su")) { askSudo(""); return true; }
        if (g_rootShell) { runAsRoot(r); return true; }
        askSudo(r);
        return true;
    }
    if ((r = word("su"))) { if (g_rootShell) pr("уже root\n"); else askSudo(""); return true; }
    if (word("passwd")) {
        if (deskapi::passwordSet() && !g_rootShell) ask(ASK_OLD, "Текущий пароль: ");
        else ask(ASK_NEW, "Новый пароль (пусто - без пароля): ");
        return true;
    }
    if ((r = word("exit")) && g_rootShell && !*r) { g_rootShell = false; pr("выход из root-шелла\n"); return true; }
    return false;
}

bool isSlowLine(const char* line) {
    static const char* SLOW[] = { "ping", "update", "wget", "curl", "host", "nslookup", "wifi", "python", "py", "питон", "linux",
        "traceroute", "tracepath", "nc", "netcat", "dig", "nslookup", "whois", "ntpdate", "top", "htop", "vmstat", "watch", "timeout", "time",
        "sleep", "yes", "factor", "md5sum", "sha1sum", "sha224sum", "sha256sum", "sha384sum", "sha512sum", "dd", "gzip", "gunzip",
        "zcat", "zstd", "unzstd", "unzip", "diff", "strings", "ssh", "scp", "bt", "bluetooth",
        "sh", "source", ".", "for", "while", "until", "if", "case" };
    const char* p = line;
    while (*p) {
        while (*p == ' ' || *p == '|' || *p == ';' || *p == '&') ++p;
        const char* w = p;
        while (*p && *p != ' ' && *p != '|' && *p != ';' && *p != '&') ++p;
        int l = (int)(p - w);
        for (const char* c : SLOW) if ((int)strlen(c) == l && !strncmp(c, w, (u64)l)) return true;
    }
    return false;
}

[[noreturn]] void jobThread() {
    for (;;) {
        if (g_jobPending) {
            g_jobPending = false;
            bool far = g_remote;
            if (far) remoteRun(g_remote); else runLine(g_line);
            g_jobActive = false;
            g_scriptActive = false;
            if (g_cancel && !far) { term::setColor(term::C_DIM); term::print("^C\n"); term::setColor(0); }
            g_cancel = false;
            printPrompt();
        }
        u64 t0 = pit::ticks();
        while (pit::ticks() - t0 < 5) sched::nap();
    }
}

bool ensureJobThread() {
    if (g_jobTid < 0) {
        g_jobTid = sched::create(jobThread, 512 * 1024);
        if (g_jobTid >= 0) sched::setName(g_jobTid, "Терминал: команда");
    }
    return g_jobTid >= 0;
}

void submit() {
    char tmp[IN_MAX * 4];
    inputUtf8(tmp, sizeof(tmp));
    if (g_ask) {
        term::setColor(term::C_ACCENT); term::print(g_askPrompt); term::setColor(0); term::print("\n");
        sbStr(g_askPrompt); sbStr("\n");
        g_inLen = 0; g_inCur = 0;
        answer(tmp);
        g_inLen = 0; g_inCur = 0;
        wipe(tmp, sizeof(tmp));
        if (!g_ask) printPrompt();
        return;
    }

    term::setColor(term::C_ACCENT); term::print(g_prompt); term::setColor(0);
    term::print(tmp); term::print("\n");
    sbPrompt(g_prompt); sbStr(tmp); sbStr("\n");
    if (tmp[0] && (g_histN == 0 || !streq(g_hist[(g_histN - 1) % HIST], tmp))) {
        int k = 0; for (; tmp[k] && k < IN_MAX * 2 - 1; ++k) g_hist[g_histN % HIST][k] = tmp[k];
        g_hist[g_histN % HIST][k] = 0;
        ++g_histN;
    }
    g_histPos = -1;
    if (!sessionCommand(tmp)) {
        if ((isSlowLine(tmp) || g_nfuncs) && ensureJobThread()) {     // свои функции могут крутиться долго
            parse();
            g_cancel = false;
            g_jobActive = true;
            g_scriptActive = true;
            asm volatile("" ::: "memory");
            g_jobPending = true;
        } else { g_cancel = false; execute(); }
    }
    g_inLen = 0; g_inCur = 0;
    if (!g_scriptActive) printPrompt();
}

void onChar(u32 cp) {
    if (cp == '\n') submit();
    else if (cp == 8) onKey(0, keyboard::K_BACKSPACE, 0);
    else if (cp >= ' ' && cp < 0xE000) onKey(cp, 0, 0);
}

void onKey(u32 cp, u16 key, u8 mods) {
    bool ctrl = mods & 2;
    if (g_ask) {
        if (key == keyboard::K_ESC || (ctrl && key == 'c')) {
            term::setColor(term::C_ACCENT); term::print(g_askPrompt); term::setColor(term::C_DIM); term::print("^C\n"); term::setColor(0);
            g_ask = ASK_NONE; g_inLen = 0; g_inCur = 0; wipe(g_newPass, sizeof(g_newPass));
            printPrompt();
            return;
        }
        if (key == keyboard::K_UP || key == keyboard::K_DOWN || key == keyboard::K_TAB) return;
    }
    switch (key) {
        case keyboard::K_ENTER: submit(); return;
        case keyboard::K_BACKSPACE:
            if (g_inCur > 0) { for (int i = g_inCur - 1; i + 1 < g_inLen; ++i) g_in[i] = g_in[i + 1]; --g_inLen; --g_inCur; }
            return;
        case keyboard::K_DELETE:
            if (g_inCur < g_inLen) { for (int i = g_inCur; i + 1 < g_inLen; ++i) g_in[i] = g_in[i + 1]; --g_inLen; }
            return;
        case keyboard::K_LEFT:
            if (ctrl) { while (g_inCur > 0 && g_in[g_inCur - 1] == ' ') --g_inCur; while (g_inCur > 0 && g_in[g_inCur - 1] != ' ') --g_inCur; }
            else if (g_inCur > 0) --g_inCur;
            return;
        case keyboard::K_RIGHT:
            if (ctrl) { while (g_inCur < g_inLen && g_in[g_inCur] == ' ') ++g_inCur; while (g_inCur < g_inLen && g_in[g_inCur] != ' ') ++g_inCur; }
            else if (g_inCur < g_inLen) ++g_inCur;
            return;
        case keyboard::K_HOME: g_inCur = 0; return;
        case keyboard::K_END: g_inCur = g_inLen; return;
        case keyboard::K_UP:
            if (g_histN == 0) return;
            if (g_histPos < 0) g_histPos = g_histN;
            if (g_histPos > 0 && g_histPos > g_histN - HIST) --g_histPos;
            setInputUtf8(g_hist[g_histPos % HIST]);
            return;
        case keyboard::K_DOWN:
            if (g_histPos < 0) return;
            ++g_histPos;
            if (g_histPos >= g_histN) { g_histPos = -1; g_inLen = 0; g_inCur = 0; return; }
            setInputUtf8(g_hist[g_histPos % HIST]);
            return;
        case keyboard::K_TAB: complete(); return;
        case keyboard::K_ESC: g_inLen = 0; g_inCur = 0; g_histPos = -1; return;
        default: break;
    }
    if (ctrl && (cp == 0 || key == 'l' || key == 'c' || key == 'u')) {
        if (key == 'l') { g_sbLen = 0; g_sb[0] = 0; term::clear(); }
        else if (key == 'c') {
            char tmp[IN_MAX * 4]; inputUtf8(tmp, sizeof(tmp));
            term::setColor(term::C_ACCENT); term::print(g_prompt); term::setColor(0);
            term::print(tmp); term::setColor(term::C_DIM); term::print("^C\n"); term::setColor(0);
            g_inLen = 0; g_inCur = 0;
        } else if (key == 'u') { for (int i = g_inCur; i < g_inLen; ++i) g_in[i - g_inCur] = g_in[i]; g_inLen -= g_inCur; g_inCur = 0; }
        return;
    }
    if (cp >= ' ' && cp < 0xE000 && g_inLen < IN_MAX) {
        for (int i = g_inLen; i > g_inCur; --i) g_in[i] = g_in[i - 1];
        g_in[g_inCur++] = cp; ++g_inLen;
    }
}

void remoteQueue(Remote* r) {
    MutexGuard g(g_remoteLock);
    if (r->state == R_QUEUED && !g_remoteNext) g_remoteNext = r;
}
void remoteTick() {
    if (Remote* r = g_remote) { if (r->cancel) g_cancel = true; return; }
    Remote* r;
    {
        if (!g_remoteNext || g_jobActive || g_scriptActive || g_ask) {
            // Местная команда ещё идёт. Отменённую не держим.
            MutexGuard g(g_remoteLock);
            r = g_remoteNext;
            if (r && r->cancel) { g_remoteNext = nullptr; r->state = R_DONE; }
            return;
        }
        MutexGuard g(g_remoteLock);
        r = g_remoteNext;
        g_remoteNext = nullptr;
    }
    if (r->cancel) { r->status = 130; r->state = R_DONE; return; }
    static const char* const LOCAL[] = { "sudo", "su", "passwd", "clear" };
    char w[16]; int k = 0;
    for (const char* c = r->line; *c && *c != ' ' && k < 15; ++c) w[k++] = *c;
    w[k] = 0;
    for (const char* l : LOCAL) if (streq(w, l)) {
        remoteText(r, w, true); remoteText(r, ": по сети не работает, только за самим компьютером\n", true);
        r->status = 1; r->state = R_DONE;
        return;
    }
    r->state = R_RUNNING;
    g_cancel = false;
    r->ownThread = (isSlowLine(r->line) || g_nfuncs) && ensureJobThread();
    g_remote = r;
    if (!r->ownThread) { remoteRun(r); return; }
    g_jobActive = true;
    g_scriptActive = true;
    asm volatile("" ::: "memory");
    g_jobPending = true;
}

bool remoteNotice() {
    static Remote* told = nullptr;
    static u64 when = 0;
    Remote* r = g_remote;
    if (!r) return false;
    if (told == r && pit::ticks() - when < 5ull * pit::hz()) return true;       // не на каждую букву
    told = r; when = pit::ticks();
    char line[120]; int k = 0;
    for (const char* c = r->line; *c && k < 100; ++c) line[k++] = *c;
    while (k && ((u8)line[k - 1] & 0xC0) == 0x80 && k >= 100) --k;
    line[k] = 0;
    const char* parts[] = { "[по сети выполняется: ", line, ". Ctrl+C прервёт]\n" };
    for (const char* p : parts) feed(p, strlen(p));
    return true;
}

const char* prompt() { return g_ask ? g_askPrompt : g_prompt; }
void input(char* out, int cap) {
    if (!g_ask) { inputUtf8(out, cap); return; }
    int k = 0;
    for (int i = 0; i < g_inLen && k + 4 < cap; ++i) { out[k++] = (char)0xE2; out[k++] = (char)0x80; out[k++] = (char)0xA2; }
    out[k] = 0;
}
int inputCaret() { return g_inCur; }
bool inputActive() { return !g_scriptActive; }
bool jobActive() {
    // Терминал спрашивает нас каждый кадр: здесь же срабатывает timeout.
    if (g_alarmAt && pit::ticks() >= g_alarmAt) { g_alarmAt = 0; g_alarmHit = true; g_cancel = true; }
    return g_jobActive;
}
void cancelJob() { g_cancel = true; }

void scriptFinished() { g_scriptActive = false; printPrompt(); }

void feed(const char* s, u64 n) {
    term::printN(s, (int)n);
    sbAppend(s, n);
}

void render() {
    term::clear();
    term::printN(g_sb, (int)g_sbLen);
    term::setColor(term::C_NORMAL);
}

// Ни одна карта не ответила. Это не то же, что "карты нет": в ноутбуке она может спать.
static const char* noCardReason(const nvidia::Info* cards, int n) {
    if (n <= 0) return "Видеокарта NVIDIA не найдена";
    for (int i = 0; i < n; ++i)
        if (nvidia::adaDevice(cards[i].pci.device)) return "Видеокарта NVIDIA есть, но не отвечает: похоже, она выключена. Будить её система пока не умеет";
    return "Видеокарта NVIDIA есть, но драйвер пока умеет только RTX 40";
}

const char* enableSecondMonitor() {
    nvidia::Info cards[nvidia::MAX_CARDS];
    int n = nvidia::probe(cards, nvidia::MAX_CARDS);
    for (int i = 0; i < n; ++i) {
        if (!cards[i].mmioOk) continue;
        g_prMuted = true;
        const char* problem = gpuBringUp(cards[i]);
        g_prMuted = false;
        return problem;
    }
    return noCardReason(cards, n);
}

const char* enableCopyEngine() {
    nvidia::Info cards[nvidia::MAX_CARDS];
    int n = nvidia::probe(cards, nvidia::MAX_CARDS);
    for (int i = 0; i < n; ++i) {
        if (!cards[i].mmioOk) continue;
        g_prMuted = true;
        const char* problem = gpuCeStart(cards[i]);
        g_prMuted = false;
        return problem;
    }
    return noCardReason(cards, n);
}

bool hasUser() {
    char buf[1024]; char* f[8]; int nf = 0;
    return readUserLine(buf, sizeof(buf), f, nf);
}

void createProfile(const char* fullname, const char* login, const char* avatar) {
    trimTo(g_fullname, fullname, sizeof(g_fullname));
    if (!g_fullname[0]) strcpyN(g_fullname, "Гость", sizeof(g_fullname));
    firstTokenSafe(g_login, login, sizeof(g_login));
    if (!g_login[0]) firstTokenSafe(g_login, g_fullname, sizeof(g_login));
    if (!g_login[0]) strcpyN(g_login, "гость", sizeof(g_login));
    if (avatar && avatar[0]) strcpyN(g_avatar, avatar, sizeof(g_avatar));
    onboardApply();

    sbStr("Профиль создан: "); sbStr(g_fullname); sbStr(" "); sbStr(avatarFace()); sbStr("\n");
    sbStr("Введите help.\n\n");
    updatePrompt();
}

const char* userName()   { return g_fullname; }

void savePasswd() { writeAccounts(); }
void setFullName(const char* name) {
    trimTo(g_fullname, name, sizeof(g_fullname));
    if (!g_fullname[0]) strcpyN(g_fullname, "Гость", sizeof(g_fullname));
    savePasswd();
}

void setAvatar(const char* av) {
    int k = 0;
    for (int i = 0; av && av[i] && k < (int)sizeof(g_avatar) - 1; ++i) if (av[i] != ':' && av[i] != '\n') g_avatar[k++] = av[i];
    g_avatar[k] = 0;
    saveAvatarFile();
    fs::sync();
}
const char* userLogin()  { return g_login; }
const char* userAvatar() { return g_avatar; }
const char* userHome()   { return g_home; }

namespace {
struct Session {
    char sb[SB_CAP + 1]; u64 sbLen;
    u32 in[IN_MAX]; int inLen, inCur;
    fs::Node* cwd;
    bool root, rootShell;
    char hist[HIST][IN_MAX * 2]; int histN, histPos;
    int status, lastStatus;
};
}

void* newSession(bool here) {
    Session* s = static_cast<Session*>(heap::kmalloc(sizeof(Session)));
    if (!s) return nullptr;
    memset(s, 0, sizeof(Session));
    fs::Node* h = fs::resolve(g_home, nullptr);
    s->cwd = here && g_cwd && !fs::gone(g_cwd) ? g_cwd : h && h->isDir ? h : fs::root();
    s->histPos = -1;
    // Историю новая вкладка берёт у текущей: так привычнее, чем начинать с пустой.
    memcpy(s->hist, g_hist, sizeof(g_hist));
    s->histN = g_histN;
    return s;
}

void freeSession(void* s) { if (s) heap::kfree(s); }

void saveSession(void* p) {
    Session* s = static_cast<Session*>(p);
    if (!s) return;
    memcpy(s->sb, g_sb, (u64)g_sbLen + 1); s->sbLen = g_sbLen;
    memcpy(s->in, g_in, sizeof(g_in)); s->inLen = g_inLen; s->inCur = g_inCur;
    s->cwd = g_cwd; s->root = g_root; s->rootShell = g_rootShell;
    memcpy(s->hist, g_hist, sizeof(g_hist)); s->histN = g_histN; s->histPos = g_histPos;
    s->status = g_status; s->lastStatus = g_lastStatus;
}

void loadSession(const void* p) {
    const Session* s = static_cast<const Session*>(p);
    if (!s) return;
    memcpy(g_sb, s->sb, (u64)s->sbLen + 1); g_sbLen = s->sbLen;
    memcpy(g_in, s->in, sizeof(g_in)); g_inLen = s->inLen; g_inCur = s->inCur;
    g_cwd = s->cwd && !fs::gone(s->cwd) ? s->cwd : fs::root();
    g_root = s->root; g_rootShell = s->rootShell;
    memcpy(g_hist, s->hist, sizeof(g_hist)); g_histN = s->histN; g_histPos = s->histPos;
    g_status = s->status; g_lastStatus = s->lastStatus;
    updatePrompt();
}

void sessionPath(const void* p, char* out, int cap) {
    fs::Node* d = p ? static_cast<const Session*>(p)->cwd : g_cwd;
    fs::pathOf(d && !fs::gone(d) ? d : fs::root(), out, cap);
}

const char* sessionDirName(const void* p) {
    const fs::Node* d = p ? static_cast<const Session*>(p)->cwd : g_cwd;
    if (!d || d == fs::root()) return "/";
    return d->name;
}
}

namespace yvak::shell {
// Список команд для поиска рабочего стола: имя, второе имя, аргументы, что делает.
int commandCount() { return NCMDS; }
bool commandInfo(int i, const char** name, const char** alias, const char** args, const char** desc) {
    if (i < 0 || i >= NCMDS) return false;
    *name = CMDS[i].name; *alias = CMDS[i].alias; *args = CMDS[i].args; *desc = CMDS[i].desc;
    return true;
}
}

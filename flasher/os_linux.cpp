#include "os.hpp"
#include "lang.hpp"
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

int appMain(const std::vector<std::string>& args);
int main(int n, char** v) { return appMain({ v + 1, v + n }); }

namespace os {
const char* const NAME = "linux";
namespace {
bool g_close = false;
constexpr const char* AS_ROOT = "pkexec";

// Запустить и прочитать ответ. Без оболочки: имена файлов бывают любые.
struct Child {
    pid_t pid = -1;
    int out = -1, in = -1;
    explicit Child(const std::vector<std::string>& args) {
        int o[2], i[2];
        if (pipe2(o, O_CLOEXEC) || pipe2(i, O_CLOEXEC)) return;     // чужим детям эти концы ни к чему
        std::vector<char*> v;
        for (auto& a : args) v.push_back(const_cast<char*>(a.c_str()));
        v.push_back(nullptr);
        pid = fork();
        if (!pid) {
            dup2(o[1], 1); dup2(i[0], 0);
            execvp(v[0], v.data());
            _exit(127);
        }
        close(o[1]); close(i[0]);
        out = o[0]; in = i[1];
    }
    int wait() {
        for (int* fd : { &in, &out }) if (*fd >= 0) { close(*fd); *fd = -1; }
        int st = 0;
        if (pid > 0) waitpid(pid, &st, 0);
        pid = -1;
        return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    }
    ~Child() { if (pid > 0) wait(); }
};
bool have(const char* tool) {
    std::string path = getenv("PATH") ? getenv("PATH") : "/usr/bin";
    for (size_t at = 0; at <= path.size();) {
        size_t e = std::min(path.find(':', at), path.size());
        if (access((path.substr(at, e - at) + "/" + tool).c_str(), X_OK) == 0) return true;
        at = e + 1;
    }
    return false;
}

struct X {
#define FN(name) decltype(&::name) name = nullptr;
#define ALL(F) F(XOpenDisplay) F(XCloseDisplay) F(XCreateSimpleWindow) F(XSelectInput) F(XMapWindow) F(XStoreName) F(XInternAtom) F(XSetWMProtocols) \
    F(XChangeProperty) F(XSetWMNormalHints) F(XSetClassHint) F(XCreateImage) F(XPutImage) F(XPending) F(XNextEvent) F(XLookupString) F(XFlush) \
    F(XResourceManagerString) F(XDefineCursor) F(XGetErrorText)
    ALL(FN)
#undef FN
    bool ok = false;
    X() {
        void* h = dlopen("libX11.so.6", RTLD_NOW);
        if (!h) return;
        ok = true;
#define LOAD(name) name = reinterpret_cast<decltype(name)>(dlsym(h, #name)); ok = ok && name;
        ALL(LOAD)
#undef LOAD
    }
};
// Знак по коду клавиши X11: латиница как есть, кириллица в порядке КОИ-8, прочее со сдвигом.
uint32_t letter(KeySym k) {
    static const char16_t KOI[] = u"юабцдефгхийклмнопярстужвьызшэщчъЮАБЦДЕФГХИЙКЛМНОПЯРСТУЖВЬЫЗШЭЩЧЪ";
    if ((k >= 0x20 && k <= 0x7E) || (k >= 0xA0 && k <= 0xFF)) return uint32_t(k);
    if (k >= 0x6C0 && k <= 0x6FF) return KOI[k - 0x6C0];
    if (k == 0x6A3) return u'ё';
    if (k == 0x6B3) return u'Ё';
    if (k == 0x6B0) return u'№';
    if (k >= XK_KP_0 && k <= XK_KP_9) return uint32_t('0' + (k - XK_KP_0));
    return k > 0x1000000 && k < 0x1010000 ? uint32_t(k - 0x1000000) : 0;
}
int screenScale(X& x, Display* d, int h) {
    int dpi = 0;
    if (const char* own = getenv("YVAK_SCALE")) return Canvas::nearestScale(atoi(own));
    if (const char* r = x.XResourceManagerString(d)) if (const char* p = strstr(r, "Xft.dpi:")) dpi = atoi(p + 8);
    int s = dpi ? dpi * 100 / 96 : DisplayHeight(d, DefaultScreen(d)) > 1700 ? 150 : 100;
    int best = Canvas::nearestScale(s);
    while (best > 100 && h * best / 100 > DisplayHeight(d, DefaultScreen(d)) - 60) best -= 25;
    return Canvas::nearestScale(best);
}
}

bool english() {
    for (const char* k : { "LC_ALL", "LC_MESSAGES", "LANG" })
        if (const char* v = getenv(k); v && *v) { std::string s(v, strnlen(v, 2)); return s != "ru" && s != "be" && s != "uk" && s != "kk"; }
    return true;
}
void quit() { g_close = true; }

bool window(App& app, int w, int h, const std::string& title) {
    static X x;
    Display* d = x.ok ? x.XOpenDisplay(nullptr) : nullptr;
    if (!d) return false;
    int screen = DefaultScreen(d);
    if (DefaultDepth(d, screen) < 24) { x.XCloseDisplay(d); return false; }
    Canvas c(w, h, screenScale(x, d, h));
    Window win = x.XCreateSimpleWindow(d, RootWindow(d, screen), 0, 0, unsigned(c.width), unsigned(c.height), 0, 0, 0xFBF6EC);
    XSizeHints hints{};
    hints.flags = PMinSize | PMaxSize;
    hints.min_width = hints.max_width = c.width; hints.min_height = hints.max_height = c.height;
    x.XSetWMNormalHints(d, win, &hints);
    char name[] = "yvak-flasher";
    XClassHint cls{ name, name };
    x.XSetClassHint(d, win, &cls);
    x.XStoreName(d, win, "YvakOS Flasher");
    x.XChangeProperty(d, win, x.XInternAtom(d, "_NET_WM_NAME", False), x.XInternAtom(d, "UTF8_STRING", False), 8, PropModeReplace,
                      reinterpret_cast<const unsigned char*>(title.data()), int(title.size()));
    Atom bye = x.XInternAtom(d, "WM_DELETE_WINDOW", False);
    x.XSetWMProtocols(d, win, &bye, 1);
    x.XSelectInput(d, win, ExposureMask | ButtonPressMask | PointerMotionMask | KeyPressMask);
    x.XMapWindow(d, win);
    XImage* img = x.XCreateImage(d, DefaultVisual(d, screen), unsigned(DefaultDepth(d, screen)), ZPixmap, 0, reinterpret_cast<char*>(c.px.data()),
                                 unsigned(c.width), unsigned(c.height), 32, 0);
    bool show = true;
    while (!g_close) {
        while (x.XPending(d)) {
            XEvent e;
            x.XNextEvent(d, &e);
            auto at = [&](int px, int py, Input::Kind k) { app.input({ k, px * 100 / c.scale, py * 100 / c.scale }); };
            if (e.type == Expose) show = true;
            if (e.type == MotionNotify) at(e.xmotion.x, e.xmotion.y, Input::MOVE);
            if (e.type == ButtonPress && e.xbutton.button == 1) at(e.xbutton.x, e.xbutton.y, Input::DOWN);
            if (e.type == ButtonPress && (e.xbutton.button == 4 || e.xbutton.button == 5)) app.input({ Input::WHEEL, 0, e.xbutton.button == 4 ? 1 : -1 });
            if (e.type == KeyPress) {
                KeySym k = 0;
                char raw[16];
                x.XLookupString(&e.xkey, raw, sizeof raw, &k, nullptr);
                bool command = e.xkey.state & (ControlMask | Mod1Mask);
                if (uint32_t cp = command ? 0 : letter(k)) app.input({ Input::TEXT, 0, 0, cp });
                if (k == XK_BackSpace) app.input({ Input::BACKSPACE });
                if (k == XK_Tab || k == XK_ISO_Left_Tab) app.input({ Input::TAB });
                if (k == XK_Return || k == XK_KP_Enter) app.input({ Input::ENTER });
                if (k == XK_Escape) app.input({ Input::ESCAPE });
            }
            if (e.type == ClientMessage && Atom(e.xclient.data.l[0]) == bye && app.canClose()) g_close = true;
        }
        if (app.tick() || show) {
            app.paint(c);
            x.XPutImage(d, win, DefaultGC(d, screen), img, 0, 0, 0, 0, unsigned(c.width), unsigned(c.height));
            x.XFlush(d);
            show = false;
        }
        pollfd p{ ConnectionNumber(d), POLLIN, 0 };
        poll(&p, 1, TICK_MS);
    }
    x.XCloseDisplay(d);                                  // картинку не освобождаю: память у неё от Canvas
    return true;
}

std::string pickImage() {
    std::string t = L("Образ ЫвакОС", "YvakOS image");
    std::vector<std::string> cmd;
    if (have("kdialog") && getenv("KDE_FULL_SESSION")) cmd = { "kdialog", "--title", t, "--getopenfilename", downloads(), "*.iso" };
    else if (have("zenity")) cmd = { "zenity", "--file-selection", "--title=" + t, "--filename=" + downloads() + "/", "--file-filter=*.iso" };
    else if (have("kdialog")) cmd = { "kdialog", "--title", t, "--getopenfilename", downloads(), "*.iso" };
    else if (have("yad")) cmd = { "yad", "--file", "--title=" + t, "--filename=" + downloads() + "/" };
    else return "";
    Child c(cmd);
    std::string s;
    char b[1024];
    for (ssize_t n; (n = read(c.out, b, sizeof b)) > 0;) s.append(b, size_t(n));
    while (!s.empty() && s.back() == '\n') s.pop_back();
    return c.wait() ? "" : s;
}

std::string downloads() {
    std::string home = getenv("HOME") ? getenv("HOME") : "/tmp";
    std::ifstream f(home + "/.config/user-dirs.dirs");
    for (std::string l; std::getline(f, l);) {
        if (l.rfind("XDG_DOWNLOAD_DIR=\"", 0)) continue;
        std::string p = l.substr(18, l.find('"', 18) - 18);
        if (p.rfind("$HOME", 0) == 0) p = home + p.substr(5);
        if (access(p.c_str(), W_OK) == 0) return p;
    }
    std::string p = home + "/Downloads";
    return access(p.c_str(), W_OK) == 0 ? p : home;
}
void openUrl(const std::string& url) { Child c({ "xdg-open", url }); }

void burn(const flash::Order& order, const flash::Progress& progress) {
    const std::string& disk = order.disk;
    std::error_code e;
    std::string self = std::filesystem::canonical("/proc/self/exe", e).string();
    std::vector<std::string> cmd = { self, order.update ? "update" : "write", order.image, disk, "piped", g_english ? "en" : "ru" };
    if (order.unsignedOk) cmd.push_back("--unsigned");
    if (!order.setup.empty()) { cmd.push_back("--setup"); cmd.push_back("-"); }
    if (!order.linux.empty()) for (auto& s : { std::string("--linux"), order.linux, std::string("--linux-version"), order.linuxVersion }) cmd.push_back(s);
    if (geteuid() && disk.rfind("/dev/", 0) == 0) {
        if (!have(AS_ROOT)) throw flash::Error(L("Для записи нужны права администратора, а pkexec в системе нет. Запустите прошивальщик через sudo", "Writing needs administrator rights and there is no pkexec here. Run the flasher with sudo"));
        cmd.insert(cmd.begin(), AS_ROOT);
    }
    Child c(cmd);
    if (c.pid < 0) throw flash::Error(L("Не запустилась запись", "Could not start writing"));
    if (!order.setup.empty()) {
        std::string s = order.setup + ".\n";
        signal(SIGPIPE, SIG_IGN);                        // отказались вводить пароль - дальше разберёт код выхода
        if (::write(c.in, s.data(), s.size()) != ssize_t(s.size())) { close(c.in); c.in = -1; }
    }
    FILE* f = fdopen(dup(c.out), "r");
    char line[1024];
    std::string error;
    bool ok = false, stopped = false;
    int s = 0; unsigned long long a = 0, b = 0;
    // Пока спрашивают пароль и пишется большой кусок, строк нет, а "Остановить" должно работать.
    while (true) {
        pollfd p{ c.out, POLLIN, 0 };
        poll(&p, 1, 200);
        if (!stopped && !progress(flash::Stage(s), a, b)) { stopped = true; close(c.in); c.in = -1; }
        if (!p.revents) continue;
        if (!fgets(line, sizeof line, f)) break;
        if (sscanf(line, "s %d %llu %llu", &s, &a, &b) == 3) continue;
        if (!strcmp(line, "ok\n")) ok = true;
        else if (!strncmp(line, "e ", 2)) error.assign(line + 2, strcspn(line + 2, "\n"));
    }
    fclose(f);
    int code = c.wait();
    if (ok) return;
    if (stopped) throw flash::Cancelled();
    if (!error.empty()) throw flash::Error(error);
    if (code == 126 || code == 127) throw flash::Error(L("Без пароля администратора на диск не записать", "The disk cannot be written without the administrator password"));
    throw flash::Error(L("Запись прервалась", "Writing was interrupted"));
}
}

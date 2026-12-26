// ЫвакОС - схема экранов: сохранение и загрузка расположения мониторов.
#include "applist.hpp"
#include "../framebuffer.hpp"
#include "../fs/mount.hpp"
#include "dpi.hpp"
#include "../drivers/board.hpp"

namespace yvak::desk {
void rememberBootMode(int w, int h);

namespace {
void key(char* out, int i, const char* field) {
    const char* prefix = "display.out"; int n = 0;
    while (*prefix) out[n++] = *prefix++;
    out[n++] = '0' + i; out[n++] = '.';
    while (*field) out[n++] = *field++;
    out[n] = 0;
}
int read(int i, const char* field, int fallback) { char k[48]; key(k, i, field); return cfgInt(k, fallback); }
void write(int i, const char* field, int value) { char k[48]; key(k, i, field); setCfgInt(k, value); }
// Limine ищет конфигурацию в нескольких местах, правим все найденные копии.
const char* const BOOT_CONFS[] = { "limine.conf", "EFI/BOOT/limine.conf", "boot/limine/limine.conf",
                                   "limine/limine.conf", "boot/limine.conf" };
constexpr int CONF_CAP = 64 * 1024;
char g_conf[CONF_CAP], g_out[CONF_CAP + 64];

void putNum(char* d, int& n, int v) {
    char t[12]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) d[n++] = t[--k];
}
bool startsWith(const char* s, const char* prefix) {
    while (*s == ' ' || *s == '\t') ++s;
    while (*prefix) if (*s++ != *prefix++) return false;
    return true;
}
// Строка resolution: ставится вместо старой или сразу после protocol: limine.
int withResolution(const char* in, int len, int w, int h) {
    char line[40]; int ln = 0;
    for (const char* c = "    resolution: "; *c; ++c) line[ln++] = *c;
    putNum(line, ln, w); line[ln++] = 'x'; putNum(line, ln, h);
    for (const char* c = "x32\n"; *c; ++c) line[ln++] = *c;
    int n = 0; bool done = false;
    for (int i = 0; i < len;) {
        int e = i; while (e < len && in[e] != '\n') ++e;
        if (e < len) ++e;
        bool res = startsWith(in + i, "resolution:");
        if (res && done) { i = e; continue; }
        if (n + (e - i) + ln >= (int)sizeof(g_out)) return -1;
        if (res) { for (int k = 0; k < ln; ++k) g_out[n++] = line[k]; done = true; }
        else {
            for (int k = i; k < e; ++k) g_out[n++] = in[k];
            if (!done && startsWith(in + i, "protocol:")) {
                if (g_out[n-1] != '\n') g_out[n++] = '\n';
                for (int k = 0; k < ln; ++k) g_out[n++] = line[k];
                done = true;
            }
        }
        i = e;
    }
    return done ? n : -1;
}
bool parseMode(const char* s, int& w, int& h) {
    w = h = 0;
    while (*s >= '0' && *s <= '9') w = w * 10 + (*s++ - '0');
    if (*s++ != 'x') return false;
    while (*s >= '0' && *s <= '9') h = h * 10 + (*s++ - '0');
    return w >= 640 && h >= 480;
}

class ModeConfirm : public Form {
public:
    Button *keep, *back;
    u64 deadline;
    char size[32] = {};
    ModeConfirm() : Form("", 420, 176, WF_POPUP | WF_TOPMOST | WF_NOTASKBAR) {
        const auto* o = fb::output(fb::primaryOutput());
        int n = 0;
        if (o) { putNum(size, n, o->nativeWidth); for (const char* c = " × "; *c; ++c) size[n++] = *c; putNum(size, n, o->nativeHeight); }
        size[n] = 0;
        radius = RADIUS_L;
        keep = add(new Button("Оставить", BTN_PRIMARY, "check"));
        back = add(new Button("Вернуть", BTN_SECONDARY, "rotate-ccw"));
        keep->r = Rect(24, 108, 180, 44); back->r = Rect(216, 108, 180, 44);
        ModeConfirm* self = this;
        keep->onClick = [self]() {
            setCfgInt("display.bootTry", 0);
            if (const auto* o = fb::output(fb::primaryOutput())) rememberBootMode(o->nativeWidth, o->nativeHeight);
            self->destroy();
        };
        back->onClick = []() { revertBootMode(); };
        deadline = wm::nowMs() + 30000;
        Rect a = wm::primaryArea();
        frame.x = a.x + (a.w - frame.w) / 2; frame.y = a.y + (a.h - frame.h) / 2;
        setFocus(keep);
        setTimer(250);
        onTimer();
    }
    void paintContent(Painter& p) override {
        p.icon("monitor", 28, 24, 30, theme().text);
        p.textIn(Rect(68, 24, frame.w - 92, 40), size, fonts().title, theme().text, AL_LEFT | AL_VCENTER);
    }
    void onTimer() override {
        u64 now = wm::nowMs();
        if (now >= deadline) { revertBootMode(); return; }
        char t[32] = "Вернуть "; int n = (int)strlen(t);
        putNum(t, n, (int)((deadline - now + 999) / 1000)); t[n] = 0;
        back->setText(t);
    }
};
int identity(const fb::Output& o) {
    u32 h = 2166136261u;
    for (const char* p = o.name; *p; ++p) h = (h ^ (u8)*p) * 16777619u;
    h = (h ^ (u32)o.nativeWidth) * 16777619u;
    h = (h ^ (u32)o.nativeHeight) * 16777619u;
    return (int)(h & 0x7fffffff);
}
}
int outputIdentity(const fb::Output& o) { return identity(o); }
void diagonalKey(char* out, const fb::Output& o) {
    int n = 0;
    for (const char* p = "display.diag"; *p; ++p) out[n++] = *p;
    putNum(out, n, identity(o));
    out[n] = 0;
}
int outputDiagonal(int i) {
    const auto* o = fb::output(i);
    if (!o) return 0;
    char k[32];
    diagonalKey(k, *o);
    return cfgInt(k, 0);
}
void setOutputDiagonal(int i, int tenths) {
    const auto* o = fb::output(i);
    if (!o) return;
    char k[32];
    diagonalKey(k, *o);
    setCfgInt(k, tenths);
}
int outputScalePercent(int i) {
    const auto* o = fb::output(i);
    return o ? autoScalePercent(o->nativeWidth, o->nativeHeight, o->mmWidth, outputDiagonal(i)) : 100;
}
// Без сохранённой схемы мониторы встают в ряд, каждый со своим масштабом по размеру экрана.
void defaultLayout() {
    int n = fb::outputCount();
    if (n == 1 && cfgInt("display.scale", 1) == 2) return;
    fb::OutputConfig c[fb::MAX_OUTPUTS];
    int x = 0;
    for (int i = 0; i < n; ++i) {
        const auto& o = *fb::output(i);
        c[i] = o.config;
        int percent = outputScalePercent(i);
        c[i].width = o.nativeWidth * 100 / percent; c[i].height = o.nativeHeight * 100 / percent;
        c[i].x = x; c[i].y = 0;
        if (c[i].enabled) x += c[i].width;
    }
    fb::configureOutputs(c, n);
}
void displayChanged() {
    wm::displayChanged();
    initWallpaper();
    applyTaskbarLook();
    desktopOutputsChanged();
    wm::damageAll();
}
// Монитор ищется по имени и размеру, а не по номеру: при загрузке экран один, а второй
// появляется позже, и сравнение числа экранов каждый раз выбрасывало всю схему.
void loadDisplayLayout() {
    int n = fb::outputCount();
    if (!n) return;
    int saved = cfgInt("display.outputs", 0);
    fb::OutputConfig c[fb::MAX_OUTPUTS];
    bool found = false;
    for (int i = 0; i < n; ++i) {
        const auto& o = *fb::output(i);
        c[i] = o.config;
        for (int s = 0; s < saved; ++s) {
            if (read(s, "id", -1) != identity(o)) continue;
            c[i].x = read(s, "x", c[i].x); c[i].y = read(s, "y", c[i].y);
            c[i].width = read(s, "w", c[i].width); c[i].height = read(s, "h", c[i].height);
            c[i].rotation = read(s, "rotation", 0); c[i].fit = read(s, "fit", 0);
            c[i].enabled = read(s, "enabled", 1) != 0; c[i].primary = read(s, "primary", s == 0) != 0;
            found = true;
            break;
        }
    }
    if (!found) { defaultLayout(); return; }
    int primary = -1, firstOn = -1;
    for (int i = 0; i < n; ++i) {
        if (c[i].enabled && firstOn < 0) firstOn = i;
        if (c[i].enabled && c[i].primary && primary < 0) primary = i;
    }
    if (firstOn < 0) { c[0].enabled = true; firstOn = 0; }
    if (primary < 0) primary = firstOn;
    for (int i = 0; i < n; ++i) c[i].primary = i == primary;
    fb::configureOutputs(c, n);
}
void saveDisplayLayout() {
    int n = fb::outputCount();
    // Число экранов пишем последним, чтобы недописанная схема не применилась.
    setCfgInt("display.outputs", 0);
    for (int i = 0; i < n; ++i) {
        const auto& o = *fb::output(i); const auto& c = o.config;
        write(i, "id", identity(o));
        write(i, "x", c.x); write(i, "y", c.y); write(i, "w", c.width); write(i, "h", c.height);
        write(i, "rotation", c.rotation); write(i, "fit", c.fit);
        write(i, "enabled", c.enabled); write(i, "primary", c.primary);
    }
    setCfgInt("display.outputs", n);
}

// Разрешение загрузчика живёт в limine.conf на разделе EFI, а прошивка системы этот
// раздел перезаписывает: на M6400 после каждой прошивки возвращались 1920x1080, которых
// у его 16:10 нет, и Limine падал в мелкие 4:3. Выбор запоминаю ещё и в настройках
// (раздел YVAK прошивка не трогает), отдельно для каждой машины: флешка ходит между ними.
void machineModeKey(char* out) {
    u32 h = 2166136261u;
    for (const char* p = board::known() ? board::name() : "?"; *p; ++p) h = (h ^ (u8)*p) * 16777619u;
    int n = 0;
    for (const char* p = "display.boot."; *p; ++p) out[n++] = *p;
    putNum(out, n, (int)(h & 0x7fffffff));
    out[n] = 0;
}
void rememberBootMode(int w, int h) {
    char k[40], v[24]; int n = 0;
    machineModeKey(k);
    putNum(v, n, w); v[n++] = 'x'; putNum(v, n, h); v[n] = 0;
    setCfg(k, v);
}

bool setBootMode(int w, int h) {
    bool any = false;
    for (const char* path : BOOT_CONFS) {
        int len = mount::readBootEsp(path, g_conf, CONF_CAP);
        if (len < 0) continue;
        int n = withResolution(g_conf, len, w, h);
        if (n < 0 || !mount::rewriteBootEsp(path, g_out, (u64)n)) return false;
        any = true;
    }
    return any;
}
bool tryBootMode(int w, int h) {
    const auto* o = fb::output(fb::primaryOutput());
    if (!o) return false;
    char prev[24]; int n = 0;
    putNum(prev, n, o->nativeWidth); prev[n++] = 'x'; putNum(prev, n, o->nativeHeight); prev[n] = 0;
    if (!setBootMode(w, h)) return false;
    setCfg("display.bootPrev", prev);
    setCfgInt("display.bootTry", 1);
    return true;
}
void revertBootMode() {
    int w, h;
    setCfgInt("display.bootTry", 0);
    if (!parseMode(cfg("display.bootPrev"), w, h) || !setBootMode(w, h)) {
        notify("Дисплей", "Не удалось вернуть разрешение", "monitor", N_WARN);
        return;
    }
    reboot();
}
void checkBootMode() {
    if (cfgInt("display.bootTry", 0)) { wm::add(new ModeConfirm(), true); return; }
    // Сохранённый выбор для этой машины, а загрузчик дал другое: значит, раздел EFI
    // перезаписали. Возвращаю строку resolution, включится после перезагрузки.
    char k[40]; machineModeKey(k);
    int w, h;
    const auto* o = fb::output(fb::primaryOutput());
    if (!o || !parseMode(cfg(k, ""), w, h) || (o->nativeWidth == w && o->nativeHeight == h)) return;
    if (!setBootMode(w, h)) return;
    char msg[120] = "После обновления загрузчик сбросил разрешение. Вернул ";
    int n = (int)strlen(msg);
    putNum(msg, n, w); msg[n++] = 'x'; putNum(msg, n, h);
    for (const char* c = ", включится после перезагрузки."; *c && n < (int)sizeof(msg) - 1; ++c) msg[n++] = *c;
    msg[n] = 0;
    notifyAction("Дисплей", msg, "monitor", N_INFO, "Перезагрузить", []() { reboot(); });
}
}

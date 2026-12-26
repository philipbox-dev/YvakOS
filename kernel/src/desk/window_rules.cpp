// ЫвакОС - правила окон, как KWin Rules: на каком экране и столе открывать и разворачивать ли.
// Правило живёт в настройках по заголовку окна: номер экрана, развёрнуто, рабочий стол.
#include "applist.hpp"
#include "../framebuffer.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
struct Rule { int screen = -1, maximized = 0, desk = 0; };

void ruleKey(char* out, const char* title) {
    u32 hash = 2166136261u;
    for (const char* p = title; *p; ++p) hash = (hash ^ (u8)*p) * 16777619u;
    static const char HEX[] = "0123456789abcdef";
    int n = 0;
    for (const char* p = "rule."; *p; ++p) out[n++] = *p;
    for (int shift = 28; shift >= 0; shift -= 4) out[n++] = HEX[(hash >> shift) & 15];
    out[n] = 0;
}

int readNumber(const char*& s) {
    bool minus = *s == '-';
    if (minus) ++s;
    int n = 0;
    while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
    if (*s == ',') ++s;
    return minus ? -n : n;
}

void writeNumber(char* out, int& at, int value) {
    if (value < 0) { out[at++] = '-'; value = -value; }
    char digits[12];
    int n = 0;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) out[at++] = digits[--n];
}

Rule readRule(const char* title) {
    char key[24];
    ruleKey(key, title);
    const char* s = cfg(key, "");
    Rule r;
    if (!*s) return r;
    r.screen = readNumber(s);
    r.maximized = readNumber(s);
    r.desk = readNumber(s);
    return r;
}

void writeRule(const char* title, const Rule& r) {
    char key[24], text[48];
    ruleKey(key, title);
    int at = 0;
    writeNumber(text, at, r.screen); text[at++] = ',';
    writeNumber(text, at, r.maximized); text[at++] = ',';
    writeNumber(text, at, r.desk);
    text[at] = 0;
    setCfg(key, text);
}

int outputById(int id) {
    for (int i = 0; i < fb::outputCount(); ++i)
        if (fb::output(i)->config.enabled && outputIdentity(*fb::output(i)) == id) return i;
    return -1;
}

int windowOutput(const Window* w) {
    int out = fb::outputAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2);
    return out >= 0 ? out : fb::primaryOutput();
}
}

// Экрана из правила сейчас нет: окно откроется как обычно, а правило дождётся монитора.
void windowRuleApply(Window* w) {
    Rule r = readRule(w->title);
    if (r.desk > 0) w->workspace = r.desk - 1;
    int out = r.screen >= 0 ? outputById(r.screen) : -1;
    if (out >= 0 && out != windowOutput(w)) {
        Rect wa = wm::outputWorkArea(out);
        int width = imin(w->frame.w, wa.w), height = imin(w->frame.h, wa.h);
        w->frame = Rect(wa.x + (wa.w - width) / 2, wa.y + (wa.h - height) / 2, width, height);
    }
    if (r.maximized && (w->flags & WF_RESIZE) && !w->maximized) wm::toggleMaximize(w);
}

bool windowRuleOnScreen(const Window* w) {
    Rule r = readRule(w->title);
    return r.screen >= 0 && r.screen == outputIdentity(*fb::output(windowOutput(w)));
}
bool windowRuleMaximized(const Window* w) { return readRule(w->title).maximized != 0; }
bool windowRuleOnDesk(const Window* w) {
    int desk = readRule(w->title).desk;
    return desk > 0 && desk - 1 == w->workspace;
}

void windowRuleToggleScreen(const Window* w) {
    Rule r = readRule(w->title);
    r.screen = windowRuleOnScreen(w) ? -1 : outputIdentity(*fb::output(windowOutput(w)));
    writeRule(w->title, r);
}
void windowRuleToggleMaximized(const Window* w) {
    Rule r = readRule(w->title);
    r.maximized = !r.maximized;
    writeRule(w->title, r);
}
void windowRuleToggleDesk(const Window* w) {
    Rule r = readRule(w->title);
    r.desk = windowRuleOnDesk(w) ? 0 : w->workspace + 1;
    writeRule(w->title, r);
}
}

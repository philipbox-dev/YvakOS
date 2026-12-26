// ЫвакОС - реализация простого интерфейса рабочего стола (см. api.hpp).
#include "../profile.hpp"
#include "applist.hpp"
#include "api.hpp"
#include "applist.hpp"
#include "../drivers/rtc.hpp"

namespace yvak::deskapi {
using namespace yvak::desk;

namespace {
Window* normalWindow(int i) {
    int k = 0;
    for (int j = 0; j < wm::count(); ++j) {
        Window* w = wm::at(j);
        if (w->dead || (w->flags & (WF_POPUP | WF_SHELL | WF_NOTASKBAR))) continue;
        if (k++ == i) return w;
    }
    return nullptr;
}
}

bool launch(const char* id, const char* arg) { return findApp(id) && desk::launch(id, arg) != nullptr; }
bool openPath(const char* path) { return desk::openPath(path); }
bool pashalka(const char* id) { return !profile::is(profile::TEXT) && desk::pashalka(id); }
void notify(const char* title, const char* text, int kind) { desk::notify(title, text, nullptr, kind); }
int appCount() { return desk::appCount(); }
const char* appId(int i) { return appAt(i) ? appAt(i)->id : ""; }
const char* appName(int i) { return appAt(i) ? appAt(i)->name : ""; }
const char* appDesc(int i) { return appAt(i) ? appAt(i)->desc : ""; }
void setDark(bool d) { applyTheme(d, themeAccent()); }
bool dark() { return themeDark(); }
void setAccent(int i) { applyTheme(themeDark(), i); }
int accent() { return themeAccent(); }
int accentCount() { return ACCENT_COUNT; }
const char* accentName(int i) { return ui::accentName(i); }
void nextWallpaper() { setWallpaper((wallpaperCurrent() + 1) % wallpaperCount()); }
const char* wallpaperName() { return desk::wallpaperName(wallpaperCurrent()); }
void lock() { desk::lock(); }
void shutdown() { desk::shutdown(); }
void reboot() { desk::reboot(); }
void screenshot() { desk::screenshot(); }
bool passwordSet() { return desk::passwordSet(); }
bool checkPassword(const char* p) { return desk::checkPassword(p); }
void setPassword(const char* p) { desk::setPassword(p); }
int windowCount() { int k = 0; while (normalWindow(k)) ++k; return k; }
const char* windowTitle(int i) { Window* w = normalWindow(i); return w ? w->title : ""; }
bool closeWindow(int i) { Window* w = normalWindow(i); if (!w) return false; w->close(); return true; }
int fps() { return wm::fps(); }
int screenW() { return wm::screenW(); }
int screenH() { return wm::screenH(); }
int tzMinutes() { return rtc::tzOffset(); }
void setTzMinutes(int m) { rtc::setTzOffset(m); setCfgInt("tz", m); }
}

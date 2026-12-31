// ЫвакОС - рабочий стол: панель задач, Пуск, уведомления, обои, приложения.
#pragma once
#include "../ui/widgets.hpp"
#include "../fs/ramfs.hpp"

namespace yvak::desk {
using namespace yvak::ui;

void init();
[[noreturn]] void run();

enum Category { CAT_WORK, CAT_SYSTEM, CAT_CREATE, CAT_DEV, CAT_GAMES, CAT_OTHER };

struct AppInfo {
    const char* id;
    const char* name;
    const char* icon;
    const char* desc;
    const char* keywords;
    int category;
    Window* (*launch)(const char* arg);
    bool single;
    bool pinned;
};

int appCount();
const AppInfo* appAt(int i);
const AppInfo* findApp(const char* id);
// Открыть адрес или файл в Ындексе; true, если запуск пошёл (окно WebKit появится позже).
bool openInBrowser(const char* arg);

Window* launch(const char* id, const char* arg = nullptr);

bool openFile(fs::Node* f);
bool openPath(const char* path);
bool unpackHere(fs::Node* f);          // распаковать архив рядом и показать
bool openDiskImage(const char* path);  // подключить .iso или .img и показать

bool openShortcut(fs::Node* f);

bool desktopAddShortcut(const char* name, const char* body);

int  programCount();
const char* programName(int i);
const char* programIcon(const char* name);
const char* programTitle(const char* name);
Window* launchProgram(const char* name);

int  pinnedCount();
const char* pinnedAt(int i);
bool isPinned(const char* id);
void setPinned(const char* id, bool on);
void setPinnedOrder(const char* const* ids, int n);

void addRecent(const char* path);
int  recentCount();
const char* recentAt(int i);

enum NotifyKind { N_INFO, N_OK, N_WARN, N_ERROR };
void notify(const char* title, const char* text, const char* icon = nullptr, int kind = N_INFO);
void notifyQuiet(const char* title, const char* text, const char* icon = nullptr);
// Уведомление с кнопкой (например "Открыть папку"): щелчок по ней вызывает action.
void notifyAction(const char* title, const char* text, const char* icon, int kind, const char* button, Fn<void()> action);
// Звук для следующего уведомления, номер audio::Event.
void notifySound(int event);
int  notifyCount();
void clearNotifications();

const char* cfg(const char* key, const char* def = "");
int  cfgInt(const char* key, int def = 0);

int  zoomFont(int size, int dir, int def);
void setCfg(const char* key, const char* value);
void setCfgInt(const char* key, int value);
// Домашняя папка переехала: пути в настройках идут за ней.
void cfgRebasePaths(const char* from, const char* to);

void applyDisplayPrefs();
// ЫВАК-667 (prank.cpp): портит снимок экрана поверх стола. false - уже идёт.
bool startPrank();
void applyMousePrefs();

void applyTheme(bool dark, int accent);
void applyContrast();                  // высокий контраст из настройки a11y.contrast
// "Не беспокоить": вручную, по часам или пока программа занимает весь экран. Уведомления
// тогда копятся молча. notifyUrgent показывает своё всё равно (будильник, таймер).
bool dndActive();
void notifyUrgent(const char* title, const char* text, const char* icon, int kind);
void setWallColorsCfg(bool wallAccent, bool wallDark);
int  wallpaperCount();
const char* wallpaperName(int i);
int  wallpaperCurrent();
// Обои конкретного монитора. Номер меньше нуля значит основной.
int  wallpaperOn(int output);
void setWallpaperOn(int output, int i);
void setWallpaper(int i);

void wallpaperThumb(int i, Surface& out, int w, int h);
// Миниатюра из потока "Обои": пусто, пока не готова. Счётчик растёт с каждой готовой.
const Surface* wallpaperThumbReady(int i, int w, int h);
u32 wallpaperThumbSeq();
// Раз в цикл интерфейса: показать обои, которые досчитались.
void wallpaperTick();

void drawAvatar(Painter& p, int cx, int cy, int r, const char* av, const char* name, bool shadow = true);
void drawUserAvatar(Painter& p, int cx, int cy, int r, bool shadow = true);

int  avatarChoices(char (*out)[64], int max);

bool importAvatar(const char* path, char* nameOut, int cap);

bool drawLogo(Painter& p, Rect r);
enum Brand { BRAND_OS = 0, BRAND_INC = 1 };
bool drawBrand(Painter& p, Rect r, Brand which);
// Номер версии плакатом: крупные цифры с объёмной тенью. Возвращает ширину.
int drawRelease(Painter& p, int x, int y, int size, Color face, Color side);
bool hasLogo();
void refreshWallpapers();
// Перерисовать обои после смены режима заполнения или "для всех экранов".
void wallpaperRedraw();

bool setWallpaperFile(fs::Node* f);

const char* userName();
const char* userLogin();
void lock();
// Несколько пользователей: выход к экрану входа с выбором, смена, первый пользователь.
void logoutUser();
void userSwitched();
bool isPrimaryUser();
bool telegramRunning();
void resetAutostart();
void applyUserLook();
void cfgReload();
// Блокировка по простою: graceMs первые миллисекунды экран снимается без пароля.
void lockAfterIdle(int graceMs);
bool locked();
void powerMenu(int x, int y, Window* owner = nullptr);
void shutdown();
void reboot();
void showStart(bool on);
bool startOpen();
void toggleQuick(int which);

void taskbarChanged();
void taskbarRepaint();   // только перерисовать, раскладка та же
enum TrayBit : u32 { TRAY_LAYOUT = 1, TRAY_NET = 2, TRAY_VOL = 4, TRAY_BELL = 8, TRAY_ALL = 15 };
// Вид панели: полоса во весь край, пилюля по размеру значков или пилюля с жидким стеклом
// (капля под значком перетекает за мышью, щелчок пускает круги).
enum BarStyle { BAR_STRIP, BAR_PILL, BAR_LIQUID, BAR_STYLE_COUNT };
struct BarLook {
    int  pos = 0;           // 0 снизу, 1 сверху, 2 слева, 3 справа
    int  style = BAR_STRIP;
    int  size = TASKBAR_H;  // толщина
    bool hide = false;
    bool floating = false;  // с отступом от края
    bool center = false;    // значки по центру
    int  length = 100;      // длина в процентах края
    bool seconds = false;
    bool date = true;
    u32  tray = TRAY_ALL;
};
bool taskbarTop();
bool taskbarAutohide();
int  taskbarPos();
const BarLook& taskbarLook();
void setTaskbarLook(const BarLook& l);
void applyTaskbarLook();
bool secondBarOn();
int  secondBarPos();
int  secondBarSize();
void setSecondBar(bool on, int pos, int size);
// Куда поставить всплывающее окно у панели: atEnd - со стороны часов.
Rect panelPopup(int w, int h, bool atEnd);
void taskbarTick();
void saveVolume();
// Верх ползунка громкости: 100, а с "Громче 100%" (sound.boost) 150.
int  volumeCap();
// Шаг громкости колесом или клавишей: снимает "без звука" и сохраняет.
void changeVolume(int delta);

void screenshot();
}

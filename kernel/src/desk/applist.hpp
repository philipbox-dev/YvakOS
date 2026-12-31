// ЫвакОС - точки входа встроенных приложений (каждое - в своём файле desk/app_*.cpp).
#pragma once
#include "desk.hpp"
#include "../framebuffer.hpp"

namespace yvak::desk {
__attribute__((weak)) Window* launchTerminal(const char* arg);
// Терминал в папке path: в открытом терминале новой вкладкой, иначе новое окно.
__attribute__((weak)) Window* terminalAt(const char* path);
// Набрать текст в строке Терминала без Enter.
__attribute__((weak)) Window* terminalType(const char* text);
__attribute__((weak)) Window* launchAbout(const char* arg);
__attribute__((weak)) Window* launchFiles(const char* arg);
__attribute__((weak)) Window* launchFind(const char* arg);
__attribute__((weak)) Window* launchDiskMap(const char* arg);
__attribute__((weak)) Window* launchBackup(const char* arg);
__attribute__((weak)) Window* launchNotepad(const char* arg);
__attribute__((weak)) Window* launchThemes(const char* arg);
__attribute__((weak)) Window* launchFonts(const char* arg);
__attribute__((weak)) Window* launchWidgetMaker(const char* arg);
__attribute__((weak)) Window* launchPackages(const char* arg);
__attribute__((weak)) Window* launchTelegram(const char* arg);
void telegramTick();
__attribute__((weak)) Window* launchText(const char* arg);
__attribute__((weak)) Window* launchDocs(const char* arg);
__attribute__((weak)) Window* launchCalc(const char* arg);
__attribute__((weak)) Window* launchSettings(const char* arg);
__attribute__((weak)) Window* launchTaskmgr(const char* arg);
__attribute__((weak)) Window* launchInstall(const char* arg);
__attribute__((weak)) Window* launchTour(const char* arg);
__attribute__((weak)) Window* launchWhatsNew(const char* arg);
__attribute__((weak)) Window* launchDemo(const char* arg);
void whatsNewCheck();
// На живой флешке один раз спросить, ставить ли на диск компьютера.
void installOfferCheck();
// Живая флешка полной сборки: на столе значок установки, при запуске вопрос.
bool installOffered();
void sleepNow();               // лёгкий сон (session.cpp)
void sleepWake();
bool sleeping();          // при входе: показать "Что нового", если версия сменилась
yvak::u64 bootReadyMs();       // мс от старта до экрана входа (замер этой загрузки)
__attribute__((weak)) Window* launchTasks(const char* arg);
__attribute__((weak)) Window* launchCalendar(const char* arg);
__attribute__((weak)) Window* launchClock(const char* arg);
__attribute__((weak)) Window* launchNotes(const char* arg);
__attribute__((weak)) Window* launchPhotos(const char* arg);
__attribute__((weak)) Window* launchPhotoEdit(const char* arg);
__attribute__((weak)) Window* launchWeather(const char* arg);
__attribute__((weak)) Window* launchShare(const char* arg);
__attribute__((weak)) Window* launchVault(const char* arg);
__attribute__((weak)) Window* launchConnect(const char* arg);
__attribute__((weak)) Window* launchPhoneScreen(const char* arg);
__attribute__((weak)) Window* launchIde(const char* arg);
__attribute__((weak)) Window* launchRazum(const char* arg);
__attribute__((weak)) Window* launchWelcome(const char* arg);
__attribute__((weak)) Window* launchPause(const char* arg);
__attribute__((weak)) Window* launchNewYear(const char* arg);
__attribute__((weak)) Window* launchPaint(const char* arg);
__attribute__((weak)) Window* launchAudias(const char* arg);
__attribute__((weak)) Window* launchRecorder(const char* arg);
__attribute__((weak)) Window* launchConverter(const char* arg);
__attribute__((weak)) Window* launchYLayer(const char* arg);
__attribute__((weak)) Window* launchBoard(const char* arg);
__attribute__((weak)) Window* launchBoardGames(const char* arg);
// Пасхалка по имени: dumay, kotletka, tux. false - такой нет.
bool pashalka(const char* id);
__attribute__((weak)) Window* launchTouchCal(const char* arg);
__attribute__((weak)) Window* launchTouchDiag(const char* arg);
__attribute__((weak)) Window* launchKeyDiag(const char* arg);
__attribute__((weak)) Window* launchAudioDiag(const char* arg);
__attribute__((weak)) Window* launchVpn(const char* arg);
__attribute__((weak)) Window* launchBluetooth(const char* arg);
__attribute__((weak)) Window* launchVideo(const char* arg);
__attribute__((weak)) Window* launchBrowser(const char* arg);
__attribute__((weak)) Window* launchOsk(const char* arg);
bool audiasOpenFile(const char* path);

enum ShotMode { SHOT_REGION, SHOT_FULL, SHOT_WINDOW, SHOT_PICK, SHOT_RECORD };
void shotCapture(int mode);
void shotPump();
Window* launchShot(const char* arg);
// WebKit из корня Linux (app_lxwin.cpp): false - корня нет или не запустился.
bool launchWebKit(const char* url);
__attribute__((weak)) Window* launchClassicBrowser(const char* arg);
bool webkitAvailable();
// Ындекс-WK на месте (без поиска по флешкам, для такта стола): классический тогда спрятан.
bool webkitInstalledQuick();
// Спрятать классический Ындекс из Пуска, поиска и панели; запуск по имени уходит в Ындекс-WK.
void setClassicBrowserHidden(bool hidden);
// Корень Linux (тот же, что у WebKit): false - не найден.
bool linuxRootPath(char* out, int cap);
// Терминал Linux (app_lxterm.cpp): программа из корня в окне с псевдотерминалом.
Window* launchLinuxTerminal(const char* path, int argc, const char* const* argv, const char* title);
// Claude Code из корня Linux; argv - его аргументы без имени программы.
Window* launchClaudeCode(int argc, const char* const* argv);
Window* launchClaude(const char* arg);
Window* launchLxTerm(const char* arg);
// Программа, поставленная из окна "Программы Linux" (lx/store.hpp).
bool launchLayerApp(const char* id);
// arg - архив yvakos-linux.zip: предложить поставить слой из него.
Window* launchLxStore(const char* arg);
Window* launchUpdate(const char* arg);
// Видео через FFmpeg из корня (yplay): всё, что не умеет встроенный проигрыватель.
bool launchLinuxPlayer(const char* path);
// Ындекс на WebKit (app_browser.cpp): страницы самого браузера для yvak://, история,
// закладки и цвета главной, чтобы панель окна была в одной гамме со страницей.
char* browserPage(const char* req, u64& len);   // req: "home?scene=zen", "logo"; heap::kfree
void  browserRemember(const char* url, const char* title);
bool  browserMarked(const char* url);
void  browserToggleMark(const char* url, const char* title);
void  browserHomeUrl(char* out, int cap);
struct BrowserPalette { u32 bg, card, ink, text, dim, accent, onAccent; };
BrowserPalette browserPalette();
// Программа Linux из папки приложения (.yapp с ключом linux= в app.ini): папка видна
// внутри корня Debian как /app, домашняя папка - как /media/home. x11 - через yx11.
bool launchLinuxApp(const char* appDir, const char* run, bool x11, const char* name, const char* icon = nullptr);
// Окно "Сочетания клавиш" (app_hotkeys.cpp).
Window* openHotkeyEditor();
// Пока редактор ждёт нажатия, глобальные сочетания не срабатывают.
void pauseHotkeys(bool on);
Window* launchTestTools(const char* arg);
void taskbarCreate();
// Телеграм живёт в трее: окно можно закрыть, а уведомления и значок останутся.
bool telegramInTray();
int  telegramUnread();
void telegramTrayClick();
void telegramQuit();
void desktopCreate();
void birthdayTick();
void desktopDamage(ui::Rect r);
void desktopRepaint();
int  taskbarHeight();
Window* taskbarWindow();
bool taskbarIconOf(Window* w, Rect& out);
enum TaskbarPart { TB_START, TB_APPS, TB_TRAY, TB_CLOCK };
bool taskbarPart(int part, Rect& out);
// Круг на обоях рядом с точкой, в общих координатах: туда встают круглые часы.
bool wallCircleAt(Point at, Rect& out);
void startMenuToggle(bool searchFocus = false);
void notifyInit();
void quickVolume();
// Экран выхода. selected: 0 блокировка, 1 перезагрузка, 2 выключение.
void logoutScreen(int selected);
void quickNetwork();
void quickBluetooth();                         // панель Bluetooth у значка (bluetooth_view.cpp)
void bluetoothTick();                          // новости: сообщения, что играет
__attribute__((weak)) Window* launchSms(const char* arg);
void quickCalendar();
void quickNotifications();
// История буфера обмена (cliphist.cpp): окно по Win+V, сбор скопированного, смена пользователя.
void clipHistoryInit();
void clipHistoryToggle();
// Имя файла с датой и временем: "Снимок 29-12-26 17.40.05".
void stampName(const char* prefix, char* name, int cap);

// Запись экрана в видео (screenrec.cpp). Пустая область - монитор под курсором.
bool recActive();
int  recSeconds();
void recStart(ui::Rect area);
void recStop();
void recToggle();
void recTick();

// Экранная лупа (magnifier.cpp).
bool magnifierOn();
void magnifierSet(bool on);
void magnifierStep(int dir);
// Обзор рабочих столов (overview.cpp).
void overviewToggle();
// Открытые окна после входа (restore.cpp).
void sessionRestore();
void sessionTick();
void sessionEnd();
void clipHistoryReset();
void volumeOsd();

void sessionStart();
bool sessionActive();
bool checkPassword(const char* p);
void passwordSum(char* out, int cap);     // хэш пароля вошедшего (lib/passhash), пусто - пароля нет
int passwordWait();                       // сколько секунд ждать после череды ошибок, 0 - можно
void setPasswordSum(const char* sum);     // готовая сумма lib/passhash.hpp
void presetApply();                       // предустановка администратора (preset_apply.cpp)
int presetBadLine();                      // строка с ошибкой в ней, 0 - ошибок нет
void applyOff();                          // настройка admin.off: выключенные возможности
void setPassword(const char* p);
bool passwordSet();
void initWallpaper();
void displayChanged();
void applyGraphicsMode();
void desktopOutputsChanged();
int  outputDiagonal(int output);
void setOutputDiagonal(int output, int tenths);
int  outputScalePercent(int output);
enum SecondMonitorState { SECOND_IDLE, SECOND_RUNNING, SECOND_DONE, SECOND_FAILED };
int  secondMonitorState();
void secondMonitorStart();
// Правила окон: применить при появлении и переключить из меню заголовка.
void windowRuleApply(Window* w);
bool windowRuleOnScreen(const Window* w);
bool windowRuleMaximized(const Window* w);
bool windowRuleOnDesk(const Window* w);
void windowRuleToggleScreen(const Window* w);
void windowRuleToggleMaximized(const Window* w);
void windowRuleToggleDesk(const Window* w);
int outputIdentity(const fb::Output& o);
void secondMonitorPoll();
// Возможности карты: курсор, переворот кадров, плоскости для видео. Ключи display.*.
void gpuFeatureSet(const char* key, bool on);
void gpuFeaturesApply();
const char* gpuCursorProblem();
// Мониторы на NVIDIA: сон DisplayPort (D3) и яркость по DDC/CI. Работают, если карта поднята.
void gpuMonitorsPower(bool on);
void gpuMonitorsBrightness(int percent);
const char* gpuCeProblem();
// Ждёт карту на заставке, один раз при загрузке. Возвращается и по таймауту.
void secondMonitorBoot();
void loadDisplayLayout();
void saveDisplayLayout();
// Видеорежим через загрузчик: пишется в limine.conf, после перезагрузки ждёт подтверждения.
bool tryBootMode(int w, int h);
void revertBootMode();
void checkBootMode();
const Surface* wallpaperSurface();
int  wallpaperLum(Rect r);                      // средняя яркость обоев под прямоугольником, 0..255

Window* openProcessWindow(int slot);

Window* scriptWindow();
void scriptWindowOpen(const char* title, int w, int h);

void terminalPump();
// Клавиша шеллу и тому, что он запустил (app_terminal.cpp). Текстовый режим ходит сюда же.
void terminalKey(const KeyEvent& e);

void setProgramOutput(void (*fn)(const char*, int));
void startScript(const char* src, int sink, void (*out)(const char*));
int  scriptSink();
void tasksTick();
void clockTick();
}

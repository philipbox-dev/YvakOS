// ЫвакОС - оконный менеджер и композитор.

#pragma once
#include "core.hpp"
#include "gfx.hpp"
#include "fn.hpp"
#include "warp.hpp"
#include "wmpolicy.hpp"
#include "../framebuffer.hpp"

namespace yvak::ui {
namespace closefx { struct State; }
enum CursorKind { CUR_ARROW, CUR_TEXT, CUR_HAND, CUR_EW, CUR_NS, CUR_NWSE, CUR_NESW, CUR_MOVE, CUR_COUNT };

enum MouseType { MOUSE_MOVE, MOUSE_DOWN, MOUSE_UP, MOUSE_WHEEL, MOUSE_LEAVE };
enum MouseButton { BTN_LEFT = 1, BTN_RIGHT = 2, BTN_MIDDLE = 4 };

struct MouseEvent {
    int type;
    int x, y;
    int button;
    int buttons;
    int wheel;
    int clicks;
    u8 mods;
};

struct KeyEvent {
    u32 cp;
    u16 key;
    u8 mods;
    bool down;
};

enum WinFlags : u32 {
    WF_DECOR     = 1 << 0,
    WF_RESIZE    = 1 << 1,
    WF_POPUP     = 1 << 2,
    WF_TOPMOST   = 1 << 3,
    WF_NOFOCUS   = 1 << 4,
    WF_NOTASKBAR = 1 << 5,
    WF_TRANSIENT = 1 << 6,
    WF_NOSHADOW  = 1 << 8,
    WF_NOMAX     = 1 << 9,
    WF_NOMIN     = 1 << 10,
    WF_SHELL     = 1 << 11,
    WF_MODAL     = 1 << 12,
    WF_TRANSPARENT = 1 << 13,
    WF_DESKTOP   = 1 << 14,
    WF_MENU      = 1 << 16,   // закрывается от любого клика мимо, в том числе по своему окну
    WF_BELOW     = 1 << 15,   // виджет из скрипта: над рабочим столом, под окнами
    WF_NOTIFY    = 1 << 17,   // всплывающее уведомление: выезжает сбоку, если так настроено
    WF_ABOVEALL  = 1 << 18,   // экранная клавиатура: выше даже окон поверх всех (экран входа)
};

constexpr u32 WF_NORMAL = WF_DECOR | WF_RESIZE;
constexpr u32 WF_DIALOG = WF_DECOR | WF_NOMAX | WF_NOMIN | WF_NOTASKBAR | WF_MODAL;

enum DropEffect { DROP_NONE = 0, DROP_MOVE, DROP_COPY, DROP_OPEN };
struct DragData {
    static constexpr int MAX = 32;
    int count = 0;
    char paths[MAX][200];
    char label[96];
    char icon[32];
    class Window* source = nullptr;
};

enum ScreenEdge { EDGE_BOTTOM = 0, EDGE_TOP = 1, EDGE_LEFT = 2, EDGE_RIGHT = 3 };

class Window {
public:
    Window(const char* title, int clientW, int clientH, u32 flags = WF_NORMAL);
    virtual ~Window();

    virtual void paint(Painter& p) { (void)p; }
    virtual void onMouse(const MouseEvent& e) { (void)e; }
    virtual bool onKey(const KeyEvent& e) { (void)e; return false; }
    // Мышь захвачена (wm::lockMouse): сдвиг в точках, кнопки BTN_*, колесо.
    virtual void onMouseMoved(int dx, int dy, int buttons, int dz) { (void)dx; (void)dy; (void)buttons; (void)dz; }
    virtual void onResize() {}
    // Вставить из буфера обмена, как по Ctrl+V. У терминалов это сочетание занято, у них своё.
    virtual void onPaste();
    virtual void onFocus(bool focused) { (void)focused; }
    virtual void onTimer() {}
    virtual bool onCloseRequest() { return true; }
    virtual int  cursorAt(int x, int y) { (void)x; (void)y; return CUR_ARROW; }
    virtual void onThemeChanged() {}
    // Что открыто в окне, чтобы вернуть после перезагрузки (desk/restore.cpp): i-й файл,
    // папка или адрес. Первый уходит программе при запуске, остальные в sessionOpen.
    virtual bool sessionItem(int i, char* out, int cap) { (void)i; (void)out; (void)cap; return false; }
    virtual int  sessionCurrent() { return 0; }
    virtual void sessionOpen(const char* item) { (void)item; }
    virtual void sessionSelect(int i) { (void)i; }      // всё открыто, показать вкладку i

    virtual int  onDragOver(int x, int y, const DragData& d) { (void)x; (void)y; (void)d; return DROP_NONE; }
    virtual void onDragLeave() {}
    virtual void onDrop(int x, int y, const DragData& d, int effect) { (void)x; (void)y; (void)d; (void)effect; }

    virtual Color background() const;

    void invalidate();
    void invalidate(Rect clientRect);
    void close();
    void destroy();
    void setTitle(const char* t);
    void setIcon(const char* name);
    void setTimer(int ms);
    void setClientSize(int w, int h);
    void setFrame(Rect r);
    void moveTo(int x, int y) { setFrame(Rect(x, y, frame.w, frame.h)); }
    void centerOn(const Window* over);
    void show();
    void hide();
    // Как layer-shell: окно объявляет край монитора и запас, рабочую область считает WM.
    // output -1 значит основной, какой бы экран им сейчас ни был.
    void setExclusive(int output, int edge, int size);
    bool focused() const;
    void requestFocus();

    Rect clientRect() const;
    int clientW() const { return clientRect().w; }
    int clientH() const { return clientRect().h; }
    Point toScreen(int cx, int cy) const;

    Rect frame;
    u32 flags;
    char title[96];
    char icon[32];
    Window* owner = nullptr;
    int minW = 220, minH = 140;
    // Под каким именем помнить место окна. Пусто - по заголовку (у браузера он свой у каждой страницы).
    const char* placeKey = nullptr;
    // Сплошной фон без фактуры темы (дерево, бумага, стекло): терминалы, холсты программ.
    // Под светлым текстом терминала бумажная фактура делала его нечитаемым.
    bool solidBg = false;
    int radius = 10;
    bool minimized = false, maximized = false, visible = true;
    bool dead = false;
    Rect restoreFrame;
    int snapped = 0;
    // Плиточная политика: окно в раскладке, его место в порядке плиток и где оно стояло
    // до плитки. floating - пользователь вынул окно из раскладки (Win+F).
    bool tiled = false, floating = false;
    u32 tileSeq = 0;
    Rect floatFrame;

    Surface surf;
    bool dirtyAll = true;
    static constexpr int MAX_DIRTY = 8;
    Rect dirty[MAX_DIRTY];
    int ndirty = 0;
    u32 themeGen = 0;
    int timerMs = 0;
    u64 nextTimer = 0;
    int hoverBtn = -1, pressBtn = -1;

    u64 animT0 = 0;
    int animKind = 0;
    u32 opacity = 255;
    int animDy = 0, animDx = 0;
    Rect animFrom;            // откуда растягивается при разворачивании
    Warp warp;                // строки на время лампы и приближения, иначе пусто
    bool warping = false;
    closefx::State* fx = nullptr;   // эффект закрытия (стекло, вода, бумага, взрыв)
    Rect fxBounds;                  // где он рисует сейчас, в точках экрана
    float fxTime = 0;               // секунды от начала эффекта
    int fadeMs = 0;           // своё растворение при открытии и закрытии: >0 мс, <0 мгновенно
    u64 lastFocusTick = 0;
    int workspace = 0;
    int exclusiveOutput = -1, exclusiveEdge = EDGE_BOTTOM, exclusiveSize = 0;
    bool parked = false;
    Rect homeFrame;     // где окно жило до того, как погас его монитор
    int appId = -1;
};

namespace wm {
void init();
void displayChanged();
int screenW();
int pixelScale();
// У мониторов разная плотность: то, что рисует в обои напрямую, должно это учитывать.
bool mixedDensity();
void paintWallpaperIn(Painter& p, const Rect& window);
int screenH();
Rect primaryArea();
Rect workArea();
// Рабочая область монитора под курсором.
Rect pointerArea();
// Весь монитор под точкой, вместе с панелью задач. Меню прижимаются к его краям.
Rect outputArea(int x, int y);
// Рабочая область экрана за вычетом его панели.
Rect outputWorkArea(int output);
Rect workAreaFor(const Window* w);

void add(Window* w, bool focus = true);
void focus(Window* w);
Window* focused();
// Было ли касание пальцем за последние ms миллисекунд.
bool touchRecent(u64 ms);
// Окно забирает касания в своей области себе (читает touch::pollContact): пальцы там
// не превращаются в мышь. nullptr - отпустить. Закрываясь, окно обязано отпустить.
void setTouchGrab(Window* w);
// Захват мыши для игр: указатель спрятан и стоит, окно получает сдвиги. Снимается сам:
// Esc, другое окно в фокусе, закрытие. nullptr - отпустить.
void lockMouse(Window* w);
Window* mouseLock();
Window* touchGrab();
// Поле ввода получило фокус: рабочий стол решает, выдвигать ли экранную клавиатуру.
using TextFocusHook = void (*)();
void setTextFocusHook(TextFocusHook h);
void textFocused();
Window* active();
void raise(Window* w);
void minimize(Window* w);
void restore(Window* w);
void toggleMaximize(Window* w);
void snap(Window* w, int side);
// Политика расстановки обычных окон (wmpolicy.hpp): плавающая, плитка, монокль, сетка.
void setPolicy(wmpolicy::Kind k);
wmpolicy::Kind policy();
void setPolicyParams(const wmpolicy::Params& p);
wmpolicy::Params policyParams();
void cyclePolicy();                // следующая раскладка по кругу
void toggleFloating(Window* w);    // вынуть окно из плитки или вернуть в неё
void promote(Window* w);           // сделать окно главным в плитке
Rect snapPreviewRect(Rect wa, int side);
void closeTransients(Window* except = nullptr);
void showDesktop();

int count();
Window* at(int i);

void damage(Rect r);
void damageAll();
u64  benchFrames(int frames);
// Куда ушло время последнего bench, в тактах TSC: ожидание показа прошлого кадра картой,
// сборка слоёв в задний буфер, вывод в видеопамять (вместе со вторым буфером при флипе).
struct BenchSplit { u64 wait = 0, compose = 0, output = 0; bool flip = false; fb::PresentStat outputs[fb::MAX_OUTPUTS]; };
BenchSplit benchSplit();
// Без теней, подложки и анимаций: для слабых машин.
void setLowPower(bool on);
bool lowPower();

// Виртуальные рабочие столы. Панели, сам стол и всплывающие окна видны на всех.
int  workspace();
int  workspaceCount();
void setWorkspaceCount(int count);
void setWorkspace(int index);
void moveToWorkspace(Window* w, int index);
bool onWorkspace(const Window* w);
void dropWorkspace(int index);         // убрать стол, его окна переезжают на соседний
bool alive(const Window* w);           // окно ещё на экране, указатель на него не протух
int  outputIndex(int x, int y);        // монитор под точкой, иначе главный
void paintWallpaper(Painter& p, int output, Rect to);
// Переносит окно на соседний монитор, сохраняя положение внутри экрана.
void moveToNextOutput(Window* w);
// Запомненное положение окон. Хранит настройки стол: у wm нет доступа к файлам.
// Переворот кадра по vblank. Откат на прежний вывод происходит сам, если карта промолчит.
void setVsync(bool on);
bool vsync();
void setHardwareCursor(bool on);
bool hardwareCursor();
void setVideoPlanes(bool on);
// Счётчик кадров в углу каждого экрана.
void setFpsCounter(bool on);

// Анимации как в настройках KDE. Скорость в процентах длительности, 0 значит мгновенно.
enum AnimOpen { ANIM_GLIDE, ANIM_FADE, ANIM_ZOOM, ANIM_NONE };
enum AnimMin { MIN_LAMP, MIN_ZOOM, MIN_FADE, MIN_NONE };
enum AnimDesk { DESK_SLIDE, DESK_FADE, DESK_NONE };
struct AnimConfig {
    int speed = 100;
    int open = ANIM_GLIDE, minimize = MIN_LAMP, desk = DESK_SLIDE;
    bool stretch = true, popupFade = true, popupSlide = true, notifySlide = true;
    int closeFx = 0;                // closefx::Kind или closefx::FX_RANDOM
};
void setAnimConfig(const AnimConfig& c);
const AnimConfig& animConfig();
// Эффект закрытия начался: рабочий стол играет его звук.
void setCloseFxHook(void (*hook)(int kind));
// Куда сворачивается окно: значок на панели задач. Нет значка, значит лампа станет растворением.
void setMinimizeTarget(Fn<bool(Window*, Rect&)> find);
// Сколько миллисекунд займёт анимация длиной base при текущей скорости.
int animMs(int base);
// Сколько прошло с последнего движения мыши или клавиши: для автоблокировки.
u32 keyPresses();
u64 idleMs();
void setCursorStyle(bool dark, int size);
// След за курсором (trail.hpp): 0 нет, дальше точки, комета, искры, радуга.
void setCursorTrail(int style);
int  cursorTrail();
// Отклик запуска (launchfx.hpp): иконка прыгает у курсора, пока программа не открыла окно.
// Пустое имя или stop - убрать. Сама пропадает через launchfx::TIMEOUT_MS.
void startLaunchFeedback(const char* icon);
// Для сторожа стола: идёт ли цикл интерфейса и выходят ли кадры.
struct StallProbe { u64 beat, flushes; int thread; bool damagePending, frameReady; };
void stallProbe(StallProbe& p);
void stopLaunchFeedback();
// Убрать окна с глаз на время правки стола и вернуть именно их.
void parkWindows(bool park);
bool videoPlaneActive();
// Кадр видео окна. true: ушёл на плоскость карты, перерисовывать окно не надо.
bool presentVideo(Window* w, const Surface& frame, Rect clientArea);
// Поверх кадра надо рисовать (субтитры): убрать его с плоскости видеокарты.
void dropVideo(Window* w);
// Правило окна применяется один раз, когда окно появилось.
void setRuleHook(Fn<void(Window*)> apply);
void setPlacementHooks(Fn<bool(const char*, Rect&)> recall, Fn<void(const char*, Rect)> remember);

void setBackground(Surface* wall);
// Подложка окон из темы, nullptr снимает.
void setMaterial(Surface* mat);

void step();
// Останавливает отрисовку: нужно, когда поверх всего рисуют напрямую.
void setFrozen(bool on);
// Для снимка без курсора: он нарисован прямо в заднем буфере.
void setCursorHidden(bool on);

void setKeyHook(Fn<bool(const KeyEvent&)> hook);

// Win+щелчок левой в любом месте экрана. true - щелчок съеден.
void setSuperClickHook(bool (*hook)(int x, int y));
void setDesktopHook(Fn<void(const MouseEvent&)> hook);
// Правая кнопка по заголовку окна.
void setTitleMenuHook(Fn<void(Window*, int, int)> hook);

void setChangeHook(Fn<void()> hook);

Point cursorPos();
// Ввод с телефона (desk/connect.cpp). Зовёт поток интерфейса.
void pointerInput(int x, int y, int buttons, int wheel);
void keyInput(const KeyEvent& e);
u32 flushes();                       // растёт с каждым выведенным кадром
int   mouseButtons();       // какие кнопки зажаты сейчас
void setCursorOverride(int kind);
void refreshCursor(Window* w);      // окно сменило cursorAt без движения мыши

void beginDrag(const DragData& d);
bool dragActive();
u8 heldMods();
u64 nowMs();
int fps();
// Раз в несколько секунд писать в журнал, на что уходит время кадра.
void setPerfLog(bool on);
// Кто исполняет список слоёв кадра. Пока только процессор, карточный бэкенд появится на Г3.
const char* backendName();
bool inputGrab();

bool screenshot(Surface& out);
// Готовый кадр куском r (логические точки) в пикселях монитора: для лупы и записи экрана.
bool copyRegion(Rect r, Surface& out);
}
}

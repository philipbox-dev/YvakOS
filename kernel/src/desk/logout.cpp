// ЫвакОС - экран выхода: размытый рабочий стол, профиль, обратный отсчёт и две
// круглые кнопки. Держу его отдельно от меню, чтобы случайный клик в Пуске не
// выключал ноутбук сразу, а ушедший от компьютера человек всё равно его выключил.
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/image.hpp"
#include "../framebuffer.hpp"

namespace yvak::desk {
namespace {
constexpr int COUNTDOWN_SEC = 30;
constexpr int CELL = 190, DISC = 76, ICON = 32, AVATAR_R = 62, DIM = 150;
constexpr int BLUR_DOWN = 6, BLUR_RADIUS = 7;
// Пуск гаснет 110 мс. Снимаю экран чуть позже, иначе меню попадает в размытие
// мутным пятном ровно там, откуда человек только что нажал кнопку.
constexpr int CAPTURE_DELAY_MS = 140;
constexpr int LOGOUT_FADE_MS = 260;

// Ctrl+Alt+Del открывает ту же панель, но вместо отсчёта даёт выбор, как в Windows.
// Кнопка питания: всё меню сразу, выбрано "Выключить" и на нём идёт отсчёт.
enum Mode { MODE_SHUTDOWN, MODE_RESTART, MODE_MENU, MODE_POWER };
enum Action { ACT_SHUTDOWN, ACT_RESTART, ACT_LOCK, ACT_LOGOUT, ACT_TASKS, ACT_SLEEP, ACT_CANCEL };
struct Choice { Action act; const char* icon; const char* label; };
const Choice SHUTDOWN_CHOICES[] = { { ACT_SHUTDOWN, "power", "Выключить сейчас" }, { ACT_CANCEL, "x", "Отмена" } };
const Choice RESTART_CHOICES[] = { { ACT_RESTART, "rotate-ccw", "Перезагрузить сейчас" }, { ACT_CANCEL, "x", "Отмена" } };
const Choice MENU_CHOICES[] = {
    { ACT_LOCK, "lock", "Заблокировать" }, { ACT_LOGOUT, "log-out", "Выйти" }, { ACT_TASKS, "activity", "Диспетчер задач" },
    { ACT_SLEEP, "moon", "Сон" },
    { ACT_RESTART, "rotate-ccw", "Перезагрузить" }, { ACT_SHUTDOWN, "power", "Выключить" }, { ACT_CANCEL, "x", "Отмена" },
};

const char* secondsWord(int n) {
    int tens = n % 100, ones = n % 10;
    if (tens >= 11 && tens <= 14) return "секунд";
    if (ones == 1) return "секунду";
    if (ones >= 2 && ones <= 4) return "секунды";
    return "секунд";
}

int putText(char* out, int at, int cap, const char* s) {
    while (*s && at < cap - 1) out[at++] = *s++;
    out[at] = 0;
    return at;
}

int putNumber(char* out, int at, int cap, int n) {
    if (n >= 10) at = putNumber(out, at, cap, n / 10);
    char digit[2] = { (char)('0' + n % 10), 0 };
    return putText(out, at, cap, digit);
}

// Окно на каждый экран. Одно на весь холст при мониторах разной плотности выходило размером
// с сотню мегабайт, памяти не хватало, и экран выключения оставался прозрачным.
class LogoutScreen;
constexpr int MAX_SCREENS = fb::MAX_OUTPUTS;
LogoutScreen* g_screens[MAX_SCREENS] = {};
int g_sel = 0, g_left = COUNTDOWN_SEC, g_mode = MODE_SHUTDOWN;

bool fullMenu() { return g_mode == MODE_MENU || g_mode == MODE_POWER; }
int choiceCount() { return fullMenu() ? (int)(sizeof MENU_CHOICES / sizeof MENU_CHOICES[0]) : 2; }
int shutdownIndex() {
    for (int i = 0; i < (int)(sizeof MENU_CHOICES / sizeof MENU_CHOICES[0]); ++i)
        if (MENU_CHOICES[i].act == ACT_SHUTDOWN) return i;
    return 0;
}
const Choice& choice(int i) {
    if (fullMenu()) return MENU_CHOICES[i];
    return g_mode == MODE_RESTART ? RESTART_CHOICES[i] : SHUTDOWN_CHOICES[i];
}

class LogoutScreen : public Window {
public:
    bool lead;
    int density;
    bool captured = false;
    Surface backdrop;

    LogoutScreen(Rect area, int density_, bool lead_)
        : Window("", area.w, area.h, WF_POPUP | WF_TOPMOST | WF_NOTASKBAR), lead(lead_), density(density_) {
        frame = area;
        visible = false;
        radius = 0;
        if (lead) setTimer(CAPTURE_DELAY_MS);
    }
    ~LogoutScreen() override {
        backdrop.release();
        for (LogoutScreen*& s : g_screens) if (s == this) s = nullptr;
    }

    void capture(const Surface& shot) {
        Surface view = shot;
        view.px = const_cast<u32*>(shot.row(frame.y)) + frame.x;
        view.w = frame.w;
        view.h = frame.h;
        view.owned = false;
        // Подложка в масштабе экрана, иначе каждая секунда отсчёта растягивала бы её заново.
        backdrop.scale = density;
        if (backdrop.alloc(frame.w * density, frame.h * density))
            blurInto(view, backdrop, BLUR_DOWN * density, BLUR_RADIUS);
    }

    void onTimer() override {
        if (!captured) {
            captured = true;
            setTimer(1000);
            Surface shot;
            bool have = wm::screenshot(shot);
            for (LogoutScreen* s : g_screens) {
                if (!s) continue;
                if (have) s->capture(shot);
                // Экран выключения проявляется, как в KDE; выключено в настройках, значит сразу.
                int fade = cfgInt("anim.logout", 1) ? wm::animMs(LOGOUT_FADE_MS) : 0;
                s->fadeMs = fade > 0 ? fade : -1;
                s->show();
            }
            if (have) shot.release();
            requestFocus();
            return;
        }
        if (g_mode == MODE_MENU) return;
        if (--g_left <= 0) { pick(g_mode == MODE_POWER ? shutdownIndex() : 0); return; }
        for (LogoutScreen* s : g_screens) if (s) s->invalidate();
    }

    Rect area() const { return Rect(0, 0, frame.w, frame.h); }

    Rect cell(int i) const {
        Rect a = area();
        // Семь кнопок по 190 точек не влезают в 1024 (M6400): ужимаем по экрану.
        int cw = imin(CELL, (a.w - 32) / choiceCount());
        int x = a.x + (a.w - cw * choiceCount()) / 2, y = a.y + a.h / 2 + 70;
        return Rect(x + i * cw, y, cw, DISC + 44);
    }

    void countdownText(char* out, int cap) const {
        if (g_mode == MODE_MENU) { putText(out, 0, cap, "Что сделать?"); return; }
        int at = putText(out, 0, cap, g_mode == MODE_RESTART ? "Перезагрузка через " : "Выключение через ");
        if (g_mode == MODE_POWER) at = putText(out, 0, cap, "Нажата кнопка питания. Выключение через ");
        at = putNumber(out, at, cap, g_left);
        at = putText(out, at, cap, " ");
        putText(out, at, cap, secondsWord(g_left));
    }

    void button(Painter& p, int i, const char* icon, const char* label, Color white) {
        Rect c = cell(i);
        // Отсчёт прямо на кнопке "Выключить": видно, что случится, если ничего не трогать.
        char withLeft[48];
        if (g_mode == MODE_POWER && choice(i).act == ACT_SHUTDOWN) {
            int at = putText(withLeft, 0, sizeof withLeft, label);
            at = putText(withLeft, at, sizeof withLeft, " (");
            at = putNumber(withLeft, at, sizeof withLeft, g_left);
            putText(withLeft, at, sizeof withLeft, ")");
            label = withLeft;
        }
        Rect d(c.x + (c.w - DISC) / 2, c.y, DISC, DISC);
        p.fillRound(d, DISC / 2.0f, withAlpha(white, i == g_sel ? 46 : 22));
        if (i == g_sel) p.strokeRound(d, DISC / 2.0f, 2, theme().accent);
        p.iconCentered(icon, ICON, d, white);
        p.textIn(Rect(c.x, d.bottom() + 10, c.w, 28), label, fonts().body, white, AL_CENTER | AL_VCENTER);
    }

    void paint(Painter& p) override {
        Rect all(0, 0, frame.w, frame.h);
        if (backdrop.px) p.blit(backdrop, 0, 0);
        else wm::paintWallpaperIn(p, frame);
        p.fill(all, withAlpha(rgb(0x0A0C10), DIM));

        paintPanel(p, area(), rgb(0xFFFFFF));
    }

    void paintPanel(Painter& p, const Rect& a, Color white) {
        int cy = a.y + a.h / 2 - 120;
        drawUserAvatar(p, a.x + a.w / 2, cy, AVATAR_R);
        p.textIn(Rect(a.x, cy + AVATAR_R + 14, a.w, 36), userName(), fonts().title, white, AL_CENTER | AL_VCENTER);
        char line[96];
        countdownText(line, sizeof line);
        p.textIn(Rect(a.x, cy + AVATAR_R + 54, a.w, 28), line, fonts().body, withAlpha(white, 200), AL_CENTER | AL_VCENTER);
        for (int i = 0; i < choiceCount(); ++i) button(p, i, choice(i).icon, choice(i).label, white);
    }

    static void closeAll() {
        for (LogoutScreen* s : g_screens) if (s) s->destroy();
    }

    void pick(int i) {
        Action act = choice(i).act;
        closeAll();
        if (act == ACT_SHUTDOWN) shutdown();
        else if (act == ACT_RESTART) reboot();
        else if (act == ACT_LOCK) lock();
        else if (act == ACT_LOGOUT) logoutUser();
        else if (act == ACT_TASKS) launch("taskmgr");
        else if (act == ACT_SLEEP) sleepNow();
    }

    void onMouse(const MouseEvent& e) override {
        int h = -1;
        for (int i = 0; i < choiceCount(); ++i) if (cell(i).contains(e.x, e.y)) h = i;
        if (e.type == MOUSE_MOVE && h >= 0 && h != g_sel) {
            g_sel = h;
            for (LogoutScreen* s : g_screens) if (s) s->invalidate();
        }
        if (e.type == MOUSE_UP && e.button == BTN_LEFT) { if (h >= 0) pick(h); else closeAll(); }
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return true;
        using namespace keyboard;
        if (e.key == K_ESC) closeAll();
        else if (e.key == K_ENTER) pick(g_sel);
        else if (e.key == K_LEFT || e.key == K_RIGHT || e.key == K_TAB) {
            int n = choiceCount();
            g_sel = (g_sel + (e.key == K_LEFT ? n - 1 : 1)) % n;
            for (LogoutScreen* s : g_screens) if (s) s->invalidate();
        }
        return true;
    }
};
}

// selected: 1 - перезагрузка, -1 - меню Ctrl+Alt+Del, 2 - кнопка питания (меню с
// выбранным выключением и отсчётом), всё остальное - выключение.
void logoutScreen(int selected) {
    for (LogoutScreen* s : g_screens) if (s) return;
    wm::closeTransients();
    g_mode = selected < 0 ? MODE_MENU : selected == 1 ? MODE_RESTART : selected == 2 ? MODE_POWER : MODE_SHUTDOWN;
    g_sel = g_mode == MODE_POWER ? shutdownIndex() : 0;
    g_left = COUNTDOWN_SEC;
    int primary = fb::primaryOutput(), made = 0;
    Rect used[MAX_SCREENS];
    // Первым основной экран: он получает клавиатуру и ведёт отсчёт.
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < fb::outputCount() && made < MAX_SCREENS; ++i) {
            const fb::Output* o = fb::output(i);
            if (!o->config.enabled || (i == primary) != (pass == 0)) continue;
            Rect r(o->config.x, o->config.y, o->config.width, o->config.height);
            bool repeat = false;
            for (int j = 0; j < made; ++j) if (used[j] == r) repeat = true;
            if (repeat) continue;
            used[made] = r;
            g_screens[made] = new LogoutScreen(r, imax(1, fb::outputPixels(i).k), made == 0);
            wm::add(g_screens[made], made == 0);
            ++made;
        }
    }
    if (!made) {
        g_screens[0] = new LogoutScreen(wm::primaryArea(), wm::pixelScale(), true);
        wm::add(g_screens[0], true);
    }
}
}

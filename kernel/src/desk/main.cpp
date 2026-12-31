// ЫвакОС - рабочий стол: запуск, главный цикл, сочетания клавиш, питание.
#include "safe.hpp"
#include "versions.hpp"
#include "backups.hpp"
#include "ownfonts.hpp"
#include "printing.hpp"
#include "../lib/klog.hpp"
#include "winter_desk.hpp"
#include "../ui/winter.hpp"
#include "../drivers/camera.hpp"
#include "../drivers/hwinfo.hpp"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../net/bt/service.hpp"
#include "../net/net.hpp"
#include "../profile.hpp"
#include "../lib/bootwatch.hpp"
#include "../lib/stallwatch.hpp"
#include "../lx/lx.hpp"
#include "settings_pages.hpp"
#include "settings_keys.hpp"
#include "applist.hpp"
#include "newyear.hpp"
#include "network.hpp"
#include "connect.hpp"
#include "ssh_client.hpp"
#include "sshd.hpp"
#include "../js/app.hpp"
#include "themes.hpp"
#include "fileutil.hpp"
#include "../ui/icons.hpp"
#include "../ui/image.hpp"
#include "../apps/shell.hpp"
#include "../apps/term.hpp"
#include "../apps/process.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/mouse.hpp"
#include "../framebuffer.hpp"
#include "../drivers/backlight.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/board.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"
#include "boot_menu.hpp"
#include "edition.hpp"
#include "../ui/appguard.hpp"
#include "api.hpp"
#include "../drivers/blk.hpp"
#include "../fs/mount.hpp"
#include "../drivers/rtc.hpp"
#include "../audio/audio.hpp"
#include "../audio/gain.hpp"
#include "../lang/script.hpp"
#include "../syscall.hpp"
#include "../power.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../gui/gui.hpp"
#include "../lib/string.h"
#include "../ui/splash.hpp"
#include "scene.hpp"
#include "player.hpp"
#include "../acpi/acpi.hpp"
#include "hotkeys.hpp"
#include "panel.hpp"
#include "../lang/python.hpp"
#include "../net/wifi.hpp"
#include "../net/tls.hpp"
#include "../net/ntp.hpp"
#include "../fs/journal.hpp"

namespace yvak::desk {
void profileFirstBoot();
void textModeStart();
void textModeTick();
bool textModeLoggedIn();
bool profileDesktop();
void profileAfterDesktop();
void profileAutostart();
void notifyTick();
void lxWindowsTick();

namespace {
bool g_superAlone = false;
bool g_hotkeysPaused = false;
bool g_wasRunning[process::MAX];

class Switcher : public Window {
public:
    Window* list[24];
    Surface thumb[24];
    int n = 0, sel = 0;
    // У скинов вместо значков живые уменьшенные окна.
    static int cellW() { return theme().skin ? 216 : 150; }
    static int cellH() { return theme().skin ? 172 : 140; }
    ~Switcher() override { for (Surface& s : thumb) s.release(); }
    Switcher() : Window("", 200, 160, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR) {
        for (int i = 0; i < wm::count() && n < 24; ++i) {
            Window* w = wm::at(i);
            if (w->dead || (w->flags & (WF_NOTASKBAR | WF_POPUP | WF_SHELL)) || !wm::onWorkspace(w)) continue;
            list[n++] = w;
        }
        for (int i = 1; i < n; ++i) {
            Window* t = list[i]; int j = i - 1;
            while (j >= 0 && list[j]->lastFocusTick < t->lastFocusTick) { list[j + 1] = list[j]; --j; }
            list[j + 1] = t;
        }
        int cell = cellW();
        for (int i = 0; theme().skin && i < n; ++i) windowThumb(list[i], thumb[i], 184, 112);
        Rect screen = wm::primaryArea();
        int cols = imin(n, imax(1, (screen.w - 120) / cell));
        int rows = (n + cols - 1) / imax(1, cols);
        frame = Rect(0, 0, imax(1, cols) * cell + 40, rows * cellH() + 40);
        frame.x = screen.x + (screen.w - frame.w) / 2;
        frame.y = screen.y + (screen.h - frame.h) / 2 - 40;
        radius = RADIUS_L;
        sel = n > 1 ? 1 : 0;
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        int cell = cellW();
        int cols = imax(1, (frame.w - 40) / cell);
        for (int i = 0; t.skin && i < n; ++i) {
            Rect r(20 + (i % cols) * cell + 5, 20 + (i / cols) * cellH() + 5, cell - 10, cellH() - 10);
            if (i == sel) skin::row(p, r, { true, false, false, true, true });
            Rect box(r.x + 11, r.y + 10, 184, 112);
            const char* ic = list[i]->icon[0] ? list[i]->icon : "app-program";
            if (thumb[i].px) {
                Rect at(box.x + (box.w - thumb[i].w) / 2, box.y + (box.h - thumb[i].h) / 2, thumb[i].w, thumb[i].h);
                p.shadow(at, 4, 8, rgba(0x000814, 110), 2);
                p.blitScaled(thumb[i], at);
                p.icon(ic, 32, at.right() - 24, at.bottom() - 24);
            } else p.icon(ic, 64, box.x + 60, box.y + 24);
            p.textIn(Rect(r.x + 8, r.bottom() - 34, r.w - 16, 28), list[i]->title, fonts().bodyMed, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
        for (int i = 0; !t.skin && i < n; ++i) {
            Rect r(20 + (i % cols) * cell + 6, 20 + (i / cols) * 140 + 6, cell - 12, 128);
            if (i == sel) {
                p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, t.accent);
                p.strokeRound(r, RADIUS_S, 2, t.ink);
            }
            p.icon(list[i]->icon[0] ? list[i]->icon : "app-program", 64, r.x + (r.w - 64) / 2, r.y + 14);
            p.textIn(Rect(r.x + 6, r.y + 88, r.w - 12, 32), list[i]->title, fonts().bold, i == sel ? t.onAccent : t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
    }
    void step(int d) { if (n) { sel = (sel + d + n) % n; invalidate(); } }
    void commit() { if (sel >= 0 && sel < n && !list[sel]->dead) { wm::restore(list[sel]); wm::focus(list[sel]); } destroy(); }
};
Switcher* g_switch = nullptr;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

// Играет телефон через Bluetooth: кнопки плеера управляют им.
bool phoneKey(unsigned key) {
    namespace bts = net::bt::service; namespace rc = net::bt::avrcp;
    bts::Media m;
    bts::media(m);
    return m.controls && bts::press(key == keyboard::K_NEXT ? rc::NEXT : key == keyboard::K_PREV ? rc::PREV : m.playing ? rc::PAUSE : rc::PLAY);
}

// Отдельные кнопки громкости и проигрывания на корпусе. Работают всегда, в том
// числе на экране входа, поэтому стоят до проверки сессии.
bool mediaKey(const KeyEvent& e) {
    using namespace keyboard;
    if (e.key == K_CALC) { if (e.down) deskapi::launch("calc"); return true; }
    if (e.key != K_VOLUP && e.key != K_VOLDOWN && e.key != K_MUTE &&
        e.key != K_PLAY && e.key != K_STOPMEDIA && e.key != K_NEXT && e.key != K_PREV) return false;
    // Кнопки на корпусе дают автоповтор: одно нажатие приходит шесть раз.
    // Пока кнопку держат, громкость двигаем не чаще раза в 400 мс, а мьют не повторяем вовсе.
    static unsigned held = 0;
    static u64 lastMs = 0;
    if (!e.down) { if (e.key == held) held = 0; return true; }
    u64 now = wm::nowMs();
    if (e.key == held) {
        if (e.key == K_MUTE || e.key == K_PLAY || e.key == K_STOPMEDIA ||
            e.key == K_NEXT || e.key == K_PREV) return true;
        if (now - lastMs < 400) return true;
    }
    held = e.key;
    lastMs = now;
    switch (e.key) {
        case K_VOLUP:
        case K_VOLDOWN: {
            changeVolume(e.key == K_VOLUP ? 5 : -5);
            // Щелчок уже на новой громкости, чтобы её было слышно (как в macOS).
            // Выключается настройкой snd.volClick=0.
            if (!audio::muted() && cfgInt("snd.volClick", 1)) audio::play(audio::SND_CLICK);
            break;
        }
        case K_MUTE: audio::setMuted(!audio::muted()); saveVolume(); break;
        case K_PLAY: if (player::active()) player::pause(!player::paused()); else phoneKey(e.key); break;
        case K_STOPMEDIA: player::stop(); break;
        case K_NEXT: if (player::active() || !phoneKey(e.key)) player::step(1); break;
        case K_PREV: if (player::active() || !phoneKey(e.key)) player::step(-1); break;
        default: break;
    }
    if (e.key == K_VOLUP || e.key == K_VOLDOWN || e.key == K_MUTE) volumeOsd();
    return true;
}

// Ctrl+Win+стрелки как в Plasma. С Shift окно едет вместе со столом.
void switchWorkspace(int step, bool takeWindow) {
    int count = wm::workspaceCount(), next = (wm::workspace() + step + count) % count;
    if (takeWindow) wm::moveToWorkspace(wm::active(), next);
    wm::setWorkspace(next);
    char text[32] = "Рабочий стол ";
    int at = (int)strlen(text);
    text[at] = (char)('1' + next);
    text[at + 1] = 0;
    notifyQuiet(text, nullptr, "monitor");
}


// Выполнить действие из таблицы сочетаний.
static void runHotkeyAction(const char* id) {
    auto is = [id](const char* x) { return !strcmp(id, x); };
    if (is("terminal") || is("run")) launch("terminal");
    else if (is("files")) launch("files");
    else if (is("settings")) launch("settings");
    else if (is("search")) startMenuToggle(true);
    else if (is("notifications")) quickNotifications();
    else if (is("desktop")) wm::showDesktop();
    else if (is("cliphist")) clipHistoryToggle();
    else if (is("overview")) overviewToggle();
    else if (is("zoomin")) magnifierStep(1);
    else if (is("zoomout")) magnifierStep(-1);
    else if (is("dnd")) {
        bool on = !cfgInt("notify.dnd", 0);
        if (!on) setCfgInt("notify.dnd", 0);
        notifyUrgent("Не беспокоить", on ? "Включено: уведомления копятся молча." : "Выключено.", on ? "bell-off" : "bell", N_INFO);
        if (on) setCfgInt("notify.dnd", 1);
        taskbarChanged();
    }
    else if (is("lock")) lock();
    else if (is("layout")) keyboard::toggleLayout();
    else if (is("taskmgr")) launch("taskmgr");
    else if (is("wm.policy")) {
        wm::cyclePolicy();
        setCfgInt("wm.policy", wm::policy());
        notifyQuiet("Раскладка окон", wmpolicy::title(wm::policy()), "layout-grid");
    }
    else if (is("wm.float")) wm::toggleFloating(wm::active());
    else if (is("wm.master")) wm::promote(wm::active());
    else if (is("power")) logoutScreen(-1);
    else if (is("shot.region")) shotCapture(SHOT_REGION);
    else if (is("shot.full")) shotCapture(SHOT_FULL);
    else if (is("shot.window")) shotCapture(SHOT_WINDOW);
    else if (is("rec")) recToggle();
    else launch(id);   // остальные действия называются как приложения
}

// Сочетание из настроек, а если его там нет, то по умолчанию.
static bool runHotkey(u16 key, u8 mods) {
    if (g_hotkeysPaused) return false;
    for (int i = 0; i < hotkeys::actionCount(); ++i) {
        const hotkeys::Action& a = hotkeys::actionAt(i);
        char ck[48] = "keys.";
        int k = 5;
        for (const char* c = a.id; *c && k < 47; ++c) ck[k++] = *c;
        ck[k] = 0;
        hotkeys::Combo c[hotkeys::MAX_PER_ACTION];
        int n = hotkeys::parseList(cfg(ck, a.defaults), c);
        for (int j = 0; j < n; ++j) if (hotkeys::matches(c[j], key, mods)) { runHotkeyAction(a.id); return true; }
    }
    return false;
}

bool globalKey(const KeyEvent& e) {
    using namespace keyboard;
    if (mediaKey(e)) return true;
    if (sessionActive()) {
        return false;
    }
    bool ctrl = e.mods & M_CTRL, alt = e.mods & M_ALT, shift = e.mods & M_SHIFT, super = e.mods & M_SUPER;

    if (e.key == K_SUPER) {
        if (!e.down && flipOpen()) { g_superAlone = false; flipCommit(); return true; }
        if (e.down) g_superAlone = true;
        // На Табло (киоск) Win ничего не открывает: Пуск только кнопкой на панели,
        // чтобы случайное нажатие не закрывало часы меню.
        else if (g_superAlone) { g_superAlone = false; if (profile::info().shell != profile::SHELL_HOME) startMenuToggle(); }
        return true;
    }
    if (e.down) g_superAlone = false;

    if (e.key == K_ALT && !e.down && alive(g_switch)) { g_switch->commit(); g_switch = nullptr; return true; }
    if (e.down && alt && e.key == K_TAB) {
        if (!alive(g_switch)) { g_switch = new Switcher(); if (g_switch->n == 0) { delete g_switch; g_switch = nullptr; return true; } wm::add(g_switch, false); }
        else g_switch->step(shift ? -1 : 1);
        return true;
    }
    // Win+Tab: окна стопкой в глубину. Листается, пока держат Win.
    if (e.key == K_TAB && super) { if (e.down) flipStep(shift ? -1 : 1); return true; }
    if (flipOpen() && e.down) {
        if (e.key == K_ESC) { flipCancel(); return true; }
        if (e.key == K_LEFT || e.key == K_UP) { flipStep(-1); return true; }
        if (e.key == K_RIGHT || e.key == K_DOWN) { flipStep(1); return true; }
        if (e.key == K_ENTER) { flipCommit(); return true; }
    }
    if (alive(g_switch) && e.down) {
        if (e.key == K_ESC) { g_switch->destroy(); g_switch = nullptr; return true; }
        if (e.key == K_LEFT) { g_switch->step(-1); return true; }
        if (e.key == K_RIGHT) { g_switch->step(1); return true; }
        if (e.key == K_ENTER) { g_switch->commit(); g_switch = nullptr; return true; }
    }
    if (!e.down) return false;
    if (js::deskHotkey(e)) return true;
    if (alt && e.key == K_F4) {
        Window* f = wm::focused();
        if (f && !(f->flags & WF_SHELL)) f->close();
        else { Rect a = wm::primaryArea(); powerMenu(a.x + a.w / 2 - 110, a.y + a.h / 2 - 80); }
        return true;
    }
    // Переназначаемые сочетания (hotkeys.cpp, свои лежат в keys.<действие>).
    if (runHotkey(e.key, e.mods)) return true;
    if (super) {
        Window* f = wm::active();
        switch (e.key) {
            case K_UP: if (f) { if (f->maximized) return true; wm::toggleMaximize(f); } return true;
            case K_DOWN: if (f) { if (f->maximized || f->snapped) wm::snap(f, 0); else wm::minimize(f); } return true;
            case K_LEFT:
                if (ctrl) { switchWorkspace(-1, shift); return true; }
                if (shift) { wm::moveToNextOutput(f); return true; }
                if (f) wm::snap(f, f->snapped == 1 ? 0 : -1);
                return true;
            case K_RIGHT:
                if (ctrl) { switchWorkspace(1, shift); return true; }
                if (shift) { wm::moveToNextOutput(f); return true; }
                if (f) wm::snap(f, f->snapped == -1 ? 0 : 1);
                return true;
            default: break;
        }
        if (e.key >= '1' && e.key <= '9') {
            int i = e.key - '1';
            if (i < pinnedCount()) launch(pinnedAt(i));
            return true;
        }
    }
    return false;
}

void desktopClick(const MouseEvent& e) {
    if (e.button == BTN_RIGHT) {
        static const MenuItem mi[] = {
            { "Открыть терминал", "terminal", "Ctrl+Alt+T", 1, false, false },
            { "Открыть Файлы", "folder", "Win+E", 2, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Сменить обои", "image", nullptr, 3, false, false },
            { "Настройки", "settings", "Win+I", 4, false, false },
            { "Снимок экрана", "monitor", "PrtSc", 5, false, false },
        };
        showMenu(nullptr, e.x, e.y, mi, 6, [](int id) {
            if (id == 1) launch("terminal");
            else if (id == 2) launch("files");
            else if (id == 3) setWallpaper((wallpaperCurrent() + 1) % wallpaperCount());
            else if (id == 4) launch("settings", "personal");
            else if (id == 5) screenshot();
        });
    }
}

// Программа кольца 3 просит открыть приложение. Аргумент только тем, кто открывает им
// файл или адрес: терминалу он уходил как команда оболочки, и программа выполняла что угодно.
const char* programLaunchArg(const char* id, const char* arg) {
    static const char* const WITH_ARG[] = { "files", "notepad", "text", "docs", "browser", "classic",
                                            "photos", "video", "audias", "paint" };
    if (!arg || !arg[0]) return nullptr;
    for (const char* ok : WITH_ARG) if (!strcmp(ok, id)) return arg;
    return nullptr;
}

void pumpPrograms() {
    for (int s = 0; s < process::MAX; ++s) {
        bool r = process::slotRunning(s);
        if (r && !g_wasRunning[s]) openProcessWindow(s);
        g_wasRunning[s] = r;
    }
    // Просьбы программ кольца 3 (уведомление, запуск, буфер обмена).
    process::DeskReq q;
    for (int guard = 0; guard < 8 && process::takeDeskReq(q); ++guard) {
        if (q.kind == process::REQ_NOTIFY) notify(q.a, q.b, "info", N_INFO);
        else if (q.kind == process::REQ_LAUNCH) deskapi::launch(q.a, programLaunchArg(q.a, q.b));
        else if (q.kind == process::REQ_CLIP_SET) ui::clipboard::set(q.b, q.blen);
    }
    // Копия буфера обмена для программ (до 4 КБ, дёшево делать каждый проход).
    process::clipSnapshot(ui::clipboard::get(), ui::clipboard::length());
}

// Имя USB-звука похоже на микрофон: Microphone, Mic, микрофон (без учёта регистра латиницы).
bool looksLikeMic(const char* n) {
    for (const char* p = n; p && *p; ++p) {
        auto lc = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
        if (lc(p[0]) == 'm' && lc(p[1]) == 'i' && lc(p[2]) == 'c' && (!p[3] || p[3] == ' ' || lc(p[3]) == 'r')) return true;
        if (!strncmp(p, "микрофон", 16) || !strncmp(p, "Микрофон", 16)) return true;
    }
    return false;
}

// Батарея и крышка (acpi/): панель, предупреждения о заряде, звук при закрытой крышке.
void pumpAcpi() {
    static bool batWas = false;
    static u64 lastPaint = 0;
    static int warned = 100;           // последний порог, о котором сказали (10, 5)
    static u32 lidGen = 0;
    static bool lidMuted = false, lidPaused = false;
    acpi::Battery b;
    bool have = acpi::battery(b);
    Window* bar = taskbarWindow();
    u64 now = wm::nowMs();
    if (have != batWas) { batWas = have; if (bar) { bar->onResize(); bar->invalidate(); } }
    if (have && bar && now - lastPaint >= 10000) { lastPaint = now; bar->invalidate(); }
    if (have && b.percent >= 0) {
        bool draining = b.discharging && acpi::acPower() != 1;
        if (!draining || b.percent > 15) warned = 100;
        int level = b.percent <= 5 ? 5 : b.percent <= 10 ? 10 : 100;
        if (draining && level < warned && cfgInt("bat.warn", 1)) {
            warned = level;
            notifySound(audio::SND_WARN);
            notify(level == 5 ? "Батарея почти разряжена" : "Батарея садится",
                   level == 5 ? "Осталось меньше 5%. Подключите зарядку, иначе ноутбук выключится." : "Осталось 10%. Пора подключить зарядку.",
                   "power", N_WARN);
        }
    }
    // Крышку закрыли: звук глушим и плеер ставим на паузу (раньше на закрытом
    // ноутбуке карта крутила последний кусок буфера). Открыли - возвращаем как было.
    u32 g = acpi::lidGeneration();
    if (g != lidGen) {
        bool first = lidGen == 0;
        lidGen = g;
        int open = acpi::lidOpen();
        int action = cfgInt("lid.action", 0);   // 0 звук, 1 ничего, 2 выключить, 3 сон
        if (!first && open == 0 && action == 3) {
            sleepNow();
        } else if (!first && open == 1 && sleeping()) {
            sleepWake();
        } else if (!first && open == 0 && action == 2) {
            klog::f("крышка закрыта: выключаю, как задано в настройках\n");
            shutdown();
        } else if (!first && open == 0 && action == 0) {
            lidMuted = !audio::muted();
            if (lidMuted) audio::setMuted(true);
            lidPaused = player::active() && !player::paused();
            if (lidPaused) player::pause(true);
        } else if (open == 1) {
            if (lidMuted) audio::setMuted(false);
            if (lidPaused) player::pause(false);
            lidMuted = lidPaused = false;
        }
    }
}

void pumpHotplug() {
    pumpAcpi();
    // Наушники в гнезде компьютера (HDA сама глушит динамик, тут только сказать).
    static int hpWas = -1;
    int hp = hda::headphones();
    if (hp >= 0 && hp != hpWas) {
        if (hpWas >= 0) {
            notifySound(hp ? audio::SND_DEVICE_IN : audio::SND_DEVICE_OUT);
            notify(hp ? "Наушники вставлены" : "Наушники вынуты",
                   hp ? "Динамики выключены, звук в наушниках." : "Звук снова в динамиках.", hp ? "headphones" : "volume-2", N_INFO);
        }
        hpWas = hp;
    }
    int ht; bool attached;
    while (xhci::pollHotplug(ht, attached)) {
        const char* msg;
        if (ht == 1)      msg = attached ? "Клавиатура подключена"    : "Клавиатура отключена";
        else if (ht == 2) msg = attached ? "Мышь подключена"          : "Мышь отключена";
        else if (ht == 4) msg = attached ? "Сенсорный экран подключён" : "Сенсорный экран отключён";
        else if (ht == 5) {
            // Гарнитуру воткнули: звук переходит на неё, как в Linux, если не выключено
            // в настройке snd.usbAuto. Выдернули: audio::output сам вернётся на HDA.
            // Мостех: динамики панели слушают HDMI, а C-Media на плате ведёт в пустое гнездо.
            // USB-микрофон (fifine и т.п.) тоже бывает звуковой картой: у него гнездо для
            // наушников, обычно пустое. Звук туда без спроса не уводим, иначе в звонке
            // собеседника не слышно (M4800, 11.12). Переключить можно в Настройки - Звук.
            int usbAutoDef = board::mostech() && hda::ready() ? 0 : 1;
            bool isMic = looksLikeMic(xhci::audioName());
            if (attached && !(isMic && hda::ready()) && cfgInt("snd.usbAuto", usbAutoDef)) audio::setOutput(audio::OUT_USB);
            char t[128]; int k = 0;
            for (const char* c = xhci::audioName(); *c && k < 60; ++c) t[k++] = *c;
            if (attached && isMic && hda::ready())
                for (const char* c = ": звук остался в динамиках"; *c && k < 126; ++c) t[k++] = *c;
            t[k] = 0;
            notifySound(attached ? audio::SND_DEVICE_IN : audio::SND_DEVICE_OUT);
            notify(attached ? (isMic ? "Микрофон подключён" : "Гарнитура подключена") : (isMic ? "Микрофон отключён" : "Гарнитура отключена"),
                   attached ? t : "Звук снова идёт через карту компьютера.", attached ? (isMic ? "mic-vocal" : "headphones") : "volume-x", attached ? N_OK : N_INFO);
            continue;
        }
        else if (ht == 6) {
            char t[64];
            bool named = false;
            for (int i = camera::MAX - 1; i >= 0 && !named; --i) named = camera::name(i, t, sizeof(t));
            notifySound(attached ? audio::SND_DEVICE_IN : audio::SND_DEVICE_OUT);
            notify(attached ? "Камера подключена" : "Камера отключена", attached && named ? t : "", "video", attached ? N_OK : N_INFO);
            continue;
        }
        else {
            blk::noteHotplug();
            int added = 0, removed = 0;
            mount::refresh(&added, &removed);
            if (attached && added) {
                char t[160]; int k = 0;
                for (const char* c = "\""; *c; ++c) t[k++] = *c;
                for (const char* c = mount::lastAdded(); *c && k < 100; ++c) t[k++] = *c;
                for (const char* c = "\""; *c && k < 158; ++c) t[k++] = *c;
                t[k] = 0;
                notifySound(audio::SND_DEVICE_IN);
                notify("Флешка подключена", t, "app-usb", N_OK);
            } else if (attached && mount::unreadable()) {
                notify("USB-накопитель подключён", "Не читается: подходят FAT и exFAT.", "app-usb", N_WARN);
            }
            else { notifySound(audio::SND_DEVICE_OUT); notify("USB-накопитель отключён", removed ? "Без извлечения файлы на нём могли не дописаться." : "", "app-usb", N_INFO); }
            if (attached && !fs::mounted())
                notify("Флешка нашлась поздно", "Профиль остался на ней. Перезагрузите систему, чтобы вернуть файлы и настройки.", "hard-drive", N_WARN);
            continue;
        }
        notify("USB", msg, "app-usb", attached ? N_OK : N_WARN);
    }
}

u64 g_lastSaveCheck = 0;
bool g_saveWarned = false;

// Раз в секунду: если памяти мало, отдать кэш файлов программ Linux.
void pumpMemory() {
    static u64 last = 0;
    u64 now = wm::nowMs();
    if (now - last < 1000) return;
    last = now;
    lx::memoryPressureCheck();
}

void pumpAutosave() {
    u64 now = wm::nowMs();
    if (now - g_lastSaveCheck < 500) return;
    g_lastSaveCheck = now;
    if (wm::inputGrab()) return;
    if (!fs::mounted()) {
        if (!g_saveWarned) {
            g_saveWarned = true;
            // Флешка за хабом на старом ноутбуке не видна: хабов на USB 2.0 пока нет.
            const char* why = xhci::legacyControllers() && !usb2::controllers() && !blk::present()
                ? "Система работает только в памяти: файлы и настройки не сохранятся. Переткните флешку в синий порт USB 3.0 и перезагрузитесь: порты USB 2.0 этой системе пока не видны."
                : usb2::controllers()
                ? "Система работает только в памяти: файлы и настройки не сохранятся. Воткните флешку прямо в порт ноутбука, без хаба, и перезагрузитесь."
                : "Система работает только в памяти: файлы и настройки не сохранятся. Выключите и включите ноутбук, флешка иногда отвечает не сразу.";
            notify("Раздел YVAK не найден", why, "hard-drive", N_ERROR);
        }
        return;
    }
    if (fs::autosave(now)) g_saveWarned = false;
    else if (fs::unsaved() && !fs::lastSaveOk() && !g_saveWarned && fs::mounted()) {
        g_saveWarned = true;
        notify("Не удалось сохранить", "Не хватило места на разделе YVAK или диск недоступен. Пока всё только в памяти.", "hard-drive", N_ERROR);
    }
}
}

const char* userName() { return shell::userName(); }
const char* userLogin() { return shell::userLogin(); }

void setWallColorsCfg(bool wallAccent, bool wallDark) {
    setWallColors(wallAccent, wallDark);
    setCfgInt("theme.wallAccent", wallAccent ? 1 : 0);
    setCfgInt("theme.wallDark", wallDark ? 1 : 0);
    wm::damageAll();
}

// Сменился пользователь: его тема, обои, анимации, раскладка и панель.
void applyUserLook() {
    setTheme(cfgInt("dark", 0) != 0, cfgInt("accent", 0));
    setWallColors(cfgInt("theme.wallAccent", 0) != 0, cfgInt("theme.wallDark", 0) != 0);
    applyLookSettings();
    applyKeyboard(true);
    refreshWallpapers();
    setLiveWallpaper(cfgInt("wall.live", 0) != 0);
    wm::setWorkspaceCount(cfgInt("wm.desktops", 4));
    taskbarChanged();
    wm::damageAll();
}

void applyTheme(bool dark, int accent) {
    setTheme(dark, accent);
    setCfgInt("dark", dark ? 1 : 0);
    setCfgInt("accent", accent);
    wm::damageAll();
}

// Меню заголовка окна, как в KDE.
void windowMenu(Window* w, int x, int y) {
    enum { ID_MIN = 1, ID_MAX, ID_ABOVE, ID_SHOT, ID_CLOSE, ID_RULE_SCREEN, ID_RULE_MAX, ID_RULE_DESK };
    bool above = (w->flags & WF_TOPMOST) != 0;
    bool canMax = (w->flags & WF_RESIZE) && !(w->flags & WF_NOMAX);
    bool canMin = !(w->flags & WF_NOMIN);
    MenuItem items[] = {
        { w->maximized ? "Восстановить" : "Развернуть", "square", nullptr, ID_MAX, !canMax, false },
        { "Свернуть", "minus", nullptr, ID_MIN, !canMin, false },
        { "Поверх других окон", "chevron-up", nullptr, ID_ABOVE, false, above },
        { nullptr, nullptr, nullptr, 0, false, false },
        { "Всегда на этом экране", "monitor", nullptr, ID_RULE_SCREEN, false, windowRuleOnScreen(w) },
        { "Всегда развёрнутым", "square", nullptr, ID_RULE_MAX, !canMax, windowRuleMaximized(w) },
        { "Всегда на этом столе", "layout-grid", nullptr, ID_RULE_DESK, false, windowRuleOnDesk(w) },
        { nullptr, nullptr, nullptr, 0, false, false },
        { "Снимок окна", "camera", nullptr, ID_SHOT, false, false },
        { nullptr, nullptr, nullptr, 0, false, false },
        { "Закрыть", "x", "Alt+F4", ID_CLOSE, false, false },
    };
    showMenu(w, x, y, items, sizeof(items) / sizeof(items[0]), [w](int id) {
        bool alive = false;
        for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w) alive = true;
        if (!alive || w->dead) return;
        if (id == ID_MAX) wm::toggleMaximize(w);
        else if (id == ID_MIN) wm::minimize(w);
        else if (id == ID_ABOVE) { w->flags ^= WF_TOPMOST; wm::raise(w); }
        else if (id == ID_SHOT) { wm::focus(w); shotCapture(SHOT_WINDOW); }
        else if (id == ID_RULE_SCREEN) windowRuleToggleScreen(w);
        else if (id == ID_RULE_MAX) windowRuleToggleMaximized(w);
        else if (id == ID_RULE_DESK) windowRuleToggleDesk(w);
        else if (id == ID_CLOSE) w->close();
    }, 260);
}

// Положение окна хранится по заголовку, как x,y,ш,в в одной строке настроек.
void placementKey(char* out, const char* title) {
    u32 hash = 2166136261u;
    for (const char* p = title; *p; ++p) hash = (hash ^ (u8)*p) * 16777619u;
    static const char HEX[] = "0123456789abcdef";
    int n = 0;
    for (const char* p = "win."; *p; ++p) out[n++] = *p;
    for (int shift = 28; shift >= 0; shift -= 4) out[n++] = HEX[(hash >> shift) & 15];
    out[n] = 0;
}

bool recallPlace(const char* title, Rect& out) {
    char key[20];
    placementKey(key, title);
    const char* s = cfg(key, "");
    int v[4] = {}, i = 0;
    for (; *s && i < 4; ++i) {
        bool minus = *s == '-';
        if (minus) ++s;
        int n = 0;
        while (*s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
        v[i] = minus ? -n : n;
        if (*s == ',') ++s;
    }
    if (i < 4 || v[2] < 80 || v[3] < 60) return false;
    out = Rect(v[0], v[1], v[2], v[3]);
    return true;
}

void rememberPlace(const char* title, Rect r) {
    char key[20], text[48];
    placementKey(key, title);
    int v[4] = { r.x, r.y, r.w, r.h }, n = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned value = v[i] < 0 ? (unsigned)-v[i] : (unsigned)v[i];
        char digits[12];
        int count = 0;
        do { digits[count++] = (char)('0' + value % 10); value /= 10; } while (value);
        if (v[i] < 0) text[n++] = '-';
        while (count) text[n++] = digits[--count];
        if (i < 3) text[n++] = ',';
    }
    text[n] = 0;
    setCfg(key, text);
}

// Первый замер после входа: если даже голый стол собирается дольше кадра, эффекты мешают.
void applyGraphicsMode() {
    constexpr int AUTO = 0, ALWAYS = 1, TRIAL_FRAMES = 8;
    constexpr u64 SLOW_FRAME_MS = 16;
    int mode = cfgInt("gfx.low", AUTO);
    if (mode != AUTO) { wm::setLowPower(mode == ALWAYS); return; }
    wm::setLowPower(wm::benchFrames(TRIAL_FRAMES) * 1000 / pit::hz() > SLOW_FRAME_MS * TRIAL_FRAMES);
}

void applyContrast() {
    ui::setHighContrast(cfgInt("a11y.contrast", 0) != 0);
    wm::damageAll();
}

void applyDisplayPrefs() {
    fb::setColorFilter(cfgInt("display.night", 0) ? cfgInt("display.warmth", 50) : 0, cfgInt("display.dim", 0));
    // wm выводит только повреждённое: без этого ночной свет ложился лишь на то, что
    // успело перерисоваться, и экран шёл заплатками старого и нового цвета.
    wm::damageAll();
    int bl = cfgInt("display.backlight", 0);
    if (bl >= 5) backlight::set(bl);
}

void applyMousePrefs() {
    mouse::Prefs& p = mouse::prefs();
    p.speed = cfgInt("mouse.speed", 3);
    p.scroll = cfgInt("mouse.scroll", 1);
    p.invert = cfgInt("mouse.invert", 0) != 0;
    p.middleScroll = cfgInt("mouse.midscroll", 1) != 0;
    p.tap = cfgInt("mouse.tap", 1) != 0;
    p.edge = cfgInt("mouse.edge", 1) != 0;
    p.native = cfgInt("mouse.native", 1) != 0;
    p.tpSpeed = cfgInt("touchpad.speed", 3);
    p.tpScroll = cfgInt("touchpad.scroll", 3);
    p.tpNatural = cfgInt("touchpad.natural", 0) != 0;
    p.tpDrag = cfgInt("touchpad.drag", 1) != 0;
    mouse::setNative(p.native);
}

// Ярлык хранит полный путь, поэтому после переезда папки вёл бы в никуда.
void rebaseShortcuts(fs::Node* dir, const char* from, const char* to) {
    if (!dir) return;
    fs::list(dir);
    int fromLen = (int)strlen(from);
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
        if (c->isDir || !hasExt(c->name, ".ярлык")) continue;
        int len = 0;
        char* body = readAll(c, &len);
        if (!body) continue;
        char* out = (char*)allocBytes((u64)len + 64);
        if (out) {
            int k = 0, i = 0;
            bool changed = false;
            while (i < len) {
                bool hit = i + fromLen <= len && k + 32 < len + 64 && !strncmp(body + i, from, fromLen);
                if (hit) { for (const char* t = to; *t; ++t) out[k++] = *t; i += fromLen; changed = true; }
                else out[k++] = body[i++];
            }
            if (changed) writeAll(dir, c->name, out, k);
            freeBytes(out);
        }
        freeBytes(body);
    }
}

// В первую установку логин был набран для проверки и прижился: на флешке лежит /home/1111.
// /etc/passwd живёт в снимке системы, с компьютера его не поправить, поэтому переезд здесь.
// Снимок запишет обычное автосохранение. Пропадёт питание раньше, переезд просто повторится:
// на флешке такой случай уже был, папка переименована, а в снимке старый логин.
void migrateTestUser() {
    if (!shell::renameUser("1111", "Philipbox")) return;
    constexpr const char* OLD_HOME = "/home/1111/";
    constexpr const char* NEW_HOME = "/home/Philipbox/";
    cfgRebasePaths(OLD_HOME, NEW_HOME);
    rebaseShortcuts(userDir("Desktop"), OLD_HOME, NEW_HOME);
    rebaseShortcuts(userDir("Desktop2"), OLD_HOME, NEW_HOME);
}

// Замер в журнал через 25 и 45 с после старта ядра: сколько система ест в покое.
// По нему сравниваются сборки (docs/sborki.md), и на настоящем железе видно то же самое.
void footprintTick() {
    static int done = 0;
    constexpr u64 AT_MS[2] = { 25000, 45000 };
    if (done >= 2 || pit::ticks() < AT_MS[done]) return;
    klog::f("замер %llu с: ОЗУ занято %llu МБ из %llu, куча %llu МБ, процессор %d%%\n",
            AT_MS[done] / 1000, (pmm::totalBytes() - pmm::freeBytes()) >> 20, pmm::totalBytes() >> 20,
            heap::usedBytes() >> 20, hw::loadNow());
    // На втором замере - кто держит большие куски кучи, сгруппировано по месту вызова.
    // Адрес превращается в функцию так: addr2line -f -C -e build/ydro.elf <адрес>.
    if (done == 1) {
        static heap::BigAlloc big[256];
        int n = heap::bigAllocs(big, 256);
        for (int i = 0; i < n; ++i) {
            if (!big[i].ptr) continue;
            u64 sum = big[i].size; int cnt = 1;
            for (int j = i + 1; j < n; ++j)
                if (big[j].ptr && big[j].caller == big[i].caller) { sum += big[j].size; ++cnt; big[j].ptr = nullptr; }
            klog::f("куча: %llu КБ в %d кусках, вызов %p\n", sum >> 10, cnt, big[i].caller);
        }
    }
    ++done;
}

// Текстовый режим: только то, без чего не живут шелл, Python и файлы. Ни оконного
// менеджера, ни шрифтов с иконками, ни обоев: экран рисует знакогенератор (textvideo).
void initText() {
    ui::splash::stage("Текстовый режим", 100);
    migrateTestUser();
    rtc::setTzOffset(cfgInt("tz", 180));
    audio::setVolume(iclamp(cfgInt("sound.volume", 70), 0, volumeCap()));
    audio::setMuted(cfgInt("sound.muted", 0) != 0);
    applyKeyboard(true);
    term::init();
    shell::init();
    presetApply();
    profileFirstBoot();
    mount::refresh();
}

[[noreturn]] void runText() {
    ui::splash::finish();
    fb::endSharedScreen();
    textModeStart();
    bootwatch::done();
    for (;;) {
        textModeTick();
        footprintTick();
        terminalPump();
        python::pump();
        sshd::tick(textModeLoggedIn());
        pumpHotplug();
        pumpAutosave();
        pumpMemory();
        if (power::buttonPressed()) shutdown();
        sched::nap();
    }
}

void init() {
    ui::splash::pause();
    bootMenu();
    if (profile::info().shell == profile::SHELL_TEXT) { initText(); return; }
    ui::splash::stage("Профиль", 72);
    migrateTestUser();
    ui::splash::stage("Экраны", 75);
    ui::splash::pause();
    if (cfgInt("display.scale", 1) == 2 && fb::hwWidth() / 2 >= 1280 && fb::hwHeight() / 2 >= 720) fb::setScale(2);
    loadDisplayLayout();
    applyDisplayPrefs();
    ui::splash::repaint();
    ui::splash::stage("Шрифты и значки", 78);
    applyMousePrefs();
    fontsInit();
    fontsSetup();
    icons::init();
    rtc::setTzOffset(cfgInt("tz", 180));
    themeInit();
    setTheme(cfgInt("dark", 0) != 0, cfgInt("accent", 0));
    setWallColors(cfgInt("theme.wallAccent", 0) != 0, cfgInt("theme.wallDark", 0) != 0);
    net::setGuestLan(cfgInt("net.linuxLan", 0) != 0);
    yvak::net::tls::setRussianRoots(cfgInt("net.ruRoots", 1) != 0);   // корень Минцифры для .ru
    // До 2026-11 громкость хранилась в прямой шкале: пересчитываю один раз, чтобы
    // после обновления не стало вдруг тише.
    if (!cfgInt("sound.curve", 0)) {
        int old = cfgInt("sound.volume", -1);
        if (old >= 0) setCfgInt("sound.volume", audio::linearToPerceptual(old));
        setCfgInt("sound.curve", 1);
    }
    audio::setVolume(iclamp(cfgInt("sound.volume", 70), 0, volumeCap()));
    audio::setMuted(cfgInt("sound.muted", 0) != 0);
    applyKeyboard(true);
    ui::splash::stage("Учётная запись", 84);
    term::init();
    shell::init();
    presetApply();
    // Тема выше читалась до того, как стало известно, кто входит: у него она своя.
    setTheme(cfgInt("dark", 0) != 0, cfgInt("accent", 0));
    setWallColors(cfgInt("theme.wallAccent", 0) != 0, cfgInt("theme.wallDark", 0) != 0);
    ui::splash::stage("Окна и обои", 87);
    wm::init();
    initWallpaper();
    if (cfgInt("wall.live", 0)) setLiveWallpaper(true);
    applyWallScene();
    wm::setKeyHook(globalKey);
    wm::setDesktopHook(desktopClick);
    wm::setSuperClickHook([](int x, int y) {
        if (sessionActive() || !ui::winter::throwBall(x, y)) return false;
        g_superAlone = false;          // иначе отпущенный Win открыл бы Пуск
        return true;
    });
    wm::setPlacementHooks(recallPlace, rememberPlace);
    wm::setRuleHook(windowRuleApply);
    wm::setMinimizeTarget(taskbarIconOf);
    applyLookSettings();
    wm::setFpsCounter(cfgInt("fps.counter", 0) != 0);
    wm::setWorkspaceCount(cfgInt("wm.desktops", 4));
    wm::setTitleMenuHook(windowMenu);
    wm::setChangeHook([]() { taskbarChanged(); });
    ui::splash::stage("Рабочий стол", 93);
    profileFirstBoot();
    // У Разума панели нет: машина под одну задачу, всё нужное в его окне.
    if (profile::info().shell != profile::SHELL_RAZUM) taskbarCreate();
    if (!profileDesktop()) desktopCreate();
    profileAfterDesktop();
    notifyInit();
    clipHistoryInit();
    panelInit();
    mount::refresh();
}

u64 g_bootReadyMs = 0;
u64 bootReadyMs() { return g_bootReadyMs; }

// Человек должен сесть за готовую систему: сначала карта и оба экрана, потом экран входа.
// Панель замка раньше считалась по одному экрану и после подключения второго ехала.
void finishBoot() {
    ui::splash::stage("Видеокарта", 97);
    secondMonitorBoot();
    // Звук включения звучит вместе с последним движением заставки (вырастает
    // надпись), а не позже на экране входа: так звук и картинка совпадают.
    audio::play(audio::SND_START);
    ui::splash::finish();
    fb::endSharedScreen();
    displayChanged();
    g_bootReadyMs = wm::nowMs();
    sessionStart();
    bootwatch::done();
    stallwatch::start();
    checkBootMode();
}

void pauseHotkeys(bool on) { g_hotkeysPaused = on; }

int volumeCap() { return cfgInt("sound.boost", 0) ? audio::MAX_VOLUME : 100; }

void changeVolume(int delta) {
    audio::setMuted(false);
    audio::setVolume(iclamp(audio::volume() + delta, 0, volumeCap()));
    saveVolume();
}

void saveVolume() {
    setCfgInt("sound.volume", audio::volume());
    setCfgInt("sound.muted", audio::muted() ? 1 : 0);
}

// Скрипты ждут входа: тема и панель должны меняться уже у живого пользователя.
// sessionActive значит открытый экран входа, а не вошедшего человека. Я тут сперва
// перепутал знак: скрипты стартовали под экраном входа и забирали у него клавиатуру.
bool g_autostartDone = false;
// После выхода: следующий вошедший получает свою панель и свои скрипты.
void resetAutostart() { g_autostartDone = false; }

void pumpAutostart() {
    bool& done = g_autostartDone;
    if (done || sessionActive()) return;
    done = true;
    panelAfterLogin();
    js::runAutostart();
    profileAutostart();
    sessionRestore();
}

[[noreturn]] void run() {
    yvak::net::ntp::setEnabled(cfgInt("ntp.auto", 1) != 0);
    yvak::net::ntp::start();
    if (profile::info().shell == profile::SHELL_TEXT) runText();
    setThreadQuery([]() { return sched::current(); });
    finishBoot();
    for (;;) {
        // Точка возврата на каждый проход: если программа стола упадёт, поток интерфейса
        // вернётся сюда, окно закроется, а стол поедет дальше (ui/appguard.cpp).
        if (kjmp_save(&ui::appguard::point()) != 0) {
            char title[96];
            if (ui::appguard::afterFault(title, sizeof(title)))
                notify(title, "Программа упала и закрыта. Остальное работает, подробности в dmesg.", "shield-alert", N_ERROR);
            else
                notify("Ошибка в системе стола", "Действие прервано, стол работает дальше. Подробности в dmesg.", "shield-alert", N_WARN);
        }
        ui::appguard::arm();
        wm::step();
        footprintTick();
        pumpPrograms();
        terminalPump();
        python::pump();
        pumpHotplug();
        notifyTick();
        pumpAutostart();
        sessionTick();
        versions::tick();
        backups::tick();
        ownFontsTick();
        printTick();
        networkTick();
        bluetoothTick();
        bootReportTick();
        usbOverlayTick();
        telegramTick();
        taskbarTick();
        wallpaperTick();
        liveWallpaperTick();
        lxWindowsTick();
        tasksTick();
        clockTick();
        winterTick();
        wallSceneTick();
        pumpAutosave();
        pumpMemory();
        player::pump();
        shotPump();
        recTick();
        connect::tick();
        sshd::tick(!sessionActive() && shell::hasUser());
        sshc::tick();
        net::wifi::autoTick();
        // Кнопка питания: спящую систему будит, иначе открывает меню выключения.
        if (power::buttonPressed()) { if (sleeping()) sleepWake(); else if (!sessionActive()) logoutScreen(2); }
        if (!sessionActive()) birthdayTick();
        newyearTick();
        autoLockTick();

        // Отдаём процессор до следующего тика: мышь и клавиатура всё равно приходят
        // через поток USB, а простаивать в своём кванте значит тормозить сеть и звук.
        sched::nap();
    }
}

namespace {
volatile bool g_lastSaveDone = false;

void lastSaveThread() {
    fs::sync();
    g_lastSaveDone = true;
    for (;;) sched::nap(1000);
}

// fs::sync тут стоял прямо перед анимацией: при большом снимке экран висел десятки
// секунд, и казалось, что система зависла. Теперь запись идёт отдельным потоком, а
// на экране сразу шестерня, которая остановится, когда диск допишется.
void farewellAndSave(const char* title) {
    sessionEnd();
    safeCloseAll();
    journal::flush();
    wm::setFrozen(true);
    int id = sched::create(lastSaveThread, 64 * 1024);
    if (id < 0) { fs::sync(); g_lastSaveDone = true; }
    else sched::setName(id, "Последний снимок");
    ui::splash::farewell(title, &g_lastSaveDone);
}
}

void shutdown() {
    audio::play(audio::SND_SHUTDOWN);
    farewellAndSave("До встречи");
    power::shutdown();
}

void reboot() {
    farewellAndSave("Перезагрузка");
    power::reboot();
}


__attribute__((weak)) void tasksTick() {}
__attribute__((weak)) void clockTick() {}
__attribute__((weak)) void terminalPump() {
    char c; while (syscall::poll(c)) {}
}
__attribute__((weak)) Window* openProcessWindow(int) { return nullptr; }
}

namespace yvak::gui {
void init() { desk::init(); }
[[noreturn]] void run() { desk::run(); }
void launchIDE(const char* name, const char* src, int len) {
    (void)src; (void)len;
    char path[200];
    fs::Node* f = name ? fs::resolve(name, nullptr) : nullptr;
    if (f) { fs::pathOf(f, path, sizeof(path)); desk::launch("ide", path); }
    else desk::launch("ide", nullptr);
}
void ideSetLang(int) {}
void launchFiles() { desk::launch("files"); }
void launchTasks() { desk::launch("taskmgr"); }
void launchSettings() { desk::launch("settings"); }
void launchRazum() { desk::launch("razum"); }
int redrawsPerSec() { return ui::wm::fps(); }
u64 benchRedraw(int n) {
    if (n < 1) n = 1;
    return ui::wm::benchFrames(n);
}
__attribute__((weak)) void runScript(const char* src, int sink) { (void)src; (void)sink; }
[[noreturn]] void workerA() { for (;;) asm volatile("hlt"); }
[[noreturn]] void workerB() { for (;;) asm volatile("hlt"); }
}

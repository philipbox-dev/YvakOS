// ЫвакОС - Настройки.
#include "../ui/locale.hpp"
#include "../version.hpp"
#include "../acpi/acpi.hpp"
#include "applist.hpp"
#include "themes.hpp"
#include "scene.hpp"
#include "fileutil.hpp"
#include "birthday.hpp"
#include "settings_pages.hpp"
#include "start_button.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/xhci.hpp"
#include "../fs/mount.hpp"
#include "../audio/audio.hpp"
#include "../apps/shell.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../drivers/mouse.hpp"
#include "../drivers/backlight.hpp"
#include "../drivers/pci.hpp"
#include "../drivers/nvidia.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/board.hpp"
#include "../framebuffer.hpp"
#include "../net/net.hpp"
#include "../net/ntp.hpp"
#include "../net/wifi.hpp"
#include "../net/iwlwifi.hpp"
#include "../net/wificard.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../update/update.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
// Яркость: подсветка ноутбука Intel или мониторы DP на поднятой карте NVIDIA.
bool brightAvailable() { return backlight::available() || secondMonitorState() == SECOND_DONE; }

// Сверху страницы панели карточка "Вид", остальное ниже на BAR_TOP.
constexpr int BAR_TOP = 118;
constexpr int BAR_ROWS_Y = 412 + BAR_TOP;
constexpr int THEME_OWN_HEAD = 34;
constexpr int GPU_FEATURES = 4, GPU_ROW = 48;
const char* const GPU_KEYS[GPU_FEATURES] = { "display.vsync", "display.hwCursor", "display.planes", "display.copyEngine" };
const int GPU_DEFAULT[GPU_FEATURES] = { 0, 0, 0, 0 };
const char* const GPU_TEXT[GPU_FEATURES] = { "Кадры без разрывов", "Аппаратный курсор", "Видео на плоскости карты",
                                             "Вывод кадра копировщиком" };
const char* const GPU_HINT[GPU_FEATURES] = {
    "Рывок поперёк экрана при быстром движении окна исчезает, кадр сменяется на обратном ходе луча",
    "Указатель рисует карта: не отстаёт от мыши, даже если система занята",
    "Плеер не гоняет кадры через окна, меньше нагрузка на процессор. Нужен аппаратный курсор",
    "Проба: кадр переносит движок копирования карты. На RTX 4060 крупные куски кадра не доходили до экрана",
};
constexpr int BAR_PIN_Y = BAR_ROWS_Y + 8 * 46 + 36;
// Настройки оболочки: каждая строка просто ключ конфига, читают их сами модули.
struct ShellOpt { const char* label; const char* key; int def; };
const ShellOpt SHELL_OPTS[] = {
    { "Значки на рабочем столе", "desk.icons", 1 },
    { "Виджеты на рабочем столе", "desk.widgets", 1 },
    { "Разделы Пуска открываются при наведении", "start.hover", 0 },
    { "Избранное в Пуске списком, а не плитками", "start.favlist", 0 },
    { "Разделы Пуска справа", "start.right", 0 },
    { "Пуск открывается на всех программах", "start.all", 0 },
    { "Спрашивать перед выключением", "power.ask", 1 },
    { "Открывать прошлые окна после входа", "session.restore", 1 },
    { "Номер рабочего стола на панели", "bar.desks", 1 },
    { "Плашка громкости", "osd.volume", 1 },
    { "Проверка орфографии", "spell.on", 1 },
    { "Всплывающие уведомления", "notify.popup", 1 },
    { "Уведомления держатся дольше", "notify.long", 0 },
};
constexpr int SHELL_N = sizeof(SHELL_OPTS) / sizeof(SHELL_OPTS[0]);
// Страницы из settings_pages идут сразу за Оформлением, как в KDE.
enum Page { P_LOOK, P_EXTRA, P_EXTRA_END = P_EXTRA + EXTRA_PAGES - 1, P_DISPLAY, P_MOUSE, P_NET, P_ACCOUNT, P_SOUND, P_TIME, P_TASKBAR, P_SHELL, P_STORAGE, P_SYSTEM, P_ABOUT, P_COUNT };

// Заголовок по странице, а не по номеру в массиве: страниц из settings_pages.cpp
// становится больше, и массив с пустыми местами под них разъезжался.
const char* pageTitle(int page) {
    switch (page) {
        case P_LOOK: return "Оформление";
        case P_DISPLAY: return "Дисплей";
        case P_MOUSE: return "Мышь и тачпад";
        case P_NET: return "Сеть";
        case P_ACCOUNT: return "Учётная запись";
        case P_SOUND: return "Звук";
        case P_TIME: return "Дата и время";
        case P_TASKBAR: return "Панель задач";
        case P_SHELL: return "Интерфейс";
        case P_STORAGE: return "Хранилище";
        case P_SYSTEM: return "Система";
        case P_ABOUT: return "О системе";
        default: return "";
    }
}

const char* pciClassName(u8 c, u8 sc) {
    switch (c) {
        case 0x01: return sc == 0x06 ? "SATA (AHCI)" : sc == 0x08 ? "NVMe" : sc == 0x04 ? "RAID" : "Накопители";
        case 0x02: return sc == 0x80 ? "Сеть (Wi-Fi)" : "Сеть";
        case 0x03: return "Видео";
        case 0x04: return "Звук";
        case 0x05: return "Память";
        case 0x06: return "Мост";
        case 0x07: return "Связь";
        case 0x08: return "Системное";
        case 0x0C: return sc == 0x03 ? "USB" : sc == 0x05 ? "SMBus" : "Шина";
        case 0x0D: return "Беспроводное";
        default: return "Прочее";
    }
}
const char* pciVendorName(u16 v) {
    switch (v) {
        case 0x8086: return "Intel"; case 0x10DE: return "NVIDIA"; case 0x1002: return "AMD/ATI"; case 0x1022: return "AMD";
        case 0x10EC: return "Realtek"; case 0x14E4: return "Broadcom"; case 0x168C: return "Atheros"; case 0x1217: return "O2 Micro";
        case 0x1180: return "Ricoh"; case 0x1B21: return "ASMedia"; case 0x1234: return "QEMU"; case 0x1AF4: return "VirtIO";
        case 0x15AD: return "VMware"; case 0x1B36: return "Red Hat"; case 0x8087: return "Intel"; case 0x1969: return "Qualcomm Atheros";
        default: return "?";
    }
}
const char* pciKnown(u16 v, u16 d) {
    if (v == 0x10ec && d == 0x8125) return "RTL8125 2.5GbE";
    if (v == 0x10de && d == 0x2882) return "GeForce RTX 4060";
    if (v == 0x8086) {
        if (d == 0x08B1 || d == 0x08B2) return "Wireless 7260";
        if (d == 0x08B3 || d == 0x08B4) return "Wireless 3160";
        if (d == 0x095A || d == 0x095B) return "Wireless 7265";
        if (d == 0x24F3) return "Wireless 8260";
        if (d == 0x153A || d == 0x153B) return "Ethernet I217";
        if (d == 0x0416 || d == 0x0412 || d == 0x0D26) return "HD Graphics 4600";
        if (d == 0x8C31) return "USB 3.0 (Lynx Point)";
        if (d == 0x8C20) return "HD Audio (Lynx Point)";
        if (d == 0x0C0C) return "HD Audio (HDMI)";
    }
    return "";
}

struct PciRow { u8 bus, slot, func; u16 vendor, device; u8 cls, sub; };
int scanPci(PciRow* out, int max) {
    int n = 0;
    for (int b = 0; b < 256 && n < max; ++b)
        for (int s = 0; s < 32 && n < max; ++s)
            for (int f = 0; f < 8 && n < max; ++f) {
                u32 id = pci::read32((u8)b, (u8)s, (u8)f, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (f == 0) break; continue; }
                u32 cc = pci::read32((u8)b, (u8)s, (u8)f, 8);
                out[n++] = PciRow{ (u8)b, (u8)s, (u8)f, (u16)(id & 0xFFFF), (u16)(id >> 16), (u8)(cc >> 24), (u8)(cc >> 16) };
                if (f == 0 && !(pci::read32((u8)b, (u8)s, 0, 0x0C) & 0x00800000)) break;
            }
    return n;
}

void hex4(u16 v, char* o) { const char* h = "0123456789abcdef"; o[0] = h[v >> 12]; o[1] = h[(v >> 8) & 15]; o[2] = h[(v >> 4) & 15]; o[3] = h[v & 15]; o[4] = 0; }
void numStr(u64 v, char* o) { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); int j = 0; while (k) o[j++] = t[--k]; o[j] = 0; }
void scat2(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }

struct Tz { const char* name; int min; };
const Tz TZS[] = {
    { "UTC+0 (Лондон, часы по местному)", 0 }, { "UTC+1 (Берлин, Париж)", 60 }, { "UTC+2 (Калининград, Киев)", 120 },
    { "UTC+3 (Москва, Минск)", 180 }, { "UTC+4 (Самара)", 240 }, { "UTC+5 (Екатеринбург)", 300 }, { "UTC+6 (Омск)", 360 },
    { "UTC+7 (Новосибирск)", 420 }, { "UTC+8 (Иркутск)", 480 }, { "UTC+9 (Якутск)", 540 }, { "UTC+10 (Владивосток)", 600 },
    { "UTC+11 (Магадан)", 660 }, { "UTC+12 (Камчатка)", 720 }, { "UTC-5 (Нью-Йорк)", -300 }, { "UTC-8 (Лос-Анджелес)", -480 },
};
constexpr int NTZ = sizeof(TZS) / sizeof(TZS[0]);

class Settings : public Form {
public:
    NavList* nav;
    int navPage[NavList::MAX] = {};
    int page = 0;

    Rect themeR[3], accWallR, accR[ACCENT_COUNT], styleR[MAX_THEME_CARDS], themeEditR;
    char menuTheme[200] = "";
    int nThemeCards() const { return imin(themeCount(), MAX_THEME_CARDS); }
    // Страница Оформление зависит от числа тем: и переключатель живого фона, и
    // предел прокрутки считаем отсюда. Они были числами из времён трёх тем, и
    // при двенадцати переключатель вылез поверх карточек, а обои не докручивались.
    int gridCols() const { return imax(1, (cw() - 48 + 16) / 192); }
    // Встроенные темы идут в списке первыми, свои за ними: см. themesRefresh.
    int ownThemes() const {
        int n = 0;
        for (int i = 0; i < nThemeCards(); ++i) if (!themeAt(i)->builtin) ++n;
        return n;
    }
    int rowsFor(int cards) const { return (cards + gridCols() - 1) / gridCols(); }
    int builtRows() const { return rowsFor(nThemeCards() - ownThemes()); }
    int ownBlockH() const { return ownThemes() ? THEME_OWN_HEAD + rowsFor(ownThemes()) * 126 : THEME_OWN_HEAD + 30; }
    int themeBlockH() const { return 76 + builtRows() * 126 + ownBlockH(); }
    int liveCardY() const { return 384 + 24 + themeBlockH(); }
    int lookHeight() const { return liveCardY() + 134 + 80 + (nthumbs + gridCols() - 1) / gridCols() * 140 + 24; }
    Rect wallR[24];
    u32 thumbSeq = 0;
    bool thumbsWait = false;
    int nthumbs = 0;
    int scroll = 0;
    ScrollBar bar;

    TextField* fName;
    Button* bName;
    TextField *fOld, *fNew1, *fNew2;
    Button* bPass;
    Label* passMsg;
    char avs[40][64];
    Rect avR[40];
    int nAv = 0;

    Slider* vol;
    Switch* mute;
    Switch* boostSw;
    Button* bTest[4];
    // Строки выводов звука рисуются заново на каждом кадре: гарнитуру могут воткнуть,
    // пока страница открыта, а старый выпадающий список об этом не узнавал.
    static constexpr int MAX_OUTS = 10, OUT_ROW_H = 60, OUT_ROW_BT = -2;
    Rect outR[MAX_OUTS];
    int outIdx[MAX_OUTS] = {};   // номер карты HDA, -1 это USB

    Dropdown* tz;
    TextField *fDate, *fTime;
    Button* bSetTime;
    Switch* ntpSw;
    Switch* lanSw;                     // программы Linux видны из сети
    Switch* sw24;


    Segmented* barPosSeg;
    Segmented* barStyleSeg;
    Slider* barSizeSl;
    Slider* barLenSl;
    Switch* barHideSw;
    static constexpr int BAR_SW = 8;
    Switch* barSw[BAR_SW];
    Switch* shellSw[SHELL_N];
    Switch* liveSw;
    bool pinMore = false;      // раскрыт список того, что можно закрепить
    int pinHover = -1;

    Button *bSave, *bBackup;
    Button *bOpenAbout, *bOpenUpdate;

    Segmented* scaleSeg;
    Dropdown *resDrop, *rotationDrop;
    Segmented *fitSeg, *layoutSegDisplay;
    Switch* outputSw;
    Button *primaryBtn, *displayApply, *displayUndo;
    fb::OutputConfig draft[fb::MAX_OUTPUTS], savedDisplay[fb::MAX_OUTPUTS];
    Rect monitorR[fb::MAX_OUTPUTS], monitorCanvas;
    int outputSel = 0, dragMonitor = -1, dragStartX = 0, dragStartY = 0, dragOutputX = 0, dragOutputY = 0;
    int previewDiv = 1, previewOriginX = 0, previewOriginY = 0;
    int resW[24] = {}, resH[24] = {};
    bool resBoot[24] = {};
    int bootW = 0, bootH = 0;
    u64 displayDeadline = 0;
    bool displayDirty = false;

    Switch* bar2Sw;
    Segmented* bar2PosSeg;
    Slider* bar2SizeSl;
    Dropdown* startDrop;
    TextField* startLabelF;
    Button* bStartPic;
    Segmented* wallSeg;
    Segmented* gfxSeg;
    Switch* fpsSw;
    Switch* partySw;
    TextField* fBirth;
    Switch* gpuSw[GPU_FEATURES];
    Slider* desktopsSl;
    Button* bScaleAuto;
    Button* bDiagonal;
    Button* bSecond;
    Switch* secondAutoSw;
    bool hasNvidia = false;
    int nvidiaBlock() const { return hasNvidia ? 140 + 110 + GPU_FEATURES * GPU_ROW : 0; }
    int seenOutputs = 0;
    Switch* nightSw;
    Slider* warmSl;
    Slider* dimSl;
    Slider* brightSl;
    Segmented* textSeg;

    Slider* speedSl;
    Slider* scrollSl;
    Switch* invertSw;
    Switch* midSw;
    Switch* nativeSw;
    Switch* tapSw;
    Switch* edgeSw;
    Slider* tpSpeedSl;
    Slider* tpScrollSl;
    Switch* tpNatSw;
    Switch* tpDragSw;
    Rect wheelTest;
    int wheelUp = 0, wheelDown = 0;
    u64 wheelFlash = 0;

    Dropdown* ifDrop;
    TextField *fIp, *fMask, *fGw, *fDns;
    Button *bStatic, *bDhcp, *bRenew;
    int netShown = -1;
    u64 netVer = 0, wifiVer = 0;
    Rect forgetR[8];

    Button *bSaveLog, *bRefreshLog;
    PciRow pciRows[64];
    int npci = 0;
    int logScroll = 0;

    int addNavPage(const char* title, const char* icon, int p) {
        int i = nav->add(title, icon);
        if (i >= 0) navPage[i] = p;
        return i;
    }

    int navIndexForPage(int p) const {
        for (int i = 0; i < nav->n; ++i) if (!nav->items[i].header && navPage[i] == p) return i;
        return 0;
    }

    Settings() : Form("Настройки", 1060, 700) {
        minW = 960; minH = 520;
        nav = add(new NavList());
        nav->itemH = 40;
        nav->add("Оформление", "", true);
        addNavPage("Оформление", "palette", P_LOOK);
        addNavPage(extraPageTitle(0), extraPageIcon(0), P_EXTRA + 0); // Анимации
        addNavPage(extraPageTitle(1), extraPageIcon(1), P_EXTRA + 1); // Виджеты
        addNavPage(extraPageTitle(2), extraPageIcon(2), P_EXTRA + 2); // Курсор
        addNavPage(extraPageTitle(4), extraPageIcon(4), P_EXTRA + 4); // Блокировка экрана

        addNavPage(extraPageTitle(11), extraPageIcon(11), P_EXTRA + 11); // Зима

        nav->add("Экран", "", true);
        addNavPage("Дисплей", "monitor", P_DISPLAY);
        addNavPage(extraPageTitle(5), extraPageIcon(5), P_EXTRA + 5); // Обои и экраны

        nav->add("Звук", "", true);
        addNavPage("Звук", "volume-2", P_SOUND);
        addNavPage(extraPageTitle(3), extraPageIcon(3), P_EXTRA + 3); // Системные звуки
        addNavPage(extraPageTitle(7), extraPageIcon(7), P_EXTRA + 7); // Микшер
        addNavPage(extraPageTitle(8), extraPageIcon(8), P_EXTRA + 8); // Эквалайзер

        nav->add("Устройства", "", true);
        addNavPage("Мышь и тачпад", "mouse-pointer-2", P_MOUSE);
        addNavPage(extraPageTitle(15), extraPageIcon(15), P_EXTRA + 15); // Клавиатура
        addNavPage(extraPageTitle(16), extraPageIcon(16), P_EXTRA + 16); // Сочетания клавиш
        addNavPage(extraPageTitle(14), extraPageIcon(14), P_EXTRA + 14); // Bluetooth
        addNavPage(extraPageTitle(9), extraPageIcon(9), P_EXTRA + 9); // Сенсорный экран
        { acpi::Battery b; if (acpi::battery(b)) addNavPage(extraPageTitle(10), extraPageIcon(10), P_EXTRA + 10); }   // Батарея

        nav->add("Сеть", "", true);
        addNavPage("Сеть", "network", P_NET);
        addNavPage(extraPageTitle(13), extraPageIcon(13), P_EXTRA + 13); // Вход по SSH

        nav->add("Пользователь", "", true);
        addNavPage("Учётная запись", "user", P_ACCOUNT);
        addNavPage("Дата и время", "clock", P_TIME);

        nav->add("Рабочий стол", "", true);
        addNavPage("Панель задач", "app-window", P_TASKBAR);
        addNavPage("Интерфейс", "sliders-horizontal", P_SHELL);
        addNavPage(extraPageTitle(6), extraPageIcon(6), P_EXTRA + 6); // Окна

        nav->add("Система", "", true);
        addNavPage("Хранилище", "hard-drive", P_STORAGE);
        addNavPage("Система", "cpu", P_SYSTEM);
        addNavPage("О системе", "info", P_ABOUT);
        Settings* self = this;
        nav->onSelect = [self](int i) { if (i >= 0 && i < self->nav->n && !self->nav->items[i].header) self->showPage(self->navPage[i]); };

        fName = add(new TextField("Имя"));
        fName->setText(userName());
        bName = add(new Button("Сохранить имя", BTN_PRIMARY));
        bName->onClick = [self]() { shell::setFullName(self->fName->value()); notify("Учётная запись", "Имя изменено.", "user", N_OK); taskbarChanged(); self->invalidate(); };
        fOld = add(new TextField("Текущий пароль")); fOld->password = true;
        fNew1 = add(new TextField("Новый пароль (пусто - без пароля)")); fNew1->password = true;
        fNew2 = add(new TextField("Ещё раз")); fNew2->password = true;
        bPass = add(new Button("Сменить пароль", BTN_PRIMARY, "lock"));
        bPass->onClick = [self]() { self->changePass(); };
        passMsg = add(new Label("", fonts().small));

        vol = add(new Slider(0, volumeCap(), audio::volume()));
        vol->onChange = [self]() { audio::setVolume(self->vol->value); if (self->vol->value) audio::setMuted(false); self->mute->on = audio::muted(); saveVolume(); self->invalidate(); taskbarChanged(); };
        mute = add(new Switch(audio::muted()));
        mute->onChange = [self]() { audio::setMuted(self->mute->on); saveVolume(); taskbarChanged(); };
        boostSw = add(new Switch(cfgInt("sound.boost", 0) != 0));
        boostSw->onChange = [self]() {
            setCfgInt("sound.boost", self->boostSw->on ? 1 : 0);
            // Выключили на 140%: опускаем до 100, иначе ползунок покажет больше, чем умеет.
            if (!self->boostSw->on && audio::volume() > 100) { audio::setVolume(100); saveVolume(); }
            self->vol->maxV = volumeCap();
            self->vol->value = audio::volume();
            taskbarChanged();
            self->invalidate();
        };
        static const char* TL[4] = { "Уведомление", "Ошибка", "Готово", "Старт" };
        static const int TE[4] = { audio::SND_NOTIFY, audio::SND_ERROR, audio::SND_DONE, audio::SND_START };
        for (int i = 0; i < 4; ++i) {
            bTest[i] = add(new Button(TL[i], BTN_SECONDARY, "play"));
            int e = TE[i];
            bTest[i]->onClick = [e]() { audio::play((audio::Event)e); };
        }

        tz = add(new Dropdown());
        for (int i = 0; i < NTZ; ++i) tz->add(TZS[i].name);
        tz->selected = 3;
        for (int i = 0; i < NTZ; ++i) if (TZS[i].min == rtc::tzOffset()) tz->selected = i;
        tz->onChange = [self](int i) { rtc::setTzOffset(TZS[i].min); setCfgInt("tz", TZS[i].min); self->fillTime(); taskbarChanged(); self->invalidate(); };
        fDate = add(new TextField("ДД.ММ.ГГГГ"));
        fTime = add(new TextField("ЧЧ:ММ"));
        bSetTime = add(new Button("Установить", BTN_PRIMARY, "check"));
        bSetTime->onClick = [self]() { self->setTime(); };
        lanSw = add(new Switch(net::guestLan()));
        lanSw->onChange = [self]() { setCfgInt("net.linuxLan", self->lanSw->on); net::setGuestLan(self->lanSw->on); };
        ntpSw = add(new Switch(yvak::net::ntp::enabled()));
        ntpSw->onChange = [self]() { self->setAutoTime(self->ntpSw->on); };
        fillTime();

        bar2Sw = add(new Switch(secondBarOn()));
        bar2PosSeg = add(new Segmented());
        bar2PosSeg->add("Снизу"); bar2PosSeg->add("Сверху"); bar2PosSeg->add("Слева"); bar2PosSeg->add("Справа");
        bar2PosSeg->selected = secondBarPos();
        bar2SizeSl = add(new Slider(36, 96, secondBarSize()));
        bar2SizeSl->wheelAlways = false;
        auto applySecondBar = [self]() { setSecondBar(self->bar2Sw->on, self->bar2PosSeg->selected, self->bar2SizeSl->value); self->invalidate(); };
        bar2Sw->onChange = applySecondBar;
        bar2PosSeg->onChange = [self](int) { setSecondBar(self->bar2Sw->on, self->bar2PosSeg->selected, self->bar2SizeSl->value); self->invalidate(); };
        bar2SizeSl->onChange = applySecondBar;
        startDrop = add(new Dropdown());
        for (int i = 0; i < startIconCount(); ++i) startDrop->add(startIconLabel(i));
        startDrop->selected = startIconIndex();
        startDrop->onChange = [self](int i) {
            if (eq(startIconLabel(i), "Своя картинка") && !cfg("start.image", "")[0]) { self->pickStartPicture(); return; }
            setStartIcon(i);
        };
        startLabelF = add(new TextField("Пуск"));
        startLabelF->setText(startLabel());
        startLabelF->onChange = [self]() { setStartLabel(self->startLabelF->value()); };
        bStartPic = add(new Button("Выбрать картинку…", BTN_SECONDARY, "image"));
        bStartPic->onClick = [self]() { self->pickStartPicture(); };
        wallSeg = add(new Segmented());
        wallSeg->add("Основной"); wallSeg->add("Второй");
        wallSeg->selected = 0;
        wallSeg->onChange = [self](int) { self->invalidate(); };
        for (int i = 0; i < GPU_FEATURES; ++i) {
            gpuSw[i] = add(new Switch(cfgInt(GPU_KEYS[i], GPU_DEFAULT[i]) != 0));
            gpuSw[i]->onChange = [self, i]() { gpuFeatureSet(GPU_KEYS[i], self->gpuSw[i]->on); self->invalidate(); };
        }
        fBirth = add(new TextField("25.12.1999"));
        fBirth->setText(cfg("user.birthday", ""));
        fBirth->onChange = [self]() {
            Birthday b;
            const char* text = self->fBirth->value();
            if (!text[0] || parseBirthday(text, b)) setCfg("user.birthday", text);
        };
        partySw = add(new Switch(cfgInt("user.party", 1) != 0));
        partySw->onChange = [self]() { setCfgInt("user.party", self->partySw->on ? 1 : 0); };
        fpsSw = add(new Switch(cfgInt("fps.counter", 0) != 0));
        fpsSw->onChange = [self]() { setCfgInt("fps.counter", self->fpsSw->on ? 1 : 0); wm::setFpsCounter(self->fpsSw->on); };
        gfxSeg = add(new Segmented());
        gfxSeg->add("Авто"); gfxSeg->add("Лёгкий"); gfxSeg->add("Полный");
        gfxSeg->selected = iclamp(cfgInt("gfx.low", 0), 0, 2);
        gfxSeg->onChange = [](int i) { setCfgInt("gfx.low", i); applyGraphicsMode(); };
        desktopsSl = add(new Slider(1, 9, cfgInt("wm.desktops", 4)));
        desktopsSl->wheelAlways = false;
        desktopsSl->onChange = [self]() { setCfgInt("wm.desktops", self->desktopsSl->value); wm::setWorkspaceCount(self->desktopsSl->value); self->invalidate(); };
        barPosSeg = add(new Segmented());
        barPosSeg->add("Снизу");
        barPosSeg->add("Сверху");
        barPosSeg->add("Слева");
        barPosSeg->add("Справа");
        barPosSeg->selected = taskbarPos();
        barPosSeg->onChange = [self](int) { self->applyBar(); };
        barStyleSeg = add(new Segmented());
        barStyleSeg->add("Полоса");
        barStyleSeg->add("Пилюля");
        barStyleSeg->add("Жидкое стекло");
        barStyleSeg->selected = iclamp(taskbarLook().style, 0, BAR_STYLE_COUNT - 1);
        barStyleSeg->onChange = [self](int) { self->applyBar(); };
        barSizeSl = add(new Slider(36, 96, taskbarHeight()));
        barSizeSl->wheelAlways = false;
        barSizeSl->onChange = [self]() { self->applyBar(); };
        barLenSl = add(new Slider(30, 100, taskbarLook().length));
        barLenSl->wheelAlways = false;
        barLenSl->onChange = [self]() { self->applyBar(); };
        barHideSw = add(new Switch(taskbarAutohide()));
        barHideSw->onChange = [self]() { self->applyBar(); };
        const BarLook& bl = taskbarLook();
        const bool swOn[BAR_SW] = { bl.floating, bl.center, bl.seconds, bl.date,
            (bl.tray & TRAY_LAYOUT) != 0, (bl.tray & TRAY_NET) != 0, (bl.tray & TRAY_VOL) != 0, (bl.tray & TRAY_BELL) != 0 };
        for (int i = 0; i < SHELL_N; ++i) {
            Switch* sw = add(new Switch(cfgInt(SHELL_OPTS[i].key, SHELL_OPTS[i].def) != 0));
            shellSw[i] = sw;
            const char* key = SHELL_OPTS[i].key;
            sw->onChange = [sw, key]() { setCfgInt(key, sw->on); desktopRepaint(); };
        }
        for (int i = 0; i < BAR_SW; ++i) {
            barSw[i] = add(new Switch(swOn[i]));
            barSw[i]->onChange = [self]() { self->applyBar(); };
        }

        liveSw = add(new Switch(liveWallpaper()));
        liveSw->onChange = [self]() { setLiveWallpaper(self->liveSw->on); self->invalidate(); };

        bSave = add(new Button("Сохранить на диск сейчас", BTN_PRIMARY, "save"));
        bSave->onClick = [self]() { bool ok = fs::sync(); notify("Хранилище", ok ? "Все файлы записаны на диск." : "Не удалось записать на диск.", "hard-drive", ok ? N_OK : N_ERROR); self->invalidate(); };
        bBackup = add(new Button("Резервные копии", BTN_SECONDARY, "archive"));
        bBackup->onClick = []() { launch("backup"); };
        bOpenAbout = add(new Button("Открыть \"О системе\"", BTN_SECONDARY, "info"));
        bOpenAbout->onClick = []() { launch("about"); };
        bOpenUpdate = add(new Button("Обновление системы", BTN_PRIMARY, "refresh-cw"));
        bOpenUpdate->onClick = []() { launch("update"); };

        for (int i = 0; i < fb::outputCount(); ++i) draft[i] = fb::output(i)->config;
        scaleSeg = add(new Segmented());
        for (int percent : SCALES) { char b[8]; numStr(percent, b); scat2(b, "%", 8); scaleSeg->add(b); }
        scaleSeg->onChange = [self](int i) { self->applyScale(SCALES[i]); };
        bScaleAuto = add(new Button("Авто", BTN_SECONDARY, "sparkles"));
        bScaleAuto->onClick = [self]() { self->applyScale(outputScalePercent(self->outputSel)); };
        bDiagonal = add(new Button("Диагональ", BTN_SECONDARY, "monitor"));
        bDiagonal->onClick = [self]() {
            char now[16] = {};
            int tenths = outputDiagonal(self->outputSel);
            if (tenths) { numStr(tenths / 10, now); if (tenths % 10) { char d[4]; numStr(tenths % 10, d); scat2(now, ".", 16); scat2(now, d, 16); } }
            inputBox(self, "Диагональ монитора", "В дюймах, например 27 или 28.2. Пусто: брать из монитора.", now, [self](const char* s) {
                int tenths = 0, fraction = -1;
                for (; *s; ++s) {
                    if (*s == '.' || *s == ',') { if (fraction < 0) fraction = 0; continue; }
                    if (*s < '0' || *s > '9' || tenths > 100000) continue;
                    if (fraction == 0) { tenths = tenths * 10 + (*s - '0'); fraction = 1; }
                    else if (fraction < 0) tenths = tenths * 10 + (*s - '0');
                }
                if (fraction <= 0) tenths *= 10;
                setOutputDiagonal(self->outputSel, tenths);
                self->applyScale(outputScalePercent(self->outputSel));
            });
        };
        resDrop = add(new Dropdown());
        resDrop->onChange = [self](int i) {
            if (i < 0 || i >= self->resDrop->n) return;
            if (self->resBoot[i]) { self->bootW = self->resW[i]; self->bootH = self->resH[i]; self->editDisplay(); return; }
            self->bootW = self->bootH = 0;
            self->draft[self->outputSel].width = self->resW[i];
            self->draft[self->outputSel].height = self->resH[i]; self->editDisplay();
        };
        rotationDrop = add(new Dropdown());
        rotationDrop->add("0°"); rotationDrop->add("90°"); rotationDrop->add("180°"); rotationDrop->add("270°");
        rotationDrop->onChange = [self](int i) {
            auto& c = self->draft[self->outputSel];
            if ((c.rotation ^ i) & 1) { int w = c.width; c.width = c.height; c.height = w; }
            c.rotation = i; self->editDisplay();
        };
        fitSeg = add(new Segmented()); fitSeg->add("Пропорции"); fitSeg->add("Растянуть");
        fitSeg->onChange = [self](int i) { self->draft[self->outputSel].fit = i; self->editDisplay(); };
        outputSw = add(new Switch(true));
        outputSw->onChange = [self]() {
            auto& c = self->draft[self->outputSel];
            int other = -1;
            for (int i = 0; i < fb::outputCount(); ++i) if (i != self->outputSel && self->draft[i].enabled) other = i;
            if (!self->outputSw->on && other < 0) { self->outputSw->on = true; return; }
            c.enabled = self->outputSw->on;
            if (!c.enabled && c.primary) { c.primary = false; self->draft[other].primary = true; }
            self->editDisplay();
        };
        primaryBtn = add(new Button("Основной", BTN_SECONDARY, "star"));
        primaryBtn->onClick = [self]() {
            for (int i = 0; i < fb::outputCount(); ++i) self->draft[i].primary = i == self->outputSel;
            self->draft[self->outputSel].enabled = true; self->editDisplay();
        };
        layoutSegDisplay = add(new Segmented());
        layoutSegDisplay->add("Расширить"); layoutSegDisplay->add("Повторять");
        layoutSegDisplay->onChange = [self](int mode) {
            int x = 0;
            for (int i = 0; i < fb::outputCount(); ++i) {
                auto& c = self->draft[i]; c.x = mode ? 0 : x; c.y = 0;
                if (mode) { c.width = self->draft[self->outputSel].width; c.height = self->draft[self->outputSel].height; }
                if (c.enabled) x += c.width;
            }
            self->editDisplay();
        };
        displayApply = add(new Button("Применить", BTN_PRIMARY, "check"));
        displayApply->onClick = [self]() { self->applyDisplay(); };
        displayUndo = add(new Button("Отменить", BTN_SECONDARY));
        displayUndo->onClick = [self]() { self->undoDisplay(); };
        syncDisplay();
        seenOutputs = fb::outputCount();
        nvidia::Info cards[nvidia::MAX_CARDS];
        hasNvidia = nvidia::probe(cards, nvidia::MAX_CARDS) > 0;
        bSecond = add(new Button("Включить", BTN_PRIMARY, "monitor"));
        bSecond->onClick = [self]() {
            messageBox(self, "Второй монитор",
                       "Запустится прошивка видеокарты. На несколько секунд экран может застыть, в редких случаях погаснет до выключения компьютера.",
                       "Включить|Отмена", DLG_WARN, [self](int b) { if (b == 0) { secondMonitorStart(); self->invalidate(); } });
        };
        secondAutoSw = add(new Switch(cfgInt("display.gpuAuto", 1) != 0));
        secondAutoSw->onChange = [self]() { setCfgInt("display.gpuAuto", self->secondAutoSw->on ? 1 : 0); };
        nightSw = add(new Switch(cfgInt("display.night", 0) != 0));
        nightSw->onChange = [self]() { setCfgInt("display.night", self->nightSw->on ? 1 : 0); applyDisplayPrefs(); };
        warmSl = add(new Slider(10, 100, cfgInt("display.warmth", 50)));
        warmSl->onChange = [self]() { setCfgInt("display.warmth", self->warmSl->value); if (!self->nightSw->on) { self->nightSw->on = true; setCfgInt("display.night", 1); } applyDisplayPrefs(); self->invalidate(); };
        dimSl = add(new Slider(0, 60, cfgInt("display.dim", 0)));
        dimSl->onChange = [self]() { setCfgInt("display.dim", self->dimSl->value); applyDisplayPrefs(); self->invalidate(); };
        brightSl = add(new Slider(5, 100, backlight::available() ? backlight::get() : cfgInt("display.ddc", 100)));
        brightSl->onChange = [self]() {
            int v = self->brightSl->value;
            if (backlight::available()) { backlight::set(v); setCfgInt("display.backlight", v); }
            // Мониторы на NVIDIA: DDC/CI. Поток карты берёт последнее значение, лишние пропускает.
            if (secondMonitorState() == SECOND_DONE) { gpuMonitorsBrightness(v); setCfgInt("display.ddc", v); }
            self->invalidate();
        };
        textSeg = add(new Segmented());
        textSeg->add("Мелкий"); textSeg->add("Обычный"); textSeg->add("Крупный"); textSeg->add("Огромный");
        textSeg->selected = iclamp(cfgInt("display.text", 1), 0, 3);
        textSeg->onChange = [self](int i) {
            static const int TERM[4] = { 12, 14, 16, 20 }, NOTE[4] = { 13, 15, 18, 22 }, IDE[4] = { 12, 14, 16, 20 }, WEB[4] = { 90, 100, 125, 150 };
            setCfgInt("display.text", i);
            setCfgInt("term.font", TERM[i]); setCfgInt("notepad.font", NOTE[i]); setCfgInt("ide.font", IDE[i]); setCfgInt("browser.zoom", WEB[i]);
            notify("Размер текста", "Для новых окон", "a-large-small");
            self->invalidate();
        };

        speedSl = add(new Slider(1, 5, mouse::prefs().speed));
        speedSl->onChange = [self]() { setCfgInt("mouse.speed", self->speedSl->value); applyMousePrefs(); self->invalidate(); };
        scrollSl = add(new Slider(1, 3, mouse::prefs().scroll));
        scrollSl->onChange = [self]() { setCfgInt("mouse.scroll", self->scrollSl->value); applyMousePrefs(); self->invalidate(); };
        invertSw = add(new Switch(mouse::prefs().invert));
        invertSw->onChange = [self]() { setCfgInt("mouse.invert", self->invertSw->on ? 1 : 0); applyMousePrefs(); };
        midSw = add(new Switch(mouse::prefs().middleScroll));
        midSw->onChange = [self]() { setCfgInt("mouse.midscroll", self->midSw->on ? 1 : 0); applyMousePrefs(); };
        nativeSw = add(new Switch(mouse::prefs().native));
        nativeSw->onChange = [self]() { setCfgInt("mouse.native", self->nativeSw->on ? 1 : 0); applyMousePrefs(); self->invalidate(); };
        tapSw = add(new Switch(mouse::prefs().tap));
        tapSw->onChange = [self]() { setCfgInt("mouse.tap", self->tapSw->on ? 1 : 0); applyMousePrefs(); };
        edgeSw = add(new Switch(mouse::prefs().edge));
        edgeSw->onChange = [self]() { setCfgInt("mouse.edge", self->edgeSw->on ? 1 : 0); applyMousePrefs(); };
        tpDragSw = add(new Switch(mouse::prefs().tpDrag));
        tpDragSw->onChange = [self]() { setCfgInt("touchpad.drag", self->tpDragSw->on ? 1 : 0); applyMousePrefs(); };
        tpNatSw = add(new Switch(mouse::prefs().tpNatural));
        tpNatSw->onChange = [self]() { setCfgInt("touchpad.natural", self->tpNatSw->on ? 1 : 0); applyMousePrefs(); };
        tpSpeedSl = add(new Slider(1, 5, mouse::prefs().tpSpeed));
        tpSpeedSl->onChange = [self]() { setCfgInt("touchpad.speed", self->tpSpeedSl->value); applyMousePrefs(); self->invalidate(); };
        tpScrollSl = add(new Slider(1, 5, mouse::prefs().tpScroll));
        tpScrollSl->onChange = [self]() { setCfgInt("touchpad.scroll", self->tpScrollSl->value); applyMousePrefs(); self->invalidate(); };

        ifDrop = add(new Dropdown());
        ifDrop->onChange = [self](int) { self->fillNet(); self->invalidate(); };
        fIp = add(new TextField("Адрес, напр. 192.168.1.50"));
        fMask = add(new TextField("Маска, 255.255.255.0"));
        fGw = add(new TextField("Шлюз"));
        fDns = add(new TextField("DNS"));
        bStatic = add(new Button("Задать вручную", BTN_PRIMARY, "check"));
        bStatic->onClick = [self]() { self->setStatic(); };
        bDhcp = add(new Button("Автоматически (DHCP)", BTN_SECONDARY, "rotate-cw"));
        bDhcp->onClick = [self]() { net::Netif* n = self->curIf(); if (n) { net::setStatic(n, 0, 0, 0, 0); net::renew(n); notify("Сеть", "Запрошен адрес по DHCP.", "network"); } };
        bRenew = add(new Button("Обновить адрес", BTN_SECONDARY, "refresh-cw"));
        bRenew->onClick = [self]() { net::Netif* n = self->curIf(); if (n) { net::renew(n); notify("Сеть", "Адрес запрошен заново.", "network"); } };

        bSaveLog = add(new Button("Сохранить отчёт", BTN_PRIMARY, "save"));
        bSaveLog->onClick = [self]() { self->saveReport(); };
        bRefreshLog = add(new Button("Обновить", BTN_SECONDARY, "rotate-cw"));
        bRefreshLog->onClick = [self]() { self->npci = scanPci(self->pciRows, 64); self->logScroll = 0; self->invalidate(); };

        refreshWallpapers();
        nthumbs = imin(24, wallpaperCount());
        extraPagesBuild(this);
        setTimer(1000);
        showPage(0);
    }

    ~Settings() override { if (displayDeadline) undoDisplay(); }

    int wallOutput() const { return wallSeg->selected == 1 ? fb::secondaryOutput() : fb::primaryOutput(); }

    static constexpr int SCALES[] = {100, 125, 150, 175, 200, 250};
    void applyScale(int percent) {
        const auto* o = fb::output(outputSel); if (!o) return;
        auto& c = draft[outputSel];
        int w = (c.rotation & 1) ? o->nativeHeight : o->nativeWidth;
        int h = (c.rotation & 1) ? o->nativeWidth : o->nativeHeight;
        if (w*100/percent < 800 || h*100/percent < 600) { syncDisplay(); return; }
        c.width = w*100/percent; c.height = h*100/percent; editDisplay();
    }

    void editDisplay() {
        displayDirty = true;
        if (layoutSegDisplay->selected == 1) {
            for (int i = 0; i < fb::outputCount(); ++i) {
                draft[i].x = draft[i].y = 0;
                draft[i].width = draft[outputSel].width; draft[i].height = draft[outputSel].height;
            }
        }
        syncDisplay(); invalidate();
    }
    void syncDisplay() {
        const auto* o = fb::output(outputSel);
        bool available = o != nullptr;
        Widget* controls[] = {scaleSeg, resDrop, rotationDrop, fitSeg, outputSw, primaryBtn, layoutSegDisplay};
        for (auto* w : controls) w->enabled = available && !displayDeadline;
        displayApply->enabled = available && (displayDirty || displayDeadline);
        displayUndo->enabled = displayDirty || displayDeadline;
        if (!o) return;
        auto& c = draft[outputSel];
        resDrop->n = 0;
        auto addRes = [this](int w, int h, bool boot = false) {
            if (resDrop->n >= 24) return;
            for (int i = 0; i < resDrop->n; ++i) if (resW[i] == w && resH[i] == h) return;
            char text[48], n[16]; numStr(w, text); scat2(text, " × ", 48); numStr(h, n); scat2(text, n, 48);
            // Пропорции подписываем, только если они узнаваемые.
            static const struct { int a, b; const char* name; } ratios[] = {
                {16,9,"16:9"},{16,10,"16:10"},{4,3,"4:3"},{5,4,"5:4"},{3,2,"3:2"},{21,9,"21:9"},{32,9,"32:9"},{1,1,"1:1"}};
            for (const auto& r : ratios) {
                int d = w * r.b - h * r.a; if (d < 0) d = -d;
                if (d * 100 <= h * r.a * 2) { scat2(text, "  ", 48); scat2(text, r.name, 48); break; }
            }
            int i = resDrop->n; resW[i] = w; resH[i] = h; resBoot[i] = boot; resDrop->add(text);
        };
        int nw = c.rotation & 1 ? o->nativeHeight : o->nativeWidth;
        int nh = c.rotation & 1 ? o->nativeWidth : o->nativeHeight;
        struct Cand { int w, h; bool boot; } cand[64]; int nc = 0;
        cand[nc++] = {nw, nh, false};
        // Другой видеорежим монитора включается только перезагрузкой.
        if (!(c.rotation & 1))
            for (int i = 0; i < o->modeCount && nc < 64; ++i)
                if (o->modeWidth[i] != nw || o->modeHeight[i] != nh) cand[nc++] = {o->modeWidth[i], o->modeHeight[i], true};
        static const int sizes[][2] = {{3840,2160},{3440,1440},{2560,1440},{2560,1080},{1920,1200},{1920,1080},{1680,1050},{1600,900},{1440,900},{1280,1024},{1280,800},{1280,720},{1024,768}};
        for (const auto& size : sizes) {
            int w = c.rotation & 1 ? size[1] : size[0], h = c.rotation & 1 ? size[0] : size[1];
            if (w <= nw && h <= nh && w >= 800 && h >= 600 && nc < 64) cand[nc++] = {w, h, false};
        }
        for (int i = 0; i < nc; ++i)
            for (int j = i + 1; j < nc; ++j)
                if ((u64)cand[j].w * cand[j].h > (u64)cand[i].w * cand[i].h) { Cand t = cand[i]; cand[i] = cand[j]; cand[j] = t; }
        addRes(c.width, c.height);
        for (int i = 0; i < nc; ++i) addRes(cand[i].w, cand[i].h, cand[i].boot);
        resDrop->selected = 0;
        for (int i = 0; bootW && i < resDrop->n; ++i) if (resBoot[i] && resW[i] == bootW && resH[i] == bootH) resDrop->selected = i;
        displayApply->setText(bootW ? "Перезагрузить" : displayDeadline ? "Сохранить" : "Применить");
        rotationDrop->selected = c.rotation; fitSeg->selected = c.fit; outputSw->on = c.enabled;
        primaryBtn->enabled = !displayDeadline && !c.primary;
        layoutSegDisplay->enabled = !displayDeadline && fb::outputCount() > 1;
        scaleSeg->selected = -1;
        for (int i = 0; i < 6; ++i) if (c.width == nw*100/SCALES[i] && c.height == nh*100/SCALES[i]) scaleSeg->selected = i;
        char autoText[24] = "Авто: ", number[8];
        numStr(outputScalePercent(outputSel), number); scat2(autoText, number, 24); scat2(autoText, "%", 24);
        bScaleAuto->setText(autoText);
    }
    void applyDisplay() {
        if (bootW) {
            if (!tryBootMode(bootW, bootH)) { notify("Дисплей", "Не удалось изменить разрешение", "monitor", N_WARN); return; }
            reboot(); return;
        }
        if (displayDeadline) {
            displayDeadline = 0; displayDirty = false; saveDisplayLayout();
            displayApply->setText("Применить"); syncDisplay(); invalidate(); return;
        }
        for (int i = 0; i < fb::outputCount(); ++i) savedDisplay[i] = fb::output(i)->config;
        if (!fb::configureOutputs(draft, fb::outputCount())) {
            notify("Дисплей", "Не удалось применить", "monitor", N_WARN); return;
        }
        displayDeadline = wm::nowMs()+15000;
        displayChanged();
        for (int i = 0; i < fb::outputCount(); ++i) draft[i] = fb::output(i)->config;
        displayApply->setText("Сохранить"); syncDisplay(); layout();
    }
    void undoDisplay() {
        if (displayDeadline) {
            if (!fb::configureOutputs(savedDisplay, fb::outputCount())) {
                notify("Дисплей", "Не удалось вернуть настройки", "monitor", N_WARN); return;
            }
            displayDeadline = 0; displayChanged();
        }
        for (int i = 0; i < fb::outputCount(); ++i) draft[i] = fb::output(i)->config;
        bootW = bootH = 0;
        displayDirty = false; displayApply->setText("Применить"); displayUndo->setText("Отменить"); syncDisplay(); layout();
    }
    void paintMonitors(Painter& p, int x, int y) {
        const auto& t = theme();
        monitorCanvas = Rect(x, y, cw(), 208);
        p.fillRound(monitorCanvas, 8, t.card); p.strokeRound(monitorCanvas, 8, 2, t.ink);
        if (!fb::outputCount()) return;
        int minX = draft[0].x, minY = draft[0].y, maxX = minX+draft[0].width, maxY = minY+draft[0].height;
        for (int i = 0; i < fb::outputCount(); ++i) {
            minX = imin(minX,draft[i].x); minY = imin(minY,draft[i].y);
            maxX = imax(maxX,draft[i].x+draft[i].width); maxY = imax(maxY,draft[i].y+draft[i].height);
        }
        if (dragMonitor < 0) {
            previewDiv = imax(1, imax((maxX-minX+cw()-49)/(cw()-48), (maxY-minY+151)/152));
            previewOriginX = x+(cw()-(maxX-minX)/previewDiv)/2-minX/previewDiv;
            previewOriginY = y+(208-(maxY-minY)/previewDiv)/2-minY/previewDiv;
        }
        auto state = p.save(); p.clipRect(monitorCanvas);
        for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < fb::outputCount(); ++i) {
            if ((i == outputSel) != (pass == 1)) continue;
            const auto& c = draft[i];
            Rect r(previewOriginX+c.x/previewDiv, previewOriginY+c.y/previewDiv, imax(24,c.width/previewDiv), imax(24,c.height/previewDiv));
            monitorR[i] = r;
            p.fillRound(r, 6, i == outputSel ? t.accentSoft : t.window);
            p.strokeRound(r, 6, i == outputSel ? 3 : 1, c.enabled ? t.ink : t.textDim);
            char num[8]; numStr(i+1,num);
            p.textIn(r, num, fonts().title, c.enabled ? t.text : t.textDim, AL_CENTER|AL_VCENTER);
            if (c.primary) p.icon("star",16,r.x+8,r.y+8,t.text);
            if (!c.enabled) p.icon("power",16,r.right()-24,r.y+8,t.textDim);
        }
        p.restore(state);
    }
    void displayMouse(const MouseEvent& e) {
        if (displayDeadline) return;
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && monitorCanvas.contains(e.x,e.y)) {
            int hit = -1;
            // Совпадающие экраны в режиме зеркала перебираем по кругу.
            for (int j = 1; j <= fb::outputCount(); ++j) {
                int i = (outputSel+j)%fb::outputCount(); if (monitorR[i].contains(e.x,e.y)) { hit=i; break; }
            }
            if (hit < 0) return;
            outputSel=hit; dragMonitor=hit; dragStartX=e.x; dragStartY=e.y;
            dragOutputX=draft[hit].x; dragOutputY=draft[hit].y; syncDisplay(); invalidate();
        } else if (e.type == MOUSE_MOVE && dragMonitor >= 0 && (e.buttons & BTN_LEFT)) {
            auto& c = draft[dragMonitor];
            c.x = iclamp(dragOutputX+(e.x-dragStartX)*previewDiv,-12000,12000);
            c.y = iclamp(dragOutputY+(e.y-dragStartY)*previewDiv,-6000,6000);
            layoutSegDisplay->selected=0; displayDirty=true; displayApply->enabled=true; displayUndo->enabled=true; invalidate();
        } else if ((e.type == MOUSE_UP || e.type == MOUSE_LEAVE) && dragMonitor >= 0) {
            auto& c=draft[dragMonitor];
            for (int i=0;i<fb::outputCount();++i) if (i!=dragMonitor && draft[i].enabled) {
                const auto& b=draft[i]; int snap=previewDiv*12;
                int xs[]={b.x+b.width,b.x-c.width,b.x}; int ys[]={b.y+b.height,b.y-c.height,b.y,b.y+b.height-c.height};
                for (int v:xs) if (iabs(c.x-v)<snap) {c.x=v;break;}
                for (int v:ys) if (iabs(c.y-v)<snap) {c.y=v;break;}
            }
            dragMonitor=-1; invalidate();
        }
    }

    void pickStartPicture() {
        Settings* self = this;
        fileDialog(this, FD_OPEN, "Картинка для кнопки Пуск", "~/Картинки", nullptr, [self](const char* path) {
            if (!path || !path[0]) { self->startDrop->selected = startIconIndex(); self->invalidate(); return; }
            setStartImage(path);
            self->startDrop->selected = startIconIndex();
            self->invalidate();
        });
    }

    // Закреплённые программы: плитки со значками, щелчок убирает, "+" показывает остальные.
    static constexpr int PIN_TILE = 48, PIN_STEP = 56, PIN_CAPTION = 34, MAX_PINS = 16;
    int pinCols() const { return imax(1, (cw() + PIN_STEP - PIN_TILE) / PIN_STEP); }
    int pinRows(int n) const { return (n + pinCols() - 1) / pinCols(); }
    int pinHeight() const {
        const int top = pinRows(pinnedCount() + 1) * PIN_STEP + PIN_CAPTION;
        return pinMore ? top + pinRows(appCount() - pinnedCount()) * PIN_STEP : top;
    }
    Rect pinTile(int i, int x, int y) const { return Rect(x + i % pinCols() * PIN_STEP, y + i / pinCols() * PIN_STEP, PIN_TILE, PIN_TILE); }
    // Плитка под курсором: номер программы, PIN_PLUS или -1.
    static constexpr int PIN_PLUS = -2;
    template <typename F> void eachPin(int x, int y, F f) const {
        int k = 0;
        for (; k < pinnedCount(); ++k) for (int a = 0; a < appCount(); ++a) if (eq(appAt(a)->id, pinnedAt(k))) f(a, pinTile(k, x, y), true);
        f(PIN_PLUS, pinTile(k, x, y), false);
        if (!pinMore) return;
        const int low = y + pinRows(k + 1) * PIN_STEP + PIN_CAPTION;
        int m = 0;
        for (int a = 0; a < appCount(); ++a) if (!isPinned(appAt(a)->id)) f(a, pinTile(m++, x, low), false);
    }
    void paintPins(Painter& p, int x, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(x, y - 24, "Закреплённые программы", F.body, t.textDim);
        eachPin(x, y, [&](int a, Rect r, bool pinned) {
            const bool hot = a == pinHover;
            p.fillRound(r, RADIUS_S, hot ? t.hover : t.card);
            p.strokeRound(r, RADIUS_S, 2, hot ? t.accent : pinned ? t.ink : t.divider);
            if (a == PIN_PLUS) p.iconCentered(pinMore ? "chevron-up" : "plus", 22, r, t.text);
            else p.icon(appAt(a)->icon, 32, r.x + 8, r.y + 8);
        });
        char s[128];
        const char* hint = pinMore ? "Верхний ряд на панели, нижние можно добавить" : "Щёлкните по значку, чтобы убрать его с панели";
        if (pinHover == PIN_PLUS) hint = pinMore ? "Свернуть список" : "Добавить программу";
        if (pinHover >= 0) {
            const bool on = isPinned(appAt(pinHover)->id);
            scopy(s, ui::locale::tr(appAt(pinHover)->name), sizeof(s));
            const int l = (int)strlen(s);
            scopy(s + l, ui::locale::part(on ? ": убрать с панели" : pinnedCount() >= MAX_PINS ? ": на панели уже 16 программ" : ": закрепить на панели"), (int)sizeof(s) - l);
            hint = s;
        }
        p.textIn(Rect(x, y + pinRows(pinnedCount() + 1) * PIN_STEP - 2, cw(), 24), hint, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    bool pinMouse(const MouseEvent& e) {
        int hit = -1;
        if (e.type != MOUSE_LEAVE && e.y >= 96) eachPin(cx(), 108 - scroll + BAR_PIN_Y, [&](int a, Rect r, bool) { if (r.contains(e.x, e.y)) hit = a; });
        if (hit != pinHover) { pinHover = hit; invalidate(); }
        if (hit == -1 || e.type != MOUSE_DOWN || e.button != BTN_LEFT) return false;
        if (hit == PIN_PLUS) pinMore = !pinMore;
        else setPinned(appAt(hit)->id, !isPinned(appAt(hit)->id));
        pinHover = -1;
        layout(); invalidate();
        return true;
    }

    // Карточка "Кнопка Пуск" идёт последней на странице панели.
    int startCardY() const { return BAR_PIN_Y + pinHeight() + 16 + (fb::outputCount() > 1 ? 184 : 0); }

    void applyBar() {
        BarLook l;
        l.pos = barPosSeg->selected;
        l.style = barStyleSeg->selected;
        l.size = barSizeSl->value;
        l.length = barLenSl->value;
        l.hide = barHideSw->on;
        l.floating = barSw[0]->on;
        l.center = barSw[1]->on;
        l.seconds = barSw[2]->on;
        l.date = barSw[3]->on;
        l.tray = (barSw[4]->on ? TRAY_LAYOUT : 0u) | (barSw[5]->on ? TRAY_NET : 0u) | (barSw[6]->on ? TRAY_VOL : 0u) | (barSw[7]->on ? TRAY_BELL : 0u);
        setTaskbarLook(l);
        layout();
        invalidate();
    }

    void fillTime() {
        rtc::DateTime d = rtc::local();
        char b[16]; int k = 0;
        auto two = [&](int v) { b[k++] = (char)('0' + v / 10 % 10); b[k++] = (char)('0' + v % 10); };
        two(d.day); b[k++] = '.'; two(d.month); b[k++] = '.'; two(d.year / 100); two(d.year % 100); b[k] = 0;
        fDate->setText(b);
        k = 0; two(d.hour); b[k++] = ':'; two(d.minute); b[k] = 0;
        fTime->setText(b);
    }

    void setAutoTime(bool on) {
        setCfgInt("ntp.auto", on ? 1 : 0);
        yvak::net::ntp::setEnabled(on);
        ntpSw->on = on;
        invalidate();
    }

    // Что сказать под переключателем: когда сверяли, с кем, или почему не вышло.
    void autoTimeText(char* out, int cap) {
        out[0] = 0;
        if (!ntpSw->on) { scat2(out, "Выключено, часы идут по компьютеру.", cap); return; }
        yvak::net::ntp::State s = yvak::net::ntp::state();
        if (s.error[0]) { scat2(out, "Не получилось: ", cap); scat2(out, s.error, cap); return; }
        if (!s.synced) { scat2(out, "Сверю, как только появится сеть.", cap); return; }
        rtc::DateTime d = rtc::localFromEpoch(s.at);
        char hm[8] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
        scat2(out, "Сверено в ", cap);
        scat2(out, hm, cap);
        scat2(out, ", ", cap);
        scat2(out, s.server, cap);
    }

    void setTime() {
        const char* d = fDate->value(); const char* t = fTime->value();
        auto num = [](const char*& p) { int v = 0; while (*p && (*p < '0' || *p > '9')) ++p; while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0'); return v; };
        rtc::DateTime dt;
        dt.day = num(d); dt.month = num(d); dt.year = num(d);
        dt.hour = num(t); dt.minute = num(t); dt.second = 0;
        if (dt.year < 100) dt.year += 2000;
        if (dt.month < 1 || dt.month > 12 || dt.day < 1 || dt.day > rtc::daysInMonth(dt.year, dt.month) || dt.hour > 23 || dt.minute > 59 || dt.year < 2000) {
            messageBox(this, "Дата и время", "Проверьте формат: дата ДД.ММ.ГГГГ, время ЧЧ:ММ.", "ОК", DLG_WARN, nullptr);
            return;
        }
        dt.weekday = rtc::weekdayOf(dt.year, dt.month, dt.day);
        setAutoTime(false);                 // иначе через час часы вернулись бы обратно
        rtc::setLocal(dt);
        notify("Дата и время", "Время изменено.", "clock", N_OK);
        taskbarChanged();
        invalidate();
    }

    void changePass() {
        if (!checkPassword(fOld->value())) { passMsg->role = 4; passMsg->setText("Текущий пароль не подходит"); return; }
        if (strcmp(fNew1->value(), fNew2->value()) != 0) { passMsg->role = 4; passMsg->setText("Новые пароли не совпадают"); return; }
        setPassword(fNew1->value());
        fOld->setText(""); fNew1->setText(""); fNew2->setText("");
        passMsg->role = 5;
        passMsg->setText(passwordSet() ? "Пароль изменён" : "Пароль удалён");
    }

    net::Netif* curIf() { int i = ifDrop->selected; return i >= 0 && i < net::ifCount() ? net::ifAt(i) : nullptr; }
    int ifCardsH() const { int n = net::ifCount(); return n ? n * 112 + 8 : 128; }
    static bool hasWifi() { return net::wifi::available() || net::iwl::present() || net::wificard::present(); }
    int wifiCardH() const { return hasWifi() ? 132 + imax(1, imin(net::wifi::savedCount(), 8)) * 34 + 12 : 0; }
    int netCardsH() const { return ifCardsH() + wifiCardH(); }
    void fillIfList() {
        int keep = ifDrop->selected;
        ifDrop->n = 0;
        for (int i = 0; i < net::ifCount() && i < 24; ++i) {
            net::Netif* n = net::ifAt(i);
            char b[48]; scopy(b, n->name, 16); scat2(b, " - ", 48); scat2(b, n->desc, 48);
            ifDrop->add(b);
        }
        if (!ifDrop->n) ifDrop->add("Сетевых карт нет");
        ifDrop->selected = iclamp(keep, 0, ifDrop->n - 1);
        netVer = net::version();
        fillNet();
    }
    void fillNet() {
        net::Netif* n = curIf();
        char b[20];
        if (!n) { fIp->setText(""); fMask->setText(""); fGw->setText(""); fDns->setText(""); return; }
        net::ipStr(n->ip, b); fIp->setText(n->ip ? b : "");
        net::ipStr(n->mask, b); fMask->setText(n->mask ? b : "255.255.255.0");
        net::ipStr(n->gw, b); fGw->setText(n->gw ? b : "");
        net::ipStr(n->dns, b); fDns->setText(n->dns ? b : "");
    }
    void setStatic() {
        net::Netif* n = curIf();
        if (!n) return;
        u32 ip, mask, gw = 0, dns = 0;
        if (!net::parseIp(fIp->value(), ip) || !net::parseIp(fMask->value(), mask) ||
            (fGw->length() && !net::parseIp(fGw->value(), gw)) || (fDns->length() && !net::parseIp(fDns->value(), dns))) {
            messageBox(this, "Сеть", "Нужно четыре числа через точку, например 192.168.1.50", "ОК", DLG_WARN, nullptr);
            return;
        }
        net::setStatic(n, ip, mask, gw, dns);
        notify("Сеть", "Адрес задан вручную.", "network", N_OK);
        invalidate();
    }

    void saveReport() {
        int cap = 256 * 1024;
        char* b = static_cast<char*>(allocBytes((u64)cap));
        if (!b) return;
        b[0] = 0;
        char t[160], n1[24];
        const hw::Cpu& cpu = hw::cpu();
        scat2(b, "ЫвакОС " YVAK_VERSION " - отчёт о системе\n\nКомпьютер: ", cap); scat2(b, board::name(), cap);
        if (board::mostech()) scat2(b, " (панель Мостех)", cap);
        scat2(b, "\nПроцессор: ", cap); scat2(b, cpu.brand, cap); scat2(b, "\n", cap);
        numStr(heap::usedBytes() >> 20, n1); scat2(b, "Куча: занято ", cap); scat2(b, n1, cap);
        numStr(heap::totalBytes() >> 20, n1); scat2(b, " из ", cap); scat2(b, n1, cap); scat2(b, " МиБ\n", cap);
        numStr(fb::hwWidth(), n1); scat2(b, "Экран: ", cap); scat2(b, n1, cap); numStr(fb::hwHeight(), n1); scat2(b, "x", cap); scat2(b, n1, cap);
        scat2(b, "\nПодсветка: ", cap); scat2(b, backlight::info(), cap);
        mouse::Info mi = mouse::info();
        scat2(b, "\nМышь PS/2: id ", cap); numStr((u64)(mi.id < 0 ? 0 : mi.id), n1); scat2(b, n1, cap);
        scat2(b, mi.wheel ? ", колесо есть" : ", колеса нет", cap);
        { const char* h = "0123456789abcdef"; char e[16] = { ' ', 'E', '7', ':', ' ', h[mi.e7[0] >> 4], h[mi.e7[0] & 15], ' ', h[mi.e7[1] >> 4], h[mi.e7[1] & 15], ' ', h[mi.e7[2] >> 4], h[mi.e7[2] & 15], 0 }; scat2(b, e, cap); }
        if (mi.alps) scat2(b, " (ALPS)", cap);
        if (mi.synaptics) scat2(b, " (Synaptics)", cap);
        { const char* h = "0123456789abcdef"; char e[16] = { ' ', 'E', 'C', ':', ' ', h[mi.ec[0] >> 4], h[mi.ec[0] & 15], ' ', h[mi.ec[1] >> 4], h[mi.ec[1] & 15], ' ', h[mi.ec[2] >> 4], h[mi.ec[2] & 15], 0 }; scat2(b, e, cap); }
        numStr((u64)mi.proto, n1); scat2(b, ", версия ", cap); scat2(b, n1, cap);
        numStr(mi.packets, n1); scat2(b, ", пакетов ", cap); scat2(b, n1, cap);
        numStr(mi.wheelEvents, n1); scat2(b, ", прокруток ", cap); scat2(b, n1, cap);
        numStr(mi.usbEvents, n1); scat2(b, ", USB-событий ", cap); scat2(b, n1, cap);
        scat2(b, "\n\nУстройства PCI:\n", cap);
        npci = scanPci(pciRows, 64);
        for (int i = 0; i < npci; ++i) {
            const PciRow& r = pciRows[i];
            char v[8], d[8]; hex4(r.vendor, v); hex4(r.device, d);
            t[0] = 0;
            numStr(r.bus, n1); scat2(t, n1, 160); scat2(t, ":", 160); numStr(r.slot, n1); scat2(t, n1, 160); scat2(t, ".", 160); numStr(r.func, n1); scat2(t, n1, 160);
            scat2(t, "  ", 160); scat2(t, v, 160); scat2(t, ":", 160); scat2(t, d, 160); scat2(t, "  ", 160);
            scat2(t, pciClassName(r.cls, r.sub), 160); scat2(t, " - ", 160); scat2(t, pciVendorName(r.vendor), 160);
            scat2(t, " ", 160); scat2(t, pciKnown(r.vendor, r.device), 160); scat2(t, "\n", 160);
            scat2(b, t, cap);
        }
        scat2(b, "\nСеть:\n", cap);
        for (int i = 0; i < net::ifCount(); ++i) {
            net::Netif* n = net::ifAt(i);
            char ip[20], mac[20]; net::ipStr(n->ip, ip); net::macStr(n->mac, mac);
            scat2(b, n->name, cap); scat2(b, " ", cap); scat2(b, n->desc, cap); scat2(b, " MAC ", cap); scat2(b, mac, cap);
            scat2(b, n->link ? " связь есть, IP " : " связи нет, IP ", cap); scat2(b, ip, cap); scat2(b, "\n", cap);
        }
        scat2(b, "\nДиски:\n", cap);
        for (int d = 0; d < blk::MAX_DEV; ++d) {
            blk::Info inf = blk::info(d);
            if (!inf.present) continue;
            numStr((u64)d, n1); scat2(b, n1, cap); scat2(b, ": ", cap); scat2(b, blk::kindName(inf.kind), cap); scat2(b, " ", cap); scat2(b, inf.model, cap);
            numStr(inf.sectors / 2048, n1); scat2(b, ", ", cap); scat2(b, n1, cap); scat2(b, " МБ", cap);
            if (d == blk::systemDev()) scat2(b, ", системный", cap);
            scat2(b, "\n", cap);
            part::Part ps[part::MAX_PARTS];
            int np = part::scan(d, ps, part::MAX_PARTS);
            for (int k = 0; k < np; ++k) {
                numStr((u64)ps[k].index, n1); scat2(b, "   раздел ", cap); scat2(b, n1, cap); scat2(b, ": ", cap); scat2(b, vol::fsName(ps[k].fs), cap);
                numStr(ps[k].count / 2048, n1); scat2(b, ", ", cap); scat2(b, n1, cap); scat2(b, " МБ", cap);
                if (ps[k].esp) scat2(b, ", EFI", cap);
                if (ps[k].yvak) scat2(b, ", YVAK", cap);
                scat2(b, "\n", cap);
            }
        }
        scat2(b, "\nUSB: устройств HID ", cap); numStr((u64)xhci::devices(), n1); scat2(b, n1, cap); scat2(b, "\n", cap);
        for (int i = 0; i < xhci::usbMaxDisks(); ++i) if (xhci::usbDiskAt(i)) {
            scat2(b, "  накопитель ", cap); scat2(b, xhci::usbDiskVendor(i), cap); scat2(b, " ", cap); scat2(b, xhci::usbDiskProduct(i), cap); scat2(b, "\n", cap);
        }
        scat2(b, "--- журнал xHCI ---\n", cap); scat2(b, xhci::dbgText(), cap);
        scat2(b, "\n\nЖурнал ядра (dmesg):\n", cap);
        scat2(b, klog::text(), cap);
        fs::Node* dir = userDir("Документы");
        char fn[96];
        fs::uniqueName(dir, "отчёт-ЫвакОС", ".txt", fn, sizeof(fn));
        bool ok = dir && writeAll(dir, fn, b, (int)strlen(b));
        bool esp = mount::saveToBootEsp("YVAK-REPORT.txt", b, strlen(b));
        freeBytes(b);
        if (esp) notify("Отчёт сохранён", "На флешке: YVAK-REPORT.txt (видно с любого компьютера) и в Документах.", "save", N_OK);
        else if (ok) { char m[160]; scopy(m, "Документы/", 160); scat2(m, fn, 160); notify("Отчёт сохранён", m, "save", N_OK); }
        else notify("Отчёт", "Не удалось сохранить.", "save", N_ERROR);
    }

    static constexpr int PAGE_TOP = 96;      // ниже заголовка страницы

    void showPage(int p) {
        if (displayDeadline && p != P_DISPLAY) undoDisplay();
        dragMonitor = -1;
        page = p;
        scroll = 0;
        nav->selected = navIndexForPage(p);
        extraPagesShow(isExtra(p) ? p - P_EXTRA : -1);
        Widget* acc[] = { fName, bName, fOld, fNew1, fNew2, bPass, passMsg };
        for (Widget* w : acc) w->visible = p == P_ACCOUNT;
        fBirth->visible = partySw->visible = p == P_ACCOUNT;
        Widget* snd[] = { vol, mute, boostSw, bTest[0], bTest[1], bTest[2], bTest[3] };
        for (Widget* w : snd) w->visible = p == P_SOUND;
        Widget* tm[] = { tz, fDate, fTime, bSetTime, ntpSw };
        for (Widget* w : tm) w->visible = p == P_TIME;
        barStyleSeg->visible = p == P_TASKBAR;
        barPosSeg->visible = barSizeSl->visible = barLenSl->visible = barHideSw->visible = p == P_TASKBAR;
        for (int i = 0; i < BAR_SW; ++i) barSw[i]->visible = p == P_TASKBAR;
        for (int i = 0; i < SHELL_N; ++i) shellSw[i]->visible = p == P_SHELL;
        liveSw->visible = p == P_LOOK;
        bSave->visible = bBackup->visible = p == P_STORAGE;
        bOpenAbout->visible = bOpenUpdate->visible = p == P_ABOUT;
        bSecond->visible = secondAutoSw->visible = p == P_DISPLAY && hasNvidia;
        for (Switch* w : gpuSw) w->visible = p == P_DISPLAY && hasNvidia;
        bar2Sw->visible = bar2PosSeg->visible = bar2SizeSl->visible = p == P_TASKBAR && fb::outputCount() > 1;
        startDrop->visible = startLabelF->visible = bStartPic->visible = p == P_TASKBAR;
        wallSeg->visible = p == P_LOOK && fb::outputCount() > 1;
        Widget* disp[] = { fpsSw, gfxSeg, desktopsSl, bScaleAuto, bDiagonal, scaleSeg, nightSw, warmSl, dimSl, textSeg, resDrop, rotationDrop, fitSeg, outputSw, primaryBtn, layoutSegDisplay, displayApply, displayUndo };
        for (Widget* w : disp) w->visible = p == P_DISPLAY;
        brightSl->visible = p == P_DISPLAY && brightAvailable();
        Widget* ms[] = { speedSl, scrollSl, invertSw, midSw, nativeSw, tapSw, edgeSw,
                         tpDragSw, tpNatSw, tpSpeedSl, tpScrollSl };
        for (Widget* w : ms) w->visible = p == P_MOUSE;
        Widget* nw[] = { ifDrop, fIp, fMask, fGw, fDns, bStatic, bDhcp, bRenew, lanSw };
        for (Widget* w : nw) w->visible = p == P_NET;
        bSaveLog->visible = bRefreshLog->visible = p == P_SYSTEM;
        if (p == P_NET) fillIfList();
        if (p == P_SYSTEM) npci = scanPci(pciRows, 64);
        if (p == P_ACCOUNT) { fName->setText(userName()); nAv = avatarChoices(avs, 40); }
        layout();
    }

    int cx() const { return 280; }
    int avatarCols() const { return imax(1, (cw() - 48) / 58); }
    int avatarCardH() const { return 96 + ((nAv + avatarCols() - 1) / avatarCols()) * 58; }
    Rect avatarRect(int i, int ay) const { return Rect(cx() + 24 + (i % avatarCols()) * 58, ay + 86 + (i / avatarCols()) * 58, 48, 48); }
    bool dropHot = false;

    static bool imagePath(const char* s) {
        int n = (int)strlen(s);
        const char* e = n > 5 ? s + n - 5 : s;
        for (; *e && *e != '.'; ++e) {}
        char x[8] = {0};
        for (int i = 0; e[i] && i < 7; ++i) x[i] = (e[i] >= 'A' && e[i] <= 'Z') ? e[i] + 32 : e[i];
        return !strcmp(x, ".png") || !strcmp(x, ".jpg") || !strcmp(x, ".jpeg") || !strcmp(x, ".qoi") || !strcmp(x, ".ykt");
    }
    int onDragOver(int, int, const DragData& d) override {
        bool ok = page == P_ACCOUNT && d.count >= 1 && imagePath(d.paths[0]);
        if (ok != dropHot) { dropHot = ok; invalidate(); }
        return ok ? DROP_COPY : DROP_NONE;
    }
    void onDragLeave() override { if (dropHot) { dropHot = false; invalidate(); } }
    void onDrop(int, int, const DragData& d, int) override {
        dropHot = false;
        char nm[64];
        if (page == P_ACCOUNT && d.count >= 1 && importAvatar(d.paths[0], nm, sizeof(nm))) {
            shell::setAvatar(nm);
            nAv = avatarChoices(avs, 40);
            notify("Учётная запись", "Аватарка обновлена.", "user", N_OK);
            taskbarChanged();
        }
        invalidate();
    }
    int cw() const { return clientW() - cx() - 36; }

    // Высота раздела. Одна на колесо, полосу и клавиши: раньше часть разделов не листалась вовсе.
    int pageHeight() const {
        constexpr int TAIL = 24;
        if (isExtra(page)) return extraPageHeight(page - P_EXTRA);
        switch (page) {
            case P_LOOK: return lookHeight();
            case P_ACCOUNT: return 166 + avatarCardH() + 32 + 276 + 140 + TAIL;
            case P_SOUND: return soundCardsH() + 128 + TAIL;
            case P_TIME: return 396 + TAIL;
            case P_SHELL: return 4 + SHELL_N * 52 + 76 + TAIL;
            case P_TASKBAR: return startCardY() + 242 + TAIL;
            case P_STORAGE: return 344 + TAIL;
            case P_ABOUT: return 304 + TAIL;
            case P_DISPLAY: return 670 + 132 * 3 + 40 + nvidiaBlock() + 280;
            case P_MOUSE: return 378 + 468 + 166 + 190 + TAIL;
            case P_NET: return netCardsH() + 300 + 116 + TAIL;
            case P_SYSTEM: return 166 + 70 + npci * 22 + 16 + 70 + 60 * 18 + TAIL;
        }
        return 0;
    }
    void syncBar() {
        bar.track = Rect(clientW() - 16, 100, 12, clientH() - 108);
        bar.content = pageHeight(); bar.view = clientH() - 108; bar.pos = scroll;
        bar.clamp();
        scroll = bar.pos;
    }

    static bool isExtra(int p) { return p >= P_EXTRA && p <= P_EXTRA_END; }

    void layout() override {
        nav->r = Rect(12, 76, 236, clientH() - 90);
        syncBar();
        int x = cx(), y = 108;
        if (isExtra(page)) extraPagesLayout(page - P_EXTRA, x, y - scroll - 24, cw());
        switch (page) {
            case P_ACCOUNT: {
                y -= scroll;
                fName->r = Rect(x + 24, y + 80, 320, 44);
                bName->r = Rect(x + 360, y + 80, 170, 44);
                int py = y + avatarCardH() + 166 + 32;
                fOld->r = Rect(x + 24, py + 74, 320, 44);
                fNew1->r = Rect(x + 24, py + 130, 320, 44);
                fNew2->r = Rect(x + 360, py + 130, 260, 44);
                bPass->r = Rect(x + 24, py + 190, 200, 44);
                fBirth->r = Rect(x + 24, py + 262 + 76, 220, 44);
                partySw->r = Rect(x + cw() - 84, py + 262 + 80, 60, 36);
                passMsg->r = Rect(x + 240, py + 190, 380, 44);
                break;
            }
            case P_SOUND: {
                y -= scroll;
                int tw = imin(148, (cw() - 48 - 3 * 12) / 4);
                vol->r = Rect(x + 24, y + 64, cw() - 48, 40);
                mute->r = Rect(x + 24, y + 140, 60, 36);
                boostSw->r = Rect(x + cw() - 84, y + 140, 60, 36);
                for (int i = 0; i < 4; ++i) bTest[i]->r = Rect(x + 24 + i * (tw + 12), y + soundCardsH() + 64, tw, 40);
                break;
            }
            case P_TIME:
                y -= scroll;
                tz->r = Rect(x + 24, y + 64, imin(460, cw() - 48), 44);
                fDate->r = Rect(x + 24, y + 222, 180, 44);
                fTime->r = Rect(x + 216, y + 222, 120, 44);
                bSetTime->r = Rect(x + 348, y + 222, 160, 44);
                ntpSw->r = Rect(x + cw() - 84, y + 338, 60, 36);
                break;
            case P_LOOK:
                liveSw->r = Rect(x + cw() - 84, y - scroll + liveCardY() + 26, 60, 36);
                break;
            case P_SHELL:
                for (int i = 0; i < SHELL_N; ++i) shellSw[i]->r = Rect(x + cw() - 84, y - scroll + 4 + i * 52 + 6, 60, 36);
                break;
            case P_TASKBAR: {
                int ty = y - scroll;
                barStyleSeg->r = Rect(x + 24, ty + 64, imin(480, cw() - 48), 42);
                barPosSeg->r = Rect(x + 24, ty + BAR_TOP + 64, 420, 42);
                barSizeSl->r = Rect(x + 24, ty + BAR_TOP + 170, imin(420, cw() - 48), 36);
                barLenSl->r = Rect(x + 24, ty + BAR_TOP + 276, imin(420, cw() - 48), 36);
                barHideSw->r = Rect(x + cw() - 84, ty + BAR_TOP + 348, 60, 36);
                for (int i = 0; i < BAR_SW; ++i) barSw[i]->r = Rect(x + cw() - 84, ty + BAR_ROWS_Y + i * 46 + 6, 60, 36);
                int sy = ty + BAR_PIN_Y + pinHeight() + 16;
                bar2Sw->r = Rect(x + cw() - 84, sy + 14, 60, 36);
                bar2PosSeg->r = Rect(x + 24, sy + 64, imin(420, cw() - 48), 42);
                bar2SizeSl->r = Rect(x + 24, sy + 120, imin(420, cw() - 48), 36);
                int st = ty + startCardY();
                int half = imin(300, (cw() - 60) / 2);
                startDrop->r = Rect(x + 24, st + 98, half, 40);
                bStartPic->r = Rect(x + 36 + half, st + 98, imin(220, cw() - 60 - half), 40);
                startLabelF->r = Rect(x + 24, st + 182, half, 40);
                break;
            }
            case P_STORAGE:
                bSave->r = Rect(x + 24, y - scroll + 300, 280, 44);
                bBackup->r = Rect(x + 316, y - scroll + 300, 220, 44);
                break;
            case P_ABOUT:
                bOpenAbout->r = Rect(x + 24, y - scroll + 260, 240, 44);
                bOpenUpdate->r = Rect(x + 276, y - scroll + 260, 240, 44);
                break;
            case P_DISPLAY: {
                displayApply->r = Rect(x+cw()-288,30,140,42); displayUndo->r = Rect(x+cw()-140,30,140,42);
                y -= scroll;
                layoutSegDisplay->r = Rect(x+24,y+224,imin(360,cw()-48),36);
                outputSw->r = Rect(x+cw()-80,y+294,52,36);
                primaryBtn->r = Rect(x+cw()-224,y+294,132,36);
                int half=(cw()-60)/2;
                resDrop->r = Rect(x+24,y+384,half,40); rotationDrop->r = Rect(x+36+half,y+384,half,40);
                scaleSeg->r = Rect(x+24,y+468,half,40); fitSeg->r = Rect(x+36+half,y+468,half,40);
                bScaleAuto->r = Rect(x+24+half-150,y+430,150,32); bDiagonal->r = Rect(x+36+half+half-142,y+430,142,32);
                nightSw->r = Rect(x+cw()-84,y+550,60,36);
                warmSl->r = Rect(x+24,y+602,imin(420,cw()-48),36);
                int by=y+670;
                if (brightAvailable()) { brightSl->r=Rect(x+24,by+64,imin(420,cw()-48),36); by+=132; }
                dimSl->r=Rect(x+24,by+64,imin(420,cw()-48),36);
                textSeg->r=Rect(x+24,by+196,imin(480,cw()-48),40);
                bSecond->r=Rect(x+24,by+344,180,40);
                gfxSeg->r=Rect(x+24,by+344+nvidiaBlock()-4,imin(420,cw()-300),40);
                desktopsSl->r=Rect(x+24,by+468+nvidiaBlock(),imin(420,cw()-48),36);
                fpsSw->r=Rect(x+cw()-84,by+344+nvidiaBlock()-4,60,36);
                secondAutoSw->r=Rect(x+cw()-84,by+346,60,36);
                for (int i = 0; i < GPU_FEATURES; ++i) gpuSw[i]->r=Rect(x+cw()-84,by+486+i*GPU_ROW,60,36);
                break;
            }
            case P_MOUSE:
                y -= scroll;
                speedSl->r = Rect(x + 24, y + 64, imin(420, cw() - 48), 36);
                scrollSl->r = Rect(x + 24, y + 216, imin(420, cw() - 48), 36);
                invertSw->r = Rect(x + cw() - 84, y + 262, 60, 36);
                midSw->r = Rect(x + cw() - 84, y + 310, 60, 36);
                nativeSw->r = Rect(x + cw() - 84, y + 378 + 58, 60, 36);
                tapSw->r = Rect(x + cw() - 84, y + 378 + 106, 60, 36);
                tpDragSw->r = Rect(x + cw() - 84, y + 378 + 154, 60, 36);
                edgeSw->r = Rect(x + cw() - 84, y + 378 + 202, 60, 36);
                tpNatSw->r = Rect(x + cw() - 84, y + 378 + 250, 60, 36);
                tpSpeedSl->r = Rect(x + 24, y + 378 + 326, imin(420, cw() - 48), 36);
                tpScrollSl->r = Rect(x + 24, y + 378 + 404, imin(420, cw() - 48), 36);
                break;
            case P_NET: {
                y -= scroll;
                int ny = y + netCardsH();
                int dropW = imin(420, cw() - 48 - 202);
                ifDrop->r = Rect(x + 24, ny + 64, dropW, 42);
                bRenew->r = Rect(x + 24 + dropW + 12, ny + 64, 190, 42);
                fIp->r = Rect(x + 24, ny + 122, 220, 42);
                fMask->r = Rect(x + 256, ny + 122, 200, 42);
                fGw->r = Rect(x + 24, ny + 176, 220, 42);
                fDns->r = Rect(x + 256, ny + 176, 200, 42);
                bStatic->r = Rect(x + 24, ny + 234, 200, 42);
                bDhcp->r = Rect(x + 236, ny + 234, 240, 42);
                lanSw->r = Rect(x + cw() - 84, ny + 316 + 32, 60, 36);
                break;
            }
            case P_SYSTEM:
                bSaveLog->r = Rect(x + cw() - 330, 30, 300, 42);
                bRefreshLog->r = Rect(x + cw() - 330 - 140, 30, 130, 42);
                break;
        }
        for (int i = 0; i < nw_; ++i) {
            Widget* w = widgets_[i];
            const bool scrolls = w != nav && w->r.x >= x - 4 && page != P_SYSTEM && w != displayApply && w != displayUndo;
            w->clipTop = scrolls ? PAGE_TOP : 0;
        }
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (thumbSeq != wallpaperThumbSeq()) { thumbSeq = wallpaperThumbSeq(); if (page == P_LOOK) invalidate(); }
        setTimer(thumbsWait && page == P_LOOK ? 60 : 1000);
        // Экран мог появиться, пока окно открыто: черновик схемы тогда на другое число мониторов.
        if (seenOutputs != fb::outputCount() && !displayDeadline) {
            seenOutputs = fb::outputCount();
            for (int i = 0; i < seenOutputs; ++i) draft[i] = fb::output(i)->config;
            syncDisplay(); showPage(page);
        }
        if (page == P_DISPLAY && hasNvidia && secondMonitorState() == SECOND_RUNNING) invalidate();
        if (displayDeadline) {
            if (wm::nowMs() >= displayDeadline) undoDisplay();
            else {
                char text[48]="Вернуть ", num[16]; numStr((displayDeadline-wm::nowMs()+999)/1000,num);
                scat2(text,num,48); displayUndo->setText(text); invalidate();
            }
        }
        if (page == P_TIME || page == P_STORAGE || page == P_MOUSE || page == P_SYSTEM) invalidate();
        if (page == P_NET && net::wifi::version() != wifiVer) { wifiVer = net::wifi::version(); layout(); }
        if (page == P_NET && net::version() != netVer) { int c = ifDrop->n; fillIfList(); if (c != ifDrop->n) layout(); invalidate(); }
    }

    // reserve - сколько места справа занято кнопкой: подпись до неё не доходит.
    void card(Painter& p, Rect r, const char* title, const char* sub = nullptr, int reserve = 0) {
        const Theme& t = theme();
        p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        p.text(r.x + 24, r.y + 18, title, fonts().sub, t.text);
        if (sub) p.textIn(Rect(r.x + 24, r.y + 42, r.w - 48 - reserve, 22), sub, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    // Выводы по порядку: карты HDA, затем USB-звук. Возвращает их число.
    int listOutputs() {
        int n = 0;
        int nh = hda::deviceCount();
        for (int i = 0; i < nh && n < MAX_OUTS; ++i) outIdx[n++] = i;
        if (xhci::audioPresent() && n < MAX_OUTS) outIdx[n++] = -1;
        if (audio::bluetoothPresent() && n < MAX_OUTS) outIdx[n++] = OUT_ROW_BT;
        return n;
    }
    int soundCardsH() const {
        int n = hda::deviceCount() + (xhci::audioPresent() ? 1 : 0) + (audio::bluetoothPresent() ? 1 : 0);
        if (n > MAX_OUTS) n = MAX_OUTS;
        if (n < 1) n = 1;
        return 224 + 76 + n * (OUT_ROW_H + 8) + 16 + 24;
    }
    bool outputActive(int idx) const {
        if (idx == OUT_ROW_BT) return audio::output() == audio::OUT_BT;
        if (idx < 0) return audio::output() == audio::OUT_USB;
        return audio::output() == audio::OUT_HDA && hda::currentDevice() == idx;
    }

    void paintOutputs(Painter& p, int x, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int n = listOutputs();
        int h = 76 + (n ? n : 1) * (OUT_ROW_H + 8) + 16;
        card(p, Rect(x, y, cw(), h), "Устройство вывода", "Куда идёт звук. Щёлкните по строке, чтобы переключить.");
        for (int i = 0; i < MAX_OUTS; ++i) outR[i] = Rect();
        if (!n) {
            p.text(x + 24, y + 86, "Звуковая карта не найдена", F.body, t.danger);
            return;
        }
        for (int i = 0; i < n; ++i) {
            Rect r(x + 16, y + 76 + i * (OUT_ROW_H + 8), cw() - 32, OUT_ROW_H);
            outR[i] = r;
            int idx = outIdx[i];
            bool on = outputActive(idx);
            p.fillRound(r, RADIUS_S, on ? t.selected : t.window);
            p.strokeRound(r, RADIUS_S, 2, on ? t.accent : t.ink);
            const char* icon = idx == OUT_ROW_BT ? "headphones" : idx < 0 ? "usb" : hda::deviceIsGpu(idx) ? "monitor" : "volume-2";
            p.iconCentered(icon, 22, Rect(r.x + 8, r.y, 44, r.h), on ? t.accent : t.text);
            const char* name = idx == OUT_ROW_BT ? "Наушники Bluetooth" : idx < 0 ? xhci::audioName() : hda::deviceName(idx);
            const char* kind = idx == OUT_ROW_BT ? "Без проводов, играет с небольшой задержкой" : idx < 0 ? "USB: гарнитура, микрофон с выходом, внешняя карта"
                             : hda::deviceIsGpu(idx) ? "HDMI и DisplayPort видеокарты: звук идёт в монитор"
                             : "Разъёмы на плате: колонки и наушники";
            p.textIn(Rect(r.x + 60, r.y + 8, r.w - 200, 24), name, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(r.x + 60, r.y + 32, r.w - 200, 20), kind, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            Rect mark(r.right() - 44, r.y + (r.h - 24) / 2, 24, 24);
            if (on) {
                p.iconCentered("circle-check", 22, mark, t.accent);
                p.textIn(Rect(r.right() - 160, r.y, 108, r.h), "сейчас", F.small, t.accent, AL_RIGHT | AL_VCENTER);
            } else {
                p.iconCentered("circle", 22, mark, t.textDim);
            }
        }
    }

    void pickOutput(int idx) {
        if (idx == OUT_ROW_BT) { audio::setOutput(audio::OUT_BT); audio::play(audio::SND_NOTIFY); }
        else if (idx < 0) {
            if (!xhci::audioPresent()) return;
            audio::setOutput(audio::OUT_USB); setCfgInt("snd.out", 1);
            audio::play(audio::SND_NOTIFY);
        } else {
            audio::setOutput(audio::OUT_HDA); setCfgInt("snd.out", 0);
            if (!hda::select(idx)) notify("Звук", "Устройство не отвечает.", "volume-x", N_WARN);
            else audio::play(audio::SND_NOTIFY);
        }
        taskbarChanged();
        layout();
        invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, 256, clientH()), t.sidebar);
        p.fill(Rect(256, 0, 2, clientH()), t.ink);

        drawUserAvatar(p, 38, 38, 20);
        p.textIn(Rect(70, 18, 180, 22), userName(), F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(70, 40, 180, 18), "Локальная учётная запись", F.caption, t.textDim, AL_LEFT | AL_VCENTER);
        int x = cx(), y = 32;
        p.text(x, y, isExtra(page) ? extraPageTitle(page - P_EXTRA) : pageTitle(page), F.headerBold, t.text);
        y = 108;
        Painter::State st = p.save();
        p.clipRect(Rect(258, 96, clientW() - 258, clientH() - 96));
        if (isExtra(page)) extraPagesPaint(p, page - P_EXTRA, x, y - scroll - 24, cw());
        switch (page) {
        case P_LOOK: {
            y -= scroll;
            // Плитки и образцы сжимаются вместе с окном, а не вылезают за карточку.
            int tileW = imin(176, (cw() - 48 - 2 * 24) / 3), accStep = imin(64, (cw() - 48 - 12) / (ACCENT_COUNT + 1));
            card(p, Rect(x, y, cw(), 186), "Тёмная или светлая", nullptr);
            for (int i = 0; i < 2; ++i) {
                Rect r(x + 24 + i * (tileW + 24), y + 74, tileW, 90);
                themeR[i] = r.offset(0, 0);
                bool sel = !wallDarkOn() && themeDark() == (i == 1);
                if (sel) p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, i ? rgb(0x1D2433) : rgb(0xFBF7EE));
                p.fill(Rect(r.x + 14, r.y + 14, 90, 12), i ? rgb(0xF3EBDA) : rgb(0x161B26));
                p.fill(Rect(r.x + 14, r.y + 34, imin(120, r.w - 28), 8), i ? rgb(0x7D8494) : rgb(0x8C8F98));
                p.fillRound(Rect(r.x + 14, r.y + 54, 64, 22), 5, t.accent);
                p.strokeRound(r, RADIUS_S, sel ? 3.0f : 2.0f, t.ink);
                p.text(r.right() + 10 - 176 + 176 - 60, r.y - 0, "", F.body, t.text);
            }
            {
                // Третья плитка: светлая или тёмная по яркости обоев, половинки обоих видов.
                Rect r(x + 24 + 2 * (tileW + 24), y + 74, tileW, 90);
                themeR[2] = r;
                bool sel = wallDarkOn();
                if (sel) p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, rgb(0xFBF7EE));
                p.fillRound(Rect(r.x + r.w / 2, r.y, r.w / 2, r.h), RADIUS_S, rgb(0x1D2433));
                p.fill(Rect(r.x + r.w / 2, r.y, RADIUS_S, r.h), rgb(0x1D2433));
                Rect pill(r.x + 14, r.y + 30, r.w - 28, 32);
                p.fillRound(pill, 16, t.card);
                p.strokeRound(pill, 16, 2, t.ink);
                p.textIn(pill, "По обоям", F.bodySemi, t.text, AL_CENTER | AL_VCENTER);
                p.strokeRound(r, RADIUS_S, sel ? 3.0f : 2.0f, t.ink);
            }
            p.textIn(Rect(x + 24, y + 40, cw() - 48, 24), wallDarkOn() ? "Сейчас: по яркости обоев" : themeDark() ? "Сейчас: тёмная" : "Сейчас: светлая",
                     F.small, t.textDim, AL_LEFT | AL_VCENTER);
            y += 210;
            card(p, Rect(x, y, cw(), 150), "Акцентный цвет", nullptr);
            for (int i = 0; i < ACCENT_COUNT; ++i) {
                Rect r(x + 24 + i * accStep, y + 76, imin(50, accStep - 10), 46);
                accR[i] = r;
                bool sel = !themeHasOwnAccent() && !wallAccentOn() && themeAccent() == i;
                if (sel) p.fillRound(r.offset(4, 4), 8, t.hardShadow);
                p.fillRound(r, 8, accentColor(i));
                p.strokeRound(r, 8, 2, t.ink);
                if (sel) p.iconCentered("check", 22, r, t.onAccent);
            }
            {
                // Образец "из обоев": цвет, который тема возьмёт с картинки, и подкраска окон.
                Rect r(x + 24 + ACCENT_COUNT * accStep + 12, y + 76, imin(50, accStep - 10), 46);
                accWallR = r;
                bool sel = wallAccentOn();
                if (sel) p.fillRound(r.offset(4, 4), 8, t.hardShadow);
                p.fillRound(r, 8, wallAccentPreview());
                p.strokeRound(r, 8, 2, t.ink);
                p.iconCentered(sel ? "check" : "image", sel ? 22 : 20, r, rgb(0xFFFFFF));
            }
            p.textIn(Rect(x + cw() - 264, y + 14, 240, 30),
                     wallAccentOn() ? "Из обоев" : themeHasOwnAccent() ? "Из темы" : accentName(themeAccent()), F.bold, t.textDim, AL_RIGHT | AL_VCENTER);
            y += 174;
            {
                card(p, Rect(x, y, cw(), themeBlockH()), "Тема", "Встроенные не меняются: настройка любой из них сохранится как ваша.", 190);
                themeEditR = Rect(x + cw() - 24 - 170, y + 16, 170, 38);
                p.fillRound(themeEditR, RADIUS_S, t.card);
                p.strokeRound(themeEditR, RADIUS_S, 2, t.ink);
                p.textIn(themeEditR, "Настроить", F.bodySemi, t.text, AL_CENTER | AL_VCENTER);
                int built = nThemeCards() - ownThemes();
                paintThemeCards(p, 0, built, x + 24, y + 72);
                int ownY = y + 76 + builtRows() * 126;
                p.textIn(Rect(x + 24, ownY, cw() - 48, 26), "Свои темы", F.bodySemi, t.text, AL_LEFT | AL_VCENTER);
                if (ownThemes()) paintThemeCards(p, built, nThemeCards(), x + 24, ownY + THEME_OWN_HEAD);
                else p.textIn(Rect(x + 24, ownY + THEME_OWN_HEAD, cw() - 48, 22), "Пока пусто. Нажмите \"Настроить\", и изменённая тема появится здесь.", F.small, t.textDim, AL_LEFT | AL_VCENTER);
                y += themeBlockH() + 24;
            }
            card(p, Rect(x, y, cw(), 110), "Живой фон", "Фигуры плавают сами и разбегаются от курсора.");
            y += 134;
            int cols = imax(1, (cw() - 48 + 16) / 192);
            int rows = (nthumbs + cols - 1) / cols;
            card(p, Rect(x, y, cw(), 80 + rows * 140), "Обои", "Свои картинки кладите в ~/Картинки/Обои.", 260);
            wallSeg->r = Rect(x + cw() - 264, y + 14, 240, 36);
            thumbsWait = false;
            for (int i = 0; i < nthumbs; ++i) {
                Rect r(x + 24 + (i % cols) * 192, y + 78 + (i / cols) * 140, 176, 99);
                wallR[i] = r;
                bool sel = wallpaperOn(wallOutput()) == i;
                if (sel) p.fillRound(r.offset(5, 5), 8, t.hardShadow);
                if (const Surface* th = wallpaperThumbReady(i, 176, 99)) p.blitScaledRound(*th, r, 8);
                else { p.fillRound(r, 8, t.hover); thumbsWait = true; }
                p.strokeRound(r, 8, sel ? 3.0f : 2.0f, t.ink);
                p.textIn(Rect(r.x, r.bottom() + 6, r.w, 22), wallpaperName(i), sel ? F.bold : F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
            if (thumbsWait) setTimer(60);          // миниатюры готовит поток, забираю по мере готовности
            break;
        }
        case P_ACCOUNT: {
            y -= scroll;
            card(p, Rect(x, y, cw(), 150), "Имя", nullptr);
            int ay = y + 166;
            card(p, Rect(x, ay, cw(), avatarCardH()), "Аватарка", "Можно перетащить фото из Файлов.");
            drawUserAvatar(p, x + cw() - 64, ay + 44, 30);
            for (int i = 0; i < nAv; ++i) {
                Rect r = avatarRect(i, ay);
                avR[i] = r;
                bool sel = strcmp(avs[i], shell::userAvatar()) == 0;
                if (sel) p.strokeCircle(r.x + 24.0f, r.y + 24.0f, 27, 3, t.ink);
                drawAvatar(p, r.x + 24, r.y + 24, 23, avs[i], userName(), false);
            }
            if (dropHot) p.strokeRound(Rect(x + 4, ay + 4, cw() - 8, avatarCardH() - 8), RADIUS_S, 3, t.accent);
            card(p, Rect(x, ay + avatarCardH() + 32 + 276, cw(), 140), "День рождения", "ДД.ММ или ДД.ММ.ГГГГ. Возраст нигде не показывается.");
            p.textIn(Rect(x + 260, ay + avatarCardH() + 32 + 276 + 80, cw() - 354, 36), "Поздравлять в этот день", F.body, t.text, AL_RIGHT | AL_VCENTER);
            card(p, Rect(x, ay + avatarCardH() + 32, cw(), 260), "Пароль", passwordSet() ? "Пароль задан. Чтобы убрать, оставьте новый пустым." : "Пароль не задан.");
            break;
        }
        case P_SOUND:
            y -= scroll;
            card(p, Rect(x, y, cw(), 200), "Громкость");
            {
                char b[8]; int v = audio::volume(), k = 0;
                if (v >= 100) b[k++] = '1'; if (v >= 10) b[k++] = (char)('0' + v / 10 % 10); b[k++] = (char)('0' + v % 10); b[k++] = '%'; b[k] = 0;
                p.textIn(Rect(x + cw() - 120, y + 18, 96, 24), b, F.sub, t.text, AL_RIGHT | AL_VCENTER);
            }
            p.text(x + 100, y + 148, "Без звука", F.body, t.text);
            p.textIn(Rect(x + cw() - 340, y + 140, 240, 36), "Громче 100%", F.body, t.text, AL_RIGHT | AL_VCENTER);
            paintOutputs(p, x, y + 224);
            card(p, Rect(x, y + soundCardsH(), cw(), 128), "Проверка", "Сыграть системный звук на выбранном выходе.");
            if (!audio::ready()) p.text(x + 24, y + soundCardsH() + 108 - 4, "звуковая карта не найдена", F.small, t.danger);
            break;
        case P_TIME: {
            y -= scroll;
            card(p, Rect(x, y, cw(), 128), "Часовой пояс", nullptr);
            card(p, Rect(x, y + 152, cw(), 140), "Сейчас", nullptr);
            rtc::DateTime d = rtc::local();
            char tm[16] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), ':', (char)('0' + d.second / 10), (char)('0' + d.second % 10), 0 };
            p.textIn(Rect(x + cw() - 240, y + 152, 216, 50), tm, font(32, BOLD), t.text, AL_RIGHT | AL_VCENTER);
            p.text(x + 24, y + 196, "Поставить вручную:", F.small, t.textDim);
            char sync[160];
            autoTimeText(sync, sizeof(sync));
            card(p, Rect(x, y + 316, cw(), 80), "Точное время из интернета", sync, 80);
            break;
        }
        case P_SHELL:
            y -= scroll;
            for (int i = 0; i < SHELL_N; ++i) {
                int yy = y + 4 + i * 52;
                p.text(x, yy + 14, SHELL_OPTS[i].label, F.body, t.text);
                p.fill(Rect(x, yy + 51, cw(), 1), t.divider);
            }
            p.textWrap(Rect(x, y + 4 + SHELL_N * 52 + 16, cw(), 60), "Всё это можно менять и скриптом: desk.set(ключ, значение), подробности в справке, страница о приложениях на JavaScript.", F.small, t.textDim);
            break;
        case P_TASKBAR: {
            int ty = y - scroll;
            card(p, Rect(x, ty, cw(), 106), "Вид панели", nullptr);
            card(p, Rect(x, ty + BAR_TOP, cw(), 106), "Где держать панель", nullptr);
            card(p, Rect(x, ty + BAR_TOP + 118, cw(), 100), "Толщина", nullptr);
            card(p, Rect(x, ty + BAR_TOP + 230, cw(), 96), "Длина, процент от края", nullptr);
            card(p, Rect(x, ty + BAR_TOP + 340, cw(), 56), "Прятать, пока не подведёшь мышь к краю", nullptr);
            static const char* BAR_LBL[BAR_SW] = { "Плавающая, с отступом от края", "Значки по центру", "Часы с секундами", "Показывать дату",
                                                       "Раскладка", "Сеть", "Громкость", "Уведомления" };
            for (int i = 0; i < BAR_SW; ++i) {
                int yy = ty + BAR_ROWS_Y + i * 46;
                p.text(x, yy + 14, BAR_LBL[i], F.body, t.text);
                p.fill(Rect(x, yy + 45, cw(), 1), t.divider);
            }
            paintPins(p, x, ty + BAR_PIN_Y);
            if (fb::outputCount() > 1) card(p, Rect(x, ty + BAR_PIN_Y + pinHeight() + 16, cw(), 172), "Панель на втором мониторе", nullptr);
            {
                int st = ty + startCardY();
                card(p, Rect(x, st, cw(), 242), "Кнопка Пуск", "Значок из набора, логотип, буква или своя картинка.");
                p.text(x + 24, st + 76, "Значок", F.small, t.textDim);
                p.text(x + 24, st + 160, "Подпись рядом со значком (пусто - без подписи)", F.small, t.textDim);
            }
            break;
        }
        case P_STORAGE: {
            y -= scroll;
            fs::Stats s; fs::stats(&s);
            card(p, Rect(x, y, cw(), 270), "Раздел YVAK", fs::mounted() ? "Файлы сохраняются автоматически." : "Диска нет, файлы пропадут после выключения.");
            char a[24], b[24], c[24], line[96];
            sizeText(s.persistBytes, a); sizeText(s.persistCap, b); sizeText(s.partBytes, c);
            u64 cap = s.persistCap ? s.persistCap : 1;
            int pct = (int)(s.persistBytes * 100 / cap);
            Rect bar(x + 24, y + 90, cw() - 48, 22);
            p.fillRound(bar, 11, t.window);
            if (fs::mounted()) p.fillRound(Rect(bar.x, bar.y, imax(22, bar.w * pct / 100), 22), 11, pct > 85 ? t.danger : t.accent);
            p.strokeRound(bar, 11, 2, t.ink);
            scopy(line, a, 96); int l = (int)strlen(line); scopy(line + l, " занято из ", 96 - l); l = (int)strlen(line); scopy(line + l, b, 96 - l);
            p.text(x + 24, y + 124, line, F.bold, t.text);
            scopy(line, "Раздел целиком: ", 96); l = (int)strlen(line); scopy(line + l, c, 96 - l); l = (int)strlen(line); scopy(line + l, " (две копии на случай сбоя)", 96 - l);
            p.text(x + 24, y + 150, line, F.small, t.textDim);
            scopy(line, "Диск: ", 96); l = (int)strlen(line); scopy(line + l, blk::present() ? blk::kind() : "нет", 96 - l);
            p.text(x + 24, y + 172, line, F.small, t.textDim);
            const char* sv = !fs::mounted() ? "" : fs::unsaved() ? "Сохраняю…" : "Всё сохранено.";
            p.text(x + 24, y + 200, sv, F.small, fs::unsaved() ? t.warning : t.success);
            sizeText(s.bytes, a);
            scopy(line, "Файлов: ", 96); l = (int)strlen(line);
            u64 v = s.files; char tt[24]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) line[l++] = tt[--q]; line[l] = 0;
            l = (int)strlen(line); scopy(line + l, ", всего ", 96 - l); l = (int)strlen(line); scopy(line + l, a, 96 - l);
            p.text(x + 24, y + 222, line, F.small, t.textDim);
            break;
        }
        case P_DISPLAY: {
            y -= scroll;
            paintMonitors(p,x,y);
            const auto* o=fb::output(outputSel);
            char res[96]={}, n[16];
            if (o) {
                numStr(o->nativeWidth,res); scat2(res," × ",96); numStr(o->nativeHeight,n); scat2(res,n,96);
                if (o->mmWidth) { scat2(res," · ",96); numStr(o->mmWidth,n); scat2(res,n,96); scat2(res," мм",96); }
            }
            card(p,Rect(x,y+278,cw(),246),o ? o->name : "Экран",res);
            int half=(cw()-60)/2;
            p.text(x+24,y+356,"Разрешение",F.small,t.textDim);
            p.text(x+36+half,y+356,"Поворот",F.small,t.textDim);
            p.text(x+24,y+440,"Масштаб",F.small,t.textDim);
            p.text(x+36+half,y+440,"Заполнение",F.small,t.textDim);
            card(p,Rect(x,y+540,cw(),114),"Ночной свет");
            int by=y+670;
            if (brightAvailable()) { card(p,Rect(x,by,cw(),116),backlight::available() ? "Яркость" : "Яркость мониторов (DDC/CI, DisplayPort)"); by+=132; }
            card(p,Rect(x,by,cw(),116),"Притемнение");
            card(p,Rect(x,by+132,cw(),124),"Размер текста");
            {
                int gy=by+272+nvidiaBlock();
                card(p,Rect(x,gy,cw(),124),"Графика","Лёгкий режим отключает тени, подложку и анимации. Авто решает по скорости машины.");
                p.textIn(Rect(x+cw()-340,gy+68,250,40),"Счётчик кадров в углу",F.body,t.text,AL_RIGHT|AL_VCENTER);
                char dt[48]="Рабочих столов: ",nn[8]; numStr(desktopsSl->value,nn); scat2(dt,nn,48);
                card(p,Rect(x,gy+140,cw(),116),dt,"Ctrl+Win+стрелки переключают, с Shift окно едет вместе с вами.");
            }
            if (hasNvidia) {
                int state=secondMonitorState();
                bSecond->enabled=state==SECOND_IDLE||state==SECOND_FAILED;
                bSecond->setText(state==SECOND_RUNNING?"Запускается":state==SECOND_DONE?"Включён":"Включить");
                card(p,Rect(x,by+272,cw(),124),"Второй монитор","Выход видеокарты NVIDIA, который не зажгла прошивка платы.");
                p.textIn(Rect(x+216,by+344,cw()-316,40),"Включать при загрузке",F.body,t.text,AL_RIGHT|AL_VCENTER);
                paintGpuCard(p,x,by+412);
            }
            break;
        }
        case P_MOUSE: {
            y -= scroll;
            card(p, Rect(x, y, cw(), 116), "Скорость указателя", nullptr);
            card(p, Rect(x, y + 132, cw(), 230), "Прокрутка", nullptr);
            p.text(x + 24, y + 194, "Скорость колеса:", F.small, t.textDim);
            p.text(x + 24, y + 268, "Обратное направление", F.body, t.text);
            p.text(x + 24, y + 316, "Прокрутка средней кнопкой", F.body, t.text);
            card(p, Rect(x, y + 378, cw(), 452), "Тачпад ALPS", nullptr);
            p.text(x + 24, y + 378 + 64, "Родной режим", F.body, t.text);
            p.text(x + 24, y + 378 + 112, "Щелчок касанием", F.body, t.text);
            p.text(x + 24, y + 378 + 160, "Перетаскивание касанием", F.body, t.text);
            p.text(x + 24, y + 378 + 208, "Прокрутка по правому краю", F.body, t.text);
            p.text(x + 24, y + 378 + 256, "Прокрутка как на телефоне", F.body, t.text);
            p.text(x + 24, y + 378 + 304, "Скорость указателя под пальцем:", F.small, t.textDim);
            p.text(x + 24, y + 378 + 382, "Скорость прокрутки двумя пальцами:", F.small, t.textDim);
            int ty = y + 378 + 468;
            card(p, Rect(x, ty, cw(), 150), "Проверка колеса", "Покрутите колесо над полем.");
            wheelTest = Rect(x + 24, ty + 70, cw() - 48, 60);
            bool flash = wm::nowMs() - wheelFlash < 300;
            p.fillRound(wheelTest, 8, flash ? t.accentSoft : t.window);
            p.strokeRound(wheelTest, 8, 2, t.ink);
            char wl[96], n1[16];
            scopy(wl, "вверх: ", 96); numStr((u64)wheelUp, n1); scat2(wl, n1, 96); scat2(wl, "   вниз: ", 96); numStr((u64)wheelDown, n1); scat2(wl, n1, 96);
            p.textIn(wheelTest, wl, F.bold, t.text, AL_CENTER | AL_VCENTER);
            int dy = ty + 166;
            mouse::Info mi = mouse::info();
            card(p, Rect(x, dy, cw(), 190), "Подробности", nullptr);
            char l1[160];
            if (mi.abs) scopy(l1, "Указатель виртуальной машины (VMMouse).", 160);
            else {
                scopy(l1, "PS/2: ", 160);
                scat2(l1, mi.id == 3 ? "мышь с колесом (IntelliMouse)" : mi.id == 4 ? "мышь с колесом и 5 кнопками" : mi.id == 0 ? "без колеса (тачпад в режиме простой мыши)" : "не отвечает", 160);
                if (mi.alps) {
                    const char* v = mi.proto == 7 ? "ALPS v7" : mi.proto == 31 ? "ALPS v3 Rushmore" : mi.proto == 3 ? "ALPS v3 Pinnacle"
                                  : mi.proto == 5 ? "ALPS v5 Dolphin" : mi.proto == 6 ? "ALPS v6" : mi.proto == 8 ? "ALPS v8 SS4"
                                  : mi.proto == 2 ? "ALPS v1/v2" : "ALPS неизвестной версии";
                    scopy(l1, "PS/2: тачпад ", 160);
                    scat2(l1, v, 160);
                    scat2(l1, mi.native ? " в родном режиме" : ", работает как обычная мышь", 160);
                }
                if (mi.synaptics) {
                    scopy(l1, "PS/2: тачпад Synaptics", 160);
                    scat2(l1, mi.native ? " в родном режиме" : ", работает как обычная мышь", 160);
                }
            }
            p.text(x + 24, dy + 56, l1, F.body, t.text);
            char l2[160]; scopy(l2, "Пакетов PS/2: ", 160); numStr(mi.packets, n1); scat2(l2, n1, 160);
            scat2(l2, ",  событий USB-мыши: ", 160); numStr(mi.usbEvents, n1); scat2(l2, n1, 160);
            scat2(l2, ",  прокруток: ", 160); numStr(mi.wheelEvents, n1); scat2(l2, n1, 160);
            if (mi.edgeMaxX) {
                scat2(l2, ",  край x ", 160); numStr((u32)mi.edgeMaxX, n1); scat2(l2, n1, 160);
                scat2(l2, ", полоса с ", 160); numStr((u32)mi.edgeFrom, n1); scat2(l2, n1, 160);
            }
            p.text(x + 24, dy + 84, l2, F.small, t.textDim);
            { const char* h = "0123456789abcdef"; char e[160] = "E7: "; int k = (int)strlen(e);
              auto hex = [&](const u8* b, int n) { for (int i = 0; i < n; ++i) { e[k++] = h[b[i] >> 4]; e[k++] = h[b[i] & 15]; e[k++] = ' '; } e[k] = 0; };
              hex(mi.e7, 3); scat2(e, "  EC: ", 160); k = (int)strlen(e); hex(mi.ec, 3);
              if (mi.native) {
                  scat2(e, "  пакет: ", 160); k = (int)strlen(e); hex(mi.raw, 6);
                  scat2(e, " пальцев ", 160); numStr(mi.fingers, n1); scat2(e, n1, 160);
                  scat2(e, ", x ", 160); numStr((u64)mi.tx, n1); scat2(e, n1, 160);
                  scat2(e, ", y ", 160); numStr((u64)mi.ty, n1); scat2(e, n1, 160);
                  scat2(e, ", сбоев ", 160); numStr(mi.syncErr, n1); scat2(e, n1, 160);
              }
              p.textWrap(Rect(x + 24, dy + 106, cw() - 48, 44), e, F.small, t.textDim, 18); }
            p.textWrap(Rect(x + 24, dy + 150, cw() - 48, 40), mi.native ? "Если указатель чудит, выключите родной режим."
                                                                          : "Если прокрутка не работает, зажмите среднюю кнопку и ведите пальцем.", F.small, t.textDim, 18);
            break;
        }
        case P_NET: {
            y -= scroll;
            int n = net::ifCount();
            if (!n) card(p, Rect(x, y, cw(), 112), "Сетевых карт нет", "Подключите кабель (Intel), USB-модем (телефон) или дождитесь Wi-Fi.");
            for (int i = 0; i < n; ++i) {
                net::Netif* f = net::ifAt(i);
                Rect r(x, y + i * 112, cw(), 100);
                char title[96]; scopy(title, f->name, 96); scat2(title, " - ", 96); scat2(title, f->desc, 96);
                const char* st = !f->link ? "нет связи" : f->configured ? "подключено" : "получаю адрес…";
                card(p, r, title, st);
                p.iconCentered(f->kind == 1 || f->kind == net::NIF_BT ? "smartphone" : f->kind == 2 ? "wifi" : "ethernet-port", 22, Rect(r.right() - 56, r.y + 14, 36, 36), f->link ? t.success : t.textFaint);
                char l[200], ip[20], mac[20]; net::ipStr(f->ip, ip); net::macStr(f->mac, mac);
                scopy(l, "IP ", 200); scat2(l, f->ip ? ip : "-", 200);
                net::ipStr(f->gw, ip); scat2(l, "   шлюз ", 200); scat2(l, f->gw ? ip : "-", 200);
                net::ipStr(f->dns, ip); scat2(l, "   DNS ", 200); scat2(l, f->dns ? ip : "-", 200);
                scat2(l, "   MAC ", 200); scat2(l, mac, 200);
                p.text(r.x + 24, r.y + 68, l, F.small, t.text);
            }
            if (hasWifi()) {
                int wy = y + ifCardsH();
                Rect wr(x, wy, cw(), wifiCardH() - 12);
                char sub[160];
                scopy(sub, net::wifi::available() ? net::wifi::cardName() : net::wificard::present() ? net::wificard::name() : net::iwl::name(), 160);
                scat2(sub, " - ", 160);
                scat2(sub, net::wifi::available() ? net::wifi::stateText() : net::wificard::present() ? "не работает" : "драйвер ещё не умеет искать сети", 160);
                card(p, wr, "Wi-Fi", sub);
                p.iconCentered(net::wifi::state() == net::wifi::ST_CONNECTED ? "wifi" : "wifi-off", 22, Rect(wr.right() - 56, wr.y + 14, 36, 36),
                               net::wifi::state() == net::wifi::ST_CONNECTED ? t.success : t.textFaint);
                if (net::wificard::present()) {
                    char l[160]; scopy(l, "Карта: ", 160); scat2(l, net::wificard::status(), 160);
                    p.textIn(Rect(wr.x + 24, wr.y + 62, wr.w - 48, 20), l, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                } else if (net::iwl::present()) {
                    char l[160]; scopy(l, "Карта: ", 160); scat2(l, net::iwl::status(), 160);
                    p.textIn(Rect(wr.x + 24, wr.y + 62, wr.w - 48, 20), l, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                }
                p.text(wr.x + 24, wr.y + 96, "Сохранённые сети", F.bold, t.text);
                int ns = imin(net::wifi::savedCount(), 8);
                for (int i = 0; i < 8; ++i) forgetR[i] = Rect();
                if (!ns) p.text(wr.x + 24, wr.y + 126, "Пока пусто.", F.small, t.textDim);
                for (int i = 0; i < ns; ++i) {
                    char ss[33];
                    if (!net::wifi::savedAt(i, ss)) break;
                    int ry = wr.y + 120 + i * 34;
                    p.icon("wifi", 16, wr.x + 24, ry + 7, t.textDim);
                    p.textIn(Rect(wr.x + 50, ry, wr.w - 200, 30), ss, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                    if (!strcmp(net::wifi::connectedSsid(), ss))
                        p.textIn(Rect(wr.right() - 260, ry, 120, 30), "подключено", F.caption, t.success, AL_RIGHT | AL_VCENTER);
                    forgetR[i] = Rect(wr.right() - 124, ry + 2, 100, 26);
                    p.strokeRound(forgetR[i], RADIUS_S, 1.5f, t.ink);
                    p.textIn(forgetR[i], "Забыть", F.caption, t.text, AL_CENTER | AL_VCENTER);
                }
            }
            int ny = y + netCardsH();
            card(p, Rect(x, ny, cw(), 300), "Настройка адреса", nullptr);
            card(p, Rect(x, ny + 316, cw(), 100), "Программы Linux видны из сети", "Включайте, только если сами запускаете сервер.");
            break;
        }
        case P_SYSTEM: {
            y -= scroll;
            const hw::Cpu& cpu = hw::cpu();
            card(p, Rect(x, y, cw(), 150), board::name()[0] ? board::name() : "Компьютер", cpu.brand[0] ? cpu.brand : "процессор");
            char l[160], n1[24];
            scopy(l, "Память ядра: ", 160); numStr(heap::usedBytes() >> 20, n1); scat2(l, n1, 160); scat2(l, " из ", 160);
            numStr(heap::totalBytes() >> 20, n1); scat2(l, n1, 160); scat2(l, " МиБ.   Работает: ", 160);
            u64 sec = pit::ticks() / imax((int)pit::hz(), 1);
            numStr(sec / 3600, n1); scat2(l, n1, 160); scat2(l, " ч ", 160); numStr(sec / 60 % 60, n1); scat2(l, n1, 160); scat2(l, " мин", 160);
            p.text(x + 24, y + 76, l, F.body, t.text);
            scopy(l, "Экран ", 160); numStr(fb::hwWidth(), n1); scat2(l, n1, 160); scat2(l, "×", 160); numStr(fb::hwHeight(), n1); scat2(l, n1, 160);
            scat2(l, ".   Подсветка: ", 160); scat2(l, backlight::info(), 160);
            p.text(x + 24, y + 104, l, F.small, t.textDim);
            int py = y + 166;
            int ph = 70 + npci * 22;
            card(p, Rect(x, py, cw(), ph), "Устройства PCI", nullptr);
            for (int i = 0; i < npci; ++i) {
                const PciRow& r = pciRows[i];
                int yy = py + 64 + i * 22;
                char v[8], d[8], id[24]; hex4(r.vendor, v); hex4(r.device, d);
                scopy(id, v, 24); scat2(id, ":", 24); scat2(id, d, 24);
                p.text(x + 24, yy, id, F.mono, t.text);
                p.text(x + 140, yy, pciClassName(r.cls, r.sub), F.small, t.textDim);
                char nm[96]; scopy(nm, pciVendorName(r.vendor), 96); scat2(nm, " ", 96); scat2(nm, pciKnown(r.vendor, r.device), 96);
                p.text(x + 300, yy, nm, F.small, t.text);
            }
            int ly = py + ph + 16;

            const char* log = klog::text();
            int len = (int)strlen(log);
            int lines = 0; for (int i = 0; i < len; ++i) if (log[i] == '\n') ++lines;
            int show = imin(lines, 60);
            card(p, Rect(x, ly, cw(), 70 + show * 18), "Журнал ядра", "Как dmesg в Терминале.");
            int skip = lines - show, cur = 0, st0 = 0, row = 0;
            for (int i = 0; i <= len; ++i) {
                if (i == len || log[i] == '\n') {
                    if (cur >= skip && i > st0) {
                        Painter::State ss = p.save();
                        p.clipRect(Rect(x + 16, ly + 60, cw() - 32, show * 18 + 4));
                        p.text(x + 24, ly + 62 + row * 18, log + st0, font(12, REGULAR, MONO), t.text, i - st0);
                        p.restore(ss);
                        ++row;
                    }
                    ++cur; st0 = i + 1;
                }
            }
            break;
        }
        case P_ABOUT:
            y -= scroll;
            card(p, Rect(x, y, cw(), 220), YVAK_VERSION_FULL, "© Ывак Inc.");
            break;
        }
        p.restore(st);
        syncBar();
        bar.paint(p);
    }

    void refreshLine(char* out, int cap) {
        scopy(out, "Частота:", cap);
        for (int i = 0; i < fb::outputCount(); ++i) {
            const fb::Output* o = fb::output(i);
            if (!o->config.enabled) continue;
            char hz[12];
            numStr((u64)(o->milliHz + 500) / 1000, hz);
            scat2(out, i ? ", " : " ", cap);
            scat2(out, o->milliHz ? hz : "не сообщает", cap);
            if (o->milliHz) scat2(out, " Гц", cap);
        }
    }

    void paintGpuCard(Painter& p, int x, int y) {
        const Theme& t = theme();
        char line[96];
        refreshLine(line, sizeof(line));
        card(p, Rect(x, y, cw(), 94 + GPU_FEATURES * GPU_ROW), "Возможности видеокарты", line);
        for (int i = 0; i < GPU_FEATURES; ++i) {
            int row = y + 70 + i * GPU_ROW;
            p.textIn(Rect(x + 24, row, cw() - 240, 22), GPU_TEXT[i], fonts().body, t.text, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(x + 24, row + 22, cw() - 130, 18), GPU_HINT[i], fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            bool bad = false;
            const char* state = gpuState(i, bad);
            p.textIn(Rect(x + cw() - 300, row, 206, 22), state, fonts().small, bad ? t.danger : t.textDim, AL_RIGHT | AL_VCENTER);
        }
    }

    // Что происходит на деле, а не что нажато: откат на обычный вывод иначе не заметить.
    const char* gpuState(int i, bool& bad) {
        if (!gpuSw[i]->on) return "";
        if (secondMonitorState() != SECOND_DONE) return "ждёт видеокарту";
        if (i == 0) { bad = !wm::vsync(); return bad ? "карта не ответила, откат" : "работает"; }
        if (i == 1) {
            if (wm::hardwareCursor()) return "работает";
            bad = gpuCursorProblem() != nullptr;
            return bad ? "не включился" : "включается";
        }
        if (i == 3) {
            if (nvidia::cePresentOn()) return "работает";
            bad = gpuCeProblem() != nullptr;
            return bad ? "не прошёл проверку, вывод через BAR1" : "проверяется";
        }
        if (!wm::hardwareCursor()) { bad = true; return "нужен аппаратный курсор"; }
        return wm::videoPlaneActive() ? "видео идёт через карту" : "ждёт видео";
    }

    void paintThemeCards(Painter& p, int from, int to, int x, int y) {
        int cols = gridCols();
        for (int i = from; i < to; ++i) {
            int k = i - from;
            Rect r(x + (k % cols) * 192, y + (k / cols) * 126, 176, 112);
            styleR[i] = r;
            themePreviewCard(p, r, themeAt(i));
        }
    }

    void themeCardMenu(int i, int x, int y) {
        static const MenuItem ITEMS[] = {
            { "Настроить", "sliders-horizontal", nullptr, 1, false, false },
            { "Удалить", "trash-2", nullptr, 2, false, false },
        };
        // Запись в списке тем после удаления исчезнет, поэтому меню держит свою копию пути.
        scopy(menuTheme, themeAt(i)->id, sizeof(menuTheme));
        Settings* self = this;
        showMenu(this, x, y, ITEMS, 2, [self](int pick) {
            if (pick == 1) { themeApply(self->menuTheme); launch("themes"); }
            else if (pick == 2) themeDeleteUser(self->menuTheme);
            self->invalidate();
        });
    }

    // Без мыши: Tab ходит по кнопкам и переключателям (Пробел или Enter нажимает), а
    // страница сама едет за выбранным. На панели, где сенсор ещё не работает, иначе до
    // нижних кнопок не добраться. PageUp/PageDown листают страницу.
    void scrollBy(int wheel) {
        MouseEvent w{};
        w.type = MOUSE_WHEEL; w.x = -1; w.y = -1; w.wheel = wheel;
        onMouseContent(w);
        invalidate();
    }

    // Колесо листает раздел, даже если под курсором ползунок или кнопка: случайно
    // сбить громкость при прокрутке хуже, чем лишний раз потянуть ползунок.
    void onMouse(const MouseEvent& e) override {
        bool wheel = e.type == MOUSE_WHEEL && !nav->r.contains(e.x, e.y);
        if (wheel || bar.drag) { onMouseContent(e); return; }
        Form::onMouse(e);
    }

    void revealFocus() {
        Widget* f = focusWidget();
        if (!f || f == nav || !f->visible) return;
        int top = 84, bottom = clientH() - 16;
        int delta = 0;
        if (f->r.y < top) delta = f->r.y - top - 24;
        else if (f->r.y + f->r.h > bottom) delta = f->r.y + f->r.h - bottom + 24;
        if (!delta) return;
        scroll = imax(0, scroll + delta);
        scrollBy(0);            // предел прокрутки и раскладка
    }

    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        if (e.down && (e.key == K_PGUP || e.key == K_PGDN) && !(e.mods & (M_CTRL | M_ALT))) {
            scrollBy(e.key == K_PGUP ? 8 : -8);
            return true;
        }
        Widget* before = focusWidget();
        bool r = Form::onKey(e);
        if (e.down && focusWidget() != before) revealFocus();
        return r;
    }

    void onMouseContent(const MouseEvent& e) override {
        if (page == P_DISPLAY) displayMouse(e);
        if (page == P_TASKBAR && e.type != MOUSE_WHEEL && !bar.drag && pinMouse(e)) return;
        if (e.type == MOUSE_WHEEL && page == P_MOUSE && wheelTest.contains(e.x, e.y)) {
            if (e.wheel > 0) wheelUp += e.wheel; else wheelDown -= e.wheel;
            wheelFlash = wm::nowMs();
            invalidate();
            return;
        }
        if (e.type == MOUSE_WHEEL) {
            scroll -= e.wheel * 50;
            layout();               // предел ставит syncBar
            return;
        }
        syncBar();
        bool lit = bar.hover;
        if (bar.mouse(e)) { scroll = bar.pos; layout(); return; }
        if (lit != bar.hover) invalidate();
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && page == P_NET) {
            for (int i = 0; i < 8; ++i) if (forgetR[i].contains(e.x, e.y)) {
                char ss[33];
                if (!net::wifi::savedAt(i, ss)) return;
                if (!strcmp(net::wifi::connectedSsid(), ss)) net::wifi::disconnect();
                net::wifi::forget(ss);
                layout();
                return;
            }
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && page == P_SOUND) {
            int n = listOutputs();
            for (int i = 0; i < n; ++i) if (outR[i].contains(e.x, e.y)) { pickOutput(outIdx[i]); return; }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && page == P_ACCOUNT) {
            for (int i = 0; i < nAv; ++i) if (avR[i].contains(e.x, e.y)) {
                shell::setAvatar(avs[i]);
                taskbarChanged();
                wm::damageAll();
                invalidate();
                return;
            }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT && page == P_LOOK) {
            for (int i = 0; i < nThemeCards(); ++i)
                if (!themeAt(i)->builtin && styleR[i].contains(e.x, e.y)) { themeCardMenu(i, e.x, e.y); return; }
            return;
        }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || page != P_LOOK) return;
        for (int i = 0; i < 2; ++i) if (themeR[i].contains(e.x, e.y)) { setWallColorsCfg(wallAccentOn(), false); applyTheme(i == 1, themeAccent()); invalidate(); return; }
        if (themeR[2].contains(e.x, e.y)) { setWallColorsCfg(wallAccentOn(), !wallDarkOn()); invalidate(); return; }
        if (accWallR.contains(e.x, e.y)) { setWallColorsCfg(!wallAccentOn(), wallDarkOn()); invalidate(); return; }
        for (int i = 0; i < ACCENT_COUNT; ++i) if (accR[i].contains(e.x, e.y)) { themeUseUserAccent(); setWallColorsCfg(false, wallDarkOn()); applyTheme(themeDark(), i); invalidate(); return; }
        if (themeEditR.contains(e.x, e.y)) { launch("themes"); return; }
        for (int i = 0; i < nThemeCards(); ++i) if (styleR[i].contains(e.x, e.y)) { themeApply(themeAt(i)->id); invalidate(); return; }
        for (int i = 0; i < nthumbs; ++i) if (wallR[i].contains(e.x, e.y)) { setWallpaperOn(wallOutput(), i); invalidate(); return; }
    }
};
}

Window* launchSettings(const char* arg) {
    Settings* s = new Settings();
    if (arg) {
        if (eq(arg, "account")) s->showPage(P_ACCOUNT);
        else if (eq(arg, "time")) s->showPage(P_TIME);
        else if (eq(arg, "taskbar")) s->showPage(P_TASKBAR);
        else if (eq(arg, "sound")) s->showPage(P_SOUND);
        else if (eq(arg, "storage")) s->showPage(P_STORAGE);
        else if (eq(arg, "display")) s->showPage(P_DISPLAY);
        else if (eq(arg, "mouse")) s->showPage(P_MOUSE);
        else if (eq(arg, "network")) s->showPage(P_NET);
        else if (eq(arg, "system")) s->showPage(P_SYSTEM);
        else if (eq(arg, "battery")) s->showPage(P_EXTRA + 10);
        else if (eq(arg, "bluetooth")) s->showPage(P_EXTRA + 14);
        else if (eq(arg, "access")) {
            for (int i = 0; i < extraPageCount(); ++i)
                if (!strcmp(extraPageTitle(i), "Доступность и тишина")) { s->showPage(P_EXTRA + i); break; }
        }
        else if (eq(arg, "touch")) {
            for (int i = 0; i < extraPageCount(); ++i)
                if (!strcmp(extraPageTitle(i), "Сенсорный экран")) { s->showPage(P_EXTRA + i); break; }
        } else
            // Поиск открывает раздел по названию, как он подписан слева.
            for (int i = 0; i < s->nav->n; ++i)
                if (!s->nav->items[i].header && !strcmp(s->nav->items[i].text, arg)) { s->showPage(s->navPage[i]); break; }
    }
    s->centerOn(nullptr);
    wm::add(s, true);
    return s;
}
}

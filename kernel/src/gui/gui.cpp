// ЫвакОС - рабочий стол: верхняя панель, область приложения, таскбар, меню "Пуск".
#include "gui.hpp"
#include "../framebuffer.hpp"
#include "../font.hpp"
#include "../icon.hpp"
#include "../console.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/mouse.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../mem/pmm.hpp"
#include "../mem/heap.hpp"
#include "../fs/ramfs.hpp"
#include "../syscall.hpp"
#include "../apps/program.hpp"
#include "../apps/process.hpp"
#include "../apps/shell.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/speaker.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/hwinfo.hpp"
#include "../apps/virus.hpp"
#include "../lang/script.hpp"
#include "../lang/cc.hpp"
#include "../lang/host.hpp"
#include "../power.hpp"
#include "../audio/audio.hpp"
#include "../ai/service.hpp"
#include "../lib/string.h"

namespace yvak::gui {

using namespace yvak;

namespace {

// Палитра - изменяемая (тема меняется в Настройках). По умолчанию - "Ывак Inc.".
u32 C_DESKTOP  = 0xE7E0D0; // фон рабочего стола
u32 C_PANEL    = 0x29384F; // панели/заголовки
u32 C_ACCENT   = 0xBE3A2B; // акцент
u32 C_TEXT     = 0xF0EADB; // текст на панелях
u32 C_TASKBAR  = 0x202C3E; // таскбар
u32 C_BTN      = 0x394A63; // кнопка
u32 C_FRAME    = 0xBE3A2B; // рамка окна в фокусе
u32 C_BODY     = 0xF4F0E6; // тело окна
u32 C_BODY_TXT = 0x29384F; // текст в теле окна
u32 C_DIM      = 0x8A8475; // приглушённый
u32 C_MENU     = 0x29384F; // меню "Пуск"

void invalidateDesktop();   // сбросить кэш рабочего стола (определена ниже)

int g_theme = 0;
void applyTheme(int t) {
    g_theme = t;
    invalidateDesktop();     // цвет стола входит в кэш - пересобрать
    if (t == 1) {            // Тёмная
        C_DESKTOP = 0x1A1D22; C_PANEL = 0x11141A; C_ACCENT = 0xE0853A; C_TEXT = 0xE8E2D6;
        C_TASKBAR = 0x0C0E12; C_BTN = 0x242832; C_FRAME = 0xE0853A; C_BODY = 0x21252E;
        C_BODY_TXT = 0xDDD6C8; C_DIM = 0x7A8088; C_MENU = 0x11141A;
    } else if (t == 2) {     // Светлая
        C_DESKTOP = 0xDCE3EA; C_PANEL = 0x4A5E78; C_ACCENT = 0x1E7A6E; C_TEXT = 0xF4F8FB;
        C_TASKBAR = 0x3A4C63; C_BTN = 0x5A6E88; C_FRAME = 0x1E7A6E; C_BODY = 0xFBFCFE;
        C_BODY_TXT = 0x26303C; C_DIM = 0x8A94A0; C_MENU = 0x4A5E78;
    } else {                 // Советская (по умолчанию)
        C_DESKTOP = 0xE7E0D0; C_PANEL = 0x29384F; C_ACCENT = 0xBE3A2B; C_TEXT = 0xF0EADB;
        C_TASKBAR = 0x202C3E; C_BTN = 0x394A63; C_FRAME = 0xBE3A2B; C_BODY = 0xF4F0E6;
        C_BODY_TXT = 0x29384F; C_DIM = 0x8A8475; C_MENU = 0x29384F;
    }
}

// Геометрия.
// Верхней панели больше нет: часы, раскладка и счётчики переехали в таскбар,
// а рабочий стол начинается прямо от нуля. PANEL_H оставлен нулём как "верхняя
// граница рабочей области" - на него завязано размещение и клампы окон, и
// сводить это к голым нулям по всему файлу смысла нет.
constexpr u64 PANEL_H   = 0;
constexpr u64 TASKBAR_H = 46;
constexpr u64 TITLE_H   = 32;
u64 g_w = 0, g_h = 0;
u64 taskY = 0;
u64 bodyX, bodyY, bodyW, bodyH;   // тело ТЕКУЩЕГО рисуемого окна (выставляется перед отрисовкой)

// Приложения.
enum App { APP_TERMINAL, APP_USBDBG, APP_FILES, APP_MONITOR, APP_HELP, APP_ABOUT, APP_CLOCK,
           APP_VIEWER, APP_NOTEPAD, APP_CHARMAP, APP_SETTINGS, APP_IDE, APP_SCRIPT, APP_TASKS,
           APP_RAZUM, APP_COUNT };
const char* kAppName[APP_COUNT] = {
    "Терминал", "USB-отладка", "Файлы", "Монитор", "Помощь", "О системе", "Часы", "Картинка",
    "Блокнот", "Карта символов", "Настройки", "ЫвакIDE", "YScript", "Диспетчер задач", "Разум"
};
bool g_open[APP_COUNT] = {};
constexpr int APP_PROC0     = APP_COUNT;                    // окно процесса: APP_PROC0+slot
constexpr int APP_PRANK     = APP_COUNT + process::MAX;     // окошко-шутка ":) хихи"
int  g_active = -1;
bool g_menuOpen = false;
bool g_needRedraw = false;
u64  g_lastSec = (u64)-1;
u64  g_canvasX = 0, g_canvasY = 0;         // положение холста программы на экране

// Канва графического окна YScript (host::win*).
u32* g_scrCanvas = nullptr;
int  g_scrW = 0, g_scrH = 0;

// Запущенная YScript-программа (кооперативный степпер).
int  g_scriptSink = 0;             // 0 нет, 1 терминал, 2 IDE
char g_scriptLine[256]; int g_scriptLineLen = 0;   // строка ввода для input()

// "Шутка-вирус": не ломает систему, но мешает - телепортирует окошко ":) хи-хи",
// иногда открывает/закрывает окна. Включается из Настроек (с подтверждением).
bool g_prankOn = false;
u32  g_prankSeed = 0x00C0FFEE;
u64  g_prankNextTp = 0, g_prankNextMis = 0, g_prankRespawn = 0;

bool g_wasRunning[process::MAX] = {};

inline bool isProcWin(int a) { return a >= APP_PROC0 && a < APP_PROC0 + process::MAX; }
inline int  procOf(int a) { return a - APP_PROC0; }

// ---- Оконный менеджер: каждое окно = id (встроенное app / APP_PROC0+slot / установщик) ----
constexpr int WIN_MAX = APP_PRANK + 1;
constexpr u64 WIN_MIN_W = 260, WIN_MIN_H = 150;     // минимальный размер при ресайзе
constexpr u64 RESIZE_GRIP = 16;                     // уголок ресайза справа-снизу
struct Win {
    i64 x = 0, y = 0; u64 w = 0, h = 0;
    bool minimized = false, maximized = false;
    i64 preMaxX = 0, preMaxY = 0; u64 preMaxW = 0, preMaxH = 0;   // геометрия для восстановления
};
Win g_win[WIN_MAX];
int g_zlist[WIN_MAX];        // открытые окна в порядке снизу-вверх (последнее = в фокусе)
int g_zn = 0;
int g_drag = -1;            // окно, которое тащим за заголовок (-1 = нет)
i64 g_dragDX = 0, g_dragDY = 0;
int g_resize = -1;          // окно, которое тянем за уголок (-1 = нет)
u64 g_cascade = 0;

int  zIndex(int id) { for (int i = 0; i < g_zn; ++i) if (g_zlist[i] == id) return i; return -1; }
void zRemove(int id) {
    int k = zIndex(id); if (k < 0) return;
    for (int i = k; i < g_zn - 1; ++i) g_zlist[i] = g_zlist[i + 1];
    --g_zn;
}
void zRaise(int id) { zRemove(id); g_zlist[g_zn++] = id; g_active = id; }
void zTop()         { g_active = g_zn ? g_zlist[g_zn - 1] : -1; }

const char* winTitle(int id) {
    if (id == APP_PRANK) return "хи-хи";
    if (isProcWin(id)) return process::slotName(procOf(id));
    if (id >= 0 && id < APP_COUNT) return kAppName[id];
    return "ЫвакОС";
}

// Можно ли менять размер окна (установщик/шутка - нет).
inline bool winResizable(int id) { return id != APP_PRANK; }

// Выставить bodyX/Y/W/H под тело конкретного окна.
void useBody(int id) {
    Win& w = g_win[id];
    bodyX = (u64)w.x + 4; bodyY = (u64)w.y + TITLE_H;
    bodyW = w.w - 8;      bodyH = w.h - TITLE_H - 4;
}

void setDefaultGeom(int id) {
    u64 ww = 660, hh = 430;
    if (id == APP_FILES || id == APP_VIEWER || id == APP_USBDBG || id == APP_TASKS) { ww = 760; hh = 490; }
    // Настройкам нужно больше: строк там прибавилось (обои), и последние ряды
    // кнопок просто не влезали в окно.
    else if (id == APP_SETTINGS) { ww = 900; hh = 620; }
    else if (id == APP_RAZUM) { ww = 940; hh = 640; }
    else if (id == APP_MONITOR)  { ww = 860; hh = 620; }
    else if (id == APP_NOTEPAD || id == APP_CHARMAP) { ww = 620, hh = 460; }
    else if (id == APP_IDE) { ww = 740; hh = 520; }
    else if (id == APP_SCRIPT) { ww = 680; hh = 500; }
    else if (id == APP_PRANK)     { ww = 150; hh = 78; }
    else if (isProcWin(id)) { ww = 700; hh = 470; }
    if (ww > g_w - 16) ww = g_w - 16;
    if (hh > taskY - PANEL_H - 16) hh = taskY - PANEL_H - 16;
    i64 x = 36 + (i64)((g_cascade % 6) * 30);
    i64 y = (i64)PANEL_H + 14 + (i64)((g_cascade % 6) * 26);
    ++g_cascade;
    if (x + (i64)ww > (i64)g_w - 6)  x = (i64)g_w - (i64)ww - 6;
    if (y + (i64)hh > (i64)taskY - 6) y = (i64)taskY - (i64)hh - 6;
    if (x < 4) x = 4;
    if (y < (i64)PANEL_H + 4) y = (i64)PANEL_H + 4;
    g_win[id].x = x; g_win[id].y = y; g_win[id].w = ww; g_win[id].h = hh;
}

// Геометрия таскбара/меню (высоты увеличены под более крупный шрифт).
// Кнопка "Пуск" теперь с логотипом, поэтому шире и своей пропорции.
constexpr u64 START_W = 132;
constexpr u64 TB_X0 = START_W + 14, TB_GAP = 6;
constexpr u64 TB_W_WIDE = 180;                       // кнопка с названием
constexpr u64 TB_W_SQUARE = TASKBAR_H - 10;          // только иконка (квадрат)
// Начиная с этого числа окон подписи в таскбаре убираются, кнопки становятся
// квадратными: иначе на пятом окне названия всё равно превращаются в "Дисп…".
constexpr int TB_SQUARE_FROM = 4;
// Определены ниже, рядом со значком громкости: правый предел ряда считается по
// нему, а не числом на глаз (иначе отрисовка и хит-тест разъезжаются).
u64  tbRightLimit();
bool tbSquare();
u64  tbBtnW();
// Меню "Пуск" - компактная сетка с иконками (не длинный столбец). Ширина ячейки
// с запасом под самые длинные названия ("Диспетчер задач" и т.п.); длинные имена
// пользовательских программ дополнительно обрезаются truncateCols() при отрисовке.
constexpr u64 MENU_COLS = 3, MENU_CELL_W = 230, MENU_CELL_H = 34;
constexpr u64 MENU_PAD = 8, MENU_HDR = 68;   // шапка с аватаркой и именем
constexpr u64 MENU_FOOTER = 42;                     // полоса с кнопками питания
constexpr u64 MENU_W = MENU_COLS * MENU_CELL_W + MENU_PAD * 2;

// Мышь/курсор.
constexpr int CUR_W = 12, CUR_H = 19;
const char* kCursor[CUR_H] = {
    "o...........","oo..........","owo.........","owwo........","owwwo.......",
    "owwwwo......","owwwwwo.....","owwwwwwo....","owwwwwwwo...","owwwwwwwwo..",
    "owwwwwwwwwo.","owwwwwooooo.","owwowwo.....","owo.owwo....","oo..owwo....",
    "o....owwo...",".....owwo...","......owwo..","......oooo..",
};
u32 g_under[CUR_W * CUR_H];
i64 g_cursorSens = 2;                 // ускорение курсора (множитель дельты мыши; меняется в Настройках)
i64 g_curX = 0, g_curY = 0;
i64 g_savedX = -1, g_savedY = -1;
bool g_prevLeft = false, g_curLeft = false;

// Демо-счётчики.
volatile u64 g_cntA = 0, g_cntB = 0;

// Счётчик полных перерисовок за секунду. Оболочка событийная, в покое тут будет
// около единицы - смысл в другом: потаскай окно и смотри, что показывает
// "Монитор". Это единственный честный способ сравнить скорость отрисовки на
// реальном железе, где профайлера нет и не будет.
u32 g_frames = 0, g_fps = 0;

// Пока оболочка поднимается, звуки окон молчат: на старте сама система
// открывает терминал и отладку USB, и приветствие тонуло в двух "окно открылось".
bool g_bootDone = false;

// ---- отсечение ----
// Вложенное отсечение: сузить текущий прямоугольник и вернуть прежний, чтобы
// вызывающий положил его обратно через fb::restoreClip(). Именно так содержимое
// окна перестаёт вылезать за рамку, а уехавшее за край экрана окно обрезается,
// а не заворачивается на противоположную сторону.
fb::ClipRect pushClip(i64 x0, i64 y0, i64 x1, i64 y1) {
    fb::ClipRect s = fb::getClip();
    fb::setClip(x0 > s.x0 ? x0 : s.x0, y0 > s.y0 ? y0 : s.y0,
                x1 < s.x1 ? x1 : s.x1, y1 < s.y1 ? y1 : s.y1);
    return s;
}

// ---- текст ----
u64 drawText(u64 x, u64 y, const char* s, u32 fgHex, u32 bgHex, bool drawBg) {
    u32 fg = fb::packHex(fgHex), bg = fb::packHex(bgHex);
    u32 gw = font::width(), gh = font::height();
    u64 cx = x;
    fb::ClipRect cl = fb::getClip();
    // Строка целиком выше/ниже отсечения - считать ширину надо (её ждёт
    // вызывающий, чтобы поставить следующий кусок), а рисовать нечего.
    bool visibleRow = ((i64)y + (i64)gh > cl.y0) && ((i64)y < cl.y1);
    while (*s) {
        u32 cp = 0; s += font::decodeUtf8(s, cp);
        if (visibleRow && (i64)cx < cl.x1 && (i64)cx + (i64)gw > cl.x0) {
            font::blitGlyph<false>(cp, cx, y, [&](u64 dx, u64 dy, u8 cov) {
                if (cov) fb::blendPixel(dx, dy, fg, cov);
                else if (drawBg) fb::putPixel(dx, dy, bg);
            });
        }
        cx += gw;
        if ((i64)cx >= cl.x1 && !drawBg) {
            // Дальше вправо всё равно ничего не видно: досчитываем ширину без
            // отрисовки, чтобы не гонять блиттер по невидимым глифам.
            while (*s) { u32 c2; s += font::decodeUtf8(s, c2); cx += gw; }
            break;
        }
    }
    return cx;
}
// Одна строка с переносом по ширине maxW (по границам слов, если получается).
// Возвращает Y следующей свободной строки. Нужна там, где текст фиксированный,
// а ширина окна - нет: раньше такие строки просто уезжали за рамку.
u64 drawTextWrap(u64 x, u64 y, u64 maxW, const char* s, u32 fgHex, u32 bgHex, u64 lineH) {
    u32 gw = font::width();
    u64 cols = maxW / gw; if (cols < 1) cols = 1;
    char line[192];
    while (*s) {
        int used = 0;          // байт в line
        u64 ncols = 0;
        int lastSpaceBytes = -1;      // где был последний пробел (для переноса по словам)
        u64 lastSpaceCols = 0;
        const char* p = s;
        while (*p && ncols < cols && used < (int)sizeof(line) - 4) {
            u32 cp; int n = font::decodeUtf8(p, cp);
            if (cp == ' ') { lastSpaceBytes = used; lastSpaceCols = ncols; }
            for (int k = 0; k < n; ++k) line[used++] = p[k];
            p += n; ++ncols;
        }
        // Строка кончилась не по границе слова - откатываемся до последнего пробела.
        if (*p && lastSpaceBytes > 0 && ncols >= cols) {
            used = lastSpaceBytes; ncols = lastSpaceCols;
            p = s + used;
            while (*p == ' ') ++p;                    // ведущие пробелы следующей строки не нужны
        }
        line[used] = 0;
        drawText(x, y, line, fgHex, bgHex, false);
        y += lineH;
        s = p;
    }
    return y;
}

u64 drawDec(u64 x, u64 y, u64 v, u32 fg, u32 bg) {
    char b[21]; int i = 20; b[i--] = 0;
    if (v == 0) b[i--] = '0';
    while (v) { b[i--] = '0' + (v % 10); v /= 10; }
    return drawText(x, y, &b[i + 1], fg, bg, true);
}
void draw2(u64 x, u64 y, u64 v, u32 fg, u32 bg) {   // двузначное число
    char b[3] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0 };
    drawText(x, y, b, fg, bg, true);
}

// Многострочный текст (показывает "хвост" - последние строки, что влезают).
void drawLog(u64 x, u64 y, const char* s, u32 fg, u32 bg, u64 maxLines, u64 lineH) {
    u64 nl = 1;
    for (const char* p = s; *p; ++p) if (*p == '\n') ++nl;
    u64 skip = (nl > maxLines) ? (nl - maxLines) : 0;
    const char* p = s;
    while (skip && *p) { if (*p == '\n') --skip; ++p; }
    char line[160];
    while (*p && maxLines) {
        int li = 0;
        while (*p && *p != '\n' && li < 159) line[li++] = *p++;
        line[li] = 0;
        if (*p == '\n') ++p;
        drawText(x, y, line, fg, bg, false);
        y += lineH; --maxLines;
    }
}

// ---- Логотип ЫвакОС (файл logo.ykt в корне ФС) ----
fs::Node* logoNode() {
    fs::Node* n = fs::find(fs::root(), "logo.ykt");
    if (!n) n = fs::find(fs::root(), "лого.ykt");
    return n;
}
// Нарисовать YKT2-картинку, вписав в рамку boxW×boxH с альфа-наложением на сплошной
// цвет bgHex. centerX - центрировать по ширине. Возвращает фактическую ширину (0 = не нарисовано).
u64 drawYkt(fs::Node* n, u64 dstX, u64 dstY, u64 boxW, u64 boxH, u32 bgHex, bool centerX) {
    const u8* d = n ? reinterpret_cast<const u8*>(n->data) : nullptr;
    if (!d || n->size < 8 || d[0]!='Y' || d[1]!='K' || d[2]!='T' || d[3]!='2') return 0;
    int iw = d[4] | (d[5] << 8), ih = d[6] | (d[7] << 8);
    if (iw <= 0 || ih <= 0 || iw > 2048 || ih > 2048 || (u64)(8 + (u64)iw * ih * 4) > n->size) return 0;
    u64 dw = boxW, dh = (u64)ih * boxW / (u64)iw;
    if (dh > boxH) { dh = boxH; dw = (u64)iw * boxH / (u64)ih; }
    if (dw > (u64)iw && dh > (u64)ih) { dw = iw; dh = ih; }     // не растягивать мелкое
    u64 ox = centerX ? (dstX + (boxW - dw) / 2) : dstX;
    u64 oy = dstY + (boxH > dh ? (boxH - dh) / 2 : 0);
    u32 br = (bgHex >> 16) & 0xFF, bgc = (bgHex >> 8) & 0xFF, bb = bgHex & 0xFF;
    // Билинейная выборка (4 текселя, интерполяция по RGB И альфе - иначе край
    // полупрозрачного PNG остаётся "лесенкой" даже при гладком RGB). Только
    // здесь (фото/обои/лого) - present() и пиксель-арт (.ыкр) остаются чёткими.
    const u8* px = d + 8;
    for (u64 py = 0; py < dh; ++py) {
        u64 fy = py * ((u64)ih << 16) / dh;
        int sy0 = (int)(fy >> 16); u32 wy = (fy >> 8) & 0xFF;
        int sy1 = (sy0 + 1 < ih) ? sy0 + 1 : sy0;
        for (u64 pxd = 0; pxd < dw; ++pxd) {
            u64 fx = pxd * ((u64)iw << 16) / dw;
            int sx0 = (int)(fx >> 16); u32 wx = (fx >> 8) & 0xFF;
            int sx1 = (sx0 + 1 < iw) ? sx0 + 1 : sx0;
            const u8* s00 = px + ((u64)sy0 * iw + sx0) * 4;
            const u8* s10 = px + ((u64)sy0 * iw + sx1) * 4;
            const u8* s01 = px + ((u64)sy1 * iw + sx0) * 4;
            const u8* s11 = px + ((u64)sy1 * iw + sx1) * 4;
            u32 out[4];
            for (int c = 0; c < 4; ++c) {
                u32 top = s00[c] * (255 - wx) + s10[c] * wx;
                u32 bot = s01[c] * (255 - wx) + s11[c] * wx;
                out[c] = (top * (255 - wy) + bot * wy) / (255u * 255u);
            }
            u32 a = out[3]; if (a == 0) continue;
            u32 r = (out[0] * a + br  * (255 - a)) / 255;
            u32 g = (out[1] * a + bgc * (255 - a)) / 255;
            u32 b = (out[2] * a + bb  * (255 - a)) / 255;
            fb::putPixel(ox + pxd, oy + py, fb::pack((u8)r, (u8)g, (u8)b));
        }
    }
    return dw;
}

// ======== Файловый менеджер + просмотрщик картинок ========
void openApp(int app);   // предварительное объявление (определён ниже)
icon::Id appIconId(int i);   // определена ниже, вместе с appIcon()
void saveDlgOpen(int owner);  // диалог "Сохранить как" (определён ниже)
void startPrank();       // "шутка-вирус" (определён ниже)
void stopPrank();

// Палитра картинок .ыкр - ДОЛЖНА совпадать с PAL[] в userland/paint.c.
const u32 PAL[16] = {
    0x101820, 0xF0EADB, 0x16202A, 0xBE3A2B, 0xE0853A, 0xE8B923, 0x49C24A, 0x2BB6A8,
    0x4A6FD6, 0x29384F, 0xB05BD6, 0xE57AB0, 0x8A5A2B, 0x9098A0, 0x86B6E0, 0xE7E0D0,
};

fs::Node* g_fmDir  = nullptr;     // текущий каталог
fs::Node* g_fmSel  = nullptr;     // выбранный элемент
fs::Node* g_clip   = nullptr;     // буфер обмена (копирование/вырезание)
bool g_clipCut = false;           // true - при вставке перемещаем, а не копируем
fs::Node* g_viewNode = nullptr;   // открытый в просмотрщике файл
char g_fmMsg[64] = {0};
int  g_fmGrid = 0;                 // 0 = список, 1 = сетка

constexpr u64 FM_ROW_H   = 30;
constexpr u64 FM_TILE_W  = 120, FM_TILE_H = 88;

int  utf8enc(yvak::u32 cp, char* out);   // определён ниже (общий кодировщик UTF-8)
int  sLen(const char* s) { int n = 0; while (s[n]) ++n; return n; }
void sCopy(char* d, const char* s, int max) { int i = 0; for (; s[i] && i < max - 1; ++i) d[i] = s[i]; d[i] = 0; }
void fmMsg(const char* m) { sCopy(g_fmMsg, m, sizeof(g_fmMsg)); }

u64 fmListTop()   { return bodyY + 88; }

// Сравнить имена без учёта регистра для латиницы и кириллицы: список файлов,
// отсортированный "Яблоко, banana, Арбуз", выглядит сломанным.
int fmCmpName(const char* a, const char* b) {
    auto lo = [](unsigned char c) -> u32 {
        if (c >= 'A' && c <= 'Z') return c + 32;
        return c;
    };
    // Кириллица в UTF-8: приводим заглавные А-Я и Ё к строчным для сравнения.
    auto decode = [](const char*& p) -> u32 {
        unsigned char c = (unsigned char)*p;
        if (c < 0x80) { ++p; return c; }
        u32 cp = 0; int n = 0;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 2; }
        else { ++p; return c; }
        ++p;
        for (int i = 0; i < n && (*p & 0xC0) == 0x80; ++i) { cp = (cp << 6) | (*p & 0x3F); ++p; }
        if (cp >= 0x410 && cp <= 0x42F) cp += 0x20;      // А-Я -> а-я
        else if (cp == 0x401) cp = 0x451;                // Ё -> ё
        return cp;
    };
    for (;;) {
        if (!*a || !*b) return (*a ? 1 : 0) - (*b ? 1 : 0);
        u32 ca, cb;
        const char* pa = a; const char* pb = b;
        if ((unsigned char)*a < 0x80) { ca = lo((unsigned char)*a); ++a; }
        else { ca = decode(pa); a = pa; }
        if ((unsigned char)*b < 0x80) { cb = lo((unsigned char)*b); ++b; }
        else { cb = decode(pb); b = pb; }
        if (ca != cb) return ca < cb ? -1 : 1;
    }
}

// Отсортированный список детей каталога: сначала папки, потом файлы, внутри -
// по имени. Один порядок на отрисовку, клик и клавиши, иначе они разъезжаются.
constexpr int FM_MAX_ITEMS = 512;
int fmChildren(fs::Node* dir, fs::Node** out, int max) {
    int n = 0;
    if (!dir) return 0;
    for (fs::Node* c = dir->firstChild; c && n < max; c = c->nextSibling) out[n++] = c;
    // Вставками: детей обычно десятки, ради этого тащить быструю сортировку незачем.
    for (int i = 1; i < n; ++i) {
        fs::Node* v = out[i]; int j = i - 1;
        auto less = [](fs::Node* x, fs::Node* y) {
            if (x->isDir != y->isDir) return x->isDir;               // папки выше
            return fmCmpName(x->name, y->name) < 0;
        };
        while (j >= 0 && less(v, out[j])) { out[j + 1] = out[j]; --j; }
        out[j + 1] = v;
    }
    return n;
}

bool fmIsAncestor(fs::Node* a, fs::Node* d) {
    for (fs::Node* p = d; p; p = p->parent) if (p == a) return true;
    return false;
}

void fmCopyInto(fs::Node* src, fs::Node* dst) {
    if (!src || !dst) return;
    char name[fs::NAME_MAX + 1];
    sCopy(name, src->name, sizeof(name));
    if (fs::find(dst, name)) {                       // имя занято -> префикс "копия-"
        char tmp[fs::NAME_MAX + 1];
        sCopy(tmp, "копия-", sizeof(tmp));
        int l = sLen(tmp);
        sCopy(tmp + l, src->name, sizeof(tmp) - l);
        sCopy(name, tmp, sizeof(name));
    }
    if (src->isDir) {
        fs::Node* nd = fs::mkdir(dst, name);
        if (nd) for (fs::Node* c = src->firstChild; c; c = c->nextSibling) fmCopyInto(c, nd);
    } else {
        fs::Node* nf = fs::createFile(dst, name);
        if (nf && src->data && src->size) fs::write(nf, src->data, src->size, false);
    }
}

bool fmIsImage(fs::Node* n) {
    const u8* d = n ? reinterpret_cast<const u8*>(n->data) : nullptr;
    if (!d || n->size < 8 || d[0] != 'Y' || d[1] != 'K') return false;
    return (d[2] == 'R' && d[3] == '1') || (d[2] == 'T' && d[3] == '2');
}
// Файл - программа YScript? (по расширению .ys)
bool fmIsYvulya(fs::Node* n) {
    if (!n || n->isDir) return false;
    const char* s = n->name; int len = 0; while (s[len]) ++len;
    if (len < 3) return false;
    return s[len-3] == '.' && s[len-2] == 'y' && s[len-1] == 's';
}
// Файл - программа ЫвакCC? (по расширению .c)
bool fmIsC(fs::Node* n) {
    if (!n || n->isDir) return false;
    const char* s = n->name; int len = 0; while (s[len]) ++len;
    if (len < 2) return false;
    return s[len-2] == '.' && s[len-1] == 'c';
}
void npLoadFrom(fs::Node* f);   // предварительное объявление (Блокнот ниже)
void ideLoadFrom(fs::Node* f);  // предварительное объявление (ЫвакIDE ниже)
// ideSetLang() уже объявлена в gui.hpp (внешняя линковка, определена ниже)
void fmOpen() {
    if (!g_fmSel) { fmMsg("Сначала выберите элемент"); return; }
    if (g_fmSel->isDir) { g_fmDir = g_fmSel; g_fmSel = nullptr; fmMsg(""); }
    else if (fmIsImage(g_fmSel)) { g_viewNode = g_fmSel; openApp(APP_VIEWER); return; }
    else if (fmIsYvulya(g_fmSel)) { ideLoadFrom(g_fmSel); ideSetLang(0); openApp(APP_IDE); return; }   // .ys -> ЫвакIDE
    else if (fmIsC(g_fmSel)) { ideLoadFrom(g_fmSel); ideSetLang(1); openApp(APP_IDE); return; }         // .c -> ЫвакIDE (Си)
    else { npLoadFrom(g_fmSel); openApp(APP_NOTEPAD); return; }   // текст -> Блокнот
    g_needRedraw = true;
}
void fmUp() {
    if (g_fmDir && g_fmDir->parent) { g_fmDir = g_fmDir->parent; g_fmSel = nullptr; fmMsg(""); g_needRedraw = true; }
}
void fmCopy()  { if (g_fmSel) { g_clip = g_fmSel; g_clipCut = false; fmMsg("Скопировано в буфер"); } else fmMsg("Нечего копировать"); }
void fmCut()   { if (g_fmSel && g_fmSel != fs::root()) { g_clip = g_fmSel; g_clipCut = true; fmMsg("Вырезано - вставьте в другой папке"); } else fmMsg("Нечего вырезать"); }
void fmPaste() {
    if (!g_clip) { fmMsg("Буфер пуст"); return; }
    if (g_clip->isDir && fmIsAncestor(g_clip, g_fmDir)) { fmMsg("Нельзя вложить папку в саму себя"); return; }
    if (g_clipCut && g_clip->parent == g_fmDir) { fmMsg("Уже в этой папке"); return; }
    fmCopyInto(g_clip, g_fmDir);
    if (g_clipCut) {                              // перемещение = копия + удаление оригинала
        if (g_fmSel == g_clip) g_fmSel = nullptr;
        fs::remove(g_clip);
        g_clip = nullptr; g_clipCut = false;
        fmMsg("Перемещено");
    } else fmMsg("Вставлено");
    fs::sync();
    g_needRedraw = true;
}
void fmDelete() {
    if (!g_fmSel || g_fmSel == fs::root()) { fmMsg("Выберите файл/папку"); return; }
    if (g_clip == g_fmSel) { g_clip = nullptr; g_clipCut = false; }
    fs::remove(g_fmSel); g_fmSel = nullptr; fmMsg("Удалено"); fs::sync(); g_needRedraw = true;
}

// ---- диалог ввода имени (новая папка/файл, переименование) ----
enum FmPrompt { FP_NONE, FP_NEWDIR, FP_NEWFILE, FP_RENAME };
int  g_fmPrompt = FP_NONE;
char g_fmInput[fs::NAME_MAX + 1] = {0};

void fmPromptOpen(int kind) {
    g_fmPrompt = kind;
    if (kind == FP_RENAME) {
        if (!g_fmSel || g_fmSel == fs::root()) { g_fmPrompt = FP_NONE; fmMsg("Выберите, что переименовать"); return; }
        sCopy(g_fmInput, g_fmSel->name, sizeof(g_fmInput));
    } else g_fmInput[0] = 0;
    g_needRedraw = true;
}

void fmPromptConfirm() {
    int kind = g_fmPrompt;
    g_fmPrompt = FP_NONE;
    if (!g_fmInput[0]) { fmMsg("Пустое имя"); g_needRedraw = true; return; }
    // Слэш в имени сломал бы пути - его в диалог не пускаем (см. fmPromptKey).
    if (kind == FP_RENAME) {
        if (!g_fmSel) return;
        fs::Node* ex = fs::find(g_fmDir, g_fmInput);
        if (ex && ex != g_fmSel) { fmMsg("Такое имя уже занято"); g_needRedraw = true; return; }
        sCopy(g_fmSel->name, g_fmInput, fs::NAME_MAX + 1);
        fmMsg("Переименовано");
    } else {
        if (fs::find(g_fmDir, g_fmInput)) { fmMsg("Такое имя уже занято"); g_needRedraw = true; return; }
        fs::Node* n = (kind == FP_NEWDIR) ? fs::mkdir(g_fmDir, g_fmInput)
                                          : fs::createFile(g_fmDir, g_fmInput);
        if (n) { g_fmSel = n; fmMsg(kind == FP_NEWDIR ? "Папка создана" : "Файл создан"); }
        else fmMsg("Не удалось создать");
    }
    fs::sync();
    g_needRedraw = true;
}

void fmPromptKey(u32 cp) {
    if (cp == 27) { g_fmPrompt = FP_NONE; g_needRedraw = true; return; }   // Esc
    if (cp == '\n') { fmPromptConfirm(); return; }
    if (cp == 8) {                                                          // Backspace (по UTF-8)
        int l = sLen(g_fmInput);
        while (l > 0 && ((u8)g_fmInput[l - 1] & 0xC0) == 0x80) g_fmInput[--l] = 0;
        if (l > 0) g_fmInput[l - 1] = 0;
    } else if (cp >= ' ' && cp != '/') {
        char b[4]; int n = utf8enc(cp, b); int l = sLen(g_fmInput);
        if (l + n < (int)sizeof(g_fmInput) - 1) { for (int k = 0; k < n; ++k) g_fmInput[l + k] = b[k]; g_fmInput[l + n] = 0; }
    }
    g_needRedraw = true;
}

void drawFmPrompt() {
    if (g_fmPrompt == FP_NONE) return;
    const char* title = g_fmPrompt == FP_NEWDIR ? "Новая папка"
                      : g_fmPrompt == FP_NEWFILE ? "Новый файл" : "Переименовать";
    u64 w = 420, h = 150;
    if (w > g_w - 20) w = g_w - 20;
    u64 x = (g_w - w) / 2, y = (taskY - h) / 2;
    fb::drawSoftShadow(x - 3, y - 3, w + 6, h + 6, 8, 80, 4);
    fb::fillRoundedRect(x - 3, y - 3, w + 6, h + 6, 8, fb::packHex(C_ACCENT), 0x3);
    fb::fillRect(x, y, w, h, fb::packHex(C_BODY));
    fb::fillRoundedRect(x, y, w, TITLE_H, 6, fb::packHex(C_PANEL), 0x3);
    drawText(x + 12, y + 6, title, C_TEXT, C_PANEL, false);

    drawText(x + 14, y + TITLE_H + 12, "Имя:", C_DIM, C_BODY, false);
    u64 fx = x + 14, fy = y + TITLE_H + 34, fw = w - 28;
    fb::fillRect(fx, fy, fw, 30, fb::packHex(0xFFFFFF));
    fb::fillRect(fx, fy + 28, fw, 2, fb::packHex(C_ACCENT));
    fb::ClipRect s = pushClip((i64)fx, (i64)fy, (i64)(fx + fw) - 6, (i64)(fy + 30));
    u64 tx = drawText(fx + 8, fy + 7, g_fmInput, 0x101820, 0xFFFFFF, false);
    if ((pit::ticks() / (pit::hz() ? pit::hz() / 2 : 50)) & 1)      // мигающий курсор
        fb::fillRect(tx + 1, fy + 6, 2, 18, fb::packHex(C_ACCENT));
    fb::restoreClip(s);

    drawText(x + 14, y + h - 26, "Enter - подтвердить, Esc - отмена", C_DIM, C_BODY, false);
}

// Иконка по типу узла (или ".." при isUp). sz - размер стороны (16 для списка, ~40 для сетки).
// Цветная плашка-подложка (как раньше) + векторный глиф поверх контрастным цветом.
void fmIcon(u64 x, u64 y, u64 sz, fs::Node* c, bool isUp) {
    u64 u = sz / 8; if (u < 1) u = 1;
    u64 pad = sz / 6;
    u64 gs = sz - 2 * pad;   // размер глифа внутри подложки
    if (isUp || (c && c->isDir)) {
        fb::fillRoundedRect(x, y, sz, sz, u, fb::packHex(0xE8B923));
        icon::blit(icon::FOLDER, x + pad, y + pad, (u32)gs, fb::packHex(0x6E5308));
        if (isUp) { fb::fillRect(x + sz/3, y + sz/2 - u, sz/3, u, fb::packHex(0x6E5308)); fb::fillRect(x + sz/2 - u, y + sz/3, u, sz/3, fb::packHex(0x6E5308)); }
        return;
    }
    if (fmIsImage(c)) {
        fb::fillRoundedRect(x, y, sz, sz, u, fb::packHex(0x49C24A));
        icon::blit(icon::IMAGE, x + pad, y + pad, (u32)gs, fb::packHex(0xEAF6EA));
        return;
    }
    if (fmIsYvulya(c)) {
        fb::fillRoundedRect(x, y, sz, sz, u, fb::packHex(0x00A3A3));
        icon::blit(icon::BRACES, x + pad, y + pad, (u32)gs, fb::packHex(0x7EF0F0));
        return;
    }
    fb::fillRoundedRect(x, y, sz, sz, u, fb::packHex(0xF2EEE0));
    icon::blit(icon::FILE_GENERIC, x + pad, y + pad, (u32)gs, fb::packHex(0x6E86B0));
}

// Сравнение имён (обе строки - короткие имена файлов).
bool sEqName(const char* a, const char* b) { int i = 0; for (; a[i] && b[i]; ++i) if (a[i] != b[i]) return false; return a[i] == b[i]; }

i64  mbCellW(const char* t);                                    // определены ниже
int  strCols(const char* s);
void truncateCols(const char* s, char* out, int outCap, int maxCols);
// Аватарка пользователя: картинка из папки "Аватары" либо текстовая рожица.
// Нужна и меню "Пуск", и мастеру первого запуска, а определена ниже - рядом с
// мастером, где живёт весь остальной код про аватарки.
void drawAvatar(const char* av, yvak::u64 x, yvak::u64 y, yvak::u64 size, yvak::u32 bgHex);

// ======== Обои рабочего стола ========
// Картинки из wallpapers/ приезжают модулями в папку "Обои" (см. boot.cpp).
// Выбранное имя пустое - значит стандартные обои wall.ykt из корня.
constexpr const char* WALL_DIR = "Обои";
constexpr const char* WALL_CFG = "обои.cfg";
char g_wallName[fs::NAME_MAX + 1] = {0};

fs::Node* wallDir() { return fs::find(fs::root(), WALL_DIR); }

// Узел активных обоев (nullptr - обоев нет, стол рисуется заливкой/узором).
fs::Node* activeWallNode() {
    if (g_wallName[0]) {
        fs::Node* d = wallDir();
        fs::Node* n = d ? fs::find(d, g_wallName) : nullptr;
        if (n) return n;
        g_wallName[0] = 0;          // файл пропал (например, ФС перезалили с диска)
    }
    return fs::find(fs::root(), "wall.ykt");
}

// Выбор обоев переживает перезагрузку: имя лежит в обычном файле ФС, а ФС и так
// умеет сохраняться на диск.
void saveWallChoice() {
    fs::Node* f = fs::find(fs::root(), WALL_CFG);
    if (!f) f = fs::createFile(fs::root(), WALL_CFG);
    if (!f) return;
    int n = 0; while (g_wallName[n]) ++n;
    fs::write(f, g_wallName, (u64)n, false);
    fs::sync();
}
void loadWallChoice() {
    fs::Node* f = fs::find(fs::root(), WALL_CFG);
    if (!f || f->isDir || !f->data) return;
    u64 n = f->size; if (n > fs::NAME_MAX) n = fs::NAME_MAX;
    for (u64 i = 0; i < n; ++i) g_wallName[i] = f->data[i];
    g_wallName[n] = 0;
}

// ======== Настройки (панель управления) ========
int  g_tzOffset = 0;             // часовой пояс, ч
char g_setMsg[80] = {0};
void setSetMsg(const char* m) { sCopy(g_setMsg, m, sizeof(g_setMsg)); }

enum {
    SA_SCALE1, SA_SCALE2, SA_SCALE3, SA_SENS_DN, SA_SENS_UP,
    SA_THEME0, SA_THEME1, SA_THEME2, SA_TZ_DN, SA_TZ_UP,
    SA_SND_LO, SA_SND_MID, SA_SND_HI, SA_SND_OFF, SA_SND_MEL,
    SA_KB_US, SA_KB_RU, SA_DISK_SAVE, SA_DISK_LOAD,
    SA_CRASH_UD, SA_CRASH_DE, SA_CRASH_PF, SA_VIRUS, SA_PRANK, SA_PRANK_OFF,
    SA_VOL_DN, SA_VOL_UP, SA_MUTE,
    SA_HWTAB0,                                  // + номер вкладки в "Железе" (до 8)
    SA_SNDDEV0 = SA_HWTAB0 + 8,                 // + номер звукового контроллера (до 8)
    // Раздел настроек: SA_SEC0 + номер. Диапазон фиксированный, чтобы обои
    // за ним начинались с известного места.
    SA_SEC0 = SA_SNDDEV0 + 8,
    // Обои: SA_WALL0 - стандартные, дальше по индексу файла в папке "Обои".
    SA_WALL0 = SA_SEC0 + 16
};
int g_armAction = -1; u64 g_armExpire = 0;     // двойной клик для запуска вирусов
// Прокрутка панели настроек. Строк тут больше, чем влезает в окно на масштабе x2
// (логических строк всего 540), и растянуть окно уже некуда - остаётся крутить.
i64 g_setScroll = 0, g_setContentH = 0;
int g_hwTab = 0;                 // выбранная вкладка в "Железе" (см. HwTab ниже)

// Настройки разбиты на разделы: слева список, справа только выбранное. Одной
// простынёй с прокруткой это стало нечитаемо, стоило добавить обои и звук.
enum SetSec {
    SEC_THEME, SEC_WALL, SEC_SCREEN,
    SEC_MOUSE, SEC_KEYB, SEC_SOUND,
    SEC_TIME, SEC_DISK, SEC_DANGER,
    SEC_COUNT
};
struct SecRow { const char* text; int sec; };      // sec < 0 - заголовок группы
const SecRow kSecRows[] = {
    { "ОФОРМЛЕНИЕ",     -1 },
    { "Тема",           SEC_THEME },
    { "Обои",           SEC_WALL },
    { "Экран",          SEC_SCREEN },
    { "ВВОД И ВЫВОД",   -1 },
    { "Мышь",           SEC_MOUSE },
    { "Клавиатура",     SEC_KEYB },
    { "Звук",           SEC_SOUND },
    { "СИСТЕМА",        -1 },
    { "Время",          SEC_TIME },
    { "Диск и память",  SEC_DISK },
    { "ОСТОРОЖНО",      -1 },
    { "Тесты и вирусы", SEC_DANGER },
};
constexpr int SEC_ROWS = (int)(sizeof(kSecRows) / sizeof(kSecRows[0]));
int g_setSec = SEC_THEME;

const char* secTitle(int s) {
    switch (s) {
    case SEC_THEME:  return "Тема оформления";
    case SEC_WALL:   return "Обои рабочего стола";
    case SEC_SCREEN: return "Экран и масштаб";
    case SEC_MOUSE:  return "Мышь";
    case SEC_KEYB:   return "Клавиатура";
    case SEC_SOUND:  return "Звук";
    case SEC_TIME:   return "Дата и время";
    case SEC_DISK:   return "Диск и память";
    default:         return "Тесты и вирусы";
    }
}
struct SBtn { i64 x, y, w, h; int action; };
SBtn g_sbtn[64]; int g_nsbtn = 0;
constexpr int SBTN_MAX = 64;

void busyTicks(u64 n) { u64 s = pit::ticks(); while (pit::ticks() - s < n) asm volatile("pause"); }
void busyMs(u64 ms) { u64 hz = pit::hz() ? pit::hz() : 100; busyTicks((ms * hz) / 1000 + 1); }
void playMelody() {
    static const u32 notes[] = { 262, 330, 392, 523, 392, 330, 262 };
    for (u32 f : notes) { speaker::tone(f); busyMs(80); }
    speaker::silence();
    setSetMsg("Мелодия сыграна");
}

// Сменить масштаб интерфейса и пересчитать раскладку окон.
void applyScale(int s) {
    if (!fb::setScale(s)) { setSetMsg("Масштаб не изменён"); return; }
    g_w = fb::get().width; g_h = fb::get().height; taskY = g_h - TASKBAR_H;
    invalidateDesktop();          // сменился размер стола - кэш фона больше не годится
    for (int id = 0; id < WIN_MAX; ++id) {
        Win& w = g_win[id];
        if (w.w > g_w - 8) w.w = g_w - 8;
        if (w.h > taskY - PANEL_H - 8) w.h = taskY - PANEL_H - 8;
        if (w.x + (i64)w.w > (i64)g_w - 4) w.x = (i64)g_w - (i64)w.w - 4;
        if (w.y + (i64)w.h > (i64)taskY - 4) w.y = (i64)taskY - (i64)w.h - 4;
        if (w.x < 2) w.x = 2;
        if (w.y < (i64)PANEL_H + 2) w.y = (i64)PANEL_H + 2;
    }
    g_curX = g_w / 2; g_curY = g_h / 2; g_savedX = -1;
    setSetMsg("Масштаб изменён");
    g_needRedraw = true;
}

constexpr i64 BTN_H = 32;
// w - ЖЕЛАЕМАЯ ширина; если подпись в неё не влезает, кнопка расширяется.
// Раньше ширины были проставлены числами на глаз, и стоило поменять шрифт, как
// "Советская" превращалась в "Советска". Теперь число - это минимум, а не
// обещание, и подпись не режется никогда.
i64 drawBtn(i64 x, i64 y, i64 w, const char* label, int action, bool on) {
    i64 need = (i64)strCols(label) * (i64)font::width() + 20;
    if (w < need) w = need;
    u32 bg = on ? C_ACCENT : C_PANEL;
    fb::fillRoundedRect((u64)x, (u64)y, (u64)w, BTN_H, 4, fb::packHex(bg));
    drawText((u64)x + 10, (u64)y + 5, label, C_TEXT, bg, false);
    if (g_nsbtn < SBTN_MAX) g_sbtn[g_nsbtn++] = { x, y, w, BTN_H, action };
    return x + w + 8;
}

void drawSettings() {
    g_nsbtn = 0;

    // ---- боковая колонка разделов ----
    // Ширина колонки - по самой длинной подписи, а не числом на глаз: иначе
    // "Диск и память" обрезается ровно на границе.
    int widest = 0;
    for (int i = 0; i < SEC_ROWS; ++i) { int c = strCols(kSecRows[i].text); if (c > widest) widest = c; }
    i64 sideW = (i64)widest * (i64)font::width() + 40;
    if (sideW > (i64)bodyW / 2) sideW = (i64)bodyW / 2;
    fb::fillRect(bodyX, bodyY, (u64)sideW, bodyH, fb::packHex(C_PANEL));
    fb::fillRect(bodyX + (u64)sideW - 1, bodyY, 1, bodyH, fb::packHex(C_FRAME));
    {
        i64 ry = (i64)bodyY + 12;
        for (int i = 0; i < SEC_ROWS; ++i) {
            const SecRow& r = kSecRows[i];
            if (r.sec < 0) {                            // заголовок группы
                if (i) ry += 10;
                drawText((u64)bodyX + 14, (u64)ry, r.text, C_DIM, C_PANEL, false);
                ry += 22;
                fb::fillRect(bodyX + 14, (u64)ry, (u64)sideW - 28, 1, fb::packHex(C_DIM));
                ry += 8;
                continue;
            }
            bool on = (r.sec == g_setSec);
            if (on) fb::fillRoundedRect(bodyX + 6, (u64)ry - 4, (u64)sideW - 12, 28, 4, fb::packHex(C_ACCENT));
            drawText((u64)bodyX + 20, (u64)ry, r.text, C_TEXT, on ? C_ACCENT : C_PANEL, false);
            if (g_nsbtn < SBTN_MAX)
                g_sbtn[g_nsbtn++] = { (i64)bodyX + 6, ry - 4, sideW - 12, 28, SA_SEC0 + r.sec };
            ry += 30;
        }
    }

    // ---- правая половина: только выбранный раздел ----
    const i64 x0 = (i64)bodyX + sideW + 22;
    const i64 right = (i64)bodyX + (i64)bodyW - 16;
    const i64 top = (i64)bodyY + 14;
    i64 y = top - g_setScroll, bx;

    drawText((u64)x0, (u64)y, secTitle(g_setSec), C_ACCENT, C_BODY, false);
    y += 36;

    // Подпись над рядом кнопок: колонок больше нет, всё идёт сверху вниз.
    auto label = [&](const char* t) {
        drawText((u64)x0, (u64)y, t, C_DIM, C_BODY, false);
        y += 22;
    };
    auto note = [&](const char* t) {
        y = (i64)drawTextWrap((u64)x0, (u64)y, (u64)(right - x0), t, C_DIM, C_BODY, 22) + 8;
    };

    switch (g_setSec) {

    case SEC_THEME:
        label("Набор цветов:");
        bx = x0;
        bx = drawBtn(bx, y, 120, "Советская", SA_THEME0, g_theme == 0);
        bx = drawBtn(bx, y, 92,  "Темная",    SA_THEME1, g_theme == 1);
        bx = drawBtn(bx, y, 100, "Светлая",   SA_THEME2, g_theme == 2);
        y += BTN_H + 18;
        note("Тема меняется сразу, весь стол перерисовывается заново.");
        break;

    case SEC_WALL: {
        label("Картинка на столе:");
        bx = x0;
        auto wallBtn = [&](const char* lbl, int act, bool on) {
            i64 w = mbCellW(lbl) + 8;
            if (bx + w > right && bx > x0) { bx = x0; y += BTN_H + 6; }
            bx = drawBtn(bx, y, w, lbl, act, on);
        };
        wallBtn("Стандартные", SA_WALL0, g_wallName[0] == 0);
        fs::Node* d = wallDir();
        int idx = 0;
        if (d) for (fs::Node* c = d->firstChild; c && idx < 24; c = c->nextSibling, ++idx) {
            char nm[40]; truncateCols(c->name, nm, sizeof(nm), 18);
            for (int k = 0; nm[k]; ++k)                       // ".ykt" в подписи ни к чему
                if (nm[k] == '.' && nm[k+1] == 'y') { nm[k] = 0; break; }
            wallBtn(nm, SA_WALL0 + 1 + idx, sEqName(c->name, g_wallName));
        }
        y += BTN_H + 18;
        if (!d) note("Положи картинки .ykt в папку wallpapers/ - появятся здесь.");
        break;
    }

    case SEC_SCREEN:
        label("Масштаб интерфейса:");
        bx = x0;
        bx = drawBtn(bx, y, 52, "x1", SA_SCALE1, fb::uiScale() == 1);
        bx = drawBtn(bx, y, 52, "x2", SA_SCALE2, fb::uiScale() == 2);
        bx = drawBtn(bx, y, 52, "x3", SA_SCALE3, fb::uiScale() == 3);
        y += BTN_H + 18;
        { u64 ix = drawText((u64)x0, (u64)y, "Логическое разрешение ", C_DIM, C_BODY, false);
          ix = drawDec(ix, (u64)y, g_w, C_BODY_TXT, C_BODY);
          ix = drawText(ix, (u64)y, " x ", C_DIM, C_BODY, false);
          drawDec(ix, (u64)y, g_h, C_BODY_TXT, C_BODY); }
        y += 26;
        note("Чем крупнее масштаб, тем меньше пикселей на кадр - и тем быстрее.");
        break;

    case SEC_MOUSE:
        label("Скорость курсора:");
        bx = x0;
        bx = drawBtn(bx, y, 38, "-", SA_SENS_DN, false);
        drawDec((u64)bx + 6, (u64)y + 5, (u64)g_cursorSens, C_BODY_TXT, C_BODY);
        bx += 38;
        drawBtn(bx, y, 38, "+", SA_SENS_UP, false);
        y += BTN_H + 18;
        note(mouse::absolute() ? "Мышь абсолютная (VMMouse): курсор идёт за указателем хоста."
                               : "Мышь относительная: множитель применяется к каждому шагу.");
        break;

    case SEC_KEYB:
        label("Раскладка:");
        bx = x0;
        bx = drawBtn(bx, y, 60, "US", SA_KB_US, keyboard::layout() == keyboard::Layout::US);
        bx = drawBtn(bx, y, 60, "RU", SA_KB_RU, keyboard::layout() == keyboard::Layout::RU);
        y += BTN_H + 18;
        note("Переключается и с клавиатуры: Alt+Shift.");
        break;

    case SEC_SOUND:
        label("Громкость:");
        bx = x0;
        bx = drawBtn(bx, y, 38, "-", SA_VOL_DN, false);
        { u64 vx = drawDec((u64)bx + 8, (u64)y + 5, (u64)audio::volume(), C_BODY_TXT, C_BODY);
          drawText(vx, (u64)y + 5, "%", C_DIM, C_BODY, false); }
        bx += 54;
        bx = drawBtn(bx, y, 38, "+", SA_VOL_UP, false);
        bx = drawBtn(bx + 8, y, 110, audio::muted() ? "Включить" : "Без звука", SA_MUTE, audio::muted());
        y += BTN_H + 18;

        label("Звуковой выход:");
        {
            int n = hda::deviceCount();
            if (!n) {
                drawText((u64)x0, (u64)y, "контроллеров HD Audio в машине нет", C_ACCENT, C_BODY, false);
                y += 26;
            }
            for (int i = 0; i < n; ++i) {
                bool on = (i == hda::currentDevice());
                bx = drawBtn(x0, y, 240, hda::deviceName(i), SA_SNDDEV0 + i, on);
                // Звук видеокарты идёт только в HDMI/DP - об этом лучше предупредить
                // заранее, чем оставить человека гадать, почему колонки молчат.
                if (hda::deviceIsGpu(i))
                    drawText((u64)bx + 4, (u64)y + 5, "только HDMI/DP", C_DIM, C_BODY, false);
                else if (on)
                    drawText((u64)bx + 4, (u64)y + 5, "аналоговый выход платы", C_DIM, C_BODY, false);
                y += BTN_H + 6;
            }
            y += 10;
        }

        label("Тест пищалки:");
        bx = x0;
        bx = drawBtn(bx, y, 78, "Низкий",  SA_SND_LO,  false);
        bx = drawBtn(bx, y, 88, "Средний", SA_SND_MID, false);
        bx = drawBtn(bx, y, 84, "Высокий", SA_SND_HI,  false);
        bx = drawBtn(bx, y, 76, "Тишина",  SA_SND_OFF, false);
        bx = drawBtn(bx, y, 86, "Мелодия", SA_SND_MEL, false);
        y += BTN_H + 18;
        note("Громкость есть и в таскбаре - значок динамика слева от раскладки.");
        break;

    case SEC_TIME:
        label("Часовой пояс (часов от UTC):");
        bx = x0;
        bx = drawBtn(bx, y, 38, "-", SA_TZ_DN, false);
        { char sb[8]; int v = g_tzOffset, i = 0;
          sb[i++] = (v < 0) ? '-' : '+'; if (v < 0) v = -v;
          if (v >= 10) sb[i++] = (char)('0' + v / 10); sb[i++] = (char)('0' + v % 10); sb[i] = 0;
          drawText((u64)bx + 6, (u64)y + 5, sb, C_BODY_TXT, C_BODY, false); }
        bx += 42;
        bx = drawBtn(bx, y, 38, "+", SA_TZ_UP, false);
        y += BTN_H + 18;
        { rtc::DateTime t = rtc::now(); int h = t.hour + g_tzOffset;
          while (h < 0) h += 24; while (h >= 24) h -= 24;
          u64 tx = drawText((u64)x0, (u64)y, "Сейчас ", C_DIM, C_BODY, false);
          tx = drawDec(tx, (u64)y, (u64)h, C_BODY_TXT, C_BODY);
          tx = drawText(tx, (u64)y, ":", C_BODY_TXT, C_BODY, false);
          draw2(tx, (u64)y, (u64)t.minute, C_BODY_TXT, C_BODY); }
        y += 26;
        note("Часы идут от аппаратного RTC, поправка применяется только к показу.");
        break;

    case SEC_DISK:
        { u64 lx = drawText((u64)x0, (u64)y, "Носитель: ", C_DIM, C_BODY, false);
          drawText(lx, (u64)y, blk::kind(), C_BODY_TXT, C_BODY, false); }
        y += 26;
        label("Файловая система:");
        bx = x0;
        bx = drawBtn(bx, y, 158, "Сохранить на диск", SA_DISK_SAVE, false);
        bx = drawBtn(bx, y, 162, "Загрузить с диска", SA_DISK_LOAD, false);
        y += BTN_H + 18;
        { u64 ix = drawText((u64)x0, (u64)y, "Память ", C_DIM, C_BODY, false);
          ix = drawDec(ix, (u64)y, (pmm::totalBytes() - pmm::freeBytes()) / (1024 * 1024), C_BODY_TXT, C_BODY);
          ix = drawText(ix, (u64)y, " / ", C_DIM, C_BODY, false);
          ix = drawDec(ix, (u64)y, pmm::totalBytes() / (1024 * 1024), C_BODY_TXT, C_BODY);
          drawText(ix, (u64)y, " МиБ", C_DIM, C_BODY, false); }
        y += 24;
        { u64 ix = drawText((u64)x0, (u64)y, "Потоков ", C_DIM, C_BODY, false);
          ix = drawDec(ix, (u64)y, (u64)sched::threadCount(), C_BODY_TXT, C_BODY);
          ix = drawText(ix, (u64)y, "   Устройств USB ", C_DIM, C_BODY, false);
          drawDec(ix, (u64)y, (u64)xhci::devices(), C_BODY_TXT, C_BODY); }
        y += 30;
        break;

    case SEC_DANGER:
        label("Тесты сбоев (ядро уйдёт в панику):");
        bx = x0;
        bx = drawBtn(bx, y, 92, "Краш #UD", SA_CRASH_UD, false);
        bx = drawBtn(bx, y, 92, "Краш #DE", SA_CRASH_DE, false);
        bx = drawBtn(bx, y, 92, "Краш #PF", SA_CRASH_PF, false);
        y += BTN_H + 18;
        label("Вирусы:");
        bx = x0;
        bx = drawBtn(bx, y, 150, "Шутка-вирус", SA_PRANK, g_prankOn);
        bx = drawBtn(bx, y, 120, "Стоп шутке",  SA_PRANK_OFF, false);
        bx = drawBtn(bx, y, 130, "Злой вирус",  SA_VIRUS, false);
        y += BTN_H + 14;
        note("Запускаются двойным нажатием - случайно не включить.");
        break;
    }

    // Высота содержимого известна только после отрисовки - запоминаем её для
    // ограничителя прокрутки (см. onWheel).
    g_setContentH = y + 24 - (top - g_setScroll);

    // Сообщение о последнем действии прибито к низу окна и не уезжает при прокрутке.
    if (g_setMsg[0]) {
        i64 my = (i64)bodyY + (i64)bodyH - 26;
        fb::fillRect((u64)x0, (u64)my - 4, (u64)(right - x0), 24, fb::packHex(C_BODY));
        drawText((u64)x0, (u64)my, g_setMsg, C_ACCENT, C_BODY, false);
    }
}

// Применить выбор обоев: 0 - стандартные, дальше по индексу в папке "Обои".
void setWallpaper(int idx) {
    if (idx == 0) { g_wallName[0] = 0; setSetMsg("Обои: стандартные"); }
    else {
        fs::Node* d = wallDir();
        fs::Node* pick = nullptr; int k = 1;
        if (d) for (fs::Node* c = d->firstChild; c; c = c->nextSibling, ++k)
            if (k == idx) { pick = c; break; }
        if (!pick) { setSetMsg("Эти обои пропали"); return; }
        sCopy(g_wallName, pick->name, sizeof(g_wallName));
        setSetMsg("Обои изменены");
    }
    saveWallChoice();
    invalidateDesktop();
    g_needRedraw = true;
}

void doSettingsAction(int a) {
    if (a >= SA_HWTAB0 && a < SA_SNDDEV0) {      // вкладка в "Железе"
        g_hwTab = a - SA_HWTAB0; g_needRedraw = true; return;
    }
    if (a >= SA_SNDDEV0 && a < SA_SEC0) {        // выбор звукового выхода
        int d = a - SA_SNDDEV0;
        if (hda::select(d)) {
            setSetMsg("Звук переключён");
            audio::setMuted(false);
            audio::play(audio::SND_NOTIFY);
        } else setSetMsg("Этот контроллер не завёлся - звук остался прежним");
        g_needRedraw = true;
        return;
    }
    if (a >= SA_SEC0 && a < SA_WALL0) {          // переключение раздела слева
        g_setSec = a - SA_SEC0; g_setScroll = 0; g_setMsg[0] = 0; g_needRedraw = true; return;
    }
    if (a >= SA_WALL0) { setWallpaper(a - SA_WALL0); return; }
    switch (a) {
    case SA_SCALE1: applyScale(1); break;
    case SA_SCALE2: applyScale(2); break;
    case SA_SCALE3: applyScale(3); break;
    case SA_SENS_DN: if (g_cursorSens > 1) --g_cursorSens; setSetMsg("Скорость курсора изменена"); break;
    case SA_SENS_UP: if (g_cursorSens < 8) ++g_cursorSens; setSetMsg("Скорость курсора изменена"); break;
    case SA_THEME0: applyTheme(0); setSetMsg("Тема: Советская"); break;
    case SA_THEME1: applyTheme(1); setSetMsg("Тема: Тёмная"); break;
    case SA_THEME2: applyTheme(2); setSetMsg("Тема: Светлая"); break;
    case SA_TZ_DN: if (g_tzOffset > -12) --g_tzOffset; break;
    case SA_TZ_UP: if (g_tzOffset < 14) ++g_tzOffset; break;
    case SA_SND_LO:  speaker::tone(180); setSetMsg("Тон 180 Гц"); break;
    case SA_SND_MID: speaker::tone(440); setSetMsg("Тон 440 Гц"); break;
    case SA_SND_HI:  speaker::tone(880); setSetMsg("Тон 880 Гц"); break;
    case SA_SND_OFF: speaker::silence(); setSetMsg("Звук выключен"); break;
    case SA_SND_MEL: playMelody(); break;
    case SA_VOL_DN: audio::setVolume(audio::volume() - 5); setSetMsg("Громкость изменена"); break;
    case SA_VOL_UP: audio::setVolume(audio::volume() + 5); audio::setMuted(false); setSetMsg("Громкость изменена"); break;
    case SA_MUTE:   audio::setMuted(!audio::muted()); setSetMsg(audio::muted() ? "Звук выключен" : "Звук включён"); break;
    case SA_KB_US: keyboard::setLayout(keyboard::Layout::US); setSetMsg("Раскладка US"); break;
    case SA_KB_RU: keyboard::setLayout(keyboard::Layout::RU); setSetMsg("Раскладка RU"); break;
    case SA_DISK_SAVE: setSetMsg(fs::saveToDisk() ? "Сохранено на диск" : "Диск защищён/ошибка"); break;
    case SA_DISK_LOAD: setSetMsg(fs::loadFromDisk() ? "Загружено с диска" : "На диске нет данных"); break;
    case SA_CRASH_UD: asm volatile("ud2"); break;
    case SA_CRASH_DE: { volatile int z = 0, x = 1; x = x / z; (void)x; } break;
    case SA_CRASH_PF: { volatile int* p = (volatile int*)0; *p = 0xDEAD; } break;
    case SA_PRANK_OFF: stopPrank(); setSetMsg("Шутка остановлена"); break;
    case SA_VIRUS:
    case SA_PRANK: {                            // запуск вируса - только двойным кликом
        u64 t = pit::ticks(), hz = pit::hz() ? pit::hz() : 100;
        if (g_armAction == a && t < g_armExpire) {
            g_armAction = -1;
            if (a == SA_VIRUS) virus::unleash();        // не возвращается
            else { startPrank(); setSetMsg("Шутка запущена - теперь не соскучишься :)"); }
        } else {
            g_armAction = a; g_armExpire = t + hz * 4;
            setSetMsg(a == SA_VIRUS ? "ОПАСНО! Нажмите 'Злой вирус' ещё раз для запуска"
                                    : "Точно? Нажмите 'Шутка-вирус' ещё раз");
        }
        break;
    }
    }
    g_needRedraw = true;
}

void settingsClick(i64 mx, i64 my) {
    for (int i = 0; i < g_nsbtn; ++i) {
        SBtn& b = g_sbtn[i];
        if (mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h) { doSettingsAction(b.action); return; }
    }
}

// Закодировать кодовую точку в UTF-8 (1..3 байта). Возвращает число байт.
int utf8enc(u32 cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

// Нарисовать текст с переносом по ширине. caretPos - байтовое смещение каретки
// (или -1, если каретки нет). При наличии каретки прокрутка следует за ней,
// иначе показывается "хвост" (последние строки).
constexpr int TABW = 4;   // ширина табуляции в "клетках" (один символ '\t')

void drawWrapped(u64 x0, u64 y0, u64 maxW, u64 maxH, const char* s, int len,
                 u32 fg, u32 bg, int caretPos, int scrollUp = 0,
                 int gutterW = 0, u32 gutFg = 0x5A6E52, u32 gutBg = 0x0B1418,
                 int selA = -1, int selB = -1, u32 selBg = 0x2E5C8A) {
    u32 gw = font::width(), gh = font::height();
    bool hasSel = (selA >= 0 && selB > selA);
    u64 cols = maxW / gw; if (cols < 1) cols = 1;
    u64 rows = maxH / gh; if (rows < 1) rows = 1;

    auto step = [&](u32 cp, u64& col) -> u64 {          // на сколько "клеток" сдвигает символ
        u64 w = (cp == '\t') ? (TABW - (col % TABW)) : 1;
        return w;
    };

    // Проход 1: всего визуальных строк + визуальная строка каретки.
    u64 totalRows = 1, col = 0, vrow = 0;
    long caretVRow = (caretPos == 0) ? 0 : -1;
    {
        int i = 0;
        while (i < len) {
            if ((long)i == caretPos) caretVRow = (long)vrow;
            u32 cp; i += font::decodeUtf8(s + i, cp);
            if (cp == '\n') { ++vrow; ++totalRows; col = 0; }
            else { col += step(cp, col); if (col >= cols) { ++vrow; ++totalRows; col = 0; } }
        }
        if (caretPos == len) caretVRow = (long)vrow;
    }
    u64 skipRows;
    if (caretPos < 0) {
        u64 tail = (totalRows > rows) ? (totalRows - rows) : 0;
        if ((u64)scrollUp > tail) scrollUp = (int)tail;    // не листаем выше начала
        skipRows = tail - (u64)scrollUp;
    } else {
        u64 base = (caretVRow >= (long)rows) ? ((u64)caretVRow - rows + 1) : 0;
        if (scrollUp > 0) { if ((u64)scrollUp > base) scrollUp = (int)base; base -= (u64)scrollUp; }  // колесо от вида каретки
        skipRows = base;
    }

    // Проход 2: рисуем, пропуская skipRows; запоминаем экранную позицию каретки.
    u64 row = 0; col = 0; int i = 0;
    u64 cx = x0, cy = y0;
    bool draw = (skipRows == 0);
    long cX = -1, cY = -1;
    u64 lineNo = 1;
    // Номер строки в гуттере (право-выключка), только на первой визуальной строке лог. строки.
    auto gutNum = [&](u64 yy) {
        if (gutterW <= 0) return;
        char t[12]; int k = 0; u64 v = lineNo; if (!v) t[k++] = '0'; while (v) { t[k++] = '0' + (char)(v % 10); v /= 10; }
        char b[12]; int o = 0; while (k) b[o++] = t[--k]; b[o] = 0;
        u64 nx = x0 - 6 - (u64)o * gw;
        drawText(nx, yy, b, gutFg, gutBg, false);
    };
    if (draw) gutNum(cy);
    // Ниже этой строки текст уже не влезает в отведённую область. Раньше второй
    // проход просто не знал, где остановиться, и дорисовывал весь хвост буфера
    // ПОД панелью - в IDE это вылезало нижней строкой кода за рамку редактора.
    const u64 lastRow = skipRows + rows;
    for (;;) {
        if ((long)i == caretPos && draw) { cX = (long)cx; cY = (long)cy; }
        if (i >= len) break;
        if (row >= lastRow) break;
        int cs = i;                                      // байтовое смещение начала символа
        bool selHere = hasSel && cs >= selA && cs < selB;
        u32 cp; i += font::decodeUtf8(s + i, cp);
        if (cp == '\n') {
            if (selHere && draw) fb::fillRect(cx, cy, gw, gh, fb::packHex(selBg));   // перевод строки в выделении
            ++row; col = 0; if (draw) cy += gh; if (row >= skipRows) draw = true; cx = x0;
            ++lineNo; if (draw && row < lastRow) gutNum(cy);
            continue;
        }
        u64 w = step(cp, col);
        if (draw && selHere) fb::fillRect(cx, cy, w * gw, gh, fb::packHex(selBg));   // подсветка выделения
        if (cp != '\t' && draw) { char b[4]; int n = utf8enc(cp, b); b[n] = 0; drawText(cx, cy, b, fg, selHere ? selBg : bg, false); }
        if (draw) cx += w * gw;                          // таб - просто пустое место
        col += w;
        if (col >= cols) { ++row; col = 0; if (draw) cy += gh; if (row >= skipRows) draw = true; cx = x0; }  // перенос: без номера
    }
    if (caretPos >= 0 && cX >= 0 && (u64)cY + gh <= y0 + maxH)
        fb::fillRect((u64)cX, (u64)cY + 2, 2, gh - 2, fb::packHex(fg));
}

// Обратное отображение: экранная точка (qx,qy) -> байтовое смещение каретки. Повторяет
// раскладку drawWrapped с ТЕМИ ЖЕ параметрами (caretPos/scrollUp/gutterW), чтобы попасть
// в ту же прокрутку. Возвращает ближайшую позицию вставки.
//
// Да, это копипаста обоих проходов drawWrapped. Второй день не могу придумать,
// как вынести раскладку в одну функцию так, чтобы она не тащила за собой ни
// отрисовку, ни поиск точки: пробовал колбэк на символ - становится медленнее и
// читается ещё хуже. Пока живём так, но если поправишь перенос в drawWrapped и
// забудешь поправить здесь - клик мышью встанет не туда, и ты будешь долго
// думать, почему каретка "прыгает". Проверено на себе.
int wrapOffsetAt(u64 x0, u64 y0, u64 maxW, u64 maxH, const char* s, int len,
                 int caretPos, int scrollUp, int gutterW, i64 qx, i64 qy) {
    (void)gutterW;
    u32 gw = font::width(), gh = font::height();
    u64 cols = maxW / gw; if (cols < 1) cols = 1;
    u64 rows = maxH / gh; if (rows < 1) rows = 1;
    auto step = [&](u32 cp, u64 col) -> u64 { return (cp == '\t') ? (TABW - (col % TABW)) : 1; };
    // Проход 1 (как в drawWrapped): totalRows, caretVRow, skipRows.
    u64 totalRows = 1, col = 0, vrow = 0; long caretVRow = (caretPos == 0) ? 0 : -1;
    { int i = 0; while (i < len) { if ((long)i == caretPos) caretVRow = (long)vrow; u32 cp; i += font::decodeUtf8(s + i, cp);
        if (cp == '\n') { ++vrow; ++totalRows; col = 0; } else { col += step(cp, col); if (col >= cols) { ++vrow; ++totalRows; col = 0; } } }
      if (caretPos == len) caretVRow = (long)vrow; }
    u64 skipRows;
    if (caretPos < 0) { u64 tail = (totalRows > rows) ? (totalRows - rows) : 0; if ((u64)scrollUp > tail) scrollUp = (int)tail; skipRows = tail - (u64)scrollUp; }
    else { u64 base = (caretVRow >= (long)rows) ? ((u64)caretVRow - rows + 1) : 0; if (scrollUp > 0) { if ((u64)scrollUp > base) scrollUp = (int)base; base -= (u64)scrollUp; } skipRows = base; }
    // Проход 2: ищем границу символа, ближайшую к (qx,qy) на строке, содержащей qy.
    u64 rrow = 0; col = 0; int i = 0; u64 cx = x0, cy = y0; bool draw = (skipRows == 0);
    int bestI = -1; i64 bestD = 1 << 30; i64 lastCy = -1;
    auto consider = [&](int off) { if (!draw) return; lastCy = (i64)cy; if (qy >= (i64)cy && qy < (i64)cy + (i64)gh) { i64 d = qx > (i64)cx ? qx - (i64)cx : (i64)cx - qx; if (d < bestD) { bestD = d; bestI = off; } } };
    for (;;) {
        consider(i);
        if (i >= len) break;
        u32 cp; i += font::decodeUtf8(s + i, cp);
        if (cp == '\n') { ++rrow; col = 0; if (draw) cy += gh; if (rrow >= skipRows) draw = true; cx = x0; continue; }
        u64 w = step(cp, col);
        if (draw) cx += w * gw;
        col += w;
        if (col >= cols) { ++rrow; col = 0; if (draw) cy += gh; if (rrow >= skipRows) draw = true; cx = x0; }
    }
    if (bestI >= 0) return bestI;
    if (lastCy >= 0 && qy >= lastCy) return len;         // клик ниже текста
    return 0;                                            // клик выше текста
}

// ======== Текстовый курсор (UTF-8), редактирование и буфер обмена ========
char g_clipText[8192]; int g_clipLen = 0;

// ---- Выделение текста мышью (общее для Блокнота и редактора кода IDE) ----
const char* g_selBuf = nullptr;    // буфер с активным выделением
int  g_selAnchor = -1;             // якорь; второй конец - текущая каретка буфера
bool g_selDrag = false;            // идёт перетаскивание выделения мышью
void selClear() { g_selBuf = nullptr; g_selAnchor = -1; g_selDrag = false; }
bool selActive(const char* b, int cur) { return g_selBuf == b && g_selAnchor >= 0 && g_selAnchor != cur; }
void selRange(int cur, int& a, int& e) { a = g_selAnchor < cur ? g_selAnchor : cur; e = g_selAnchor < cur ? cur : g_selAnchor; }

int u8Len(unsigned char c) { if (c < 0x80) return 1; if ((c >> 5) == 0x6) return 2; if ((c >> 4) == 0xE) return 3; return 1; }
// Обрезать UTF-8 строку до maxCols символов (в колонках моноширинного шрифта) -
// чтобы длинные названия (программ, окон) не вылезали за пределы отведённой ячейки.
void truncateCols(const char* s, char* out, int outCap, int maxCols) {
    int k = 0, cols = 0;
    for (const char* p = s; *p && cols < maxCols && k < outCap - 1; ++cols) {
        int cl = u8Len((unsigned char)*p);
        for (int b = 0; b < cl && *p && k < outCap - 1; ++b) out[k++] = *p++;
    }
    out[k] = 0;
}
int prevStart(const char* b, int i) { if (i <= 0) return 0; --i; while (i > 0 && ((unsigned char)b[i] & 0xC0) == 0x80) --i; return i; }
int lineStartAt(const char* b, int i) { while (i > 0 && b[i - 1] != '\n') --i; return i; }
int lineEndAt(const char* b, int len, int i) { while (i < len && b[i] != '\n') ++i; return i; }
int countCols(const char* b, int a, int c) { int n = 0; while (a < c) { a += u8Len((unsigned char)b[a]); ++n; } return n; }
int advCols(const char* b, int start, int lim, int cols) { int i = start; while (cols > 0 && i < lim) { i += u8Len((unsigned char)b[i]); --cols; } return i; }

void editInsert(char* b, int& len, int& cur, const char* ins, int n, int cap) {
    if (n <= 0 || len + n >= cap - 1) return;
    for (int k = len; k >= cur; --k) b[k + n] = b[k];      // сдвиг вправо (вкл. NUL)
    for (int k = 0; k < n; ++k) b[cur + k] = ins[k];
    len += n; cur += n; b[len] = 0;
}
void editDeleteRange(char* b, int& len, int& cur, int from, int n) {
    for (int k = from; k <= len - n; ++k) b[k] = b[k + n];
    len -= n; cur = from; b[len] = 0;
}

// forward decls (clipboard defined below)
void clipCopy(const char* b, int len, int cur);
void clipCut(char* b, int& len, int& cur);
void clipPaste(char* b, int& len, int& cur, int cap);

// ---- undo / redo (кольца снимков, общие для Блокнота и IDE; owner = буфер) ----
constexpr int HIST = 40;
struct Hist { char b[8192]; int len, cur; const char* owner; };
Hist g_uH[HIST]; int g_uHead = 0, g_uN = 0;      // undo
Hist g_rH[HIST]; int g_rHead = 0, g_rN = 0;      // redo
void hPush(Hist ring[], int& head, int& n, const char* b, int len, int cur, const char* owner) {
    int idx; if (n < HIST) { idx = (head + n) % HIST; ++n; } else { idx = head; head = (head + 1) % HIST; }
    if (len > 8191) len = 8191;
    for (int i = 0; i <= len; ++i) ring[idx].b[i] = b[i];
    ring[idx].len = len; ring[idx].cur = cur; ring[idx].owner = owner;
}
Hist* hPop(Hist ring[], int& head, int& n, const char* owner) {
    if (n == 0) return nullptr; int idx = (head + n - 1) % HIST;
    if (ring[idx].owner != owner) return nullptr;   // история другого буфера
    --n; return &ring[idx];
}
void editSnapshot(const char* b, int len, int cur, const char* owner) { hPush(g_uH, g_uHead, g_uN, b, len, cur, owner); g_rN = 0; g_rHead = 0; }
void editRestore(char* b, int& len, int& cur, const Hist* h) { for (int i = 0; i <= h->len; ++i) b[i] = h->b[i]; len = h->len; cur = h->cur; if (cur > len) cur = len; }
void editUndo(char* b, int& len, int& cur, const char* owner) { Hist* h = hPop(g_uH, g_uHead, g_uN, owner); if (!h) return; hPush(g_rH, g_rHead, g_rN, b, len, cur, owner); editRestore(b, len, cur, h); }
void editRedo(char* b, int& len, int& cur, const char* owner) { Hist* h = hPop(g_rH, g_rHead, g_rN, owner); if (!h) return; hPush(g_uH, g_uHead, g_uN, b, len, cur, owner); editRestore(b, len, cur, h); }

void editKey(char* b, int& len, int& cur, u32 cp, int cap) {
    using namespace yvak::keyboard;
    if (cur > len) cur = len; if (cur < 0) cur = 0;
    // Ctrl-хоткеи и undo/redo.
    switch (cp) {
        case KEY_CTRL_C: clipCopy(b, len, cur); return;
        case KEY_CTRL_A: cur = len; return;                                   // (просто в конец; выделения пока нет)
        case KEY_CTRL_X: clipCut(b, len, cur); return;
        case KEY_CTRL_V: clipPaste(b, len, cur, cap); return;
        case KEY_CTRL_Z: editUndo(b, len, cur, b); return;
        case KEY_CTRL_Y: editRedo(b, len, cur, b); return;
    }
    // Выделение мышью: ввод/удаление заменяют его; всё прочее (навигация, схлопнутый
    // после клика якорь) - снимает выделение, чтобы не тянулось фантомом.
    if (g_selBuf == b) {
        bool ins = (cp == '\n') || (cp == '\t') || (cp >= ' ' && cp < 0xE000);
        bool del = (cp == 8) || (cp == KEY_DELETE);
        if (selActive(b, cur) && (ins || del)) {
            int a, e; selRange(cur, a, e); selClear();
            editSnapshot(b, len, cur, b);
            editDeleteRange(b, len, cur, a, e - a);       // каретка встаёт в a
            if (del) return;                              // выделение удалено
        } else selClear();
    }
    // Модифицирующие операции - снимок для undo.
    bool modifying = (cp == KEY_DELETE) || (cp == 8) || (cp == '\n') || (cp == '\t') || (cp >= ' ' && cp < 0xE000);
    if (modifying) editSnapshot(b, len, cur, b);
    switch (cp) {
        case KEY_LEFT:  if (cur > 0) cur = prevStart(b, cur); break;
        case KEY_RIGHT: if (cur < len) cur += u8Len((unsigned char)b[cur]); break;
        case KEY_HOME:  cur = lineStartAt(b, cur); break;
        case KEY_END:   cur = lineEndAt(b, len, cur); break;
        case KEY_UP: { int ls = lineStartAt(b, cur); int col = countCols(b, ls, cur);
                       if (ls == 0) cur = 0; else { int pls = lineStartAt(b, ls - 1); cur = advCols(b, pls, ls - 1, col); } } break;
        case KEY_DOWN: { int ls = lineStartAt(b, cur); int col = countCols(b, ls, cur); int le = lineEndAt(b, len, cur);
                        if (le == len) cur = len; else { int nls = le + 1; int nle = lineEndAt(b, len, nls); cur = advCols(b, nls, nle, col); } } break;
        case KEY_DELETE: if (cur < len) editDeleteRange(b, len, cur, cur, u8Len((unsigned char)b[cur])); break;
        case 8: if (cur > 0) { int ps = prevStart(b, cur); editDeleteRange(b, len, cur, ps, cur - ps); } break;
        case '\n': {
            // Авто-отступ: перенос строки + копия ведущих пробелов/табов текущей строки.
            int ls = lineStartAt(b, cur);
            char t[80]; int tn = 0; t[tn++] = '\n';
            for (int p = ls; p < len && (b[p] == ' ' || b[p] == '\t') && tn < 79; ++p) t[tn++] = b[p];
            editInsert(b, len, cur, t, tn, cap);
        } break;
        case '\t': { char t = '\t'; editInsert(b, len, cur, &t, 1, cap); } break;   // один символ-таб
        default:
            if (cp >= ' ' && cp < 0xE000) { char t[4]; int n = utf8enc(cp, t); editInsert(b, len, cur, t, n, cap); }
            break;
    }
}
void clipCopy(const char* b, int len, int cur) {
    int ls, le;
    if (selActive(b, cur)) selRange(cur, ls, le);         // есть выделение - копируем его
    else { ls = lineStartAt(b, cur); le = lineEndAt(b, len, cur); }  // иначе - текущую строку
    int n = le - ls;
    if (n > (int)sizeof(g_clipText) - 1) n = sizeof(g_clipText) - 1;
    for (int k = 0; k < n; ++k) g_clipText[k] = b[ls + k]; g_clipLen = n; g_clipText[n] = 0;
}
void clipPaste(char* b, int& len, int& cur, int cap) {
    if (!g_clipLen) return;
    editSnapshot(b, len, cur, b);
    if (selActive(b, cur)) { int a, e; selRange(cur, a, e); selClear(); editDeleteRange(b, len, cur, a, e - a); }  // вставка замещает выделение
    editInsert(b, len, cur, g_clipText, g_clipLen, cap);
}
void clipCut(char* b, int& len, int& cur) {
    editSnapshot(b, len, cur, b);
    clipCopy(b, len, cur);
    if (selActive(b, cur)) {                               // вырезаем выделение
        int a, e; selRange(cur, a, e); selClear();
        editDeleteRange(b, len, cur, a, e - a);
        return;
    }
    int ls = lineStartAt(b, cur), le = lineEndAt(b, len, cur);
    if (le < len && b[le] == '\n') ++le;                   // вырезаем и перевод строки
    editDeleteRange(b, len, cur, ls, le - ls);
}

// ======== Конфигурируемый меню-бар приложений (Файл/Правка/…/Справка) ========
// Модель: приложение объявляет список меню; каждое меню - заголовок + список пунктов
// (подпись + код действия). Отрисовка и попадания считаются из геометрии тела окна,
// поэтому не зависят от порядка отрисовки. Действия разбирает mbDispatch (ниже).
struct MItem { const char* label; int act; };
struct MMenu { const char* title; const MItem* items; int n; };

// Коды действий совпадают с прежними кнопками; 100+ - "Справка".
const MItem NP_FILE[] = { {"Создать", 1}, {"Сохранить как…", 0} };
const MItem NP_EDIT[] = { {"Копировать", 2}, {"Вырезать", 3}, {"Вставить", 4} };
const MItem NP_HELP[] = { {"Горячие клавиши", 100} };
const MMenu NP_MENUS[] = { {"Файл", NP_FILE, 2}, {"Правка", NP_EDIT, 3}, {"Справка", NP_HELP, 1} };

const MItem IDE_FILE[] = { {"Создать", 3}, {"Сохранить как…", 2} };
const MItem IDE_EDIT[] = { {"Копировать", 4}, {"Вырезать", 5}, {"Вставить", 6} };
const MItem IDE_RUN[]  = { {"Проверить", 0}, {"Запустить", 1}, {"Язык: YScript/Си", 7} };
const MItem IDE_HELP[] = { {"Горячие клавиши", 100} };
const MMenu IDE_MENUS[] = { {"Файл", IDE_FILE, 2}, {"Правка", IDE_EDIT, 3},
                           {"Запуск", IDE_RUN, 3}, {"Справка", IDE_HELP, 1} };

const MItem FM_FILE[] = { {"Новая папка", 5}, {"Новый файл", 6}, {"Открыть", 0},
                          {"Переименовать", 7}, {"Удалить", 3}, {"На уровень вверх", 4} };
const MItem FM_EDIT[] = { {"Копировать", 1}, {"Вырезать", 8}, {"Вставить", 2} };
const MItem FM_VIEW[] = { {"Список", 10}, {"Сетка", 11} };
const MItem FM_HELP[] = { {"Горячие клавиши", 100} };
const MMenu FM_MENUS[] = { {"Файл", FM_FILE, 6}, {"Правка", FM_EDIT, 3}, {"Вид", FM_VIEW, 2}, {"Справка", FM_HELP, 1} };

const MMenu* appMenus(int id, int& n) {
    switch (id) {
        case APP_NOTEPAD: n = 3; return NP_MENUS;
        case APP_IDE:     n = 4; return IDE_MENUS;
        case APP_FILES:   n = 4; return FM_MENUS;
    }
    n = 0; return nullptr;
}

constexpr i64 MB_OFF = 34, MB_H = 32, MB_PADX = 14, MB_MARGIN = 16;
constexpr i64 MB_ITEM_H = 32, MB_DROP_W = 260;

int g_mbApp = -1, g_mbMenu = -1;     // открытый выпадающий список: приложение и индекс меню
void mbClose() { if (g_mbApp != -1) { g_mbApp = -1; g_mbMenu = -1; g_needRedraw = true; } }

int strCols(const char* s) { int n = 0; u32 cp; while (*s) { s += font::decodeUtf8(s, cp); ++n; } return n; }
i64 mbCellW(const char* t) { return (i64)strCols(t) * (i64)font::width() + 2 * MB_PADX; }
i64 mbTitleX(const MMenu* menus, int m) {
    i64 tx = (i64)bodyX + MB_MARGIN;
    for (int k = 0; k < m; ++k) tx += mbCellW(menus[k].title);
    return tx;
}

// Нарисовать полосу меню; вернуть Y начала содержимого (под полосой).
u64 drawMenuBar(int id) {
    int n; const MMenu* menus = appMenus(id, n);
    i64 barY = (i64)bodyY + MB_OFF;
    fb::fillRect(bodyX, (u64)barY, bodyW, (u64)MB_H, fb::packHex(C_PANEL));
    fb::fillRect(bodyX, (u64)barY, bodyW, 2, fb::packHex(C_ACCENT));
    i64 tx = (i64)bodyX + MB_MARGIN;
    for (int m = 0; m < n; ++m) {
        i64 w = mbCellW(menus[m].title);
        bool open = (g_mbApp == id && g_mbMenu == m);
        if (open) fb::fillRect((u64)tx, (u64)barY, (u64)w, (u64)MB_H, fb::packHex(C_BTN));
        drawText((u64)tx + MB_PADX, (u64)barY + 5, menus[m].title, C_TEXT, open ? C_BTN : C_PANEL, false);
        tx += w;
    }
    return (u64)(barY + MB_H);
}

// Нарисовать открытый выпадающий список поверх содержимого (вызывать в конце отрисовки app).
void drawMenuDrop(int id) {
    if (g_mbApp != id) return;
    int n; const MMenu* menus = appMenus(id, n);
    if (g_mbMenu < 0 || g_mbMenu >= n) return;
    const MMenu& mm = menus[g_mbMenu];
    i64 tx = mbTitleX(menus, g_mbMenu);
    i64 dy = (i64)bodyY + MB_OFF + MB_H;
    i64 dh = mm.n * MB_ITEM_H + 4;
    fb::drawSoftShadow((u64)tx, (u64)dy, (u64)MB_DROP_W, (u64)dh, 4, 60, 3);
    fb::fillRoundedRect((u64)tx, (u64)dy, (u64)MB_DROP_W, (u64)dh, 4, fb::packHex(C_ACCENT));
    fb::fillRoundedRect((u64)tx + 1, (u64)dy + 1, (u64)MB_DROP_W - 2, (u64)dh - 2, 3, fb::packHex(C_MENU));
    for (int k = 0; k < mm.n; ++k) {
        i64 iy = dy + 2 + k * MB_ITEM_H;
        if (g_curX >= tx && g_curX < tx + MB_DROP_W && g_curY >= iy && g_curY < iy + MB_ITEM_H)
            fb::fillRect((u64)tx + 1, (u64)iy, (u64)MB_DROP_W - 2, (u64)MB_ITEM_H, fb::packHex(C_BTN));  // ховер
        drawText((u64)tx + 14, (u64)iy + 5, mm.items[k].label, C_TEXT, C_MENU, false);
    }
}

void mbDispatch(int id, int act);   // определён ниже (после действий приложений)

// Клик по меню-бару приложения id. true - клик поглощён (переключение/пункт/пустое место бара).
bool menuBarClick(int id, i64 mx, i64 my) {
    int n; const MMenu* menus = appMenus(id, n);
    if (!menus) return false;
    i64 barY = (i64)bodyY + MB_OFF;
    // 1) Открытый список: попадание по пункту.
    if (g_mbApp == id && g_mbMenu >= 0 && g_mbMenu < n) {
        const MMenu& mm = menus[g_mbMenu];
        i64 tx = mbTitleX(menus, g_mbMenu);
        i64 dy = barY + MB_H;
        for (int k = 0; k < mm.n; ++k) {
            i64 iy = dy + 2 + k * MB_ITEM_H;
            if (mx >= tx && mx < tx + MB_DROP_W && my >= iy && my < iy + MB_ITEM_H) {
                int act = mm.items[k].act;
                g_mbApp = -1; g_mbMenu = -1;
                mbDispatch(id, act);
                g_needRedraw = true;
                return true;
            }
        }
        g_mbApp = -1; g_mbMenu = -1;         // клик мимо пунктов - закрыть, дальше проверим заголовки
        g_needRedraw = true;
    }
    // 2) Строка заголовков.
    if (my >= barY && my < barY + MB_H) {
        i64 tx = (i64)bodyX + MB_MARGIN;
        for (int m = 0; m < n; ++m) {
            i64 w = mbCellW(menus[m].title);
            if (mx >= tx && mx < tx + w) {
                if (g_mbApp == id && g_mbMenu == m) { g_mbApp = -1; g_mbMenu = -1; }
                else { g_mbApp = id; g_mbMenu = m; }
                g_needRedraw = true;
                return true;
            }
            tx += w;
        }
        return true;                          // пустое место полосы - поглотить
    }
    return false;
}

// ======== Блокнот (простой текстовый редактор) ========
char g_npBuf[8192];
int  g_npLen = 0;
int  g_npCur = 0;
int  g_npScroll = 0;   // прокрутка колесом (строк вверх от каретки)
char g_npName[fs::NAME_MAX + 1] = "заметка.txt";
char g_npMsg[80] = {0};

void npNew() { g_npLen = 0; g_npCur = 0; g_npBuf[0] = 0; selClear(); sCopy(g_npMsg, "Новый документ", sizeof(g_npMsg)); }
void npLoadFrom(fs::Node* f) {
    if (!f || f->isDir) return;
    int n = (int)f->size; if (n > (int)sizeof(g_npBuf) - 1) n = (int)sizeof(g_npBuf) - 1;
    for (int k = 0; k < n; ++k) g_npBuf[k] = f->data[k];
    g_npLen = n; g_npCur = 0; g_npBuf[n] = 0; selClear();
    sCopy(g_npName, f->name, sizeof(g_npName));
    sCopy(g_npMsg, "Открыто", sizeof(g_npMsg));
}
void npKey(u32 cp) {
    g_npScroll = 0;                                   // ввод возвращает вид к каретке
    editKey(g_npBuf, g_npLen, g_npCur, cp, sizeof(g_npBuf));
    g_needRedraw = true;
}

// Внутренний прямоугольник текста Блокнота (для отрисовки и хит-теста мыши).
void npTextArea(u64& tx, u64& ty, u64& tw, u64& th) {
    u64 top = (u64)bodyY + MB_OFF + MB_H;
    u64 ax = bodyX + 12, ay = top + 10, aw = bodyW - 24, ah = (bodyY + bodyH) - ay - 12;
    tx = ax + 6; ty = ay + 6; tw = aw - 12; th = ah - 12;
}
void drawNotepad() {
    u64 x = bodyX + 16, y = bodyY + 12;
    u64 hx = drawText(x, y, "Блокнот - ", C_ACCENT, C_BODY, false);
    hx = drawText(hx, y, g_npName, C_BODY_TXT, C_BODY, false);
    if (g_npMsg[0]) drawText(hx + 16, y, g_npMsg, C_DIM, C_BODY, false);
    drawMenuBar(APP_NOTEPAD);
    u64 tx, ty, tw, th; npTextArea(tx, ty, tw, th);
    fb::fillRect(tx - 6, ty - 6, tw + 12, th + 12, fb::packHex(0xFFFFFF));
    bool focused = (g_active == APP_NOTEPAD);
    int sA = -1, sB = -1; if (selActive(g_npBuf, g_npCur)) selRange(g_npCur, sA, sB);
    drawWrapped(tx, ty, tw, th, g_npBuf, g_npLen, 0x101820, 0xFFFFFF, focused ? g_npCur : -1, g_npScroll, 0, 0x5A6E52, 0x0B1418, sA, sB);
    drawMenuDrop(APP_NOTEPAD);
}
void notepadClick(i64 mx, i64 my) {
    if (menuBarClick(APP_NOTEPAD, mx, my)) return;
    u64 tx, ty, tw, th; npTextArea(tx, ty, tw, th);
    if (mx >= (i64)(tx - 6) && mx < (i64)(tx + tw + 6) && my >= (i64)(ty - 6) && my < (i64)(ty + th + 6)) {
        int off = wrapOffsetAt(tx, ty, tw, th, g_npBuf, g_npLen, g_npCur, g_npScroll, 0, mx, my);
        g_npCur = off; g_selBuf = g_npBuf; g_selAnchor = off; g_selDrag = true;   // старт выделения
        g_needRedraw = true;
    }
}

// ======== ЫвакIDE (редактор + чекер + запуск) ========
char g_ideBuf[8192];
int  g_ideLen = 0;
int  g_ideLang = 0;   // 0 = YScript, 1 = Си (ЫвакCC)
char g_ideName[fs::NAME_MAX + 1] = "program.ys";
char g_ideOut[2048]; int g_ideOutLen = 0;      // панель вывода/консоль (редактируемая)
char g_ideMsg[80] = {0};
int  g_ideCur = 0;
int  g_ideOutScroll = 0;   // прокрутка панели "Консоль" (строк вверх от конца)
int  g_ideCodeScroll = 0;  // прокрутка поля кода колесом
int  g_ideOutCur = 0;      // каретка в консоли (когда она в фокусе)
int  g_ideFocus = 0;       // 0 = редактор кода, 1 = консоль

void ideOutClear() { g_ideOutLen = 0; g_ideOutCur = 0; g_ideOut[0] = 0; }
void ideOutCb(const char* s) {                 // колбэк вывода YScript (в консоль IDE)
    for (int i = 0; s[i]; ++i) {
        if (g_ideOutLen >= (int)sizeof(g_ideOut) - 1) {           // переполнение - сдвинуть, отбросив старое
            int drop = sizeof(g_ideOut) / 2;
            for (int k = drop; k < g_ideOutLen; ++k) g_ideOut[k - drop] = g_ideOut[k];
            g_ideOutLen -= drop;
        }
        g_ideOut[g_ideOutLen++] = s[i];
    }
    g_ideOut[g_ideOutLen] = 0;
    g_ideOutCur = g_ideOutLen;                 // каретка консоли следует за выводом
    g_needRedraw = true;
}

// Запуск YScript: старт кооперативного степпера (не блокирует UI).
void startScript(const char* src, int sink) {   // sink: 1=терминал, 2=IDE
    if (lang::active()) { const char* m = "busy: a program is already running\n"; if (sink == 2) ideOutCb(m); else shell::feed(m, sLen(m)); return; }
    g_scriptSink = sink; g_scriptLineLen = 0;
    lang::runStart(src, sink == 2 ? ideOutCb : [](const char* s){ shell::feed(s, sLen(s)); });
    g_needRedraw = true;
}
void ideNew() {
    g_ideLen = 0; g_ideCur = 0; g_ideBuf[0] = 0; selClear();
    sCopy(g_ideName, g_ideLang ? "program.c" : "program.ys", sizeof(g_ideName));
    ideOutClear(); sCopy(g_ideMsg, "Новая программа", sizeof(g_ideMsg));
}
bool sEq(const char* a, const char* b) { int i = 0; for (; a[i] && b[i]; ++i) if (a[i] != b[i]) return false; return a[i] == b[i]; }
// Переключить язык редактора (YScript <-> Си) - меняет имя файла по умолчанию,
// сам буфер кода не трогает (пользователь может дописать/поправить синтаксис).
void ideToggleLang() {
    g_ideLang = g_ideLang ? 0 : 1;
    bool isDefaultName = sEq(g_ideName, "program.ys") || sEq(g_ideName, "program.c");
    if (isDefaultName) sCopy(g_ideName, g_ideLang ? "program.c" : "program.ys", sizeof(g_ideName));
    sCopy(g_ideMsg, g_ideLang ? "Язык: Си (ЫвакCC)" : "Язык: YScript", sizeof(g_ideMsg));
    g_needRedraw = true;
}
void ideLoadFrom(fs::Node* f) {
    if (!f || f->isDir) return;
    int n = (int)f->size; if (n > (int)sizeof(g_ideBuf) - 1) n = (int)sizeof(g_ideBuf) - 1;
    for (int k = 0; k < n; ++k) g_ideBuf[k] = f->data[k];
    g_ideLen = n; g_ideCur = 0; g_ideBuf[n] = 0; selClear();
    sCopy(g_ideName, f->name, sizeof(g_ideName));
    ideOutClear(); sCopy(g_ideMsg, "Открыто", sizeof(g_ideMsg));
}
void ideCheck() {
    ideOutClear(); g_ideOutScroll = 0;
    if (g_ideLang) cc::check(g_ideBuf, ideOutCb);
    else lang::check(g_ideBuf, ideOutCb);
    sCopy(g_ideMsg, "Проверка", sizeof(g_ideMsg)); g_needRedraw = true;
}
void ideRun() {
    ideOutClear(); g_ideOutScroll = 0; g_ideFocus = 1;
    if (g_ideLang) {
        u8* buf = nullptr; u64 size = 0;
        if (cc::compile(g_ideBuf, &buf, &size, ideOutCb)) {
            // process::launch() копирует буфер асинхронно (на runner-потоке) -
            // синхронного момента "можно освобождать" нет, поэтому buf намеренно
            // не освобождается (одноразовая компиляция, приемлемо для хобби-ОС).
            process::launch("program", buf, size);
            sCopy(g_ideMsg, "Запущено", sizeof(g_ideMsg));
        } else {
            sCopy(g_ideMsg, "Ошибка компиляции", sizeof(g_ideMsg));
        }
        g_needRedraw = true;
    } else {
        sCopy(g_ideMsg, "Запуск...", sizeof(g_ideMsg));
        startScript(g_ideBuf, 2);
    }
}
void ideKey(u32 cp) {
    using namespace yvak::keyboard;
    if (cp == KEY_PGUP) { g_ideOutScroll += 3; g_needRedraw = true; return; }   // листать консоль
    if (cp == KEY_PGDN) { g_ideOutScroll -= 3; if (g_ideOutScroll < 0) g_ideOutScroll = 0; g_needRedraw = true; return; }
    if (cp == KEY_CTRL_A) { g_ideFocus ^= 1; g_needRedraw = true; return; }      // Ctrl+A - переключить панель фокуса
    if (g_ideFocus == 1) {                                                        // редактируем консоль
        g_ideOutScroll = 0;
        editKey(g_ideOut, g_ideOutLen, g_ideOutCur, cp, sizeof(g_ideOut));
        g_needRedraw = true; return;
    }
    g_ideCodeScroll = 0;                              // ввод возвращает вид к каретке
    editKey(g_ideBuf, g_ideLen, g_ideCur, cp, sizeof(g_ideBuf));
    g_needRedraw = true;
}
// Геометрия панелей IDE (общая для отрисовки и кликов). gutW - ширина гуттера.
void ideLayout(u64& gutW, u64& ax, u64& ay, u64& aw, u64& codeH, u64& outY, u64& outH, u64& statusY) {
    u64 top = (u64)bodyY + MB_OFF + MB_H;            // под меню-баром
    gutW = 5 * font::width() + 8;
    ax = bodyX + 12; ay = top + 10; aw = bodyW - 24;
    statusY = bodyY + bodyH - 22;
    u64 areaH = statusY - ay - 12;
    codeH = areaH * 60 / 100;
    outY = ay + codeH + 26;
    outH = statusY - 6 - outY;
}
void drawIDE() {
    u64 x = bodyX + 16, y = bodyY + 12;
    u64 hx = drawText(x, y, "ЫвакIDE - ", C_ACCENT, C_BODY, false);
    hx = drawText(hx, y, g_ideName, C_BODY_TXT, C_BODY, false);
    if (g_ideMsg[0]) drawText(hx + 16, y, g_ideMsg, C_DIM, C_BODY, false);
    drawMenuBar(APP_IDE);

    u64 gutW, ax, ay, aw, codeH, outY, outH, statusY;
    ideLayout(gutW, ax, ay, aw, codeH, outY, outH, statusY);
    bool winF = (g_active == APP_IDE);
    bool codeF = winF && g_ideFocus == 0, conF = winF && g_ideFocus == 1;

    // Редактор кода: гуттер номеров строк + акцентная рамка при фокусе.
    fb::fillRect(ax, ay, gutW, codeH, fb::packHex(0x0B1418));               // фон гуттера
    fb::fillRect(ax + gutW, ay, aw - gutW, codeH, fb::packHex(0xFFFFFF));   // фон кода
    if (codeF) { fb::fillRect(ax, ay, aw, 2, fb::packHex(C_ACCENT)); }
    int sA = -1, sB = -1; if (selActive(g_ideBuf, g_ideCur)) selRange(g_ideCur, sA, sB);
    drawWrapped(ax + gutW + 6, ay + 6, aw - gutW - 12, codeH - 12, g_ideBuf, g_ideLen,
                0x101820, 0xFFFFFF, codeF ? g_ideCur : (winF ? -1 : g_ideCur), g_ideCodeScroll,
                (int)gutW, 0x5A6E52, 0x0B1418, sA, sB);

    // Консоль (редактируемая): заголовок + курсор при фокусе.
    u64 lx = drawText(ax, outY - 18, "Консоль", conF ? C_ACCENT : C_DIM, C_BODY, false);
    drawText(lx + 8, outY - 18, lang::active() ? "(программа запущена)" : "(Ctrl+A - переключить панель)", C_DIM, C_BODY, false);
    fb::fillRect(ax, outY, aw, outH, fb::packHex(0x0B1418));
    if (conF) fb::fillRect(ax, outY, aw, 2, fb::packHex(C_ACCENT));
    drawWrapped(ax + 6, outY + 6, aw - 12, outH - 12, g_ideOut, g_ideOutLen,
                0xB8F0C0, 0x0B1418, conF ? g_ideOutCur : -1, g_ideOutScroll);
    if (g_ideOutScroll > 0) drawText(ax + aw - 90, outY - 18, "^ прокрутка", C_ACCENT, C_BODY, false);

    // Статус-бар (в стиле VS Code): позиция каретки, язык, состояние.
    fb::fillRect(bodyX, statusY, bodyW, 22, fb::packHex(C_ACCENT));
    { int ln = 1, colc = 1; for (int k = 0; k < g_ideCur && k < g_ideLen; ++k) { if (g_ideBuf[k] == '\n') { ++ln; colc = 1; } else if (((u8)g_ideBuf[k] & 0xC0) != 0x80) ++colc; }
      const char* langName = g_ideLang ? "Си" : "YScript";
      const char* panelName = g_ideFocus ? "Консоль · " : "Код · ";
      // Правый блок выключаем ПО ПРАВОМУ КРАЮ, а не по "минус 150 пикселей на
      // глазок": от языка и панели длина скачет, и "YScript" уезжал под рамку.
      i64 rightW = (i64)(strCols(panelName) + strCols(langName)) * (i64)font::width();
      i64 rightX = (i64)bodyX + (i64)bodyW - 10 - rightW;
      u64 lx2 = drawText((u64)rightX, statusY + 3, panelName, 0x1A1000, C_ACCENT, false);
      drawText(lx2, statusY + 3, langName, 0x1A1000, C_ACCENT, false);
      // Левый блок отсекаем по началу правого, чтобы они не наложились в узком окне.
      fb::ClipRect ss = pushClip((i64)bodyX, (i64)statusY, rightX - 8, (i64)statusY + 22);
      u64 sx = drawText(bodyX + 10, statusY + 3, lang::active() ? "> ВЫПОЛНЯЕТСЯ" : "· готово", 0x1A1000, C_ACCENT, false);
      sx = drawText(sx + 20, statusY + 3, "Стр ", 0x1A1000, C_ACCENT, false); sx = drawDec(sx, statusY + 3, (u64)ln, 0x1A1000, C_ACCENT);
      sx = drawText(sx, statusY + 3, ", Кол ", 0x1A1000, C_ACCENT, false); drawDec(sx, statusY + 3, (u64)colc, 0x1A1000, C_ACCENT);
      fb::restoreClip(ss); }

    drawMenuDrop(APP_IDE);
}
void ideClick(i64 mx, i64 my) {
    if (menuBarClick(APP_IDE, mx, my)) return;
    u64 gutW, ax, ay, aw, codeH, outY, outH, statusY;
    ideLayout(gutW, ax, ay, aw, codeH, outY, outH, statusY);
    if (my >= (i64)ay && my < (i64)(ay + codeH)) {                          // клик в редакторе кода
        g_ideFocus = 0;
        int off = wrapOffsetAt(ax + gutW + 6, ay + 6, aw - gutW - 12, codeH - 12, g_ideBuf, g_ideLen,
                               g_ideCur, g_ideCodeScroll, (int)gutW, mx, my);
        g_ideCur = off; g_selBuf = g_ideBuf; g_selAnchor = off; g_selDrag = true;
        g_needRedraw = true;
    } else if (my >= (i64)outY && my < (i64)(outY + outH)) { g_ideFocus = 1; g_needRedraw = true; } // клик в консоли
}

// ======== Диалог "Сохранить как" (общий для Блокнота и ЫвакIDE) ========
bool g_saveOpen = false;
int  g_saveOwner = -1;                       // APP_NOTEPAD / APP_IDE
fs::Node* g_saveDir = nullptr;
char g_saveName[fs::NAME_MAX + 1] = "";
struct SRow { i64 y; fs::Node* node; bool isUp; }; SRow g_srows[80]; int g_nsrows = 0;
i64 g_sSave[4], g_sCancel[4];                // прямоугольники кнопок {x,y,w,h}

void saveDlgRect(u64& x, u64& y, u64& w, u64& h) {
    w = 560; h = 430;
    if (w > g_w - 20) w = g_w - 20;
    if (h > taskY - 20) h = taskY - 20;
    x = (g_w - w) / 2; y = (taskY - h) / 2;
}
void saveDlgOpen(int owner) {
    g_saveOpen = true; g_saveOwner = owner;
    if (!g_saveDir) { fs::Node* h = fs::resolve("/home", nullptr); g_saveDir = h ? h : fs::root(); }
    sCopy(g_saveName, owner == APP_IDE ? g_ideName : g_npName, sizeof(g_saveName));
    g_needRedraw = true;
}
void saveDlgKey(u32 cp) {
    if (cp == 27) { g_saveOpen = false; g_needRedraw = true; return; }   // Esc - отмена
    if (cp == 8) {
        while (g_saveName[0] && ((u8)g_saveName[sLen(g_saveName) - 1] & 0xC0) == 0x80) g_saveName[sLen(g_saveName) - 1] = 0;
        if (g_saveName[0]) g_saveName[sLen(g_saveName) - 1] = 0;
    } else if (cp == '\n') { /* Enter - подтвердит через saveDlgConfirm ниже */ }
    else if (cp >= ' ' && cp != '/') {
        char b[4]; int n = utf8enc(cp, b); int l = sLen(g_saveName);
        if (l + n < (int)sizeof(g_saveName) - 1) { for (int k = 0; k < n; ++k) g_saveName[l + k] = b[k]; g_saveName[l + n] = 0; }
    }
    g_needRedraw = true;
}
void saveDlgConfirm() {
    if (!g_saveDir || !g_saveName[0]) return;
    fs::Node* f = fs::find(g_saveDir, g_saveName);
    if (f && f->isDir) return;
    if (!f) f = fs::createFile(g_saveDir, g_saveName);
    bool ok = false;
    if (f) {
        if (g_saveOwner == APP_IDE) { ok = fs::write(f, g_ideBuf, (u64)g_ideLen, false); sCopy(g_ideName, g_saveName, fs::NAME_MAX + 1); }
        else                        { ok = fs::write(f, g_npBuf,  (u64)g_npLen,  false); sCopy(g_npName,  g_saveName, fs::NAME_MAX + 1); }
    }
    if (ok) fs::sync();
    const char* m = ok ? "Сохранено" : "Не удалось сохранить";
    if (g_saveOwner == APP_IDE) sCopy(g_ideMsg, m, 80); else sCopy(g_npMsg, m, 80);
    g_saveOpen = false; g_needRedraw = true;
}
void drawSaveDlg() {
    if (!g_saveOpen) return;
    if (!g_saveDir) g_saveDir = fs::root();
    u64 x, y, w, h; saveDlgRect(x, y, w, h);
    fb::drawSoftShadow(x - 3, y - 3, w + 6, h + 6, 8, 80, 4);
    fb::fillRoundedRect(x - 3, y - 3, w + 6, h + 6, 8, fb::packHex(C_ACCENT), 0x3);   // рамка
    fb::fillRect(x, y, w, h, fb::packHex(C_BODY));
    fb::fillRoundedRect(x, y, w, TITLE_H, 6, fb::packHex(C_PANEL), 0x3);
    drawText(x + 12, y + 6, "Сохранить как - выберите папку и имя", C_TEXT, C_PANEL, false);

    u64 lx = x + 14, lw = w - 28;
    {   // длинный путь обрезаем по ширине диалога, а не выпускаем наружу
        char path[160]; fs::pathOf(g_saveDir, path, sizeof(path));
        fb::ClipRect s = pushClip((i64)x, (i64)y, (i64)(x + w) - 14, (i64)(y + h));
        u64 px = drawText(x + 14, y + TITLE_H + 8, "Папка: ", C_ACCENT, C_BODY, false);
        drawText(px, y + TITLE_H + 8, path, C_BODY_TXT, C_BODY, false);
        fb::restoreClip(s);
    }

    // Список папок/файлов.
    u64 ly = y + TITLE_H + 32;
    u64 lh = h - (TITLE_H + 32) - 96;
    fb::fillRect(lx, ly, lw, lh, fb::packHex(0xFFFFFF));
    g_nsrows = 0;
    {   // имена файлов не должны вылезать из белого списка
        fb::ClipRect s = pushClip((i64)lx, (i64)ly, (i64)(lx + lw), (i64)(ly + lh));
        u64 ry = ly + 4; const u64 rh = 20;
        if (g_saveDir->parent && g_nsrows < 80) {
            drawText(lx + 8, ry, "[..]  вверх", 0x1E5AA8, 0xFFFFFF, false);
            g_srows[g_nsrows++] = { (i64)ry, g_saveDir->parent, true }; ry += rh;
        }
        for (fs::Node* c = g_saveDir->firstChild; c && g_nsrows < 80 && ry < ly + lh - rh; c = c->nextSibling) {
            u32 col = c->isDir ? 0x1E5AA8 : 0x606060;
            u64 tx = drawText(lx + 8, ry, c->isDir ? "[кат] " : "[файл] ", col, 0xFFFFFF, false);
            drawText(tx, ry, c->name, 0x101820, 0xFFFFFF, false);
            g_srows[g_nsrows++] = { (i64)ry, c, false }; ry += rh;
        }
        fb::restoreClip(s);
    }

    // Поле имени.
    u64 ny = y + h - 72;
    drawText(lx, ny - 18, "Имя файла:", C_ACCENT, C_BODY, false);
    fb::fillRect(lx, ny, lw, 26, fb::packHex(0xFFFFFF));
    {
        fb::ClipRect s = pushClip((i64)lx, (i64)ny, (i64)(lx + lw), (i64)(ny + 26));
        u64 nx = drawText(lx + 8, ny + 5, g_saveName, 0x101820, 0xFFFFFF, false);
        fb::fillRect(nx + 1, ny + 5, 2, 16, fb::packHex(0x101820));   // каретка
        fb::restoreClip(s);
    }

    // Кнопки.
    i64 bw = 150, bh = 30, by = (i64)(y + h - 40);
    i64 bx2 = (i64)(x + w) - 14 - bw;
    i64 bx1 = bx2 - 12 - bw;
    fb::fillRect((u64)bx1, (u64)by, (u64)bw, (u64)bh, fb::packHex(C_BTN));
    drawText((u64)bx1 + 20, (u64)by + 8, "Отмена", C_TEXT, C_BTN, false);
    fb::fillRect((u64)bx2, (u64)by, (u64)bw, (u64)bh, fb::packHex(0x2E6E3A));
    drawText((u64)bx2 + 20, (u64)by + 8, "Сохранить", C_TEXT, 0x2E6E3A, false);
    g_sCancel[0] = bx1; g_sCancel[1] = by; g_sCancel[2] = bw; g_sCancel[3] = bh;
    g_sSave[0]   = bx2; g_sSave[1]   = by; g_sSave[2]   = bw; g_sSave[3]   = bh;
}
bool saveDlgClick(i64 mx, i64 my) {
    if (!g_saveOpen) return false;
    // Кнопки.
    auto hit = [&](i64* r) { return mx >= r[0] && mx < r[0] + r[2] && my >= r[1] && my < r[1] + r[3]; };
    if (hit(g_sCancel)) { g_saveOpen = false; g_needRedraw = true; return true; }
    if (hit(g_sSave))   { saveDlgConfirm(); return true; }
    // Строки списка.
    for (int i = 0; i < g_nsrows; ++i) {
        if (my >= g_srows[i].y - 2 && my < g_srows[i].y - 2 + 20) {
            fs::Node* n = g_srows[i].node;
            if (g_srows[i].isUp || (n && n->isDir)) { g_saveDir = n; g_needRedraw = true; }
            else if (n) { sCopy(g_saveName, n->name, sizeof(g_saveName)); g_needRedraw = true; }  // файл - подставить имя
            return true;
        }
    }
    return true;   // клик внутри модалки - поглощаем
}

// ======== Карта символов ========
u32  g_cm[400]; int g_cmN = 0;
u32  g_cmSel = 0x420;          // выбранная кодовая точка ("Р" по умолчанию)
char g_cmMsg[48] = {0};
void cmBuild() {
    if (g_cmN) return;
    auto add = [&](u32 a, u32 b) { for (u32 c = a; c <= b && g_cmN < 400; ++c) g_cm[g_cmN++] = c; };
    add(0x20, 0x7E);                                  // ASCII печатные
    g_cm[g_cmN++] = 0x401; g_cm[g_cmN++] = 0x451;     // Ё ё
    add(0x410, 0x44F);                                // А-я
    u32 extra[] = { 0x2116, 0x00D7, 0x2212, 0x00AB, 0x00BB, 0x2022, 0x2026, 0x2605 };
    for (u32 e : extra) if (g_cmN < 400) g_cm[g_cmN++] = e;
}
u64 CM_CELL() { u32 gw = font::width(), gh = font::height(); u32 m = gw > gh ? gw : gh; return m + 14; }
u64 cmCols() { u64 c = (bodyW - 32) / CM_CELL(); if (c < 4) c = 4; if (c > 24) c = 24; return c; }
u64 cmGridTop() { return bodyY + 96; }

void drawCharmap() {
    cmBuild();
    u64 x0 = bodyX + 16, y = bodyY + 12;
    drawText(x0, y, "Карта символов", C_ACCENT, C_BODY, false);
    // Предпросмотр выбранного символа (крупно) + код.
    char sb[4]; int sn = utf8enc(g_cmSel, sb); sb[sn] = 0;
    fb::fillRect(x0, bodyY + 36, 48, 48, fb::packHex(0xFFFFFF));
    {   // нарисовать глиф в превью, вписав в бокс 48x48
        u32 gw = font::width(), gh = font::height();
        u32 m = gw > gh ? gw : gh;
        u32 scale = m ? (48 / m) : 1; if (scale < 1) scale = 1;
        font::blitGlyph(g_cmSel, x0 + 4, bodyY + 40, [&](u64 dx, u64 dy, u8 cov) {
            u64 bx = x0 + 4 + (dx - (x0 + 4)) * scale;
            u64 by = bodyY + 40 + (dy - (bodyY + 40)) * scale;
            for (u32 sy = 0; sy < scale; ++sy)
                for (u32 sx = 0; sx < scale; ++sx)
                    fb::blendPixel(bx + sx, by + sy, fb::packHex(0x101820), cov);
        });
    }
    u64 ix = drawText(x0 + 64, bodyY + 44, "символ: ", C_BODY_TXT, C_BODY, false);
    ix = drawText(ix, bodyY + 44, sb, C_ACCENT, C_BODY, false);
    ix = drawText(ix, bodyY + 44, "   код U+", C_BODY_TXT, C_BODY, false);
    {   // hex кода
        char hx[8]; const char* H = "0123456789ABCDEF"; int p = 0;
        for (int sh = 12; sh >= 0; sh -= 4) hx[p++] = H[(g_cmSel >> sh) & 0xF];
        hx[p] = 0; drawText(ix, bodyY + 44, hx, C_ACCENT, C_BODY, false);
    }
    // Кнопка "В Блокнот".
    fb::fillRoundedRect(x0 + 64, bodyY + 62, 170, 32, 4, fb::packHex(C_PANEL));
    drawText(x0 + 74, bodyY + 66, "Вставить в Блокнот", C_TEXT, C_PANEL, false);
    if (g_cmMsg[0]) drawText(x0 + 244, bodyY + 66, g_cmMsg, C_DIM, C_BODY, false);
    // Сетка глифов.
    u64 cell = CM_CELL();
    u64 cols = cmCols(), gx0 = bodyX + 16, gy0 = cmGridTop();
    for (int i = 0; i < g_cmN; ++i) {
        u64 cx = gx0 + (u64)(i % cols) * cell;
        u64 cy = gy0 + (u64)(i / cols) * cell;
        if (cy + cell > bodyY + bodyH) break;
        bool sel = (g_cm[i] == g_cmSel);
        fb::fillRect(cx, cy, cell - 2, cell - 2, fb::packHex(sel ? C_ACCENT : 0xFFFFFF));
        u32 fg = fb::packHex(sel ? 0xFFFFFF : 0x101820);
        font::blitGlyph(g_cm[i], cx + 7, cy + 4, [&](u64 dx, u64 dy, u8 cov) {
            fb::blendPixel(dx, dy, fg, cov);
        });
    }
}
void charmapClick(i64 mx, i64 my) {
    u64 x0 = bodyX + 16;
    // Кнопка "В Блокнот".
    if (mx >= (i64)(x0 + 64) && mx < (i64)(x0 + 234) && my >= (i64)(bodyY + 62) && my < (i64)(bodyY + 94)) {
        editKey(g_npBuf, g_npLen, g_npCur, g_cmSel, sizeof(g_npBuf)); sCopy(g_cmMsg, "Добавлено", sizeof(g_cmMsg)); g_needRedraw = true; return;
    }
    // Клик по сетке.
    u64 cell = CM_CELL();
    u64 cols = cmCols(), gx0 = bodyX + 16, gy0 = cmGridTop();
    if (mx < (i64)gx0 || my < (i64)gy0) return;
    u64 cc = ((u64)mx - gx0) / cell, rr = ((u64)my - gy0) / cell;
    if (cc >= cols) return;
    int idx = (int)(rr * cols + cc);
    if (idx >= 0 && idx < g_cmN) { g_cmSel = g_cm[idx]; g_cmMsg[0] = 0; g_needRedraw = true; }
}

// ---- части интерфейса ----
// Верхней панели больше нет. Часы и индикатор раскладки живут в таскбаре
// (см. drawTaskbar), счётчики потоков и аптайма - в "Мониторе": постоянно
// мозолить ими глаза смысла не было, а полоса сверху ела 36 строк экрана.

void drawClockTime(u64 x, u64 y, u32 fg, u32 bg) {
    rtc::DateTime t = rtc::now();                  // реальное время из CMOS RTC
    int h = t.hour + g_tzOffset;                   // поправка часового пояса (из Настроек)
    while (h < 0) h += 24; while (h >= 24) h -= 24;
    u64 gw = font::width(), cx = x;
    draw2(cx, y, (u64)h, fg, bg);       cx += 2 * gw;
    cx = drawText(cx, y, ":", fg, bg, true);
    draw2(cx, y, (u64)t.minute, fg, bg); cx += 2 * gw;
    cx = drawText(cx, y, ":", fg, bg, true);
    draw2(cx, y, (u64)t.second, fg, bg);
}
// Общая ширина отрисованных часов ЧЧ:ММ:СС в пикселях (для резервирования места).
u64 clockWidth() { return 8 * font::width(); }

// Фон кнопки "Пуск". Логотип - тёмный вордмарк на прозрачном фоне, поэтому под
// ним нужна светлая плашка: на тёмном таскбаре он иначе просто не виден.
// ЭТОТ ЖЕ цвет уходит в drawYkt как фон для альфа-смешивания - тогда прозрачные
// пиксели логотипа сливаются с кнопкой, а не дают вокруг него тёмную коробку.
inline u32 startChipColor() { return g_menuOpen ? 0xD9CFB6 : 0xF0EADB; }

// Прямоугольник кнопки "Пуск" - один источник для отрисовки и для хит-теста.
void startBtnRect(u64& x, u64& y, u64& w, u64& h) {
    x = 6; y = taskY + 5; w = START_W; h = TASKBAR_H - 10;
}

// Шестнадцатеричное число фиксированной ширины - идентификаторы на шине PCI
// читаются только в таком виде.
u64 drawHexN(u64 x, u64 y, yvak::u32 v, int digits, u32 fg) {
    const char* hex = "0123456789ABCDEF";
    char b[9];
    for (int i = 0; i < digits; ++i) b[i] = hex[(v >> (4 * (digits - 1 - i))) & 0xF];
    b[digits] = 0;
    return drawText(x, y, b, fg, C_BODY, false);
}
u64 drawHex16(u64 x, u64 y, yvak::u32 v, u32 fg) { return drawHexN(x, y, v, 4, fg); }
u64 drawHex32(u64 x, u64 y, yvak::u32 v, u32 fg) { return drawHexN(x, y, v, 8, fg); }

// ---- Железо: вкладки, живые графики ----
// Показываем ровно то, что железо отдаёт само: CPUID, счётчики TSC/APERF/MPERF,
// аппаратные счётчики производительности, температурный регистр. Где источника
// нет (или мы под гипервизором) - так и пишем, а не рисуем правдоподобное.

enum HwTab { HW_CPU, HW_MEM, HW_USB, HW_SND, HW_GPU, HW_TABS };

constexpr int HWHIST = 120;               // ~12 секунд истории при шаге 100 мс
u8  g_hLoad[HWHIST], g_hMem[HWHIST], g_hIpc[HWHIST], g_hSnd[HWHIST];
int g_hHead = 0, g_hFill = 0;
u32 g_hwLoad = 0;                         // последняя посчитанная загрузка, %
u64 g_hwNext = 0;                         // когда снимать следующий срез

// Снять срез показателей. Зовётся из главного цикла оболочки.
void hwTick() {
    u64 hz = pit::hz() ? pit::hz() : 100;
    if (pit::ticks() < g_hwNext) return;
    g_hwNext = pit::ticks() + hz / 10;                  // десять раз в секунду
    hw::sample();
    const hw::Live& l = hw::live();

    // Если аппаратных счётчиков нет (а под гипервизором их нет), загрузку берём
    // у планировщика: доля тиков, доставшихся не потоку простоя.
    u32 loadPct = l.loadPct;
    if (!hw::cpu().haveAperf && !hw::cpu().havePmu) {
        static u64 prevIdle = 0, prevAll = 0;
        u64 idle = 0, all = 0;
        for (int i = 0; i < sched::maxThreads(); ++i) {
            sched::ThreadInfo ti;
            if (!sched::info(i, &ti)) continue;
            all += ti.ticks;
            if (i == 0) idle = ti.ticks;                 // поток 0 - простой
        }
        u64 dAll = all - prevAll, dIdle = idle - prevIdle;
        prevAll = all; prevIdle = idle;
        loadPct = dAll ? (u32)((dAll - dIdle) * 100 / dAll) : 0;
        if (loadPct > 100) loadPct = 100;
    }

    u64 total = pmm::totalBytes() ? pmm::totalBytes() : 1;
    u32 memPct = (u32)((pmm::totalBytes() - pmm::freeBytes()) * 100 / total);
    u32 ipc = l.ipcX100 / 4;                            // 4.0 IPC = полная шкала
    if (ipc > 100) ipc = 100;
    u32 peak = hda::ready() ? hda::dbg(14) : 0;         // пик амплитуды в кольце
    u32 snd = (u32)((u64)peak * 100 / 32768);
    if (snd > 100) snd = 100;

    g_hLoad[g_hHead] = (u8)(loadPct > 100 ? 100 : loadPct);
    g_hwLoad = loadPct;
    g_hMem[g_hHead]  = (u8)(memPct > 100 ? 100 : memPct);
    g_hIpc[g_hHead]  = (u8)ipc;
    g_hSnd[g_hHead]  = (u8)snd;
    g_hHead = (g_hHead + 1) % HWHIST;
    if (g_hFill < HWHIST) ++g_hFill;
    if (g_active == APP_MONITOR) g_needRedraw = true;
}

// Горизонтальная шкала заполнения.
void drawBar(u64 x, u64 y, u64 w, u64 h, u32 pct, u32 colorHex) {
    if (pct > 100) pct = 100;
    fb::fillRoundedRect(x, y, w, h, h / 2, fb::packHex(C_DIM));
    u64 fw = w * pct / 100;
    if (fw >= h) fb::fillRoundedRect(x, y, fw, h, h / 2, fb::packHex(colorHex));
    else if (fw) fb::fillRect(x, y, fw, h, fb::packHex(colorHex));
}

// График истории: столбики слева направо, свежее - справа.
void drawGraph(u64 x, u64 y, u64 w, u64 h, const u8* hist, u32 colorHex) {
    fb::fillRect(x, y, w, h, fb::packHex(C_PANEL));
    for (int i = 1; i < 4; ++i)                                   // сетка по четвертям
        fb::fillRect(x, y + h * (u64)i / 4, w, 1, fb::packHex(C_DIM));
    if (!g_hFill) return;
    u64 bw = w / HWHIST; if (!bw) bw = 1;
    for (int i = 0; i < g_hFill; ++i) {
        int idx = (g_hHead - g_hFill + i + HWHIST * 2) % HWHIST;
        u64 v = hist[idx];
        u64 bh = h * v / 100;
        if (!bh && v) bh = 1;
        u64 bx = x + w - (u64)(g_hFill - i) * bw;
        if (bx < x) continue;
        fb::fillRect(bx, y + h - bh, bw > 1 ? bw - 1 : 1, bh, fb::packHex(colorHex));
    }
    fb::fillRect(x, y + h - 1, w, 1, fb::packHex(C_DIM));
}

// Значок поддерживаемого набора инструкций: горит - есть, тускл - нет.
u64 drawFeature(u64 x, u64 y, const char* name, bool on) {
    u64 w = (u64)strCols(name) * font::width() + 16;
    fb::fillRoundedRect(x, y, w, 24, 4, fb::packHex(on ? C_ACCENT : C_PANEL));
    drawText(x + 8, y + 4, name, on ? C_TEXT : C_DIM, on ? C_ACCENT : C_PANEL, false);
    return x + w + 6;
}

// Строка "подпись: значение".
constexpr u64 HW_COL = 210;                 // колонка значений
u64 hwRow(u64 x, u64 y, const char* label, const char* value, u32 valColor) {
    u64 vx = drawText(x, y, label, C_DIM, C_BODY, false);
    vx = (vx < x + HW_COL) ? x + HW_COL : vx + 12;
    drawText(vx, y, value, valColor, C_BODY, false);
    return y + 24;
}
u64 hwRowNum(u64 x, u64 y, const char* label, u64 value, const char* unit) {
    u64 vx = drawText(x, y, label, C_DIM, C_BODY, false);
    vx = (vx < x + HW_COL) ? x + HW_COL : vx + 12;
    vx = drawDec(vx, y, value, C_BODY_TXT, C_BODY);
    if (unit) drawText(vx, y, unit, C_DIM, C_BODY, false);
    return y + 24;
}

// Число с точкой: 3456 при div=100 покажется как 34.56.
u64 drawFixed(u64 x, u64 y, u64 value, u64 div, u32 fg) {
    u64 vx = drawDec(x, y, value / div, fg, C_BODY);
    vx = drawText(vx, y, ",", fg, C_BODY, false);
    u64 frac = value % div;
    if (div == 100 && frac < 10) vx = drawText(vx, y, "0", fg, C_BODY, false);
    return drawDec(vx, y, frac, fg, C_BODY);
}

void drawHwTabs(u64 x, u64 y) {
    static const char* names[HW_TABS] = { "Процессор", "Память", "USB", "Звук", "Видео" };
    for (int i = 0; i < HW_TABS; ++i) {
        u64 w = (u64)strCols(names[i]) * font::width() + 24;
        bool on = (i == g_hwTab);
        fb::fillRoundedRect(x, y, w, 30, 4, fb::packHex(on ? C_ACCENT : C_PANEL));
        drawText(x + 12, y + 5, names[i], on ? C_TEXT : C_DIM, on ? C_ACCENT : C_PANEL, false);
        if (g_nsbtn < SBTN_MAX) g_sbtn[g_nsbtn++] = { (i64)x, (i64)y, (i64)w, 30, SA_HWTAB0 + i };
        x += w + 6;
    }
}

void drawHardware() {
    g_nsbtn = 0;                                   // вкладки кликаются через тот же список
    const hw::Cpu& c = hw::cpu();
    const hw::Live& l = hw::live();
    u64 x0 = bodyX + 16, y = bodyY + 12;
    u64 right = bodyX + bodyW - 16;
    u64 gw = right - x0;

    drawHwTabs(x0, y);
    y += 42;

    switch (g_hwTab) {

    case HW_CPU: {
        drawText(x0, y, c.brand[0] ? c.brand : c.vendor, C_ACCENT, C_BODY, false);
        y += 28;

        // Частота: базовая измерена по PIT, эффективная - по APERF/MPERF.
        {
            u64 vx = drawText(x0, y, "Частота", C_DIM, C_BODY, false);
            vx = x0 + HW_COL;
            if (l.effHz) {
                vx = drawFixed(vx, y, l.effHz / 10000000, 100, C_ACCENT);
                vx = drawText(vx, y, " ГГц сейчас,  ", C_DIM, C_BODY, false);
            }
            vx = drawFixed(vx, y, c.tscHz / 10000000, 100, C_BODY_TXT);
            drawText(vx, y, l.effHz ? " ГГц базовая" : " ГГц (измерено по таймеру)", C_DIM, C_BODY, false);
            y += 26;
        }
        if (l.tempC > -273) {
            u64 vx = drawText(x0, y, "Температура", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, (u64)l.tempC, l.tempC > 80 ? C_ACCENT : C_BODY_TXT, C_BODY);
            drawText(vx, y, " градусов", C_DIM, C_BODY, false);
            y += 26;
        }

        // Загрузка ядра + история.
        drawText(x0, y, "Загрузка ядра", C_DIM, C_BODY, false);
        {
            u64 vx = drawDec(x0 + HW_COL, y, (u64)g_hwLoad, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " %", C_DIM, C_BODY, false);
            drawText(vx + 12, y, (c.haveAperf || c.havePmu) ? "(по счётчикам процессора)"
                                                            : "(по планировщику)", C_DIM, C_BODY, false);
        }
        y += 22;
        drawBar(x0, y, gw, 10, g_hwLoad, 0x49C24A);
        y += 18;
        drawGraph(x0, y, gw, 64, g_hLoad, 0x49C24A);
        y += 74;

        // Внутренности конвейера - только если счётчики реально доступны.
        if (c.havePmu) {
            u64 vx = drawText(x0, y, "Инструкций за такт", C_DIM, C_BODY, false);
            vx = drawFixed(x0 + HW_COL, y, l.ipcX100, 100, C_ACCENT);
            vx = drawText(vx, y, "    промахов предсказания ", C_DIM, C_BODY, false);
            vx = drawFixed(vx, y, l.missPer1000, 10, C_BODY_TXT);
            drawText(vx, y, " % переходов", C_DIM, C_BODY, false);
            y += 22;
            drawGraph(x0, y, gw, 48, g_hIpc, 0xE0853A);
            y += 58;
        } else {
            y = drawTextWrap(x0, y, gw,
                c.hypervisor ? "Счётчики производительности ядра под гипервизором не читаются: "
                               "их значения там всё равно ничего не значат. На железе тут будут "
                               "инструкции за такт и промахи предсказания переходов."
                             : "Процессор не сообщает о поддержке счётчиков производительности.",
                C_DIM, C_BODY, 22) + 10;
        }

        // Наборы инструкций.
        drawText(x0, y, "Умеет:", C_DIM, C_BODY, false);
        y += 24;
        {
            struct Feat { const char* name; bool on; };
            const Feat fs[] = {
                { "SSE", c.sse }, { "SSE2", c.sse2 }, { "SSE4.2", c.sse42 },
                { "AVX", c.avx }, { "AVX2", c.avx2 }, { "AVX-512", c.avx512 },
                { "AES", c.aes }, { "SHA", c.sha },   { "RDRAND", c.rdrand },
            };
            u64 fx = x0;
            for (const Feat& f : fs) {
                u64 w = (u64)strCols(f.name) * font::width() + 22;
                if (fx + w > right && fx > x0) { fx = x0; y += 30; }
                fx = drawFeature(fx, y, f.name, f.on);
            }
            y += 38;
        }

        y = hwRow(x0, y, "Изготовитель", c.vendor, C_BODY_TXT);
        {
            u64 vx = drawText(x0, y, "Семейство / модель", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, c.family, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " / ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, c.model, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " / степпинг ", C_DIM, C_BODY, false);
            drawDec(vx, y, c.stepping, C_BODY_TXT, C_BODY);
            y += 24;
        }
        {
            u64 vx = drawText(x0, y, "Ядра / потоки", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, (u64)c.cores, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " / ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, (u64)c.threads, C_BODY_TXT, C_BODY);
            drawText(vx, y, "   (система пока работает на одном)", C_DIM, C_BODY, false);
            y += 24;
        }
        if (c.l2) {
            u64 vx = drawText(x0, y, "Кэш L1 / L2 / L3", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, c.l1d + c.l1i, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " / ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, c.l2, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " / ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, c.l3, C_BODY_TXT, C_BODY);
            drawText(vx, y, " КиБ", C_DIM, C_BODY, false);
            y += 24;
        }
        if (c.hypervisor)
            y = hwRow(x0, y, "Гипервизор", c.hvVendor[0] ? c.hvVendor : "есть", C_ACCENT);
        break;
    }

    case HW_MEM: {
        u64 total = pmm::totalBytes(), used = total - pmm::freeBytes();
        u32 pct = total ? (u32)(used * 100 / total) : 0;
        drawText(x0, y, "Оперативная память", C_ACCENT, C_BODY, false);
        y += 30;
        {
            u64 vx = drawDec(x0, y, used / (1024 * 1024), C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " из ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, total / (1024 * 1024), C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " МиБ занято   (", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, pct, C_ACCENT, C_BODY);
            drawText(vx, y, " %)", C_DIM, C_BODY, false);
            y += 24;
        }
        drawBar(x0, y, gw, 14, pct, 0x4A6FD6);
        y += 24;
        drawGraph(x0, y, gw, 64, g_hMem, 0x4A6FD6);
        y += 76;

        y = hwRowNum(x0, y, "Кадров по 4 КиБ", pmm::totalFrames(), nullptr);
        y = hwRowNum(x0, y, "Занято кадров", pmm::usedFrames(), nullptr);
        y = hwRowNum(x0, y, "Куча ядра", heap::usedBytes() / 1024, " КиБ занято");
        y = hwRowNum(x0, y, "Размер кучи", heap::totalBytes() / 1024, " КиБ");
        y += 8;
        {
            u32 hp = heap::totalBytes() ? (u32)(heap::usedBytes() * 100 / heap::totalBytes()) : 0;
            drawText(x0, y, "Куча ядра", C_DIM, C_BODY, false);
            y += 22;
            drawBar(x0, y, gw, 10, hp, 0xE0853A);
            y += 24;
        }
        y = drawTextWrap(x0, y, gw,
            "Память раздаётся кадрами по 4 КиБ по битовой карте. Куча ядра живёт "
            "внутри этих кадров и обслуживает мелкие выделения.", C_DIM, C_BODY, 22);
        break;
    }

    case HW_USB: {
        drawText(x0, y, "Шина USB", C_ACCENT, C_BODY, false);
        y += 30;
        int n = xhci::devices();
        y = hwRowNum(x0, y, "Устройств ввода", (u64)n, nullptr);
        y = hwRow(x0, y, "Накопитель", xhci::usbDiskPresent() ? "подключён" : "нет",
                  xhci::usbDiskPresent() ? C_BODY_TXT : C_DIM);
        y += 10;
        if (!n) {
            y = drawTextWrap(x0, y, gw,
                "Устройств нет. Воткни клавиатуру или мышь - система заметит это сама "
                "и скажет об этом всплывающим сообщением.", C_DIM, C_BODY, 22);
            break;
        }
        for (int i = 0; i < n; ++i) {
            fb::fillRoundedRect(x0, y, gw, 52, 4, fb::packHex(C_PANEL));
            int t = xhci::deviceType(i);
            drawText(x0 + 12, y + 6, t == 1 ? "Клавиатура" : t == 2 ? "Мышь" : "HID-устройство",
                     C_TEXT, C_PANEL, false);
            int st = xhci::devEpState(i);
            drawText(x0 + gw - 110, y + 6, st == 1 ? "работает" : st == 2 ? "завис" : "стоит",
                     st == 1 ? 0x49C24A : C_ACCENT, C_PANEL, false);
            u64 vx = drawText(x0 + 12, y + 28, "слот ", C_DIM, C_PANEL, false);
            vx = drawDec(vx, y + 28, (u64)xhci::devSlot(i), C_TEXT, C_PANEL);
            vx = drawText(vx, y + 28, "  шина ", C_DIM, C_PANEL, false);
            vx = drawDec(vx, y + 28, (u64)xhci::devHc(i), C_TEXT, C_PANEL);
            vx = drawText(vx, y + 28, "  отчётов ", C_DIM, C_PANEL, false);
            drawDec(vx, y + 28, (u64)xhci::devReports(i), C_TEXT, C_PANEL);
            y += 58;
            if (y > bodyY + bodyH - 40) break;
        }
        break;
    }

    case HW_SND: {
        drawText(x0, y, "Звук", C_ACCENT, C_BODY, false);
        y += 30;
        y = hwRow(x0, y, "Контроллер", hda::name(), hda::ready() ? C_BODY_TXT : C_ACCENT);
        if (hda::ready()) {
            drawText(x0, y, "Кодек", C_DIM, C_BODY, false);
            drawHex32(x0 + HW_COL, y, hda::codecVendor(), C_BODY_TXT);
            y += 24;
            y = hwRowNum(x0, y, "Выходной пин / ЦАП", (u64)hda::outputPin(), nullptr);
            y = hwRowNum(x0, y, "Узлов в кодеке", (u64)hda::dbg(8), nullptr);
            y = hwRowNum(x0, y, "Доливов буфера", (u64)hda::dbg(15), nullptr);
            y = hwRowNum(x0, y, "Позиция DMA", (u64)hda::dbg(9), " байт");
            y += 10;
            drawText(x0, y, "Уровень сигнала в кольце:", C_DIM, C_BODY, false);
            y += 24;
            u32 peak = hda::dbg(14);
            u32 pct = (u32)((u64)peak * 100 / 32768);
            drawBar(x0, y, gw, 14, pct, 0xBE3A2B);
            y += 24;
            drawGraph(x0, y, gw, 56, g_hSnd, 0xBE3A2B);
            y += 66;
            y = drawTextWrap(x0, y, gw,
                "Поток DMA крутится постоянно, даже в тишине - поэтому уровень "
                "показывает ровно то, что сейчас уходит в колонки.", C_DIM, C_BODY, 22);
        } else {
            y = drawTextWrap(x0, y, gw,
                "Рабочего звукового выхода нет. Контроллеров класса 04:03 в машине "
                "бывает несколько (плата плюс каждая видеокарта); система берёт первый, "
                "который доводит сигнал до аналогового разъёма.", C_DIM, C_BODY, 22);
        }
        break;
    }

    case HW_GPU: {
        const hw::Gpu& g = hw::gpu();
        drawText(x0, y, "Видео", C_ACCENT, C_BODY, false);
        y += 30;
        if (g.found) {
            y = hwRow(x0, y, "Видеокарта", g.vendorName, C_BODY_TXT);
            u64 vx = drawText(x0, y, "Идентификатор", C_DIM, C_BODY, false);
            vx = drawHex16(x0 + HW_COL, y, g.vendor, C_BODY_TXT);
            vx = drawText(vx, y, ":", C_DIM, C_BODY, false);
            drawHex16(vx, y, g.device, C_BODY_TXT);
            y += 24;
            if (g.vramBytes)
                y = hwRowNum(x0, y, "Апертура памяти", g.vramBytes / (1024 * 1024), " МиБ");
        } else {
            y = hwRow(x0, y, "Видеокарта", "не найдена на шине PCI", C_ACCENT);
        }
        y += 10;
        drawText(x0, y, "Кадровый буфер", C_ACCENT, C_BODY, false);
        y += 28;
        {
            const fb::Framebuffer& f = fb::get();
            u64 vx = drawText(x0, y, "Разрешение", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, f.width * (u64)fb::uiScale(), C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " x ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, f.height * (u64)fb::uiScale(), C_BODY_TXT, C_BODY);
            drawText(vx, y, " точек", C_DIM, C_BODY, false);
            y += 24;
            vx = drawText(x0, y, "Логический буфер", C_DIM, C_BODY, false);
            vx = drawDec(x0 + HW_COL, y, f.width, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, " x ", C_DIM, C_BODY, false);
            vx = drawDec(vx, y, f.height, C_BODY_TXT, C_BODY);
            vx = drawText(vx, y, "   масштаб x", C_DIM, C_BODY, false);
            drawDec(vx, y, (u64)fb::uiScale(), C_BODY_TXT, C_BODY);
            y += 24;
            y = hwRowNum(x0, y, "Строка буфера", f.pitch, " байт");
            y = hwRowNum(x0, y, "Перерисовок", (u64)g_fps, " в секунду");
        }
        y += 10;
        y = drawTextWrap(x0, y, gw,
            "Загрузку видеокарты показать нечем: своего драйвера у неё нет, "
            "система рисует в кадровый буфер процессором. Здесь видно только то, "
            "что карта сообщает о себе на шине PCI.", C_DIM, C_BODY, 22);
        break;
    }
    }
}

// ---- всплывающие уведомления ----
// Копятся в правом нижнем углу над таскбаром и сами гаснут. Нужны прежде всего
// USB: устройство воткнули или выдернули - об этом надо сказать, а не молчать.
struct Toast { char text[56]; u64 until; bool bad; };
constexpr int TOAST_MAX = 4;
constexpr u64 TOAST_W = 300, TOAST_H = 44, TOAST_GAP = 8;
Toast g_toast[TOAST_MAX];
int g_ntoast = 0;

void notify(const char* text, bool bad) {
    u64 hz = pit::hz() ? pit::hz() : 100;
    if (g_ntoast == TOAST_MAX) {                       // место под новое - сдвигаем список
        for (int i = 1; i < TOAST_MAX; ++i) g_toast[i - 1] = g_toast[i];
        --g_ntoast;
    }
    Toast& t = g_toast[g_ntoast++];
    sCopy(t.text, text, sizeof(t.text));
    t.until = pit::ticks() + hz * 4;                   // висит четыре секунды
    t.bad = bad;
    g_needRedraw = true;
}

// Снять протухшие. true - список изменился, надо перерисовать.
bool toastTick() {
    u64 now = pit::ticks();
    bool changed = false;
    for (int i = 0; i < g_ntoast; ) {
        if (now >= g_toast[i].until) {
            for (int k = i + 1; k < g_ntoast; ++k) g_toast[k - 1] = g_toast[k];
            --g_ntoast; changed = true;
        } else ++i;
    }
    return changed;
}

void drawToasts() {
    for (int i = 0; i < g_ntoast; ++i) {
        u64 w = TOAST_W;
        if (w > g_w - 24) w = g_w - 24;
        u64 x = g_w - w - 12;
        u64 y = taskY - (u64)(i + 1) * (TOAST_H + TOAST_GAP);
        if ((i64)y < (i64)PANEL_H) break;                    // выше экрана не лезем
        fb::drawSoftShadow(x, y, w, TOAST_H, 6, 80, 4);
        fb::fillRoundedRect(x, y, w, TOAST_H, 6, fb::packHex(C_MENU));
        fb::fillRect(x, y, 4, TOAST_H, fb::packHex(g_toast[i].bad ? C_ACCENT : 0x49C24A));
        fb::ClipRect sc = pushClip((i64)x + 14, (i64)y, (i64)(x + w) - 10, (i64)(y + TOAST_H));
        drawText(x + 14, y + 13, g_toast[i].text, C_TEXT, C_MENU, false);
        fb::restoreClip(sc);
    }
}

// ---- регулятор громкости в таскбаре ----
// Значок динамика стоит слева от индикатора раскладки, по клику над ним
// раскрывается узкий оверлей с вертикальным ползунком.
bool g_volOpen = false;                // раскрыт ли оверлей
bool g_volDrag = false;                 // тянем ползунок мышью

constexpr u64 VOL_W = 46, VOL_H = 142;  // оверлей
constexpr u64 VOL_TRACK_TOP = 30;       // отступ дорожки от верха оверлея
constexpr u64 VOL_TRACK_H = 76;         // высота дорожки
constexpr u64 VOL_MUTE_SZ = 22;         // кнопка "без звука" внизу оверлея

// Плашка раскладки: один источник для отрисовки и для позиционирования соседей.
void layoutChipRect(u64& x, u64& y, u64& w, u64& h) {
    u64 clockX = g_w - clockWidth() - 12;
    w = 2 * font::width() + 18;
    h = TASKBAR_H - 18;
    x = clockX - w - 14;
    y = taskY + 9;
}

void volBtnRect(u64& x, u64& y, u64& w, u64& h) {
    u64 lx, ly, lw, lh; layoutChipRect(lx, ly, lw, lh);
    w = 30; h = TASKBAR_H - 18;
    x = lx - w - 10; y = ly;
    (void)lw; (void)lh;
}

void volPopupRect(u64& x, u64& y, u64& w, u64& h) {
    u64 bx, by, bw, bh; volBtnRect(bx, by, bw, bh);
    w = VOL_W; h = VOL_H;
    x = bx + bw / 2 - w / 2;
    if (x + w > g_w - 6) x = g_w - 6 - w;
    y = taskY - h - 8;
    (void)by; (void)bh;
}

// Дорожка ползунка внутри оверлея.
void volTrackRect(u64& x, u64& y, u64& w, u64& h) {
    u64 px, py, pw, ph; volPopupRect(px, py, pw, ph);
    w = 6; h = VOL_TRACK_H;
    x = px + pw / 2 - w / 2; y = py + VOL_TRACK_TOP;
    (void)ph;
}

void volMuteRect(u64& x, u64& y, u64& w, u64& h) {
    u64 px, py, pw, ph; volPopupRect(px, py, pw, ph);
    w = VOL_MUTE_SZ; h = VOL_MUTE_SZ;
    x = px + pw / 2 - w / 2; y = py + ph - h - 10;
}

// Правая дужка окружности радиуса r - "звуковая волна" у динамика.
void soundArc(i64 cx, i64 cy, i64 r, u32 fg) {
    for (i64 dy = -r; dy <= r; ++dy) {
        i64 d2 = r * r - dy * dy;
        if (d2 < 0) continue;
        i64 dx = 0;
        while ((dx + 1) * (dx + 1) <= d2) ++dx;
        if (dx * 2 < r) continue;                     // только правая четверть
        fb::putPixel((u64)(cx + dx), (u64)(cy + dy), fg);
    }
}

// Динамик размером 18x15 с левым верхним углом в (x,y). Корпус и раструб
// собраны из прямоугольников: отдельной иконки в наборе YKI1 нет, а рисовать
// её кодом дешевле, чем гонять весь набор через geniconset.py ради одной штуки.
void drawSpeaker(u64 x, u64 y, u32 fgHex, bool waves) {
    u32 fg = fb::packHex(fgHex);
    i64 cy = (i64)y + 7;
    fb::fillRect(x + 1, (u64)(cy - 2), 4, 5, fg);              // корпус
    for (u64 i = 0; i < 6; ++i) {                              // раструб
        i64 hh = 2 + (i64)i;
        fb::fillRect(x + 5 + i, (u64)(cy - hh), 1, (u64)(hh * 2 + 1), fg);
    }
    if (waves) {
        soundArc((i64)x + 6, cy, 7, fg);
        soundArc((i64)x + 6, cy, 10, fg);
    } else {                                                   // тишина - перечёркиваем
        for (i64 i = 0; i < 7; ++i) {
            fb::putPixel((u64)((i64)x + 11 + i), (u64)(cy - 3 + i), fg);
            fb::putPixel((u64)((i64)x + 11 + i), (u64)(cy + 3 - i), fg);
        }
    }
}

// Оверлей рисуется последним и поверх всего - он всплывает над таскбаром.
void drawVolumePopup() {
    if (!g_volOpen) return;
    u64 px, py, pw, ph; volPopupRect(px, py, pw, ph);
    fb::drawSoftShadow(px, py, pw, ph, 8, 80, 4);
    fb::fillRoundedRect(px, py, pw, ph, 8, fb::packHex(C_MENU));
    fb::fillRect(px, py + ph - 3, pw, 1, fb::packHex(C_ACCENT));

    int vol = audio::volume();
    bool mute = audio::muted();

    // Проценты сверху, по центру.
    {
        u64 digits = vol >= 100 ? 3 : (vol >= 10 ? 2 : 1);
        u64 tw = digits * font::width();
        drawDec(px + pw / 2 - tw / 2, py + 8, (u64)vol, mute ? C_DIM : C_TEXT, C_MENU);
    }

    // Дорожка: пустая часть приглушённая, заполненная - акцентом, снизу вверх.
    u64 tx, ty, tw2, th; volTrackRect(tx, ty, tw2, th);
    fb::fillRoundedRect(tx, ty, tw2, th, 3, fb::packHex(C_DIM));
    u64 fh = th * (u64)vol / 100;
    if (fh) fb::fillRoundedRect(tx, ty + th - fh, tw2, fh, 3, fb::packHex(mute ? C_DIM : C_ACCENT));

    // Ползунок.
    {
        u64 kw = 14;
        i64 kx = (i64)tx + (i64)tw2 / 2 - (i64)kw / 2;
        i64 ky = (i64)(ty + th - fh) - (i64)kw / 2;
        if (ky < (i64)ty - 4) ky = (i64)ty - 4;
        if (ky > (i64)(ty + th) - (i64)kw + 4) ky = (i64)(ty + th) - (i64)kw + 4;
        fb::fillRoundedRect((u64)kx, (u64)ky, kw, kw, 7, fb::packHex(C_TEXT));
    }

    // Кнопка "без звука".
    u64 mx0, my0, mw, mh; volMuteRect(mx0, my0, mw, mh);
    fb::fillRoundedRect(mx0, my0, mw, mh, 5, fb::packHex(mute ? C_ACCENT : C_PANEL));
    drawSpeaker(mx0 + 2, my0 + 4, mute ? 0x1A1000 : C_TEXT, !mute);
}

// Громкость по вертикальной координате внутри дорожки (верх - 100%).
void volSetFromY(i64 my) {
    u64 tx, ty, tw2, th; volTrackRect(tx, ty, tw2, th);
    (void)tx; (void)tw2;
    i64 v = ((i64)(ty + th) - my) * 100 / (i64)th;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    audio::setVolume((int)v);
}

// Клик по регулятору. true - клик поглощён и дальше его разбирать не надо.
bool volumeClick(i64 mx, i64 my) {
    u64 bx, by, bw, bh; volBtnRect(bx, by, bw, bh);
    bool onBtn = mx >= (i64)bx && mx < (i64)(bx + bw) && my >= (i64)by && my < (i64)(by + bh);

    if (g_volOpen) {
        u64 px, py, pw, ph; volPopupRect(px, py, pw, ph);
        if (mx >= (i64)px && mx < (i64)(px + pw) && my >= (i64)py && my < (i64)(py + ph)) {
            u64 mx0, my0, mw, mh; volMuteRect(mx0, my0, mw, mh);
            if (mx >= (i64)mx0 && mx < (i64)(mx0 + mw) && my >= (i64)my0 && my < (i64)(my0 + mh)) {
                audio::setMuted(!audio::muted());
                g_needRedraw = true;
                return true;
            }
            volSetFromY(my);                 // куда ткнули по высоте - такая и громкость
            g_volDrag = true;                // и дальше тянем, пока держим кнопку
            audio::setMuted(false);
            g_needRedraw = true;
            return true;
        }
        if (!onBtn) { g_volOpen = false; g_needRedraw = true; return false; }   // мимо - просто закрыть
    }
    if (onBtn) {
        g_volOpen = !g_volOpen;
        if (g_volOpen) g_menuOpen = false;
        g_needRedraw = true;
        return true;
    }
    return false;
}

// Докуда тянется ряд кнопок окон: до значка громкости.
u64 tbRightLimit() {
    u64 x, y, w, h; volBtnRect(x, y, w, h);
    (void)y; (void)w; (void)h;
    return x - 10;
}
// Квадратные кнопки не только когда окон много, но и когда широкие просто не
// помещаются: на масштабе x2 логический экран узкий, и в ряд их влезает пара.
bool tbSquare() {
    if (g_zn >= TB_SQUARE_FROM) return true;
    return TB_X0 + (u64)g_zn * (TB_W_WIDE + TB_GAP) > tbRightLimit();
}
u64 tbBtnW() { return tbSquare() ? TB_W_SQUARE : TB_W_WIDE; }

void drawTaskbar() {
    fb::fillRect(0, taskY, g_w, TASKBAR_H, fb::packHex(C_TASKBAR));
    fb::fillRect(0, taskY, g_w, 2, fb::packHex(C_ACCENT));

    // Кнопка "Пуск" - логотип вместо надписи.
    {
        u64 sx, sy, sw, sh; startBtnRect(sx, sy, sw, sh);
        u32 chip = startChipColor();
        fb::fillRoundedRect(sx, sy, sw, sh, 4, fb::packHex(chip));
        fs::Node* lg = logoNode();
        if (!lg || !drawYkt(lg, sx + 6, sy + 3, sw - 12, sh - 6, chip, true))
            drawText(sx + 14, sy + 8, "Пуск", C_ACCENT, chip, false);   // нет лого - как раньше
    }

    // Кнопки окон. Когда окон много, подписи убираются и кнопки становятся
    // квадратными - иконки читаются лучше, чем обрубки названий.
    const u64 bw = tbBtnW();
    const bool square = tbSquare();
    for (int i = 0; i < g_zn; ++i) {
        int id = g_zlist[i];
        u64 bx = TB_X0 + (u64)i * (bw + TB_GAP);
        if (bx + bw > tbRightLimit()) break;            // упёрлись в громкость - дальше не рисуем
        u32 col = (id == g_active) ? C_PANEL : C_BTN;
        fb::fillRoundedRect(bx, taskY + 5, bw, TASKBAR_H - 10, 4, fb::packHex(col));
        icon::Id ic = id < APP_COUNT ? appIconId(id) : icon::CODE;
        if (square) {
            icon::blit(ic, bx + (bw - 20) / 2, taskY + (TASKBAR_H - 20) / 2, 20, fb::packHex(0xFFFFFF));
            if (id == g_active)                          // подчёркивание активного
                fb::fillRect(bx + 6, taskY + TASKBAR_H - 8, bw - 12, 2, fb::packHex(C_ACCENT));
            continue;
        }
        icon::blit(ic, bx + 8, taskY + (TASKBAR_H - 16) / 2, 16, fb::packHex(0xFFFFFF));
        const char* pre = isProcWin(id) ? "> " : "";
        u64 tx = drawText(bx + 30, taskY + 13, pre, C_ACCENT, col, false);
        char titleBuf[48];
        u64 avail = (tx - bx + 8 < bw) ? (bw - (tx - bx) - 8) : 0;
        int maxCols = (int)(avail / font::width());
        truncateCols(winTitle(id), titleBuf, sizeof(titleBuf), maxCols);
        drawText(tx, taskY + 13, titleBuf, C_TEXT, col, false);
    }

    // Справа: раскладка, затем часы. Раскладка переехала сюда с верхней панели.
    u64 clockX = g_w - clockWidth() - 12;
    drawClockTime(clockX, taskY + 13, C_ACCENT, C_TASKBAR);

    const char* lay = (keyboard::layout() == keyboard::Layout::RU) ? "RU" : "US";
    u64 textW = 2 * font::width();
    u64 flagX, flagY, flagW, flagH; layoutChipRect(flagX, flagY, flagW, flagH);
    fb::fillRoundedRect(flagX, flagY, flagW, flagH, 4, fb::packHex(C_ACCENT));
    drawText(flagX + (flagW - textW) / 2, taskY + 13, lay, 0x1A1000, C_ACCENT, false);

    // Громкость - слева от раскладки. Плашка подсвечивается, пока открыт оверлей.
    {
        u64 vx, vy, vw, vh; volBtnRect(vx, vy, vw, vh);
        u32 chip = g_volOpen ? C_PANEL : C_TASKBAR;
        if (g_volOpen) fb::fillRoundedRect(vx, vy, vw, vh, 4, fb::packHex(chip));
        bool loud = audio::ready() && !audio::muted() && audio::volume() > 0;
        drawSpeaker(vx + 5, vy + 6, loud ? C_TEXT : C_DIM, loud);
    }
}

int  menuTotal()  { return APP_COUNT + program::count(); }
u64  menuRows()   { return ((u64)menuTotal() + MENU_COLS - 1) / MENU_COLS; }
u64  menuHeight() { return MENU_HDR + menuRows() * MENU_CELL_H + MENU_PAD + MENU_FOOTER; }
u64  menuTop()    { return taskY - menuHeight(); }
u64  itemsTop()   { return menuTop() + MENU_HDR; }
u64  menuFooterY(){ return menuTop() + menuHeight() - MENU_FOOTER; }

// Кнопки питания в футере меню: {Выключить, Перезагрузить}. Возвращает прямоугольник.
void powerBtnRect(int i, u64& bx, u64& by, u64& bw, u64& bh) {
    bw = (MENU_W - MENU_PAD * 3) / 2; bh = 34;
    bx = 6 + MENU_PAD + (u64)i * (bw + MENU_PAD);
    by = menuFooterY() + 7;
}

// Цвет иконки приложения (для квадратика в меню).
u32 appIcon(int i) {
    static const u32 c[APP_COUNT] = {
        0x394A63, 0x4A6FD6, 0xE0853A, 0x49C24A, 0x2BB6A8, 0xBE3A2B,
        0xB05BD6, 0xE8B923, 0xD9CBA0, 0xE57AB0, 0x9098A0, 0x00A3A3, 0x3A7BD6, 0xC0392B };
    return (i >= 0 && i < APP_COUNT) ? c[i] : 0x49C24A;
}
// icon::Id совпадает по порядку с App-перечислением (см. icon.hpp) - отдельная
// таблица соответствий не нужна.
icon::Id appIconId(int i) {
    return (i >= 0 && i < APP_COUNT) ? (icon::Id)i : icon::GEAR;
}

void drawStartMenu() {
    if (!g_menuOpen) return;
    u64 mY = menuTop(), mH = menuHeight();
    fb::drawSoftShadow(6, mY, MENU_W, mH, 8, 80, 4);
    fb::fillRoundedRect(6, mY, MENU_W, mH, 8, fb::packHex(C_MENU));
    fb::fillRect(6, mY + MENU_HDR - 2, MENU_W, 1, fb::packHex(C_ACCENT));

    // Шапка меню - это карточка пользователя: аватарка, имя, домашняя папка.
    {
        constexpr u64 AV = 44;
        u64 ax = 6 + MENU_PAD + 4, ay = mY + (MENU_HDR - AV) / 2 - 1;
        drawAvatar(shell::userAvatar(), ax, ay, AV, 0xE4E0D4);
        u64 tx = ax + AV + 14;
        i64 right = (i64)(6 + MENU_W) - 12;
        fb::ClipRect s2 = pushClip((i64)tx, (i64)mY, right, (i64)(mY + MENU_HDR));
        drawText(tx, ay + 4, shell::userName(), C_TEXT, C_MENU, false);
        u64 hx = drawText(tx, ay + 26, "дом: ", C_DIM, C_MENU, false);
        drawText(hx, ay + 26, shell::userHome(), C_DIM, C_MENU, false);
        fb::restoreClip(s2);
    }
    int total = menuTotal();
    for (int i = 0; i < total; ++i) {
        u64 col = (u64)i % MENU_COLS, row = (u64)i / MENU_COLS;
        u64 cx = 6 + MENU_PAD + col * MENU_CELL_W;
        u64 cy = itemsTop() + row * MENU_CELL_H;
        bool isProg = (i >= APP_COUNT);
        u32 ic = isProg ? C_ACCENT : appIcon(i);
        // цветная плашка-подложка + белый векторный глиф поверх
        fb::fillRoundedRect(cx, cy + 5, 18, 18, 4, fb::packHex(ic));
        icon::blit(isProg ? icon::CODE : appIconId(i), cx + 2, cy + 7, 14, fb::packHex(0xFFFFFF));
        const char* nm;
        if (!isProg) nm = kAppName[i];
        else { const program::Prog* p = program::get(i - APP_COUNT); nm = p ? p->name : "?"; }
        char nmBuf[48];
        int maxCols = (int)((MENU_CELL_W - 34) / font::width());
        truncateCols(nm, nmBuf, sizeof(nmBuf), maxCols);
        drawText(cx + 26, cy + 9, nmBuf, C_TEXT, C_MENU, false);
    }
    // Футер: кнопки питания.
    fb::fillRect(6 + MENU_PAD, menuFooterY(), MENU_W - MENU_PAD * 2, 1, fb::packHex(C_ACCENT));
    const char* plbl[2] = { "Выключить", "Перезагрузка" };
    for (int i = 0; i < 2; ++i) {
        u64 bx, by, bw, bh; powerBtnRect(i, bx, by, bw, bh);
        u32 bg = i == 0 ? 0x7A2A22 : C_BTN;
        fb::fillRoundedRect(bx, by, bw, bh, 4, fb::packHex(bg));
        icon::blit(i == 0 ? icon::POWER : icon::REBOOT, bx + 10, by + (bh - 16) / 2, 16, fb::packHex(0xFFFFFF));
        drawText(bx + 32, by + 6, plbl[i], C_TEXT, bg, false);
    }
}

void blitCanvas(int slot);   // определены ниже
void blitScaled(const u32* src, int srcW, int srcH);
void drawProcWindow(int slot);

// ======== Диспетчер задач: живой монитор потоков планировщика ========
// (каталог программ сюда больше не входит - запуск остаётся в меню "Пуск")
int  g_tmSel = 0;
char g_tmMsg[72] = {0};
i64  g_tmBtn[3][4];                  // прямоугольники действий {x,y,w,h}
void openProgram(int progIdx);       // объявлено ниже

// Собрать список: все потоки планировщика (системные + слоты процессов), по id.
int tmBuild(int* ids, int max) {
    int n = 0;
    for (int t = 0; t < sched::threadCount() && n < max; ++t) ids[n++] = t;
    return n;
}
void tmAction(int a);                // применить действие a к выбранному (объявление)

void drawTasks() {
    u64 y = bodyY + 14;
    drawText(bodyX + 16, y, "Диспетчер задач", C_ACCENT, C_BODY, false);
    // Сводка системы.
    u64 sx = drawText(bodyX + 220, y, "потоков: ", C_DIM, C_BODY, false);
    sx = drawDec(sx, y, (u64)sched::threadCount(), C_BODY_TXT, C_BODY);
    sx = drawText(sx + 12, y, "ОЗУ: ", C_DIM, C_BODY, false);
    sx = drawDec(sx, y, (pmm::totalBytes() - pmm::freeBytes()) / (1024 * 1024), C_BODY_TXT, C_BODY);
    sx = drawText(sx, y, "/", C_DIM, C_BODY, false);
    sx = drawDec(sx, y, pmm::totalBytes() / (1024 * 1024), C_BODY_TXT, C_BODY);
    drawText(sx, y, " МиБ", C_DIM, C_BODY, false);
    y += 30;

    int ids[16]; int n = tmBuild(ids, 16);
    if (g_tmSel >= n) g_tmSel = n ? n - 1 : 0;
    if (g_tmSel < 0) g_tmSel = 0;

    u64 colName = bodyX + 36, colState = bodyX + bodyW - 410, colCpu = bodyX + bodyW - 230, colMem = bodyX + bodyW - 140;
    drawText(bodyX + 16, y, "Имя", C_DIM, C_BODY, false);
    drawText(colState, y, "Состояние", C_DIM, C_BODY, false);
    drawText(colCpu, y, "ЦП", C_DIM, C_BODY, false);
    drawText(colMem, y, "Память", C_DIM, C_BODY, false);
    y += 22;

    u64 rowH = 24, listBot = bodyY + bodyH - 92;
    u64 hz = pit::hz() ? pit::hz() : 100;
    for (int i = 0; i < n; ++i) {
        if (y + rowH > listBot) break;
        sched::ThreadInfo info;
        if (!sched::info(ids[i], &info)) continue;
        int slot = process::slotOfOwner(info.owner);
        bool running = slot >= 0 && process::slotRunning(slot);

        const char* name; const char* state; u32 dot; u64 memBytes = 0; bool hasMem = false;
        if (running) {
            name = process::slotName(slot); state = "выполняется"; dot = 0x49C24A;
            memBytes = ((process::slotSize(slot) + 4095) / 4096 + 16 + 8) * 4096; hasMem = true;
        } else if (slot >= 0) {
            name = info.name[0] ? info.name : "слот"; state = "простой"; dot = 0x9098A0;
        } else {
            name = info.name[0] ? info.name : "поток"; state = "система"; dot = 0x4A6FD6;
        }

        bool sel = (i == g_tmSel);
        u32 bg = sel ? 0xD9CFB6 : ((i & 1) ? 0xEDE8DA : C_BODY);
        fb::fillRect(bodyX + 10, y - 2, bodyW - 20, rowH, fb::packHex(bg));
        if (sel) fb::fillRect(bodyX + 10, y - 2, 3, rowH, fb::packHex(C_ACCENT));
        fb::fillRect(bodyX + 18, y + 6, 8, 8, fb::packHex(dot));
        drawText(colName, y, name, C_BODY_TXT, bg, false);
        drawText(colState, y, state, C_DIM, bg, false);

        u64 secTenths = info.ticks * 10 / hz;
        u64 cx = drawDec(colCpu, y, secTenths / 10, C_BODY_TXT, bg);
        cx = drawText(cx, y, ".", C_DIM, bg, false);
        cx = drawDec(cx, y, secTenths % 10, C_BODY_TXT, bg);
        drawText(cx, y, "с", C_DIM, bg, false);

        if (hasMem) {
            u64 mx = drawDec(colMem, y, memBytes / 1024, C_BODY_TXT, bg);
            drawText(mx, y, " КиБ", C_DIM, bg, false);
        } else {
            drawText(colMem, y, "-", C_DIM, bg, false);
        }
        y += rowH;
    }
    if (n == 0) drawText(bodyX + 36, y, "нет потоков", C_DIM, C_BODY, false);

    // Панель действий (только для строк с реально запущенным процессом).
    u64 ay = bodyY + bodyH - 60;
    if (g_tmMsg[0]) drawText(bodyX + 16, ay - 22, g_tmMsg, C_ACCENT, C_BODY, false);
    static const char* albl[3] = { "Убить", "Помехи", "Хаос" };
    static const u32   acol[3] = { 0xC0392B, 0xB07A1E, 0x8E44AD };
    i64 bx = (i64)bodyX + 16;
    for (int a = 0; a < 3; ++a) {
        i64 w = (i64)mbCellW(albl[a]) + 8;
        fb::fillRoundedRect((u64)bx, ay, (u64)w, 30, 4, fb::packHex(acol[a]));
        drawText((u64)bx + 14, ay + 8, albl[a], 0xFFFFFF, acol[a], false);
        g_tmBtn[a][0] = bx; g_tmBtn[a][1] = (i64)ay; g_tmBtn[a][2] = w; g_tmBtn[a][3] = 30;
        bx += w + 8;
    }
    drawText(bodyX + 16, ay + 34, "клавиши: Del/K - убить · P - помехи · X - хаос · стрелки - выбор", C_DIM, C_BODY, false);
}

// ======== Окно "Разум": языковая модель ========
//
// Всё тяжёлое делает ai::service в своём потоке ядра, здесь только рисование и
// клики. Поэтому окно живое и во время разбора модели, и пока идёт ответ:
// текст ленты и процент дочитываются из службы на каждой перерисовке.
namespace {

constexpr int RZ_INPUT_CAP = 512;
constexpr i64 RZ_SIDE_W = 210;      // колонка со списком чатов

char g_rzInput[RZ_INPUT_CAP] = "";
int  g_rzLen = 0, g_rzCur = 0;
int  g_rzScroll = 0;                // прокрутка ленты вверх, в строках
char g_rzPending[RZ_INPUT_CAP] = "";  // вопрос, ждущий окончания загрузки

enum {
    RZ_NONE = 0, RZ_LOAD, RZ_UNLOAD, RZ_STOP, RZ_NEW, RZ_DEL, RZ_SEND,
    RZ_TEMP_DN, RZ_TEMP_UP, RZ_TOK_DN, RZ_TOK_UP,
    RZ_CHAT0 = 100,
};

struct RzBtn { i64 x, y, w, h; int act; };
constexpr int RZ_BTN_MAX = 32;
RzBtn g_rzBtn[RZ_BTN_MAX];
int   g_rzNBtn = 0;

void rzReg(i64 x, i64 y, i64 w, i64 h, int act) {
    if (g_rzNBtn < RZ_BTN_MAX) g_rzBtn[g_rzNBtn++] = { x, y, w, h, act };
}

// Кнопка с подписью; ширина растёт под текст, как у drawBtn в Настройках.
i64 rzBtn(i64 x, i64 y, const char* label, int act, u32 bg, bool enabled) {
    i64 w = (i64)strCols(label) * (i64)font::width() + 20;
    fb::fillRoundedRect((u64)x, (u64)y, (u64)w, 28, 4, fb::packHex(enabled ? bg : 0x9A9384));
    drawText((u64)x + 10, (u64)y + 4, label, C_TEXT, enabled ? bg : 0x9A9384, false);
    if (enabled) rzReg(x, y, w, 28, act);
    return x + w + 8;
}

// Нарисовать n байт строки (у строки ввода нет завершающего нуля посередине).
void rzText(u64 x, u64 y, const char* s, int len, u32 fg, u32 bg) {
    char tmp[RZ_INPUT_CAP + 1];
    int n = len > RZ_INPUT_CAP ? RZ_INPUT_CAP : (len < 0 ? 0 : len);
    for (int i = 0; i < n; ++i) tmp[i] = s[i];
    tmp[n] = 0;
    drawText(x, y, tmp, fg, bg, false);
}

// Подпись, обрезанная по ширине - но не посреди символа UTF-8.
void rzTextClip(u64 x, u64 y, u64 maxW, const char* s, u32 fg, u32 bg) {
    const u64 cols = maxW / font::width();
    char tmp[128];
    u64 n = 0, c = 0;
    while (s[n] && c < cols && n + 4 < sizeof(tmp)) {
        u32 cp;
        int adv = font::decodeUtf8(s + n, cp);
        for (int k = 0; k < adv; ++k) tmp[n + k] = s[n + k];
        n += (u64)adv;
        ++c;
    }
    tmp[n] = 0;
    drawText(x, y, tmp, fg, bg, false);
}

void rzDrawNum(u64 x, u64 y, u64 whole, u64 frac, u32 fg, u32 bg) {
    u64 nx = drawDec(x, y, whole, fg, bg);
    nx = drawText(nx, y, ",", fg, bg, false);
    drawDec(nx, y, frac, fg, bg);
}

const char* rzStateText() {
    switch (ai::service::state()) {
        case ai::service::ST_ABSENT:   return "модели нет в образе";
        case ai::service::ST_UNLOADED: return "выгружена";
        case ai::service::ST_LOADING:  return "загрузка";
        case ai::service::ST_BUSY:     return "думает";
        default:                       return "готова";
    }
}

void drawRazum() {
    using namespace yvak::ai;
    g_rzNBtn = 0;
    const service::State st = service::state();
    const bool ready = (st == service::ST_READY);
    const bool busy  = (st == service::ST_BUSY);

    // ---- шапка ----
    u64 y = bodyY + 12;
    u64 hx = drawText(bodyX + 14, y, "Разум", C_ACCENT, C_BODY, false);
    hx = drawText(hx + 10, y, rzStateText(), C_DIM, C_BODY, false);
    if (service::weightBytes()) {
        hx = drawText(hx + 10, y, "·  веса ", C_DIM, C_BODY, false);
        hx = drawDec(hx, y, service::weightBytes() / 1048576, C_BODY_TXT, C_BODY);
        hx = drawText(hx, y, " МБ", C_DIM, C_BODY, false);
    }
    if (ready || busy) {
        hx = drawText(hx + 10, y, "·  память ", C_DIM, C_BODY, false);
        hx = drawDec(hx, y, service::runtimeBytes() / 1048576, C_BODY_TXT, C_BODY);
        drawText(hx, y, " МБ", C_DIM, C_BODY, false);
    }

    i64 bx = (i64)bodyX + 14;
    y += 26;
    if (st == service::ST_UNLOADED) bx = rzBtn(bx, (i64)y, "Загрузить", RZ_LOAD, C_ACCENT, true);
    else if (ready)                 bx = rzBtn(bx, (i64)y, "Выгрузить", RZ_UNLOAD, C_PANEL, true);
    else                            bx = rzBtn(bx, (i64)y, "Загрузить", RZ_LOAD, C_PANEL, false);
    bx = rzBtn(bx, (i64)y, "Стоп", RZ_STOP, 0xC0392B, busy);
    bx = rzBtn(bx, (i64)y, "Новый чат", RZ_NEW, C_PANEL, !busy && st != service::ST_LOADING);
    bx = rzBtn(bx, (i64)y, "Удалить чат", RZ_DEL, C_PANEL, !busy && st != service::ST_LOADING);
    y += 36;

    // ---- полоса загрузки ----
    if (st == service::ST_LOADING) {
        const u64 w = bodyW - 28;
        fb::fillRoundedRect(bodyX + 14, y, w, 18, 4, fb::packHex(0xCFC7B4));
        const u64 fill = w * (u64)service::progressPercent() / 100;
        if (fill) fb::fillRoundedRect(bodyX + 14, y, fill, 18, 4, fb::packHex(C_ACCENT));
        u64 px = drawDec(bodyX + 20, y + 1, (u64)service::progressPercent(), C_TEXT, C_ACCENT);
        px = drawText(px, y + 1, "%  ", C_TEXT, C_ACCENT, false);
        drawText(px, y + 1, service::progressPhase(), C_BODY_TXT, C_BODY, false);
        y += 26;
    } else if (service::error()[0] && st == service::ST_UNLOADED) {
        drawText(bodyX + 14, y, service::error(), 0xC0392B, C_BODY, false);
        y += 24;
    }

    const u64 listTop = y;
    const u64 footH = 30;
    const u64 inputH = 30;
    const u64 areaBot = bodyY + bodyH - footH - 10;

    // ---- колонка чатов ----
    drawText(bodyX + 14, listTop, "Чаты", C_DIM, C_BODY, false);
    u64 cy = listTop + 22;
    for (int i = 0; i < service::MAX_CHATS; ++i) {
        const char* t = service::chatTitle(i);
        if (!t[0]) continue;
        const bool sel = (i == service::currentChat());
        const u32 bg = sel ? 0xD9CFB6 : C_BODY;
        fb::fillRect(bodyX + 10, cy - 3, (u64)RZ_SIDE_W - 16, 26, fb::packHex(bg));
        if (sel) fb::fillRect(bodyX + 10, cy - 3, 3, 26, fb::packHex(C_ACCENT));
        // Помнит ли модель этот разговор: после перезагрузки текст есть, а
        // снимка кэша нет, и продолжать беседу она будет с чистой памятью.
        const u32 dot = service::chatRemembered(i) ? 0x49C24A : 0x9098A0;
        fb::fillRect(bodyX + 18, cy + 6, 7, 7, fb::packHex(dot));
        rzTextClip(bodyX + 32, cy, (u64)RZ_SIDE_W - 42, t, sel ? C_BODY_TXT : C_DIM, bg);
        rzReg((i64)bodyX + 10, (i64)cy - 3, RZ_SIDE_W - 16, 26, RZ_CHAT0 + i);
        cy += 28;
    }

    // Разделитель.
    fb::fillRect(bodyX + (u64)RZ_SIDE_W, listTop, 1, areaBot - listTop, fb::packHex(0xCFC7B4));

    // ---- лента переписки ----
    const u64 tx = bodyX + (u64)RZ_SIDE_W + 12;
    const u64 tw = bodyW - (u64)RZ_SIDE_W - 26;
    const u64 th = areaBot - listTop - inputH - 8;
    const char* text = service::transcript();
    const int tlen = (int)service::transcriptLen();
    if (tlen == 0) {
        const char* hint = (st == service::ST_ABSENT)
            ? "Модели нет в образе. Положите файл в models/model.ykm и пересоберите систему."
            : (st == service::ST_UNLOADED
                ? "Нажмите \"Загрузить\", либо просто напишите вопрос - загрузка начнётся сама."
                : "Напишите вопрос внизу и нажмите Enter.");
        drawTextWrap(tx, listTop + 4, tw, hint, C_DIM, C_BODY, 22);
    } else {
        // caretPos = конец текста: лента сама держится низа, пока не прокрутили.
        drawWrapped(tx, listTop, tw, th, text, tlen, C_BODY_TXT, C_BODY, tlen, g_rzScroll);
    }

    // ---- строка ввода ----
    const u64 iy = areaBot - inputH;
    const bool canSend = (st != service::ST_ABSENT && st != service::ST_LOADING && !busy);
    // Ширину кнопки считаем ПЕРВОЙ и отдаём полю ввода остаток: если задать
    // ширину поля числом на глаз, кнопка вылезает за край окна.
    const i64 sendW = (i64)strCols("Спросить") * (i64)font::width() + 20;
    const u64 inputW = (u64)sendW + 12 < tw ? tw - (u64)sendW - 12 : tw / 2;
    fb::fillRoundedRect(tx, iy, inputW, inputH, 4, fb::packHex(canSend ? 0xFFFFFF : 0xE6E1D4));
    const u64 cols = (inputW - 16) / font::width();
    int from = 0;
    if ((u64)g_rzCur > cols) from = g_rzCur - (int)cols;
    rzText(tx + 8, iy + 6, g_rzInput + from, g_rzLen - from, C_BODY_TXT,
           canSend ? 0xFFFFFF : 0xE6E1D4);
    if (canSend && g_active == APP_RAZUM) {
        const u64 cx = tx + 8 + (u64)(g_rzCur - from) * font::width();
        fb::fillRect(cx, iy + 5, 2, font::height(), fb::packHex(C_ACCENT));
    }
    rzBtn((i64)(tx + inputW + 4), (i64)iy + 1, "Спросить", RZ_SEND, C_ACCENT, canSend && g_rzLen > 0);

    // ---- подвал: параметры и цифры ----
    const u64 fy = bodyY + bodyH - footH + 2;
    u64 fx = drawText(bodyX + 14, fy, "темп.", C_DIM, C_BODY, false) + 6;
    fb::fillRoundedRect(fx, fy - 3, 22, 24, 3, fb::packHex(C_PANEL));
    drawText(fx + 8, fy, "-", C_TEXT, C_PANEL, false);
    rzReg((i64)fx, (i64)fy - 3, 22, 24, RZ_TEMP_DN);
    fx += 26;
    // Температура целыми десятыми: во float здесь нельзя, gui.cpp без SSE.
    const u64 t10 = service::temperatureTenths();
    rzDrawNum(fx, fy, t10 / 10, t10 % 10, C_BODY_TXT, C_BODY);
    fx += 3 * font::width() + 8;
    fb::fillRoundedRect(fx, fy - 3, 22, 24, 3, fb::packHex(C_PANEL));
    drawText(fx + 8, fy, "+", C_TEXT, C_PANEL, false);
    rzReg((i64)fx, (i64)fy - 3, 22, 24, RZ_TEMP_UP);
    fx += 34;

    fx = drawText(fx, fy, "длина", C_DIM, C_BODY, false) + 6;
    fb::fillRoundedRect(fx, fy - 3, 22, 24, 3, fb::packHex(C_PANEL));
    drawText(fx + 8, fy, "-", C_TEXT, C_PANEL, false);
    rzReg((i64)fx, (i64)fy - 3, 22, 24, RZ_TOK_DN);
    fx += 26;
    fx = drawDec(fx, fy, service::maxTokens(), C_BODY_TXT, C_BODY) + 8;
    fb::fillRoundedRect(fx, fy - 3, 22, 24, 3, fb::packHex(C_PANEL));
    drawText(fx + 8, fy, "+", C_TEXT, C_PANEL, false);
    rzReg((i64)fx, (i64)fy - 3, 22, 24, RZ_TOK_UP);
    fx += 34;

    if (ready || busy) {
        fx = drawText(fx, fy, "контекст ", C_DIM, C_BODY, false);
        fx = drawDec(fx, fy, service::ctxUsed(), C_BODY_TXT, C_BODY);
        fx = drawText(fx, fy, "/", C_DIM, C_BODY, false);
        fx = drawDec(fx, fy, service::ctxSize(), C_BODY_TXT, C_BODY);
        if (service::msPerToken()) {
            fx = drawText(fx + 12, fy, "", C_DIM, C_BODY, false);
            fx = drawDec(fx, fy, service::msPerToken(), C_BODY_TXT, C_BODY);
            drawText(fx, fy, " мс/токен", C_DIM, C_BODY, false);
        }
    }
}

// Отправить то, что набрано. Модель не загружена - запускаем загрузку и
// откладываем вопрос: пользователю не должно быть дела до порядка действий.
void rzSend() {
    using namespace yvak::ai;
    if (g_rzLen <= 0) return;
    g_rzInput[g_rzLen] = 0;
    if (service::state() == service::ST_UNLOADED) {
        sCopy(g_rzPending, g_rzInput, RZ_INPUT_CAP);
        service::requestLoad();
    } else if (!service::ask(g_rzInput)) {
        return;
    }
    g_rzLen = 0; g_rzCur = 0; g_rzInput[0] = 0;
    g_rzScroll = 0;
    g_needRedraw = true;
}

void rzAction(int a) {
    using namespace yvak::ai;
    if (a >= RZ_CHAT0) { service::selectChat(a - RZ_CHAT0); g_rzScroll = 0; g_needRedraw = true; return; }
    switch (a) {
        case RZ_LOAD:   service::requestLoad(); break;
        case RZ_UNLOAD: service::requestUnload(); break;
        case RZ_STOP:   service::stop(); break;
        case RZ_NEW:    service::newChat(); g_rzScroll = 0; break;
        case RZ_DEL:    service::deleteChat(service::currentChat()); g_rzScroll = 0; break;
        case RZ_SEND:   rzSend(); break;
        case RZ_TEMP_DN: {
            const u32 t = service::temperatureTenths();
            if (t > 0) service::setTemperatureTenths(t - 1);
            break;
        }
        case RZ_TEMP_UP: service::setTemperatureTenths(service::temperatureTenths() + 1); break;
        case RZ_TOK_DN:  service::setMaxTokens(service::maxTokens() - 16); break;
        case RZ_TOK_UP:  service::setMaxTokens(service::maxTokens() + 16); break;
    }
    g_needRedraw = true;
}

void razumClick(i64 mx, i64 my) {
    for (int i = 0; i < g_rzNBtn; ++i) {
        const RzBtn& b = g_rzBtn[i];
        if (mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h) {
            audio::play(audio::SND_CLICK);
            rzAction(b.act);
            return;
        }
    }
}

void razumKey(u32 cp) {
    using namespace yvak::keyboard;
    if (cp == '\n') { rzSend(); return; }
    if (cp == KEY_PGUP)   { g_rzScroll += 4; g_needRedraw = true; return; }
    if (cp == KEY_PGDN)   { g_rzScroll -= 4; if (g_rzScroll < 0) g_rzScroll = 0; g_needRedraw = true; return; }
    editKey(g_rzInput, g_rzLen, g_rzCur, cp, RZ_INPUT_CAP);
    g_needRedraw = true;
}

// Дёргается каждый оборот главного цикла. Две задачи.
//
// Первая: отложенный вопрос уходит в работу, как только модель готова - тому,
// кто просто написал текст при выгруженной модели, знать про порядок действий
// незачем.
//
// Вторая, и она важнее: попросить перерисовку, когда у службы что-то
// изменилось. Раньше окно перерисовывалось, пока модель "живая" (грузится или
// считает), и из-за этого застывало ровно в тот момент, когда загрузка
// заканчивалась: условие переставало выполняться, а последний кадр так и
// оставался с надписью "загрузка, 0%". Следим за самим изменением.
void razumTick() {
    using namespace yvak::ai;
    if (g_rzPending[0] && service::state() == service::ST_READY) {
        if (service::ask(g_rzPending)) g_rzPending[0] = 0;
    }
    if (!g_open[APP_RAZUM]) return;

    static int lastState = -1, lastPct = -1;
    static u32 lastLen = 0xFFFFFFFFu;
    static int lastChat = -1;
    const int st = (int)service::state();
    const int pct = service::progressPercent();
    const u32 len = service::transcriptLen();
    const int ch = service::currentChat();
    if (st != lastState || pct != lastPct || len != lastLen || ch != lastChat) {
        lastState = st; lastPct = pct; lastLen = len; lastChat = ch;
        g_needRedraw = true;
    }
}

} // namespace

void drawContentBody() {
    fb::fillRect(bodyX, bodyY, bodyW, bodyH, fb::packHex(C_BODY));
    if (g_active < 0) {
        drawText(bodyX + 16, bodyY + 16, "Нажмите \"Пуск\", чтобы открыть приложение.",
                 C_BODY_TXT, C_BODY, false);
        return;
    }
    if (isProcWin(g_active)) { drawProcWindow(procOf(g_active)); return; }
    switch (g_active) {
    case APP_TERMINAL:
        console::init(bodyX + 8, bodyY + 8, bodyW - 16, bodyH - 16, C_BODY_TXT, C_BODY);
        shell::render();
        break;
    case APP_USBDBG: {
        drawText(bodyX + 12, bodyY + 10, "USB - отладка xHCI", C_ACCENT, C_BODY, false);
        u64 sx = drawText(bodyX + 12, bodyY + 36, "Статус: ", C_BODY_TXT, C_BODY, false);
        u64 ly = bodyY + 66;
        if (xhci::devices() == 0) {
            drawText(sx, bodyY + 36, "идёт скан портов...", C_ACCENT, C_BODY, false);
        } else {
            sx = drawText(sx, bodyY + 36, "устройств: ", C_BODY_TXT, C_BODY, false);
            sx = drawDec(sx, bodyY + 36, (u64)xhci::devices(), C_ACCENT, C_BODY);
            sx = drawText(sx, bodyY + 36, "  отчётов: ", C_BODY_TXT, C_BODY, false);
            sx = drawDec(sx, bodyY + 36, (u64)xhci::reports(), C_ACCENT, C_BODY);
            sx = drawText(sx, bodyY + 36, "  событий: ", C_BODY_TXT, C_BODY, false);
            drawDec(sx, bodyY + 36, (u64)xhci::anyEvents(), C_ACCENT, C_BODY);

            // Живая диагностика: гистограмма событий + состояние эндпойнтов + байты отчётов.
            u64 lx = drawText(bodyX + 12, bodyY + 56, "глЦ:", C_BODY_TXT, C_BODY, false);
            lx = drawDec(lx, bodyY + 56, (u64)xhci::mainXfer(), C_ACCENT, C_BODY);
            lx = drawText(lx, bodyY + 56, " трансф:", C_BODY_TXT, C_BODY, false);
            lx = drawDec(lx, bodyY + 56, (u64)xhci::evType(32), C_ACCENT, C_BODY);
            lx = drawText(lx, bodyY + 56, " порт:", C_BODY_TXT, C_BODY, false);
            lx = drawDec(lx, bodyY + 56, (u64)xhci::evType(34), C_ACCENT, C_BODY);
            lx = drawText(lx, bodyY + 56, " ком:", C_BODY_TXT, C_BODY, false);
            lx = drawDec(lx, bodyY + 56, (u64)xhci::evType(33), C_ACCENT, C_BODY);
            lx = drawText(lx, bodyY + 56, " CC:", C_BODY_TXT, C_BODY, false);
            lx = drawDec(lx, bodyY + 56, (u64)(xhci::lastCC() < 0 ? 999 : xhci::lastCC()), C_ACCENT, C_BODY);
            lx = drawText(lx, bodyY + 56, " неуч:", C_BODY_TXT, C_BODY, false);
            drawDec(lx, bodyY + 56, (u64)xhci::unmatched(), C_ACCENT, C_BODY);

            ly = bodyY + 80;
            for (int i = 0; i < xhci::devices() && i < 4; ++i) {
                u64 dx = drawText(bodyX + 12, ly, "у", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)i, C_BODY_TXT, C_BODY);
                const char* lbl = !xhci::devInput(i) ? " проч" : (xhci::deviceType(i) == 2 ? " мышь" : " клав");
                dx = drawText(dx, ly, lbl, C_BODY_TXT, C_BODY, false);
                dx = drawText(dx, ly, " к", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)xhci::devHc(i), C_ACCENT, C_BODY);
                dx = drawText(dx, ly, " сл", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)xhci::devSlot(i), C_ACCENT, C_BODY);
                dx = drawText(dx, ly, " dci", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)xhci::devDci(i), C_ACCENT, C_BODY);
                dx = drawText(dx, ly, " сост", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)xhci::devEpState(i), C_ACCENT, C_BODY);
                dx = drawText(dx, ly, " отч", C_BODY_TXT, C_BODY, false);
                dx = drawDec(dx, ly, (u64)xhci::devReports(i), C_ACCENT, C_BODY);
                dx = drawText(dx, ly, " [", C_BODY_TXT, C_BODY, false);
                int n = xhci::devReportLen(i); if (n > 8) n = 8;
                for (int b = 0; b < n; ++b) {
                    dx = drawDec(dx, ly, (u64)xhci::devReportByte(i, b), C_ACCENT, C_BODY);
                    dx = drawText(dx, ly, " ", C_BODY_TXT, C_BODY, false);
                }
                drawText(dx, ly, "]", C_BODY_TXT, C_BODY, false);
                ly += 20;
            }
            ly += 6;
        }
        drawLog(bodyX + 12, ly, xhci::dbgText(), C_BODY_TXT, C_BODY,
                (bodyH > (ly - bodyY + 20)) ? (bodyH - (ly - bodyY + 20)) / 20 : 1, 20);
        break;
    }
    case APP_FILES: {
        if (!g_fmDir) g_fmDir = fs::root();
        char path[160]; fs::pathOf(g_fmDir, path, sizeof(path));
        // Шапка с путём.
        fb::fillRect(bodyX, bodyY, bodyW, 32, fb::packHex(C_PANEL));
        fb::fillRect(bodyX + 12, bodyY + 9, 16, 13, fb::packHex(0xE8B923));   // значок папки
        fb::fillRect(bodyX + 12, bodyY + 7, 8, 3, fb::packHex(0xE8B923));
        {
            fb::ClipRect s = pushClip((i64)(bodyX + 36), (i64)bodyY, (i64)(bodyX + bodyW) - 230, (i64)(bodyY + 32));
            u64 hx = drawText(bodyX + 36, bodyY + 9, "Путь: ", C_ACCENT, C_PANEL, false);
            drawText(hx, bodyY + 9, path, C_TEXT, C_PANEL, false);
            fb::restoreClip(s);
        }
        {   // счётчик папок/файлов - в правом краю шапки
            int nd = 0, nf = 0;
            for (fs::Node* c = g_fmDir->firstChild; c; c = c->nextSibling) { if (c->isDir) ++nd; else ++nf; }
            u64 cxp = bodyX + bodyW - 210;
            cxp = drawDec(cxp, bodyY + 9, (u64)nd, C_TEXT, C_PANEL);
            cxp = drawText(cxp, bodyY + 9, " пап · ", C_DIM, C_PANEL, false);
            cxp = drawDec(cxp, bodyY + 9, (u64)nf, C_TEXT, C_PANEL);
            drawText(cxp, bodyY + 9, " файл", C_DIM, C_PANEL, false);
        }

        // Меню-бар вместо ряда кнопок.
        u64 mbTop = drawMenuBar(APP_FILES);
        // Статус + буфер обмена + индикатор вида.
        u64 sx = drawText(bodyX + 16, mbTop + 6, g_fmMsg[0] ? g_fmMsg : "", C_DIM, C_BODY, false);
        if (g_clip) {
            sx = drawText(sx + 20, mbTop + 6, "буфер: ", C_ACCENT, C_BODY, false);
            sx = drawText(sx, mbTop + 6, g_clip->name, C_BODY_TXT, C_BODY, false);
        }
        drawText(bodyX + bodyW - 110, mbTop + 6, g_fmGrid ? "вид: сетка" : "вид: список", C_ACCENT, C_BODY, false);

        // Перечисление элементов: ".." (если есть родитель) + потомки. Раскладка - список или сетка.
        u64 top = fmListTop();
        u64 cols = g_fmGrid ? ((bodyW - 16) / FM_TILE_W) : 1; if (cols < 1) cols = 1;
        int idx = 0;
        bool hasUp = g_fmDir->parent != nullptr;
        auto drawItem = [&](fs::Node* c, bool isUp) {
            bool sel = (!isUp && c == g_fmSel);
            if (g_fmGrid) {
                u64 tx = bodyX + 8 + (u64)(idx % (int)cols) * FM_TILE_W;
                u64 ty = top + (u64)(idx / (int)cols) * FM_TILE_H;
                if (ty + FM_TILE_H > bodyY + bodyH) return false;
                u32 bg = sel ? 0xD9CFB6 : C_BODY;
                fb::fillRect(tx, ty, FM_TILE_W - 6, FM_TILE_H - 6, fb::packHex(bg));
                if (sel) fb::fillRect(tx, ty, FM_TILE_W - 6, 2, fb::packHex(C_ACCENT));
                fmIcon(tx + FM_TILE_W/2 - 24, ty + 8, 40, c, isUp);
                const char* nm = isUp ? ".." : c->name;
                int cols2 = (FM_TILE_W - 12) / (int)font::width();
                char tmp[48]; int k = 0, ncols = 0;                    // обрезка по границам UTF-8
                for (const char* p = nm; *p && ncols < cols2 && k < 46; ++ncols) { int cl = u8Len((unsigned char)*p); for (int b = 0; b < cl && *p; ++b) tmp[k++] = *p++; }
                tmp[k] = 0;
                u64 nx = tx + (FM_TILE_W - 6 - (u64)ncols * font::width()) / 2;
                drawText(nx, ty + 56, tmp, isUp ? C_ACCENT : C_BODY_TXT, bg, false);
            } else {
                u64 y = top + (u64)idx * FM_ROW_H;
                if (y - 2 + FM_ROW_H > bodyY + bodyH) return false;
                u32 bg = sel ? 0xD9CFB6 : ((idx & 1) ? 0xEDE8DA : C_BODY);
                fb::fillRect(bodyX + 8, y - 2, bodyW - 16, FM_ROW_H, fb::packHex(bg));
                if (sel) fb::fillRect(bodyX + 8, y - 2, 3, FM_ROW_H, fb::packHex(C_ACCENT));
                fmIcon(bodyX + 16, y, 14, c, isUp);
                drawText(bodyX + 40, y, isUp ? ".. (на уровень выше)" : c->name, isUp ? C_ACCENT : C_BODY_TXT, bg, false);
                if (!isUp && c && !c->isDir) { u64 rx = bodyX + bodyW - 96; rx = drawDec(rx, y, c->size, C_DIM, bg); drawText(rx, y, " б", C_DIM, bg, false); }
            }
            ++idx; return true;
        };
        if (hasUp) drawItem(nullptr, true);
        fs::Node* items[FM_MAX_ITEMS];
        int ni = fmChildren(g_fmDir, items, FM_MAX_ITEMS);
        for (int k = 0; k < ni; ++k) if (!drawItem(items[k], false)) break;
        drawMenuDrop(APP_FILES);
        drawFmPrompt();
        break;
    }
    case APP_VIEWER: {
        drawText(bodyX + 16, bodyY + 12, "Просмотр картинки", C_ACCENT, C_BODY, false);
        if (!g_viewNode) {
            drawText(bodyX + 16, bodyY + 48, "Откройте картинку (.ыкр или фото .ykt) в 'Файлы'.",
                     C_BODY_TXT, C_BODY, false);
            break;
        }
        drawText(bodyX + 200, bodyY + 12, g_viewNode->name, C_BODY_TXT, C_BODY, false);
        const u8* d = reinterpret_cast<const u8*>(g_viewNode->data);
        bool ykr = d && g_viewNode->size >= 8 && d[0]=='Y' && d[1]=='K' && d[2]=='R' && d[3]=='1';
        bool ykt = d && g_viewNode->size >= 8 && d[0]=='Y' && d[1]=='K' && d[2]=='T' && d[3]=='2';
        if (!ykr && !ykt) {
            drawText(bodyX + 16, bodyY + 48, "Это не картинка ЫвакОС (.ыкр / .ykt).", C_ACCENT, C_BODY, false);
            break;
        }
        int iw = d[4] | (d[5] << 8), ih = d[6] | (d[7] << 8);
        u64 need = ykt ? (8 + (u64)iw * ih * 4) : (8 + (u64)iw * ih);
        if (iw <= 0 || ih <= 0 || iw > 2048 || ih > 2048 || need > g_viewNode->size) {
            drawText(bodyX + 16, bodyY + 48, "Повреждённый файл картинки.", C_ACCENT, C_BODY, false);
            break;
        }
        u64 areaX = bodyX + 16, areaY = bodyY + 44;
        u64 areaW = bodyW - 32, areaH = bodyH - 56;
        if (ykr) {                                  // 16-цветная пиксель-арт картинка
            int sxs = (int)(areaW / iw), sys = (int)(areaH / ih);
            int sc = sxs < sys ? sxs : sys; if (sc < 1) sc = 1; if (sc > 14) sc = 14;
            u64 ox = areaX + (areaW - (u64)iw * sc) / 2, oy = areaY;
            for (int yy = 0; yy < ih; ++yy)
                for (int xx = 0; xx < iw; ++xx) {
                    u8 idx = d[8 + yy * iw + xx]; if (idx > 15) idx = 0;
                    fb::fillRect(ox + (u64)xx * sc, oy + (u64)yy * sc, sc, sc, fb::packHex(PAL[idx]));
                }
        } else {                                     // полноцветное фото (RGBA, с альфой)
            // Вписать с сохранением пропорций (умеет и увеличивать, и уменьшать).
            u64 dw = areaW, dh = (u64)ih * areaW / (u64)iw;
            if (dh > areaH) { dh = areaH; dw = (u64)iw * areaH / (u64)ih; }
            if (dw < 1) dw = 1; if (dh < 1) dh = 1;
            u64 ox = areaX + (areaW - dw) / 2, oy = areaY + (areaH - dh) / 2;
            const u8* px = d + 8;
            for (u64 py = 0; py < dh; ++py) {
                int sy = (int)(py * (u64)ih / dh);
                for (u64 pxd = 0; pxd < dw; ++pxd) {
                    int sx = (int)(pxd * (u64)iw / dw);
                    const u8* s = px + ((u64)sy * iw + sx) * 4;
                    u32 a = s[3];
                    // Прозрачность видна как "шахматка".
                    bool chk = (((ox + pxd) >> 3) ^ ((oy + py) >> 3)) & 1;
                    u32 br = chk ? 0xC8 : 0xF0, bg = chk ? 0xC8 : 0xF0, bb = chk ? 0xC8 : 0xF0;
                    u32 r = (s[0] * a + br * (255 - a)) / 255;
                    u32 g = (s[1] * a + bg * (255 - a)) / 255;
                    u32 b = (s[2] * a + bb * (255 - a)) / 255;
                    fb::putPixel(ox + pxd, oy + py, fb::pack((u8)r, (u8)g, (u8)b));
                }
            }
        }
        break;
    }
    case APP_MONITOR: drawHardware(); break;
    case APP_HELP: {
        u64 y = bodyY + 16;
        drawText(bodyX + 16, y, "Справка ЫвакОС", C_ACCENT, C_BODY, false); y += 30;
        const char* lines[] = {
            "Пуск - открыть приложение; кнопки таскбара - переключение.",
            "Раскладка клавиатуры: Alt+Shift (US / RU).",
            "Мышь: абсолютная (VMMouse), захват окна не нужен.",
            "Окна: заголовок - перетащить, уголок справа-снизу - размер.",
            "",
            "Терминал - команды: help, ls, cd, cat, mkdir, touch, write, append, rm, echo, mem, ps, uptime, run, clear.",
            "",
            "run - запускает программу в кольце 3 (через системные вызовы).",
            "Настройки - тема, масштаб, обои, звук, раскладка, диск.",
        };
        // Длина строк тут больше ширины узкого окна, поэтому переносим по словам,
        // а не обрезаем: справка, у которой не видно половину, бесполезна.
        u64 maxW = bodyW - 32;
        for (auto* s : lines) {
            if (!*s) { y += 22; continue; }
            y = drawTextWrap(bodyX + 16, y, maxW, s, C_BODY_TXT, C_BODY, 22);
        }
        break;
    }
    case APP_ABOUT: {
        u64 y;
        u64 lw = drawYkt(logoNode(), bodyX + 16, bodyY + 14, 340, 110, C_BODY, false);
        if (lw) { y = bodyY + 14 + 110 + 4; }
        else { drawText(bodyX + 16, bodyY + 16, "ЫвакОС", C_ACCENT, C_BODY, false); y = bodyY + 44; }
        u64 maxW = bodyW - 32;
        y = drawTextWrap(bodyX + 16, y, maxW, "Операционная система (c) Ывак Inc.", C_BODY_TXT, C_BODY, 22);
        y = drawTextWrap(bodyX + 16, y, maxW, "\"Сделано в России\"  ·  версия 0.17", C_BODY_TXT, C_BODY, 22);
        y = drawTextWrap(bodyX + 16, y, maxW, "Архитектура: x86-64 (Ryzen 9 5950X), long mode", C_BODY_TXT, C_BODY, 22);
        y = drawTextWrap(bodyX + 16, y, maxW, "Графика, ввод, память, многозадачность, ФС с диском, терминал, кольцо 3, и программы на C в своих окнах.", C_BODY_TXT, C_BODY, 22);
        y += 8;
        y = drawTextWrap(bodyX + 16, y, maxW, "Разработка: Philipbox, при поддержке PhilipboxFC.", C_DIM, C_BODY, 22);
        drawText(bodyX + 16, y, "Слава труду!", C_ACCENT, C_BODY, false);
        break;
    }
    case APP_CLOCK: {
        rtc::DateTime t = rtc::now();
        drawText(bodyX + 24, bodyY + 20, "Часы реального времени", C_ACCENT, C_BODY, false);
        // Крупное время (псевдо-жирное смещением).
        for (int ox = 0; ox < 3; ++ox)
            for (int oy = 0; oy < 2; ++oy)
                drawClockTime(bodyX + 24 + ox, bodyY + 62 + oy, C_BODY_TXT, C_BODY);
        // Дата словами.
        u64 y = bodyY + 108;
        u64 dx = drawText(bodyX + 24, y, "Дата: ", C_ACCENT, C_BODY, false);
        dx = drawDec(dx, y, (u64)t.day, C_BODY_TXT, C_BODY);
        dx = drawText(dx, y, " ", C_BODY_TXT, C_BODY, false);
        dx = drawText(dx, y, rtc::monthName(t.month), C_BODY_TXT, C_BODY, false);
        dx = drawText(dx, y, " ", C_BODY_TXT, C_BODY, false);
        drawDec(dx, y, (u64)t.year, C_BODY_TXT, C_BODY);
        y += 26;
        u64 wx = drawText(bodyX + 24, y, "День недели: ", C_ACCENT, C_BODY, false);
        drawText(wx, y, rtc::weekdayName(t.weekday), C_BODY_TXT, C_BODY, false);
        y += 34;
        u64 ux = drawText(bodyX + 24, y, "Аптайм системы: ", C_DIM, C_BODY, false);
        ux = drawDec(ux, y, pit::ticks() / (pit::hz() ? pit::hz() : 100), C_DIM, C_BODY);
        drawText(ux, y, " с", C_DIM, C_BODY, false);
        break;
    }
    case APP_NOTEPAD: drawNotepad(); break;
    case APP_CHARMAP: drawCharmap(); break;
    case APP_SETTINGS: drawSettings(); break;
    case APP_TASKS: drawTasks(); break;
    case APP_RAZUM: drawRazum(); break;
    case APP_IDE: drawIDE(); break;
    case APP_SCRIPT: {
        if (!g_scrCanvas) { drawText(bodyX + 16, bodyY + 16, "Окно YScript (пусто). Нарисуйте что-нибудь из программы.", C_BODY_TXT, C_BODY, false); break; }
        blitScaled(g_scrCanvas, g_scrW, g_scrH);
    } break;
    }
}

// ======== YScript graphics window (host::win*) ========
void scrPixelRaw(int x, int y, u32 rgb) {
    if (!g_scrCanvas || x < 0 || y < 0 || x >= g_scrW || y >= g_scrH) return;
    g_scrCanvas[y * g_scrW + x] = fb::packHex(rgb);
}

// Растянуть чужой холст (программы кольца 3 или YScript) на ВСЁ тело текущего
// окна. Вся арифметика с отсечением - в fb::blitScaled, чтобы она была одна на
// систему и под тестом: раньше окно, уехавшее за правый край, писало за конец
// строки буфера, и "обрезанный" край честно вылезал слева, строкой ниже.
void blitScaled(const u32* src, int srcW, int srcH) {
    fb::blitScaled((i64)bodyX, (i64)bodyY, (i64)bodyW, (i64)bodyH, src, srcW, srcH);
}

// ======== blit a program/script canvas into the current window body ========
void blitCanvas(int slot) {
    u32* cv = process::canvasOf(slot);
    if (!cv) return;
    g_canvasX = bodyX; g_canvasY = bodyY;
    blitScaled(cv, (int)process::CW, (int)process::CH);
}

void drawProcWindow(int slot) {
    if (process::slotRunning(slot)) {
        blitCanvas(slot);
    } else {
        drawText(bodyX + 16, bodyY + 16,
                 "Программа завершена. Откройте другую из \"Пуск\".",
                 C_BODY_TXT, C_BODY, false);
    }
}

// Нарисовать одно окно: рамка, заголовок (с крестиком) и тело.
// Скруглены только верхние углы (заголовок) - тело красится плоскими
// прямоугольниками содержимым приложения, поэтому низ остаётся прямым.
// Прямоугольники кнопок заголовка (close/maximize/minimize) - ОДНА функция для
// отрисовки И хит-теста, чтобы раскладка никогда не могла разъехаться с кликом.
// showMinMax=false у неизменяемых по размеру окон (шутка) - у неё только close.
struct TitleBtn { u64 x, y, w, h; };
void titleButtonRects(int id, TitleBtn& close, TitleBtn& maxBtn, TitleBtn& minBtn, bool& showMinMax) {
    const Win& w = g_win[id];
    showMinMax = winResizable(id);
    u64 by = (u64)w.y + 3, bh = TITLE_H - 6, bw = 20, gap = 4;
    close  = { (u64)w.x + w.w - bw, by, bw, bh };
    maxBtn = { close.x - bw - gap, by, bw, bh };
    minBtn = { maxBtn.x - bw - gap, by, bw, bh };
}

// ---- значки кнопок заголовка ----
// Рисуются примитивами, а не иконками из набора: их всего три, они крошечные,
// и в облегчённой сборке набора YKI1 в образе нет вовсе.

// Уголок толщиной 2 пикселя: вершина в (cx,cy), концы разведены на r.
// up=true - вершина сверху (раскрыть), up=false - снизу (свернуть).
void chevron(i64 cx, i64 cy, i64 r, bool up, u32 fg) {
    for (i64 i = 0; i <= r; ++i) {
        i64 dy = up ? i : -i;
        for (i64 t = 0; t < 2; ++t) {
            fb::putPixel((u64)(cx - i), (u64)(cy + dy + t), fg);
            fb::putPixel((u64)(cx + i), (u64)(cy + dy + t), fg);
        }
    }
}

// Ромб (контур): окно уже развёрнуто, кнопка вернёт его в прежний размер.
void diamond(i64 cx, i64 cy, i64 r, u32 fg) {
    for (i64 i = 0; i <= r; ++i) {
        i64 a = r - i;
        for (i64 t = 0; t < 2; ++t) {
            fb::putPixel((u64)(cx - i), (u64)(cy - a + t), fg);
            fb::putPixel((u64)(cx + i), (u64)(cy - a + t), fg);
            fb::putPixel((u64)(cx - i), (u64)(cy + a - t), fg);
            fb::putPixel((u64)(cx + i), (u64)(cy + a - t), fg);
        }
    }
}

// Косой крест закрытия.
void crossMark(i64 cx, i64 cy, i64 r, u32 fg) {
    for (i64 i = -r; i <= r; ++i)
        for (i64 t = 0; t < 2; ++t) {
            fb::putPixel((u64)(cx + i), (u64)(cy + i + t), fg);
            fb::putPixel((u64)(cx + i), (u64)(cy - i + t), fg);
        }
}

void drawWindow(int id) {
    Win& w = g_win[id];
    bool focused = (id == g_active);
    u32 titleBg = focused ? C_PANEL : 0x3A4658;
    u32 frameColor = fb::packHex(focused ? C_FRAME : 0x4A5568);
    constexpr u32 kRadius = 8;
    constexpr u8 kTopCorners = 0x3; // TL | TR

    fb::drawSoftShadow((u64)w.x - 2, (u64)w.y - 2, w.w + 4, w.h + 4, kRadius, 70, 4);

    // Всё окно рисуется внутри своей рамки и ни пикселя наружу. Отсюда и
    // корректное поведение на краю экрана: то, что не влезло, просто отрезается.
    fb::ClipRect savedWin = pushClip(w.x - 1, w.y - 1,
                                     w.x + (i64)w.w + 1, w.y + (i64)w.h + 1);

    fb::fillRoundedRect((u64)w.x - 1, (u64)w.y - 1, w.w + 2, w.h + 2, kRadius, frameColor, kTopCorners);
    fb::fillRoundedRect((u64)w.x, (u64)w.y, w.w, TITLE_H, kRadius - 2, fb::packHex(titleBg), kTopCorners);
    {   // заголовок не должен налезать на кнопки управления
        TitleBtn c0, m0, n0; bool smm;
        titleButtonRects(id, c0, m0, n0, smm);
        i64 lim = smm ? (i64)n0.x : (i64)c0.x;
        fb::ClipRect st = pushClip(w.x, w.y, lim - 6, w.y + (i64)TITLE_H);
        drawText((u64)w.x + 10, (u64)w.y + 5, winTitle(id), C_TEXT, titleBg, false);
        fb::restoreClip(st);
    }

    TitleBtn close, maxBtn, minBtn; bool showMinMax;
    titleButtonRects(id, close, maxBtn, minBtn, showMinMax);
    const u32 glyph = fb::packHex(0xFFFFFF);
    fb::fillRoundedRect(close.x, close.y, close.w, close.h, 4, fb::packHex(C_ACCENT));
    crossMark((i64)close.x + (i64)close.w / 2, (i64)close.y + (i64)close.h / 2 - 1, 4, glyph);
    if (showMinMax) {
        u32 btnBg = fb::packHex(0x4A5568);
        // Развернуть - уголок вверх; когда окно уже во весь экран, вместо него ромб.
        fb::fillRoundedRect(maxBtn.x, maxBtn.y, maxBtn.w, maxBtn.h, 4, btnBg);
        i64 mcx = (i64)maxBtn.x + (i64)maxBtn.w / 2, mcy = (i64)maxBtn.y + (i64)maxBtn.h / 2;
        if (w.maximized) diamond(mcx, mcy, 5, glyph);
        else             chevron(mcx, mcy - 2, 4, true, glyph);
        // Свернуть - уголок вниз.
        fb::fillRoundedRect(minBtn.x, minBtn.y, minBtn.w, minBtn.h, 4, btnBg);
        chevron((i64)minBtn.x + (i64)minBtn.w / 2, (i64)minBtn.y + (i64)minBtn.h / 2 + 1, 4, false, glyph);
    }

    useBody(id);
    {   // тело окна - своё отсечение: содержимое приложения не выйдет за него
        fb::ClipRect sb = pushClip((i64)bodyX, (i64)bodyY,
                                   (i64)bodyX + (i64)bodyW, (i64)bodyY + (i64)bodyH);
        if (id == APP_PRANK) {                      // окошко-шутка: рожица ":) хихи"
            fb::fillRect(bodyX, bodyY, bodyW, bodyH, fb::packHex(0xF6E58D));
            drawText(bodyX + 10, bodyY + 10, ":)  хи-хи", 0xB03030, 0xF6E58D, false);
            drawText(bodyX + 10, bodyY + 28, "поймай меня!", 0x7A5A20, 0xF6E58D, false);
        } else {
            int save = g_active; g_active = id;     // drawContentBody рисует по g_active
            drawContentBody();
            g_active = save;
        }
        fb::restoreClip(sb);
    }

    // Уголок изменения размера (справа-снизу).
    if (winResizable(id)) {
        u64 gx = (u64)w.x + w.w - RESIZE_GRIP, gy = (u64)w.y + w.h - RESIZE_GRIP;
        u32 gc = fb::packHex(focused ? C_FRAME : 0x6A7585);
        for (u64 i = 2; i < RESIZE_GRIP; i += 4)
            for (u64 k = 0; k <= i; ++k) fb::putPixel(gx + RESIZE_GRIP - 1 - k, gy + RESIZE_GRIP - 1 - (i - k), gc);
    }

    fb::restoreClip(savedWin);
}

// Логотип на рабочем столе: фото-файл logo.ykt (труколор с альфой), если он есть.
// Кладётся как Limine-модуль (см. images/ + Makefile). Рисуется по центру.
void drawLogo(u64 cx, u64& cyText) {
    fs::Node* n = fs::find(fs::root(), "logo.ykt");
    if (!n) n = fs::find(fs::root(), "лого.ykt");
    const u8* d = n ? reinterpret_cast<const u8*>(n->data) : nullptr;
    if (!d || n->size < 8 || d[0]!='Y' || d[1]!='K' || d[2]!='T' || d[3]!='2') return;
    int iw = d[4] | (d[5] << 8), ih = d[6] | (d[7] << 8);
    if (iw <= 0 || ih <= 0 || iw > 2048 || ih > 2048 ||
        (u64)(8 + (u64)iw * ih * 4) > n->size) return;
    u64 boxW = 360, boxH = 200;                     // вписываем в рамку (вордмарк/эмблема)
    u64 dw = boxW, dh = (u64)ih * boxW / (u64)iw;
    if (dh > boxH) { dh = boxH; dw = (u64)iw * boxH / (u64)ih; }
    if (dw > (u64)iw && dh > (u64)ih) { dw = iw; dh = ih; }   // не растягивать мелкое
    u64 ox = cx - dw / 2, oy = (PANEL_H + taskY) / 2 - dh / 2 - 10;
    u32 br = (C_DESKTOP >> 16) & 0xFF, bgc = (C_DESKTOP >> 8) & 0xFF, bb = C_DESKTOP & 0xFF;
    const u8* px = d + 8;
    for (u64 py = 0; py < dh; ++py) {
        int sy = (int)(py * (u64)ih / dh);
        for (u64 pxd = 0; pxd < dw; ++pxd) {
            int sx = (int)(pxd * (u64)iw / dw);
            const u8* s = px + ((u64)sy * iw + sx) * 4;
            u32 a = s[3]; if (a == 0) continue;     // прозрачный - оставить фон
            u32 r = (s[0] * a + br  * (255 - a)) / 255;
            u32 g = (s[1] * a + bgc * (255 - a)) / 255;
            u32 b = (s[2] * a + bb  * (255 - a)) / 255;
            fb::putPixel(ox + pxd, oy + py, fb::pack((u8)r, (u8)g, (u8)b));
        }
    }
    cyText = oy + dh + 14;                            // текст - под логотипом
}

// Обои рабочего стола: файл wall.ykt в корне ФС, растянутый "cover" (заполняет
// весь стол, лишнее обрезается по центру).
//
// Считаем обои ОДИН РАЗ в кэш размером с рабочий стол, дальше показ стола -
// это построчный memcpy. Пересчёт на каждый кадр (а перерисовка стола случается
// при каждом сдвиге окна на пиксель) стоил полумиллиона масштабирований с
// упаковкой цвета - именно от этого перетаскивание окон и было как в киселе.
u32* g_deskCache = nullptr;              // готовый фон стола (лог. пиксели)
u64  g_deskW = 0, g_deskH = 0;
bool g_deskValid = false;
void invalidateDesktop() { g_deskValid = false; }

// Отдать кэш нужного размера (перевыделяя при смене масштаба). nullptr - не вышло.
u32* deskCache(u64 w, u64 h) {
    if (g_deskCache && g_deskW == w && g_deskH == h) return g_deskCache;
    if (g_deskCache) heap::kfree(g_deskCache);
    g_deskCache = static_cast<u32*>(heap::kmalloc(w * h * 4));
    g_deskW = w; g_deskH = h; g_deskValid = false;
    if (!g_deskCache) { g_deskW = g_deskH = 0; }
    return g_deskCache;
}

// Отрисовать обои в произвольный буфер dst (шаг строки dstPitch в пикселях).
bool renderWallpaper(u32* dst, u64 dstPitch, u64 dW, u64 dH) {
    fs::Node* n = activeWallNode();
    const u8* d = n ? reinterpret_cast<const u8*>(n->data) : nullptr;
    if (!d || n->size < 8 || d[0]!='Y' || d[1]!='K' || d[2]!='T' || d[3]!='2') return false;
    int iw = d[4] | (d[5] << 8), ih = d[6] | (d[7] << 8);
    if (iw <= 0 || ih <= 0 || iw > 4096 || ih > 4096 || (u64)(8 + (u64)iw * ih * 4) > n->size) return false;
    // Размер после масштабирования "cover" (бОльшая сторона перекрывает стол).
    u64 sW, sH;
    if (dW * (u64)ih > dH * (u64)iw) { sW = dW; sH = (u64)ih * dW / (u64)iw; }
    else                            { sH = dH; sW = (u64)iw * dH / (u64)ih; }
    u64 offX = (sW - dW) / 2, offY = (sH - dH) / 2;
    static int colSx[2600];
    u64 w = dW; if (w > 2600) w = 2600;
    for (u64 dx = 0; dx < w; ++dx) colSx[dx] = (int)((dx + offX) * (u64)iw / sW);
    const u8* px = d + 8;
    for (u64 dy = 0; dy < dH; ++dy) {
        int sy = (int)((dy + offY) * (u64)ih / sH);
        const u8* srow = px + (u64)sy * iw * 4;
        u32* drow = dst + dy * dstPitch;
        for (u64 dx = 0; dx < w; ++dx) {
            const u8* s = srow + (u64)colSx[dx] * 4;
            drow[dx] = fb::pack(s[0], s[1], s[2]);
        }
    }
    return true;
}

// Выложить готовый кэш стола на экран (с отсечением).
void blitDesktopCache(u64 dX, u64 dY, u64 dW, u64 dH) {
    i64 cx = (i64)dX, cy = (i64)dY, cw = (i64)dW, ch = (i64)dH;
    if (!fb::clipTo(cx, cy, cw, ch)) return;
    for (i64 y = 0; y < ch; ++y) {
        const u32* src = g_deskCache + (u64)(cy + y - (i64)dY) * g_deskW + (u64)(cx - (i64)dX);
        memcpy(fb::rowPtr(cy + y) + cx, src, (u64)cw * 4);
    }
    fb::markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);
}

bool drawWallpaper(u64 dX, u64 dY, u64 dW, u64 dH) {
    i64 cx = (i64)dX, cy = (i64)dY, cw = (i64)dW, ch = (i64)dH;
    if (!fb::clipTo(cx, cy, cw, ch)) return true;
    if (!renderWallpaper(fb::rowPtr(cy) + cx, fb::get().pitch / 4, (u64)cw, (u64)ch)) return false;
    fb::markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);
    return true;
}

#ifdef YVAK_LITE
// Фон, посчитанный формулой: нужен облегчённой сборке, где картинки обоев в
// образе нет (она одна весила 3,2 МБ - больше, чем всё остальное вместе).
// Под #ifdef целиком: в обычной сборке эта плитка не рисуется никогда, а
// 256 КиБ .bss под неё всё равно резервировались.
//
// Считаем не на каждый пиксель стола, а один раз в плитку 128x128 и потом
// раскладываем её строками: перерисовка стола случается при каждом движении
// окна, и полтора миллиона синусов на кадр система не переживёт. Плитка
// бесшовная: узор построен на остатках от деления, поэтому края сходятся.
//
// Арифметика целочисленная намеренно: ядро собрано с -mno-sse, плавающая
// точка тут запрещена.
// Плитка 256x256 лежит в .bss - на размер образа она не влияет вовсе
// (нули в файл не пишутся), зато стыки повторов на большом экране почти не
// читаются. Внутри - четыре "шестерни" разного радиуса: узор в духе обоев,
// но посчитанный, а не привезённый картинкой.
constexpr int TILE = 256;
u32 g_tile[TILE * TILE];
bool g_tileReady = false;

void buildTile() {
    struct Gear { int cx, cy, step, thick; };
    const Gear gears[4] = { {56, 56, 11, 2}, {192, 40, 14, 2},
                            {40, 196, 15, 2}, {184, 188, 9, 2} };
    for (int y = 0; y < TILE; ++y) {
        for (int x = 0; x < TILE; ++x) {
            int ring = 0;
            for (int i = 0; i < 4 && !ring; ++i) {
                int dx = x - gears[i].cx, dy = y - gears[i].cy;
                // Квадрат расстояния со сдвигом даёт кольца без корня.
                int r = (dx * dx + dy * dy) >> 6;
                if ((r % gears[i].step) < gears[i].thick) ring = 1;
            }
            // Косая штриховка связывает шестерни между собой.
            int hatch = ((x + y * 2) % 40) < 2;
            // Диагональный градиент, чтобы фон не был плоским.
            int grad = (x + y) / 22;

            u8 r, g, b;
            if (ring)       { r = (u8)(96 + grad * 2); g = (u8)(28 + grad); b = (u8)(38 + grad); }
            else if (hatch) { r = (u8)(34 + grad);     g = (u8)(42 + grad); b = (u8)(58 + grad); }
            else            { r = (u8)(24 + grad);     g = (u8)(29 + grad); b = (u8)(40 + grad); }
            g_tile[y * TILE + x] = fb::pack(r, g, b);
        }
    }
    g_tileReady = true;
}

void drawGeneratedWallpaper(u64 dX, u64 dY, u64 dW, u64 dH) {
    if (!g_tileReady) buildTile();
    i64 cx = (i64)dX, cy = (i64)dY, cw = (i64)dW, ch = (i64)dH;
    if (!fb::clipTo(cx, cy, cw, ch)) return;
    for (i64 dy = 0; dy < ch; ++dy) {
        const u32* srow = g_tile + (u64)((cy + dy - (i64)dY) % TILE) * TILE;
        u32* drow = fb::rowPtr(cy + dy) + cx;
        i64 sx = (cx - (i64)dX) % TILE;
        for (i64 dx = 0; dx < cw; ++dx) { drow[dx] = srow[sx]; if (++sx == TILE) sx = 0; }
    }
    fb::markDirty((u64)cx, (u64)cy, (u64)cw, (u64)ch);
}
#endif // YVAK_LITE

// Собрать рабочий стол "как есть": фон (обои/заливка/узор) + лого + подпись.
void composeDesktop(u64 dX, u64 dY, u64 dW, u64 dH) {
    if (drawWallpaper(dX, dY, dW, dH)) return;   // обои покрыли весь стол (с лого внутри картинки)
#ifdef YVAK_LITE
    drawGeneratedWallpaper(dX, dY, dW, dH);
    drawText(g_w / 2 - 60, (PANEL_H + taskY) / 2 - 8, "★ ЫвакОС ★", 0xE7E0D0, 0x1C2230, false);
    return;
#endif
    fb::fillRect(dX, dY, dW, dH, fb::packHex(C_DESKTOP));
    u64 cx = g_w / 2, cyText = (PANEL_H + taskY) / 2 - 8;
    drawLogo(cx, cyText);
    drawText(cx - 60, cyText, "★ ЫвакОС ★", 0xD6CCB6, C_DESKTOP, false);
}

// Стол не меняется между кадрами, а перерисовывается он при каждом чихе (сдвиг
// окна на один пиксель - полная перерисовка). Поэтому собираем его один раз,
// снимаем готовую картинку в кэш и дальше просто выкладываем её построчным
// memcpy. Кэш сбрасывается сменой темы, масштаба и обоев - см. invalidateDesktop().
void drawDesktop() {
    u64 dX = 0, dY = PANEL_H, dW = g_w, dH = taskY - PANEL_H;
    u32* cache = deskCache(dW, dH);
    if (!cache) { composeDesktop(dX, dY, dW, dH); return; }   // без кучи - по-старому
    if (!g_deskValid) {
        composeDesktop(dX, dY, dW, dH);
        for (u64 y = 0; y < dH; ++y)
            memcpy(cache + y * dW, fb::rowPtr((i64)(dY + y)) + dX, dW * 4);
        g_deskValid = true;
        return;                                   // стол уже на экране, копировать обратно незачем
    }
    blitDesktopCache(dX, dY, dW, dH);
}

// ======== Мастер первого запуска ========
//
// Полноэкранное окно без рамки, кнопок и возможности закрыться: пока профиля
// нет, система дальше не идёт. Рабочий стол и таскбар в это время не рисуются
// вовсе - так "незакрываемость" не надо сторожить проверками в десяти местах,
// её обеспечивает сам порядок отрисовки.
enum WizStep { WZ_OFF = -1, WZ_LOAD = 0, WZ_USER, WZ_AVATAR, WZ_LOOK, WZ_EXTRA, WZ_DONE };
int  g_wizStep = WZ_OFF;
u64  g_wizT0 = 0;                       // тик начала шага (для анимации загрузки)

char g_wizName[48] = {0};  int g_wizNameLen = 0, g_wizNameCur = 0;
char g_wizLogin[32] = {0}; int g_wizLoginLen = 0, g_wizLoginCur = 0;
int  g_wizField = 0;                    // 0 - имя, 1 - логин
char g_wizAvatar[64] = "(^_^)";

// Готовые текстовые рожицы - на случай, если своих картинок в avatars/ нет.
// Все рожицы ровно по пять символов: ячейка аватарки квадратная, и всё, что
// длиннее, в неё просто не влезает - обрезанный "(=^.^=" выглядит как ошибка.
const char* kAsciiAvatars[] = { "(^_^)", "(o_o)", "(>_<)", "(^o^)", "(-_-)", "[*_*]" };
constexpr int ASCII_AV_COUNT = 6;

fs::Node* avatarDir() { return fs::find(fs::root(), "Аватары"); }

// Узел картинки-аватарки, если строка - имя файла. nullptr для текстовых рожиц.
fs::Node* avatarNode(const char* av) {
    if (!av || !av[0] || av[0] == '(' || av[0] == '[' || av[0] == '\\') return nullptr;
    fs::Node* d = avatarDir();
    return d ? fs::find(d, av) : nullptr;
}

// Нарисовать аватарку (картинку или текст) в квадрате size x size.
void drawAvatar(const char* av, u64 x, u64 y, u64 size, u32 bgHex) {
    fs::Node* n = avatarNode(av);
    if (n) {
        fb::fillRoundedRect(x, y, size, size, size / 8, fb::packHex(bgHex));
        drawYkt(n, x, y, size, size, bgHex, true);
        return;
    }
    fb::fillRoundedRect(x, y, size, size, size / 8, fb::packHex(bgHex));

    // Текстовая рожица. В маленькую плашку (меню "Пуск") пять символов не
    // влезают, и "(^_" выглядит как поломка - поэтому, если не помещается,
    // снимаем обрамляющие скобки и показываем саму мордочку: "(^_^)" -> "^_^".
    const char* face = (av && av[0]) ? av : "(^_^)";
    char trimmed[24];
    u64 gw = font::width();
    if ((u64)strCols(face) * gw > size) {
        int n = sLen(face), a = 0, b = n;
        auto isEdge = [](char c) { return c=='('||c==')'||c=='['||c==']'||c=='\\'||c=='/'; };
        while (a < b && isEdge(face[a])) ++a;
        while (b > a && isEdge(face[b-1])) --b;
        int k = 0;
        for (int i = a; i < b && k < (int)sizeof(trimmed) - 1; ++i) trimmed[k++] = face[i];
        trimmed[k] = 0;
        if (k) face = trimmed;
    }
    u64 tw = (u64)strCols(face) * gw;
    u64 tx = (tw < size) ? x + (size - tw) / 2 : x + 2;
    fb::ClipRect s = pushClip((i64)x, (i64)y, (i64)(x + size), (i64)(y + size));
    drawText(tx, y + size / 2 - font::height() / 2, face, C_BODY_TXT, bgHex, false);
    fb::restoreClip(s);
}

// ---- Проверка совместимости ----
struct WizCheck { const char* name; char detail[56]; int state; };  // 0 ждёт, 1 ок, 2 внимание, 3 нет
WizCheck g_wizChk[8];
int g_wizChkN = 0;

void wizSetDetail(WizCheck& c, const char* s) { sCopy(c.detail, s, sizeof(c.detail)); }

// Марка процессора из CPUID 0x80000002..4 (48 байт ASCII). Пусто - не поддерживается.
void cpuBrand(char* out, int cap) {
    out[0] = 0;
    u32 a, b, cx, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(cx), "=d"(d) : "a"(0x80000000u));
    if (a < 0x80000004u) return;
    char buf[49]; int o = 0;
    for (u32 leaf = 0x80000002u; leaf <= 0x80000004u; ++leaf) {
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(cx), "=d"(d) : "a"(leaf));
        u32 regs[4] = { a, b, cx, d };
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k) buf[o++] = (char)((regs[r] >> (8 * k)) & 0xFF);
    }
    buf[48] = 0;
    const char* p = buf; while (*p == ' ') ++p;      // марка часто с ведущими пробелами
    sCopy(out, p, cap);
}

void wizBuildChecks() {
    g_wizChkN = 0;
    auto add = [&](const char* name) -> WizCheck& {
        WizCheck& c = g_wizChk[g_wizChkN++];
        c.name = name; c.detail[0] = 0; c.state = 0;
        return c;
    };

    { WizCheck& c = add("Процессор");
      char brand[56]; cpuBrand(brand, sizeof(brand));
      wizSetDetail(c, brand[0] ? brand : "x86-64, long mode");
      c.state = 1; }

    { WizCheck& c = add("Оперативная память");
      u64 mb = pmm::totalBytes() / (1024 * 1024);
      char b[56]; int o = 0;
      { char t[21]; int i = 20; t[i--] = 0; u64 v = mb; if (!v) t[i--] = '0';
        while (v) { t[i--] = '0' + (char)(v % 10); v /= 10; }
        for (const char* q = &t[i + 1]; *q; ++q) b[o++] = *q; }
      const char* suf = " МиБ"; for (const char* q = suf; *q; ++q) b[o++] = *q; b[o] = 0;
      wizSetDetail(c, b);
      c.state = (mb >= 256) ? 1 : 2; }

    { WizCheck& c = add("Экран");
      char b[56]; int o = 0;
      auto num = [&](u64 v) { char t[21]; int i = 20; t[i--] = 0; if (!v) t[i--] = '0';
                              while (v) { t[i--] = '0' + (char)(v % 10); v /= 10; }
                              for (const char* q = &t[i + 1]; *q; ++q) b[o++] = *q; };
      num(g_w * (u64)fb::uiScale()); b[o++] = 'x'; num(g_h * (u64)fb::uiScale());
      const char* s2 = ", 32 бита"; for (const char* q = s2; *q; ++q) b[o++] = *q; b[o] = 0;
      wizSetDetail(c, b); c.state = 1; }

    { WizCheck& c = add("Диск");
      if (blk::present()) { wizSetDetail(c, blk::kind()); c.state = 1; }
      else { wizSetDetail(c, "не найден - файлы не сохранятся"); c.state = 2; } }

    { WizCheck& c = add("Клавиатура и мышь");
      wizSetDetail(c, mouse::absolute() ? "PS/2 + абсолютная мышь" : "PS/2");
      c.state = 1; }

    { WizCheck& c = add("Звук");
      if (audio::ready()) { wizSetDetail(c, audio::deviceName()); c.state = 1; }
      else { wizSetDetail(c, "карта не найдена - только пищалка"); c.state = 2; } }

    { WizCheck& c = add("USB");
      int n = xhci::devices();
      if (n > 0) { char b[56]; sCopy(b, "устройств: ", sizeof(b));
                   int l = sLen(b); b[l] = (char)('0' + (n > 9 ? 9 : n)); b[l + 1] = 0;
                   wizSetDetail(c, b); c.state = 1; }
      else { wizSetDetail(c, "устройств нет"); c.state = 2; } }
}

// Сколько проверок уже "проявилось" (шкала загрузки идёт по времени).
int wizRevealed() {
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 dt = pit::ticks() - g_wizT0;
    int n = (int)(dt / (hz / 4 + 1));            // примерно 4 проверки в секунду
    return n > g_wizChkN ? g_wizChkN : n;
}

// ---- Кнопки мастера ----
struct WizBtn { i64 x, y, w, h; int act; };
WizBtn g_wizBtn[48]; int g_wizNBtn = 0;

i64 wizButton(i64 x, i64 y, i64 w, const char* label, int act, bool on) {
    i64 need = (i64)strCols(label) * (i64)font::width() + 24;
    if (w < need) w = need;
    u32 bg = on ? C_ACCENT : C_BTN;
    fb::fillRoundedRect((u64)x, (u64)y, (u64)w, 34, 5, fb::packHex(bg));
    drawText((u64)x + 12, (u64)y + 8, label, C_TEXT, bg, false);
    if (g_wizNBtn < 48) g_wizBtn[g_wizNBtn++] = { x, y, w, 34, act };
    return x + w + 10;
}

// Коды действий мастера.
enum { WA_NEXT = 1, WA_BACK, WA_FIELD_NAME, WA_FIELD_LOGIN,
       WA_THEME0, WA_THEME1, WA_THEME2, WA_SCALE1, WA_SCALE2, WA_SCALE3,
       WA_KB_US, WA_KB_RU, WA_SND_ON, WA_SND_OFF, WA_VOL_DN, WA_VOL_UP,
       WA_TZ_DN, WA_TZ_UP, WA_WALL0 = 100, WA_AVATAR0 = 200 };

// Поле ввода с рамкой и кареткой.
void wizField(i64 x, i64 y, i64 w, const char* label, const char* text, bool focused, int act) {
    drawText((u64)x, (u64)y, label, C_DIM, C_PANEL, false);
    i64 fy = y + 22;
    fb::fillRoundedRect((u64)x, (u64)fy, (u64)w, 34, 4, fb::packHex(focused ? 0xFFFFFF : 0xE4E0D4));
    if (focused) fb::fillRect((u64)x, (u64)fy, (u64)w, 2, fb::packHex(C_ACCENT));
    fb::ClipRect s = pushClip(x + 6, fy, x + w - 6, fy + 34);
    u64 tx = drawText((u64)x + 10, (u64)fy + 8, text, 0x101820, 0xFFFFFF, false);
    if (focused) fb::fillRect(tx + 2, (u64)fy + 7, 2, 20, fb::packHex(C_ACCENT));
    fb::restoreClip(s);
    if (g_wizNBtn < 48) g_wizBtn[g_wizNBtn++] = { x, fy, w, 34, act };
}

// Всё содержимое мастера рисуется внутри этой рамки по центру экрана.
void wizFrame(u64& x, u64& y, u64& w, u64& h) {
    w = g_w > 900 ? 860 : g_w - 40;
    h = g_h > 620 ? 560 : g_h - 40;
    x = (g_w - w) / 2; y = (g_h - h) / 2;
}

const char* wizStepTitle() {
    switch (g_wizStep) {
        case WZ_LOAD:   return "Проверка оборудования";
        case WZ_USER:   return "Знакомство";
        case WZ_AVATAR: return "Аватарка";
        case WZ_LOOK:   return "Оформление";
        case WZ_EXTRA:  return "Ввод и звук";
        default:        return "Готово";
    }
}

void drawWizard() {
    g_wizNBtn = 0;
    fb::resetClip();
    fb::clear(fb::packHex(g_theme == 2 ? 0x2A3446 : 0x141A24));

    u64 x, y, w, h; wizFrame(x, y, w, h);
    fb::drawSoftShadow(x, y, w, h, 10, 90, 4);
    fb::fillRoundedRect(x, y, w, h, 10, fb::packHex(C_PANEL));
    fb::fillRect(x, y, w, 4, fb::packHex(C_ACCENT));

    // Шапка: логотип (если есть) и заголовок шага.
    fs::Node* lg = logoNode();
    u64 hx = x + 24;
    if (lg) {
        constexpr u32 CHIP = 0xF0EADB;      // тот же приём, что и на кнопке "Пуск"
        fb::fillRoundedRect(hx, y + 14, 200, 46, 5, fb::packHex(CHIP));
        if (drawYkt(lg, hx + 8, y + 18, 184, 38, CHIP, true)) hx += 220;
        else { drawText(hx + 12, y + 28, "ЫвакОС", C_ACCENT, CHIP, false); hx += 220; }
    } else { drawText(hx, y + 26, "ЫвакОС", C_TEXT, C_PANEL, false); hx += 130; }
    drawText(hx, y + 30, wizStepTitle(), C_ACCENT, C_PANEL, false);

    // Полоска шагов.
    {
        u64 sy = y + 66, sx = x + 24, sw = w - 48;
        fb::fillRect(sx, sy, sw, 3, fb::packHex(0x33405A));
        int total = WZ_DONE;                       // 5 содержательных шагов
        int cur = g_wizStep < 0 ? 0 : g_wizStep;
        u64 filled = sw * (u64)(cur + 1) / (u64)(total + 1);
        fb::fillRect(sx, sy, filled, 3, fb::packHex(C_ACCENT));
    }

    const i64 cx = (i64)x + 32;
    i64 cy = (i64)y + 92;
    const i64 cw = (i64)w - 64;

    switch (g_wizStep) {
    case WZ_LOAD: {
        cy = (i64)drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Смотрим, из чего собран компьютер и что из этого система умеет использовать.",
                     C_TEXT, C_PANEL, 22) + 14;
        int shown = wizRevealed();
        for (int i = 0; i < g_wizChkN; ++i) {
            bool vis = i < shown;
            u32 dot = !vis ? 0x55617A : (g_wizChk[i].state == 1 ? 0x49C24A
                                       : g_wizChk[i].state == 2 ? 0xE8B923 : 0xC0392B);
            fb::fillRoundedRect((u64)cx, (u64)cy + 6, 10, 10, 5, fb::packHex(dot));
            drawText((u64)cx + 22, (u64)cy, g_wizChk[i].name, vis ? C_TEXT : C_DIM, C_PANEL, false);
            if (vis) {
                // Колонка считается от самой длинной подписи, иначе "Оперативная
                // память" упирается в своё же значение.
                i64 dx = cx + 22 + (i64)strCols("Клавиатура и мышь") * (i64)font::width() + 24;
                fb::ClipRect s = pushClip(dx, cy, cx + cw, cy + 22);
                drawText((u64)dx, (u64)cy, g_wizChk[i].detail, C_DIM, C_PANEL, false);
                fb::restoreClip(s);
            }
            cy += 28;
        }
        cy += 10;
        if (shown >= g_wizChkN)
            drawText((u64)cx, (u64)cy, "Всё, что нужно для работы, на месте.", C_ACCENT, C_PANEL, false);
        break;
    }
    case WZ_USER:
        cy = (i64)drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Как к тебе обращаться? Имя видно в меню 'Пуск', логин станет именем домашней папки.",
                     C_TEXT, C_PANEL, 22) + 20;
        wizField(cx, cy, 420, "Имя", g_wizName, g_wizField == 0, WA_FIELD_NAME);
        cy += 76;
        wizField(cx, cy, 300, "Логин (одно слово, латиницей)", g_wizLogin, g_wizField == 1, WA_FIELD_LOGIN);
        cy += 80;
        drawText((u64)cx, (u64)cy, "Tab - переключить поле, Enter - дальше", C_DIM, C_PANEL, false);
        break;

    case WZ_AVATAR: {
        cy = (i64)drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Выбери аватарку. Свои картинки кладутся в папку avatars/ рядом с исходниками.",
                     C_TEXT, C_PANEL, 22) + 16;
        const u64 SZ = 72, GAP = 14;
        u64 perRow = (u64)cw / (SZ + GAP); if (!perRow) perRow = 1;
        int idx = 0;
        fs::Node* d = avatarDir();
        auto cell = [&](const char* name, const char* value) {
            u64 ax = (u64)cx + (u64)(idx % (int)perRow) * (SZ + GAP);
            u64 ay = (u64)cy + (u64)(idx / (int)perRow) * (SZ + GAP + 20);
            bool sel = sEqName(value, g_wizAvatar);
            if (sel) fb::fillRoundedRect(ax - 4, ay - 4, SZ + 8, SZ + 8, 8, fb::packHex(C_ACCENT));
            drawAvatar(value, ax, ay, SZ, sel ? 0xF4F0E6 : 0xE4E0D4);
            char lbl[24]; truncateCols(name, lbl, sizeof(lbl), 9);
            fb::ClipRect s = pushClip((i64)ax - 6, (i64)(ay + SZ), (i64)(ax + SZ + 6), (i64)(ay + SZ + 20));
            drawText(ax, ay + SZ + 3, lbl, C_DIM, C_PANEL, false);
            fb::restoreClip(s);
            if (g_wizNBtn < 48) g_wizBtn[g_wizNBtn++] = { (i64)ax, (i64)ay, (i64)SZ, (i64)SZ, WA_AVATAR0 + idx };
            ++idx;
        };
        if (d) for (fs::Node* c = d->firstChild; c && idx < 12; c = c->nextSibling) {
            char nm[32]; sCopy(nm, c->name, sizeof(nm));
            for (int k = 0; nm[k]; ++k) if (nm[k] == '.' && nm[k+1] == 'y') { nm[k] = 0; break; }
            cell(nm, c->name);
        }
        for (int i = 0; i < ASCII_AV_COUNT && idx < 12; ++i) cell("", kAsciiAvatars[i]);
        if (idx == ASCII_AV_COUNT)
            drawText((u64)cx, (u64)cy + 2 * (SZ + GAP + 20) + 8,
                     "Своих картинок нет - положи их в avatars/ и пересобери.", C_DIM, C_PANEL, false);
        break;
    }
    case WZ_LOOK: {
        cy = (i64)drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Оформление можно поменять когда угодно в Настройках - сейчас просто выбери, с чего начать.",
                     C_TEXT, C_PANEL, 22) + 20;
        drawText((u64)cx, (u64)cy + 8, "Тема:", C_TEXT, C_PANEL, false);
        i64 bx = cx + 150;
        bx = wizButton(bx, cy, 120, "Советская", WA_THEME0, g_theme == 0);
        bx = wizButton(bx, cy, 100, "Тёмная",    WA_THEME1, g_theme == 1);
        bx = wizButton(bx, cy, 100, "Светлая",   WA_THEME2, g_theme == 2);
        cy += 48;
        drawText((u64)cx, (u64)cy + 8, "Масштаб:", C_TEXT, C_PANEL, false);
        bx = cx + 150;
        bx = wizButton(bx, cy, 56, "x1", WA_SCALE1, fb::uiScale() == 1);
        bx = wizButton(bx, cy, 56, "x2", WA_SCALE2, fb::uiScale() == 2);
        bx = wizButton(bx, cy, 56, "x3", WA_SCALE3, fb::uiScale() == 3);
        cy += 48;
        drawText((u64)cx, (u64)cy + 8, "Обои:", C_TEXT, C_PANEL, false);
        bx = cx + 150;
        i64 right = cx + cw;
        auto wb = [&](const char* label, int act, bool on) {
            i64 need = (i64)strCols(label) * (i64)font::width() + 24;
            if (bx + need > right && bx > cx + 150) { bx = cx + 150; cy += 42; }
            bx = wizButton(bx, cy, need, label, act, on);
        };
        wb("Стандартные", WA_WALL0, g_wallName[0] == 0);
        { fs::Node* d = wallDir(); int i = 0;
          if (d) for (fs::Node* c = d->firstChild; c && i < 10; c = c->nextSibling, ++i) {
              char nm[28]; truncateCols(c->name, nm, sizeof(nm), 12);
              for (int k = 0; nm[k]; ++k) if (nm[k] == '.' && nm[k+1] == 'y') { nm[k] = 0; break; }
              wb(nm, WA_WALL0 + 1 + i, sEqName(c->name, g_wallName));
          } }
        break;
    }
    case WZ_EXTRA: {
        cy = (i64)drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Последнее: раскладка, часы и звук.", C_TEXT, C_PANEL, 22) + 20;
        drawText((u64)cx, (u64)cy + 8, "Раскладка:", C_TEXT, C_PANEL, false);
        i64 bx = cx + 190;
        bx = wizButton(bx, cy, 64, "US", WA_KB_US, keyboard::layout() == keyboard::Layout::US);
        bx = wizButton(bx, cy, 64, "RU", WA_KB_RU, keyboard::layout() == keyboard::Layout::RU);
        drawText((u64)bx + 10, (u64)cy + 8, "переключение - Alt+Shift", C_DIM, C_PANEL, false);
        cy += 48;
        drawText((u64)cx, (u64)cy + 8, "Часовой пояс:", C_TEXT, C_PANEL, false);
        bx = cx + 190;
        bx = wizButton(bx, cy, 44, "-", WA_TZ_DN, false);
        { char s2[8]; int v = g_tzOffset, i = 0;
          s2[i++] = (v < 0) ? '-' : '+'; if (v < 0) v = -v;
          if (v >= 10) s2[i++] = (char)('0' + v / 10);
          s2[i++] = (char)('0' + v % 10); s2[i] = 0;
          drawText((u64)bx + 6, (u64)cy + 8, s2, C_TEXT, C_PANEL, false); }
        bx += 46;
        bx = wizButton(bx, cy, 44, "+", WA_TZ_UP, false);
        { rtc::DateTime t = rtc::now(); int hh = t.hour + g_tzOffset;
          while (hh < 0) hh += 24; while (hh >= 24) hh -= 24;
          u64 tx = drawText((u64)bx + 14, (u64)cy + 8, "сейчас ", C_DIM, C_PANEL, false);
          tx = drawDec(tx, (u64)cy + 8, (u64)hh, C_TEXT, C_PANEL);
          tx = drawText(tx, (u64)cy + 8, ":", C_TEXT, C_PANEL, false);
          draw2(tx + 8, (u64)cy + 8, (u64)t.minute, C_TEXT, C_PANEL); }
        cy += 48;
        drawText((u64)cx, (u64)cy + 8, "Звук:", C_TEXT, C_PANEL, false);
        bx = cx + 190;
        bx = wizButton(bx, cy, 90, "Включён", WA_SND_ON, !audio::muted());
        bx = wizButton(bx, cy, 90, "Выключен", WA_SND_OFF, audio::muted());
        bx = wizButton(bx, cy, 44, "-", WA_VOL_DN, false);
        { u64 tx = drawDec((u64)bx + 4, (u64)cy + 8, (u64)audio::volume(), C_TEXT, C_PANEL);
          drawText(tx, (u64)cy + 8, "%", C_DIM, C_PANEL, false); }
        bx += 56;
        wizButton(bx, cy, 44, "+", WA_VOL_UP, false);
        cy += 46;
        drawText((u64)cx, (u64)cy, audio::ready() ? "Звуковая карта найдена - кнопки звучат."
                                                  : "Звуковой карты нет: останется писк пищалки.",
                 C_DIM, C_PANEL, false);
        break;
    }
    default: {   // WZ_DONE
        drawText((u64)cx, (u64)cy, "Профиль готов", C_ACCENT, C_PANEL, false);
        cy += 40;
        drawAvatar(g_wizAvatar, (u64)cx, (u64)cy, 96, 0xE4E0D4);
        u64 tx = (u64)cx + 118;
        drawText(tx, (u64)cy + 8, g_wizName[0] ? g_wizName : "Гость", C_TEXT, C_PANEL, false);
        u64 lx = drawText(tx, (u64)cy + 34, "домашняя папка: /home/", C_DIM, C_PANEL, false);
        drawText(lx, (u64)cy + 34, g_wizLogin[0] ? g_wizLogin : "гость", C_TEXT, C_PANEL, false);
        cy += 120;
        drawTextWrap((u64)cx, (u64)cy, (u64)cw,
                     "Всё это меняется потом в Настройках. Приятной работы!", C_DIM, C_PANEL, 22);
        break;
    }
    }

    // Нижняя полоса с кнопками.
    i64 by = (i64)(y + h) - 54;
    fb::fillRect(x + 24, (u64)by - 14, w - 48, 1, fb::packHex(0x33405A));
    if (g_wizStep > WZ_LOAD) wizButton((i64)x + 24, by, 110, "Назад", WA_BACK, false);
    {
        const char* next = (g_wizStep == WZ_DONE) ? "Начать работу"
                         : (g_wizStep == WZ_LOAD) ? "Далее" : "Далее";
        bool ready = (g_wizStep != WZ_LOAD) || (wizRevealed() >= g_wizChkN);
        i64 bw = (i64)strCols(next) * (i64)font::width() + 24;
        if (ready) wizButton((i64)(x + w) - 24 - bw, by, bw, next, WA_NEXT, true);
        else drawText((u64)((i64)(x + w) - 24 - bw), (u64)by + 8, "проверяем...", C_DIM, C_PANEL, false);
    }
}

void wizFinish() {
    // Логин по умолчанию - из имени, если пользователь поленился.
    if (!g_wizLogin[0]) sCopy(g_wizLogin, g_wizName[0] ? g_wizName : "гость", sizeof(g_wizLogin));
    shell::createProfile(g_wizName, g_wizLogin, g_wizAvatar);
    saveWallChoice();
    g_wizStep = WZ_OFF;
    audio::play(audio::SND_LOGIN);
    g_needRedraw = true;
}

void wizGo(int step) {
    if (step < WZ_LOAD) step = WZ_LOAD;
    if (step > WZ_DONE) { wizFinish(); return; }
    g_wizStep = step;
    g_wizT0 = pit::ticks();
    g_needRedraw = true;
}

void wizAction(int a) {
    if (a >= WA_AVATAR0) {
        int want = a - WA_AVATAR0, idx = 0;
        fs::Node* d = avatarDir();
        if (d) for (fs::Node* c = d->firstChild; c && idx < 12; c = c->nextSibling, ++idx)
            if (idx == want) { sCopy(g_wizAvatar, c->name, sizeof(g_wizAvatar)); g_needRedraw = true; return; }
        int ai = want - idx;
        if (ai >= 0 && ai < ASCII_AV_COUNT) sCopy(g_wizAvatar, kAsciiAvatars[ai], sizeof(g_wizAvatar));
        g_needRedraw = true;
        return;
    }
    if (a >= WA_WALL0) { setWallpaper(a - WA_WALL0); return; }
    switch (a) {
        case WA_NEXT: wizGo(g_wizStep + 1); break;
        case WA_BACK: wizGo(g_wizStep - 1); break;
        case WA_FIELD_NAME:  g_wizField = 0; break;
        case WA_FIELD_LOGIN: g_wizField = 1; break;
        case WA_THEME0: applyTheme(0); break;
        case WA_THEME1: applyTheme(1); break;
        case WA_THEME2: applyTheme(2); break;
        case WA_SCALE1: applyScale(1); break;
        case WA_SCALE2: applyScale(2); break;
        case WA_SCALE3: applyScale(3); break;
        case WA_KB_US: keyboard::setLayout(keyboard::Layout::US); break;
        case WA_KB_RU: keyboard::setLayout(keyboard::Layout::RU); break;
        case WA_TZ_DN: if (g_tzOffset > -12) --g_tzOffset; break;
        case WA_TZ_UP: if (g_tzOffset < 14) ++g_tzOffset; break;
        case WA_SND_ON:  audio::setMuted(false); audio::play(audio::SND_NOTIFY); break;
        case WA_SND_OFF: audio::setMuted(true); break;
        case WA_VOL_DN: audio::setVolume(audio::volume() - 10); audio::play(audio::SND_CLICK); break;
        case WA_VOL_UP: audio::setVolume(audio::volume() + 10); audio::play(audio::SND_CLICK); break;
    }
    g_needRedraw = true;
}

void wizardClick(i64 mx, i64 my) {
    audio::play(audio::SND_CLICK);
    for (int i = 0; i < g_wizNBtn; ++i) {
        WizBtn& b = g_wizBtn[i];
        if (mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h) { wizAction(b.act); return; }
    }
}

void wizardKey(u32 cp) {
    using namespace yvak::keyboard;
    if (cp == '\t') { g_wizField ^= 1; g_needRedraw = true; return; }
    if (cp == '\n') { wizGo(g_wizStep + 1); return; }
    if (g_wizStep == WZ_USER) {
        if (g_wizField == 0) editKey(g_wizName, g_wizNameLen, g_wizNameCur, cp, sizeof(g_wizName));
        else                 editKey(g_wizLogin, g_wizLoginLen, g_wizLoginCur, cp, sizeof(g_wizLogin));
        g_needRedraw = true;
        return;
    }
    if (cp == KEY_LEFT)  { wizGo(g_wizStep - 1); return; }
    if (cp == KEY_RIGHT) { wizGo(g_wizStep + 1); return; }
}

void wizardStart() {
    wizBuildChecks();
    sCopy(g_wizName, "", sizeof(g_wizName));
    g_wizNameLen = g_wizNameCur = 0;
    g_wizLoginLen = g_wizLoginCur = 0;
    g_wizField = 0;
    // Если пользователь положил свои картинки - первая из них стоит по умолчанию.
    fs::Node* d = avatarDir();
    if (d && d->firstChild) sCopy(g_wizAvatar, d->firstChild->name, sizeof(g_wizAvatar));
    wizGo(WZ_LOAD);
}

inline bool wizardActive() { return g_wizStep != WZ_OFF; }

// ---- Вход в систему ----
// Полноэкранная заставка при запуске: сперва короткая полоса загрузки, потом
// карточка пользователя с аватаркой и логином. Мастер первого запуска сюда не
// заходит: человек только что всё настроил, спрашивать его ещё раз незачем.
enum LoginPhase { LOG_OFF = -1, LOG_BOOT = 0, LOG_USER };
int g_loginPhase = LOG_OFF;
u64 g_loginT0 = 0;
i64 g_loginBtnX = 0, g_loginBtnY = 0, g_loginBtnW = 0, g_loginBtnH = 0;

inline bool loginActive() { return g_loginPhase != LOG_OFF; }

void loginStart() {
    g_loginPhase = LOG_BOOT;
    g_loginT0 = pit::ticks();
    g_needRedraw = true;
}

// Пустить в систему.
void loginEnter() {
    if (g_loginPhase != LOG_USER) return;
    g_loginPhase = LOG_OFF;
    audio::play(audio::SND_LOGIN);
    invalidateDesktop();       // экран был занят заставкой - стол перерисовать заново
    g_needRedraw = true;
}

// Ход времени: полоса загрузки идёт полторы секунды, дальше ждём человека.
void loginTick() {
    if (g_loginPhase != LOG_BOOT) return;
    u64 hz = pit::hz() ? pit::hz() : 100;
    if (pit::ticks() - g_loginT0 >= hz * 3 / 2) {
        g_loginPhase = LOG_USER;
        audio::play(audio::SND_START);
    }
    g_needRedraw = true;                      // полоса едет - кадр живой
}

void loginKey(yvak::u32 cp) {
    if (g_loginPhase == LOG_BOOT) {           // нетерпеливым - сразу к карточке
        g_loginPhase = LOG_USER;
        audio::play(audio::SND_START);
        g_needRedraw = true;
        return;
    }
    if (cp == '\n' || cp == ' ') loginEnter();
}

void loginClick(i64 mx, i64 my) {
    if (g_loginPhase == LOG_BOOT) { g_loginPhase = LOG_USER; g_needRedraw = true; return; }
    if (mx >= g_loginBtnX && mx < g_loginBtnX + g_loginBtnW &&
        my >= g_loginBtnY && my < g_loginBtnY + g_loginBtnH) loginEnter();
}

void drawLogin() {
    fb::resetClip();
    fb::clear(fb::packHex(g_theme == 2 ? 0x2A3446 : 0x141A24));
    const u32 BG = (g_theme == 2) ? 0x2A3446 : 0x141A24;

    u64 cx = g_w / 2;

    // Логотип по центру сверху - тот же светлый прямоугольник, что и на кнопке
    // "Пуск": вордмарк тёмный, на тёмном фоне его иначе не видно.
    {
        constexpr u32 CHIP = 0xF0EADB;
        u64 lw = 260, lh = 58, lx = cx - lw / 2, ly = g_h / 2 - 210;
        fs::Node* lg = logoNode();
        fb::fillRoundedRect(lx, ly, lw, lh, 6, fb::packHex(CHIP));
        if (!lg || !drawYkt(lg, lx + 10, ly + 8, lw - 20, lh - 16, CHIP, true)) {
            u64 tw = (u64)strCols("ЫвакОС") * font::width();
            drawText(lx + (lw - tw) / 2, ly + 20, "ЫвакОС", C_ACCENT, CHIP, false);
        }
    }

    if (g_loginPhase == LOG_BOOT) {
        u64 hz = pit::hz() ? pit::hz() : 100;
        u64 dt = pit::ticks() - g_loginT0, full = hz * 3 / 2;
        u64 pct = dt >= full ? 100 : dt * 100 / full;

        u64 bw = 360, bx = cx - bw / 2, by = g_h / 2 - 100;
        fb::fillRoundedRect(bx, by, bw, 6, 3, fb::packHex(0x33405A));
        u64 fw = bw * pct / 100;
        if (fw >= 6) fb::fillRoundedRect(bx, by, fw, 6, 3, fb::packHex(C_ACCENT));
        else if (fw) fb::fillRect(bx, by, fw, 6, fb::packHex(C_ACCENT));

        const char* cap = "Загрузка системы";
        u64 tw = (u64)strCols(cap) * font::width();
        drawText(cx - tw / 2, by + 22, cap, 0x8A94A6, BG, false);
        return;
    }

    // Карточка пользователя.
    constexpr u64 AV = 132;
    u64 ax = cx - AV / 2, ay = g_h / 2 - 120;
    // Тень тут не нужна: под аватаркой ровный фон, а её угол на плоском поле
    // читается как артефакт. Вместо неё - тонкая рамка акцентным цветом.
    fb::fillRoundedRect(ax - 3, ay - 3, AV + 6, AV + 6, AV / 8 + 3, fb::packHex(C_ACCENT));
    drawAvatar(shell::userAvatar(), ax, ay, AV, 0xE4E0D4);

    u64 ty = ay + AV + 26;
    {
        const char* nm = shell::userName();
        u64 tw = (u64)strCols(nm) * font::width();
        drawText(cx - tw / 2, ty, nm, C_TEXT, BG, false);
        ty += 28;
        const char* lg = shell::userLogin();
        u64 lw = (u64)strCols(lg) * font::width();
        drawText(cx - lw / 2, ty, lg, 0x8A94A6, BG, false);
        ty += 40;
    }

    // Кнопка входа. Её прямоугольник запоминаем - по нему же идёт и попадание.
    {
        g_loginBtnW = 200; g_loginBtnH = 44;
        g_loginBtnX = (i64)cx - g_loginBtnW / 2;
        g_loginBtnY = (i64)ty;
        fb::fillRoundedRect((u64)g_loginBtnX, (u64)g_loginBtnY,
                            (u64)g_loginBtnW, (u64)g_loginBtnH, 6, fb::packHex(C_ACCENT));
        const char* lbl = "Войти";
        u64 tw = (u64)strCols(lbl) * font::width();
        drawText((u64)g_loginBtnX + ((u64)g_loginBtnW - tw) / 2,
                 (u64)g_loginBtnY + 13, lbl, C_TEXT, C_ACCENT, false);
        ty += (u64)g_loginBtnH + 20;
    }

    const char* hint = "или просто нажмите Enter";
    u64 hw = (u64)strCols(hint) * font::width();
    drawText(cx - hw / 2, ty, hint, 0x6C7789, BG, false);
}



// Перерисовка ВСЕГО экрана целиком. Да, на каждое движение мыши при
// перетаскивании окна. Правильно было бы держать список "грязных"
// прямоугольников и трогать только их, но у окон есть тени и полупрозрачность,
// и как только окна перекрываются, аккуратный список превращается в кашу:
// пробовал, получил мусор по краям теней и откатил. Пока что вместо этого
// сделано так, чтобы сам кадр стоил дёшево - стол лежит в кэше, present
// выталкивает только изменившийся прямоугольник. Если возьмёшься за настоящие
// dirty rects - сначала посмотри `bench` до и после, а то легко сделать хуже.
void redrawAll() {
    // Мастер первого запуска забирает экран целиком: ни стола, ни таскбара, ни
    // окон. Отсюда и "незакрываемость" - закрывать просто нечего.
    if (loginActive()) { drawLogin(); return; }
    if (wizardActive()) { drawWizard(); return; }
    fb::resetClip();                 // окна сужают отсечение - начинаем кадр с чистого
    // fb::clear() тут не нужен: стол, верхняя панель и таскбар вместе покрывают
    // весь экран, а лишняя полноэкранная заливка - это ещё полмиллиона записей.
    drawDesktop();
    for (int i = 0; i < g_zn; ++i) if (!g_win[g_zlist[i]].minimized) drawWindow(g_zlist[i]);   // снизу вверх, свёрнутые пропускаем
    drawTaskbar();
    drawStartMenu();
    drawVolumePopup();
    drawToasts();
    drawSaveDlg();
}

// ---- курсор ----
void restoreUnder() {
    if (g_savedX < 0) return;
    for (int ry = 0; ry < CUR_H; ++ry)
        for (int rx = 0; rx < CUR_W; ++rx)
            fb::putPixel((u64)(g_savedX + rx), (u64)(g_savedY + ry), g_under[ry * CUR_W + rx]);
    g_savedX = -1;
}
void drawCursor() {
    const auto& f = fb::get();
    for (int ry = 0; ry < CUR_H; ++ry)
        for (int rx = 0; rx < CUR_W; ++rx) {
            u64 px = (u64)(g_curX + rx), py = (u64)(g_curY + ry);
            u32 v = 0;
            if (px < f.width && py < f.height)
                v = *reinterpret_cast<volatile u32*>(f.base + py * f.pitch + px * 4);
            g_under[ry * CUR_W + rx] = v;
        }
    g_savedX = g_curX; g_savedY = g_curY;
    u32 white = fb::packHex(0xFFFFFF), black = fb::packHex(0x000000);
    for (int ry = 0; ry < CUR_H; ++ry)
        for (int rx = 0; rx < CUR_W; ++rx) {
            char c = kCursor[ry][rx];
            if (c == 'o') fb::putPixel((u64)(g_curX + rx), (u64)(g_curY + ry), black);
            else if (c == 'w') fb::putPixel((u64)(g_curX + rx), (u64)(g_curY + ry), white);
        }
}
void clampCursor() {
    if (g_curX < 0) g_curX = 0;
    if (g_curY < 0) g_curY = 0;
    if (g_curX > (i64)g_w - 1) g_curX = g_w - 1;
    if (g_curY > (i64)g_h - 1) g_curY = g_h - 1;
}

// ---- действия ----
void openApp(int app) {
    if (!g_open[app]) {
        g_open[app] = true; setDefaultGeom(app); g_win[app].maximized = false;
        if (g_bootDone) audio::play(audio::SND_WIN_OPEN);
    }
    g_win[app].minimized = false;   // повторное открытие из "Пуска" разворачивает свёрнутое окно
    zRaise(app);
    g_menuOpen = false;
    g_needRedraw = true;
}
// Выбрать новое активное окно среди незасвёрнутых (топ z-списка), если старое
// активное только что свернулось. -1, если открытых незасвёрнутых окон нет.
void pickActiveSkipMinimized() {
    for (int i = g_zn - 1; i >= 0; --i) {
        if (!g_win[g_zlist[i]].minimized) { g_active = g_zlist[i]; return; }
    }
    g_active = -1;
}
void minimizeWindow(int id) {
    g_win[id].minimized = true;
    if (g_active == id) pickActiveSkipMinimized();
    g_needRedraw = true;
}
// Развернуть окно на всю рабочую область / вернуть в прежнюю (плавающую) геометрию.
// Границы рабочей области - те же отступы, что использует setDefaultGeom()/драг/ресайз.
void toggleMaximize(int id) {
    if (!winResizable(id)) return;
    Win& w = g_win[id];
    if (!w.maximized) {
        w.preMaxX = w.x; w.preMaxY = w.y; w.preMaxW = w.w; w.preMaxH = w.h;
        w.x = 4; w.y = (i64)PANEL_H + 4;
        w.w = g_w - 8; w.h = taskY - PANEL_H - 8;
        w.maximized = true;
    } else {
        w.x = w.preMaxX; w.y = w.preMaxY; w.w = w.preMaxW; w.h = w.preMaxH;
        w.maximized = false;
    }
    g_needRedraw = true;
}
void closeWindow(int id) {
    if (g_bootDone) audio::play(audio::SND_WIN_CLOSE);
    if (id == APP_SCRIPT && lang::active()) { lang::postEvent(4 /*window close*/, 0, 0); lang::stop(); if (g_scriptSink == 1) shell::scriptFinished(); g_scriptSink = 0; }
    if (isProcWin(id)) {
        if (process::slotRunning(procOf(id))) process::postEvent(procOf(id), {4 /*CLOSE*/, 0, 0, 0});
    } else if (id == APP_PRANK) {
        zRemove(id); zTop();                                  // шутку не закрыть насовсем -
        g_prankRespawn = pit::ticks() + (pit::hz() ? pit::hz() : 100);  // вернётся через ~1 с
    } else if (id < APP_COUNT) {
        g_open[id] = false; zRemove(id); zTop();
    }
    g_needRedraw = true;
}

// ---- Шутка-вирус: безобидная, но назойливая ----
inline u32 prnd() { g_prankSeed = g_prankSeed * 1664525u + 1013904223u; return g_prankSeed >> 8; }
inline bool prankSafe(int id) {                  // окна, которые шутке можно дёргать
    return id == APP_CLOCK || id == APP_ABOUT || id == APP_HELP || id == APP_MONITOR ||
           id == APP_USBDBG || id == APP_CHARMAP || id == APP_VIEWER;
}
void prankPlace(int id) {                         // случайная позиция окна на рабочем столе
    Win& w = g_win[id];
    if (!w.w) setDefaultGeom(id);
    i64 rx = (i64)g_w - (i64)w.w - 8, ry = (i64)taskY - (i64)w.h - 8;
    w.x = 8 + (i64)(prnd() % (rx > 8 ? (u32)(rx - 8) : 1));
    w.y = (i64)PANEL_H + 8 + (i64)(prnd() % (ry > (i64)PANEL_H + 8 ? (u32)(ry - PANEL_H - 8) : 1));
}
void startPrank() {
    g_prankSeed ^= (u32)(pit::ticks() | 1);
    g_prankOn = true; g_prankRespawn = 0;
    u64 hz = pit::hz() ? pit::hz() : 100;
    g_prankNextTp = pit::ticks(); g_prankNextMis = pit::ticks() + hz * 2;
}
void stopPrank() {
    g_prankOn = false;
    if (zIndex(APP_PRANK) >= 0) { zRemove(APP_PRANK); zTop(); }
    g_needRedraw = true;
}
void prankTick() {
    if (!g_prankOn) return;
    u64 t = pit::ticks(), hz = pit::hz() ? pit::hz() : 100;
    // Окошко ":) хи-хи" всегда должно быть на экране.
    if (zIndex(APP_PRANK) < 0 && t >= g_prankRespawn) {
        prankPlace(APP_PRANK); zRaise(APP_PRANK); g_needRedraw = true;
    }
    // Телепортируется каждые ~1.5-3.5 с.
    if (t >= g_prankNextTp && zIndex(APP_PRANK) >= 0) {
        prankPlace(APP_PRANK); zRaise(APP_PRANK);
        g_prankNextTp = t + hz + prnd() % (hz * 2 + 1);
        g_needRedraw = true;
    }
    // Мелкие пакости каждые ~5-10 с: открыть или закрыть безобидное окно.
    if (t >= g_prankNextMis) {
        g_prankNextMis = t + hz * 5 + prnd() % (hz * 5 + 1);
        int act = prnd() % 2;
        if (act == 0) {
            static const int apps[] = { APP_CLOCK, APP_ABOUT, APP_HELP, APP_CHARMAP, APP_MONITOR };
            openApp(apps[prnd() % 5]);
        } else if (g_zn > 1) {
            for (int tries = 0; tries < 8; ++tries) {
                int id = g_zlist[prnd() % (u32)g_zn];
                if (prankSafe(id)) { closeWindow(id); break; }
            }
        }
        g_needRedraw = true;
    }
}

int taskbarAppAt(i64 mx, i64 my) {
    if (my < (i64)(taskY + 5) || my > (i64)(taskY + TASKBAR_H - 5)) return -1;
    const u64 bw = tbBtnW();
    for (int i = 0; i < g_zn; ++i) {
        u64 bx = TB_X0 + (u64)i * (bw + TB_GAP);
        if (bx + bw > tbRightLimit()) break;         // ровно как в отрисовке: дальше кнопок нет
        if (mx >= (i64)bx && mx < (i64)(bx + bw)) return g_zlist[i];
    }
    return -1;
}

// Открыть программу из "Пуск": запускается сразу, без искусственной "установки"
// (копирование в память и так мгновенное - см. process::launch()/mapAndCopy()).
void openProgram(int progIdx) {
    program::Prog* p = program::get(progIdx);
    if (!p) return;
    g_menuOpen = false;
    if (!p->installed) program::setInstalled(progIdx);
    process::launch(p->name, p->data, p->size);   // окно откроется при старте слота
    g_needRedraw = true;
}

int menuItemAt(i64 mx, i64 my) {
    if (!g_menuOpen) return -1;
    i64 gx0 = 6 + (i64)MENU_PAD;
    if (mx < gx0 || mx >= gx0 + (i64)(MENU_COLS * MENU_CELL_W)) return -1;
    i64 top = (i64)itemsTop();
    if (my < top) return -1;
    u64 col = ((u64)(mx - gx0)) / MENU_CELL_W;
    u64 row = ((u64)(my - top)) / MENU_CELL_H;
    int idx = (int)(row * MENU_COLS + col);
    return (idx >= 0 && idx < menuTotal()) ? idx : -1;
}

// ---- Диспетчер задач: действия и ввод ----
void tmSetMsg(const char* m) { sCopy(g_tmMsg, m, sizeof(g_tmMsg)); }
void tmAction(int a) {
    int ids[16]; int n = tmBuild(ids, 16);
    if (n == 0 || g_tmSel < 0 || g_tmSel >= n) { tmSetMsg("Нет выбранной задачи"); g_needRedraw = true; return; }
    sched::ThreadInfo info;
    int slot = sched::info(ids[g_tmSel], &info) ? process::slotOfOwner(info.owner) : -1;
    if (slot < 0 || !process::slotRunning(slot)) { tmSetMsg("Выберите ЗАПУЩЕННУЮ задачу"); g_needRedraw = true; return; }
    if (a == 0)      { process::kill(slot);    tmSetMsg("Задача убита"); if (g_tmSel > 0) --g_tmSel; }
    else if (a == 1) { process::corrupt(slot); tmSetMsg("Помехи: холст испорчен"); }
    else if (a == 2) { process::chaos(slot);   tmSetMsg("Хаос: поток событий"); }
    g_needRedraw = true;
}
void tasksKey(u32 cp) {
    using namespace yvak::keyboard;
    int ids[16]; int n = tmBuild(ids, 16);
    if (cp == KEY_UP)   { if (g_tmSel > 0) --g_tmSel; g_needRedraw = true; return; }
    if (cp == KEY_DOWN) { if (g_tmSel < n - 1) ++g_tmSel; g_needRedraw = true; return; }
    if (cp == KEY_DELETE || cp == 'k' || cp == 'K') { tmAction(0); return; }
    if (cp == 'p' || cp == 'P') { tmAction(1); return; }
    if (cp == 'x' || cp == 'X') { tmAction(2); return; }
}
void tasksClick(i64 mx, i64 my) {
    for (int a = 0; a < 3; ++a) {
        i64* b = g_tmBtn[a];
        if (mx >= b[0] && mx < b[0] + b[2] && my >= b[1] && my < b[1] + b[3]) { tmAction(a); return; }
    }
    // Строки списка.
    int ids[16]; int n = tmBuild(ids, 16);
    i64 y0 = (i64)bodyY + 66;
    for (int i = 0; i < n; ++i) {
        i64 y = y0 + i * 24;
        if (my >= y - 2 && my < y - 2 + 24) { g_tmSel = i; tmSetMsg(""); g_needRedraw = true; return; }
    }
}

// Сдвинуть выбор на d позиций среди потомков (для навигации стрелками).
void filesSelectDelta(int d) {
    if (!g_fmDir) return;
    fs::Node* items[FM_MAX_ITEMS];
    int count = fmChildren(g_fmDir, items, FM_MAX_ITEMS);
    if (!count) return;
    int cur = -1; for (int i = 0; i < count; ++i) if (items[i] == g_fmSel) cur = i;
    int ni = (cur < 0) ? (d > 0 ? 0 : count - 1) : cur + d;
    if (ni < 0) ni = 0; if (ni >= count) ni = count - 1;
    g_fmSel = items[ni];
    fmMsg(""); g_needRedraw = true;
}
// Горячие клавиши файлового менеджера.
void filesKey(u32 cp) {
    using namespace yvak::keyboard;
    if (!g_fmDir) g_fmDir = fs::root();
    useBody(APP_FILES);
    int cols = g_fmGrid ? (int)((bodyW - 16) / FM_TILE_W) : 1; if (cols < 1) cols = 1;
    if (cp == '\n') { fmOpen(); g_needRedraw = true; return; }
    if (cp == 8) { fmUp(); return; }
    if (cp == KEY_DELETE) { fmDelete(); return; }
    if (cp == KEY_DOWN)  { filesSelectDelta(cols); return; }
    if (cp == KEY_UP)    { filesSelectDelta(-cols); return; }
    if (cp == KEY_RIGHT) { if (g_fmGrid) filesSelectDelta(1); else { fmOpen(); g_needRedraw = true; } return; }
    if (cp == KEY_LEFT)  { if (g_fmGrid) filesSelectDelta(-1); else fmUp(); return; }
    if (cp == KEY_CTRL_C) { fmCopy(); g_needRedraw = true; return; }
    if (cp == KEY_CTRL_X) { fmCut();  g_needRedraw = true; return; }
    if (cp == KEY_CTRL_V) { fmPaste(); return; }
    if (cp == KEY_CTRL_N) { fmPromptOpen(FP_NEWDIR); return; }
    if (cp == KEY_CTRL_R) { fmPromptOpen(FP_RENAME); return; }
    if (cp == KEY_CTRL_A) { g_fmGrid ^= 1; fmMsg(g_fmGrid ? "Вид: сетка" : "Вид: список"); g_needRedraw = true; return; }
}

void filesClick(i64 mx, i64 my) {
    if (!g_fmDir) g_fmDir = fs::root();
    if (g_fmPrompt) return;                        // открыт диалог имени - список не трогаем
    if (menuBarClick(APP_FILES, mx, my)) return;   // меню-бар перехватывает клики
    u64 top = fmListTop();
    u64 cols = g_fmGrid ? ((bodyW - 16) / FM_TILE_W) : 1; if (cols < 1) cols = 1;
    int idx = 0;
    // Прямоугольник элемента idx; true - курсор внутри.
    auto hit = [&]() -> bool {
        if (g_fmGrid) {
            i64 tx = (i64)bodyX + 8 + (idx % (int)cols) * (i64)FM_TILE_W;
            i64 ty = (i64)top + (idx / (int)cols) * (i64)FM_TILE_H;
            return mx >= tx && mx < tx + (i64)FM_TILE_W - 6 && my >= ty && my < ty + (i64)FM_TILE_H - 6;
        }
        i64 y = (i64)top + idx * (i64)FM_ROW_H;
        return my >= y - 2 && my < y - 2 + (i64)FM_ROW_H;
    };
    if (g_fmDir->parent) { if (hit()) { fmUp(); return; } ++idx; }
    fs::Node* items[FM_MAX_ITEMS];
    int ni = fmChildren(g_fmDir, items, FM_MAX_ITEMS);
    for (int k = 0; k < ni; ++k) {
        fs::Node* c = items[k];
        if (hit()) {
            if (g_fmSel == c) fmOpen();              // повторный клик - открыть
            else { g_fmSel = c; fmMsg(""); g_needRedraw = true; }
            return;
        }
        ++idx;
    }
}

// Выполнить действие пункта меню приложения id (коды совпадают с прежними кнопками).
void mbDispatch(int id, int act) {
    if (id == APP_NOTEPAD) {
        switch (act) {
            case 0: saveDlgOpen(APP_NOTEPAD); break;
            case 1: npNew(); break;
            case 2: clipCopy(g_npBuf, g_npLen, g_npCur); break;
            case 3: clipCut(g_npBuf, g_npLen, g_npCur); break;
            case 4: clipPaste(g_npBuf, g_npLen, g_npCur, sizeof(g_npBuf)); break;
            case 100: sCopy(g_npMsg, "Ctrl+C/X/V · Ctrl+Z/Y - отмена · колесо - прокрутка", sizeof(g_npMsg)); break;
        }
    } else if (id == APP_IDE) {
        switch (act) {
            case 0: ideCheck(); break;
            case 1: ideRun(); break;
            case 2: saveDlgOpen(APP_IDE); break;
            case 3: ideNew(); break;
            case 4: clipCopy(g_ideBuf, g_ideLen, g_ideCur); break;
            case 5: clipCut(g_ideBuf, g_ideLen, g_ideCur); break;
            case 6: clipPaste(g_ideBuf, g_ideLen, g_ideCur, sizeof(g_ideBuf)); break;
            case 7: ideToggleLang(); break;
            case 100: sCopy(g_ideMsg, "PgUp/PgDn - листать 'Вывод' · Ctrl+Z/Y - отмена", sizeof(g_ideMsg)); break;
        }
    } else if (id == APP_FILES) {
        switch (act) {
            case 0: fmOpen(); break;
            case 1: fmCopy(); break;
            case 2: fmPaste(); break;
            case 3: fmDelete(); break;
            case 4: fmUp(); break;
            case 5: fmPromptOpen(FP_NEWDIR); break;
            case 6: fmPromptOpen(FP_NEWFILE); break;
            case 7: fmPromptOpen(FP_RENAME); break;
            case 8: fmCut(); break;
            case 10: g_fmGrid = 0; fmMsg("Вид: список"); break;
            case 11: g_fmGrid = 1; fmMsg("Вид: сетка"); break;
            case 100: fmMsg("Ctrl+N - папка · Ctrl+R - переименовать · Del - удалить · Ctrl+C/X/V - копир/выр/встав · Ctrl+A - вид"); break;
        }
    }
    g_needRedraw = true;
}

// Клик по телу окна id (mx,my - экранные координаты).
void contentClick(int id, i64 mx, i64 my) {
    useBody(id);
    if (id == APP_FILES) filesClick(mx, my);
    else if (id == APP_SETTINGS || id == APP_MONITOR) settingsClick(mx, my);
    else if (id == APP_NOTEPAD) notepadClick(mx, my);
    else if (id == APP_CHARMAP) charmapClick(mx, my);
    else if (id == APP_TASKS) tasksClick(mx, my);
    else if (id == APP_RAZUM) razumClick(mx, my);
    else if (id == APP_IDE) ideClick(mx, my);
    // окна процессов получают клики через маршрутизацию мыши в run()
}

void handleClick(i64 mx, i64 my) {
    audio::play(audio::SND_CLICK);
    // Модальный диалог "Сохранить как" перехватывает все клики.
    if (g_saveOpen) { saveDlgClick(mx, my); return; }
    // Регулятор громкости в таскбаре - до всего остального: его оверлей
    // висит над окнами и должен ловить клики раньше них.
    if (volumeClick(mx, my)) return;
    // Кнопка "Пуск" (логотип).
    {
        u64 sx, sy, sw, sh; startBtnRect(sx, sy, sw, sh);
        if (mx >= (i64)sx && mx < (i64)(sx + sw) && my >= (i64)sy && my < (i64)(sy + sh)) {
            mbClose(); g_menuOpen = !g_menuOpen; g_volOpen = false; g_needRedraw = true; return;
        }
    }
    // Меню "Пуск".
    if (g_menuOpen) {
        // Кнопки питания в футере.
        for (int i = 0; i < 2; ++i) {
            u64 bx, by, bw, bh; powerBtnRect(i, bx, by, bw, bh);
            if (mx >= (i64)bx && mx < (i64)(bx + bw) && my >= (i64)by && my < (i64)(by + bh)) {
                fs::sync();                             // сохранить ФС перед питанием
                audio::play(audio::SND_SHUTDOWN);
                busyTicks(pit::hz() ? pit::hz() : 100);  // дать звуку доиграть
                if (i == 0) power::shutdown(); else power::reboot();
            }
        }
        int mi = menuItemAt(mx, my);
        if (mi >= 0) { if (mi < APP_COUNT) openApp(mi); else openProgram(mi - APP_COUNT); return; }
        g_menuOpen = false; g_needRedraw = true;       // клик мимо меню - закрыть и продолжить
    }
    // Кнопка окна в таскбаре: активное развёрнутое окно - сворачивает,
    // свёрнутое или неактивное - разворачивает/поднимает.
    int ta = taskbarAppAt(mx, my);
    if (ta >= 0) {
        if (ta != g_mbApp) mbClose();
        if (ta == g_active && !g_win[ta].minimized) minimizeWindow(ta);
        else { g_win[ta].minimized = false; zRaise(ta); }
        g_needRedraw = true; return;
    }
    // Окна: верхнее под курсором (свёрнутые не рисуются и не кликабельны).
    for (int i = g_zn - 1; i >= 0; --i) {
        int id = g_zlist[i];
        if (g_win[id].minimized) continue;
        Win& w = g_win[id];
        if (mx >= w.x - 1 && mx < (i64)(w.x + (i64)w.w + 1) &&
            my >= w.y - 1 && my < (i64)(w.y + (i64)w.h + 1)) {
            zRaise(id); g_needRedraw = true;
            TitleBtn close, maxBtn, minBtn; bool showMinMax;
            titleButtonRects(id, close, maxBtn, minBtn, showMinMax);
            if (mx >= (i64)close.x && mx < (i64)(close.x + close.w) && my >= (i64)close.y && my < (i64)(close.y + close.h)) {
                closeWindow(id); return;
            }
            if (showMinMax && mx >= (i64)maxBtn.x && mx < (i64)(maxBtn.x + maxBtn.w) && my >= (i64)maxBtn.y && my < (i64)(maxBtn.y + maxBtn.h)) {
                toggleMaximize(id); return;
            }
            if (showMinMax && mx >= (i64)minBtn.x && mx < (i64)(minBtn.x + minBtn.w) && my >= (i64)minBtn.y && my < (i64)(minBtn.y + minBtn.h)) {
                minimizeWindow(id); return;
            }
            if (winResizable(id) && mx >= (i64)(w.x + (i64)w.w - (i64)RESIZE_GRIP) &&
                my >= (i64)(w.y + (i64)w.h - (i64)RESIZE_GRIP)) {
                g_resize = id; return;                  // уголок -> изменение размера
            }
            if (my < (i64)(w.y + TITLE_H)) {            // заголовок -> перетаскивание
                g_drag = id; g_dragDX = mx - w.x; g_dragDY = my - w.y; return;
            }
            contentClick(id, mx, my);                  // тело
            return;
        }
    }
}

} // namespace

void init() {
    const auto& f = fb::get();
    g_w = f.width; g_h = f.height;
    taskY = g_h - TASKBAR_H;

    shell::init();
    loadWallChoice();              // обои, выбранные в прошлый раз
    g_fmDir = fs::root();          // файловый менеджер стартует в корне
    openApp(APP_USBDBG);           // окно отладки USB (под)
    openApp(APP_TERMINAL);         // терминал поверх, в фокусе
    g_bootDone = true;
    if (!shell::hasUser()) wizardStart();   // первый запуск - знакомство
    else loginStart();                      // иначе заставка входа (она же сыграет звук старта)
    redrawAll();

    g_curX = g_w / 2; g_curY = g_h / 2;
    drawCursor();
    fb::present();
}

// Прокрутка колесом мыши -> активный редактор (dz>0 - к началу текста).
void onWheel(int dz) {
    // Над раскрытым оверлеем громкости колесо крутит громкость, а не списки.
    if (g_volOpen) {
        audio::setVolume(audio::volume() + dz * 5);
        if (dz > 0) audio::setMuted(false);
        g_needRedraw = true;
        return;
    }
    int step = dz * 3;                                 // строк за "щелчок"
    if (g_active == APP_SETTINGS) {
        useBody(APP_SETTINGS);                              // bodyH тут ещё от чужого окна
        g_setScroll -= (i64)step * 12;                      // dz>0 - к началу списка
        i64 maxScroll = g_setContentH - (i64)bodyH;
        if (maxScroll < 0) maxScroll = 0;
        if (g_setScroll > maxScroll) g_setScroll = maxScroll;
        if (g_setScroll < 0) g_setScroll = 0;
    }
    else if (g_active == APP_NOTEPAD) { g_npScroll -= step; if (g_npScroll < 0) g_npScroll = 0; }
    else if (g_active == APP_RAZUM) { g_rzScroll -= step; if (g_rzScroll < 0) g_rzScroll = 0; }
    else if (g_active == APP_IDE) {
        if (g_ideFocus == 1) { g_ideOutScroll -= step; if (g_ideOutScroll < 0) g_ideOutScroll = 0; }
        else { g_ideCodeScroll -= step; if (g_ideCodeScroll < 0) g_ideCodeScroll = 0; }
    }
    else return;
    g_needRedraw = true;
}

[[noreturn]] void run() {
    for (;;) {
        asm volatile("hlt");
        restoreUnder();

        // Жизненный цикл окон процессов: появился слот -> открыть окно; пропал -> закрыть.
        for (int s = 0; s < process::MAX; ++s) {
            bool r = process::slotRunning(s);
            int id = APP_PROC0 + s;
            if (r && !g_wasRunning[s]) { setDefaultGeom(id); g_win[id].minimized = false; g_win[id].maximized = false; zRaise(id); g_needRedraw = true; }
            if (!r && g_wasRunning[s]) { zRemove(id); zTop(); g_needRedraw = true; }
            g_wasRunning[s] = r;
        }

        // Клавиатура -> окно в фокусе.
        u32 cp;
        while (keyboard::poll(cp)) {
            if (loginActive()) { loginKey(cp); continue; }     // заставка входа забирает всё
            if (wizardActive()) { wizardKey(cp); continue; }   // мастер забирает всё
            if (g_saveOpen) {                          // модалка "Сохранить как" ловит ввод
                if (cp == '\n') saveDlgConfirm(); else saveDlgKey(cp);
                continue;
            }
            if (cp == keyboard::KEY_MENU) {          // Ctrl+E - меню "Пуск"
                mbClose(); g_menuOpen = !g_menuOpen;
                audio::play(audio::SND_CLICK);
                g_needRedraw = true;
                continue;
            }
            if (g_menuOpen) { g_menuOpen = false; g_needRedraw = true; }
            // Пока работает YScript-программа - весь ввод идёт ей (не редакторам/шеллу).
            if (lang::active()) {
                if (cp == 27) { lang::stop(); g_needRedraw = true; continue; }   // Esc - остановить
                if (lang::waitingInput()) {                                       // сбор строки для input()
                    if (cp == '\n') {
                        g_scriptLine[g_scriptLineLen] = 0;
                        if (g_scriptSink == 2) ideOutCb("\n"); else { char nl = '\n'; shell::feed(&nl, 1); }
                        lang::provideInput(g_scriptLine); g_scriptLineLen = 0; g_needRedraw = true;
                    } else if (cp == 8) {
                        while (g_scriptLineLen > 0 && ((u8)g_scriptLine[g_scriptLineLen-1] & 0xC0) == 0x80) --g_scriptLineLen;
                        if (g_scriptLineLen > 0) --g_scriptLineLen;
                    } else if (cp >= ' ') {
                        char b[4]; int n = utf8enc(cp, b);
                        if (g_scriptLineLen + n < (int)sizeof(g_scriptLine) - 1) {
                            for (int k = 0; k < n; ++k) g_scriptLine[g_scriptLineLen++] = b[k];
                            b[n] = 0;
                            if (g_scriptSink == 2) ideOutCb(b); else shell::feed(b, n);   // эхо (консоль IDE / терминал)
                        }
                    }
                } else {
                    lang::postEvent(1 /*key*/, (int)cp, 0);                        // событие клавиши в программу
                }
                continue;
            }
            if (g_active == APP_TERMINAL) { shell::onChar(cp); g_needRedraw = true; }
            else if (g_active == APP_NOTEPAD) npKey(cp);
            else if (g_active == APP_IDE) ideKey(cp);
            else if (g_active == APP_FILES) { if (g_fmPrompt) fmPromptKey(cp); else filesKey(cp); }
            else if (g_active == APP_TASKS) tasksKey(cp);
            else if (g_active == APP_RAZUM) razumKey(cp);
            else if (isProcWin(g_active) && process::slotRunning(procOf(g_active)))
                process::postEvent(procOf(g_active), {1 /*KEY*/, cp, 0, 0});
        }
        if (keyboard::consumeLayoutChange()) g_needRedraw = true;

        // Пампинг YScript-программы (кооперативный степпер) - UI остаётся живым.
        if (lang::active()) {
            int st = lang::runStep();
            g_needRedraw = true;
            if (st == lang::YS_DONE || st == lang::YS_ERROR || !lang::active()) {
                if (g_scriptSink == 1) shell::scriptFinished();
                g_scriptSink = 0;
            }
        }

        // Вывод программ (print) -> терминал (если открыт).
        if (zIndex(APP_TERMINAL) >= 0) {
            char ob[256]; int on = 0; char c8; bool any = false;
            while (syscall::poll(c8)) {
                any = true; ob[on++] = c8;
                if (on == (int)sizeof(ob) - 1) { shell::feed(ob, on); on = 0; }
            }
            if (on) shell::feed(ob, on);
            if (any) g_needRedraw = true;
        } else {
            char c8; while (syscall::poll(c8)) {}   // терминал закрыт - выбрасываем вывод
        }

        hwTick();          // срез показателей железа для "Железа" (десять раз в секунду)

        // USB: воткнули/выдернули - сказать об этом вслух и всплывашкой.
        {
            int ht; bool attached;
            while (xhci::pollHotplug(ht, attached)) {
                const char* msg;
                if (ht == 1)      msg = attached ? "Клавиатура подключена"     : "Клавиатура отключена";
                else if (ht == 2) msg = attached ? "Мышь подключена"           : "Мышь отключена";
                else              msg = attached ? "USB-накопитель подключён"  : "USB-накопитель отключён";
                notify(msg, !attached);
                audio::play(attached ? audio::SND_NOTIFY : audio::SND_ERROR);
                g_needRedraw = true;
            }
            if (toastTick()) g_needRedraw = true;
        }

        // Мышь -> курсор.
        bool moved = false;
        int wheel = 0;
        if (mouse::absolute()) {
            mouse::Abs a;
            if (mouse::pollAbs(a)) {
                g_curX = (i64)a.x * (i64)g_w / 65535;
                g_curY = (i64)a.y * (i64)g_h / 65535;
                g_curLeft = a.left; moved = true; wheel = a.dz;
                clampCursor();
            }
        } else {
            mouse::Delta d;
            if (mouse::poll(d)) {
                g_curX += d.dx * g_cursorSens; g_curY += d.dy * g_cursorSens;
                g_curLeft = d.left; moved = true; wheel = d.dz;
                clampCursor();
            }
        }
        if (wheel) onWheel(wheel);                        // прокрутка колесом
        bool clickEdge = g_curLeft && !g_prevLeft;
        if (clickEdge) {
            if (loginActive())       loginClick(g_curX, g_curY);
            else if (wizardActive()) wizardClick(g_curX, g_curY);
            else                     handleClick(g_curX, g_curY);
        }

        if (loginActive()) {
            loginTick();
            fb::resetClip();
            if (g_needRedraw) { redrawAll(); g_needRedraw = false; ++g_frames; }
            drawCursor();
            fb::present();
            g_prevLeft = g_curLeft;
            continue;
        }

        if (wizardActive()) {
            // Шкала проверок "проявляется" по времени - держим кадр живым.
            if (g_wizStep == WZ_LOAD) g_needRedraw = true;
            fb::resetClip();
            if (g_needRedraw) { redrawAll(); g_needRedraw = false; ++g_frames; }
            drawCursor();
            fb::present();
            g_prevLeft = g_curLeft;
            continue;
        }

        // Протяжка ползунка громкости: пока держим кнопку, следим за курсором.
        if (g_volDrag) {
            if (!g_curLeft) g_volDrag = false;
            else if (moved) { volSetFromY(g_curY); g_needRedraw = true; }
        }

        // Перетаскивание окна за заголовок.
        if (g_drag >= 0) {
            if (g_curLeft) {
                Win& w = g_win[g_drag];
                i64 nx = g_curX - g_dragDX, ny = g_curY - g_dragDY;
                if (nx < -(i64)w.w + 60) nx = -(i64)w.w + 60;
                if (nx > (i64)g_w - 60) nx = (i64)g_w - 60;
                if (ny < (i64)PANEL_H + 2) ny = (i64)PANEL_H + 2;
                if (ny > (i64)taskY - (i64)TITLE_H) ny = (i64)taskY - (i64)TITLE_H;
                if (nx != w.x || ny != w.y) { w.x = nx; w.y = ny; g_needRedraw = true; }
            } else g_drag = -1;
        }

        // Изменение размера окна за уголок справа-снизу.
        if (g_resize >= 0) {
            if (g_curLeft) {
                Win& w = g_win[g_resize];
                i64 nw = g_curX - w.x + (i64)RESIZE_GRIP / 2;
                i64 nh = g_curY - w.y + (i64)RESIZE_GRIP / 2;
                if (nw < (i64)WIN_MIN_W) nw = (i64)WIN_MIN_W;
                if (nh < (i64)WIN_MIN_H) nh = (i64)WIN_MIN_H;
                if (w.x + nw > (i64)g_w - 2)    nw = (i64)g_w - 2 - w.x;
                if (w.y + nh > (i64)taskY - 2)  nh = (i64)taskY - 2 - w.y;
                if ((u64)nw != w.w || (u64)nh != w.h) { w.w = (u64)nw; w.h = (u64)nh; g_needRedraw = true; }
            } else g_resize = -1;
        }

        // Мышь -> окно процесса в фокусе (если не тащим окно).
        int curProc = isProcWin(g_active) ? procOf(g_active) : -1;
        bool curRun = (curProc >= 0) && process::slotRunning(curProc);
        if (g_drag < 0 && curRun && (moved || clickEdge)) {
            useBody(g_active);
            i64 lx = g_curX - (i64)bodyX, ly = g_curY - (i64)bodyY;
            if (lx >= 0 && ly >= 0 && lx < (i64)bodyW && ly < (i64)bodyH) {
                int cx = (int)(lx * process::CW / (i64)bodyW);
                int cy = (int)(ly * process::CH / (i64)bodyH);
                process::postEvent(curProc, {2 /*MOVE*/, (u32)(g_curLeft ? 1 : 0), cx, cy});
                if (clickEdge) process::postEvent(curProc, {3 /*CLICK*/, 0, cx, cy});
            }
        }
        // Выделение текста мышью: тянем второй конец, пока держим кнопку.
        if (g_selDrag) {
            if (!g_curLeft) g_selDrag = false;
            else if (moved && (g_active == APP_NOTEPAD || g_active == APP_IDE) && g_drag < 0 && g_resize < 0) {
                useBody(g_active);
                if (g_active == APP_NOTEPAD) {
                    u64 tx, ty, tw, th; npTextArea(tx, ty, tw, th);
                    g_npCur = wrapOffsetAt(tx, ty, tw, th, g_npBuf, g_npLen, g_npCur, g_npScroll, 0, g_curX, g_curY);
                } else if (g_ideFocus == 0) {
                    u64 gutW, ax, ay, aw, codeH, outY, outH, statusY; ideLayout(gutW, ax, ay, aw, codeH, outY, outH, statusY);
                    g_ideCur = wrapOffsetAt(ax + gutW + 6, ay + 6, aw - gutW - 12, codeH - 12, g_ideBuf, g_ideLen, g_ideCur, g_ideCodeScroll, (int)gutW, g_curX, g_curY);
                }
                g_needRedraw = true;
            }
        }
        g_prevLeft = g_curLeft;

        // Шутка-вирус (если включён): телепорт окошка, мелкие пакости.
        prankTick();

        // Раз в секунду - обновить часы/счётчики. ОПТИМИЗАЦИЯ ПРОИЗВОДИТЕЛЬНОСТИ:
        // полная перерисовка всего экрана нужна только если активное окно "живое"
        // (Часы/Монитор/USB-отладка). Иначе перерисовываем лишь верхнюю панель и
        // таскбар (часы) - это копеечно и не трогает содержимое окон.
        u64 sec = pit::ticks() / (pit::hz() ? pit::hz() : 100);
        if (sec != g_lastSec) {
            g_lastSec = sec;
            g_fps = g_frames; g_frames = 0;
            bool live = (g_active == APP_CLOCK || g_active == APP_MONITOR || g_active == APP_USBDBG);
            if (live || g_menuOpen) g_needRedraw = true;
            else if (!g_needRedraw) { drawTaskbar(); }
        }

        // Окно "Разум": перерисовать, если у службы что-то поменялось.
        razumTick();

        // Программы обновили холст: верхнее окно - блитим на месте; иначе - полная перерисовка.
        for (int s = 0; s < process::MAX; ++s) {
            if (process::slotRunning(s) && process::takeDirty(s)) {
                int id = APP_PROC0 + s;
                if (!g_menuOpen && !g_needRedraw && g_zn && g_zlist[g_zn - 1] == id) {
                    // Быстрый путь: холст верхнего окна перекладываем на месте,
                    // без полной перерисовки. Отсекаем по рабочей области -
                    // окно можно утащить под таскбар, и без этого холст его
                    // затирал (полная перерисовка рисует таскбар последним и
                    // потому проблему прятала).
                    fb::ClipRect sc = pushClip(0, (i64)PANEL_H, (i64)g_w, (i64)taskY);
                    useBody(id); blitCanvas(s);
                    fb::restoreClip(sc);
                } else {
                    g_needRedraw = true;
                }
            }
        }

        if (g_needRedraw) { redrawAll(); g_needRedraw = false; ++g_frames; }
        fb::resetClip();            // курсор рисуется поверх всего и ничем не отсекается
        drawCursor();
        fb::present();              // вытолкнуть "грязный" прямоугольник на экран
    }
}

[[noreturn]] void workerA() { for (;;) { g_cntA = g_cntA + 1; asm volatile("hlt"); } }
[[noreturn]] void workerB() { for (;;) { g_cntB = g_cntB + 1; asm volatile("hlt"); } }

// ---- YScript graphics window: gui-scope helpers (see host forwarders below) ----
void requestScriptRedraw() { g_needRedraw = true; }
void scrOpen(const char* title, int w, int h) {
    if (w < 16) w = 16; if (h < 16) h = 16;
    if (w > 1600) w = 1600; if (h > 1200) h = 1200;
    if (g_scrCanvas) heap::kfree(g_scrCanvas);
    g_scrCanvas = static_cast<u32*>(heap::kmalloc((u64)w * h * 4));
    g_scrW = w; g_scrH = h;
    if (g_scrCanvas) for (int i = 0; i < w * h; ++i) g_scrCanvas[i] = fb::packHex(0x0B1420);
    (void)title;
    openApp(APP_SCRIPT);
    g_needRedraw = true;
}
void scrClear(u32 rgb) { if (g_scrCanvas) for (int i = 0; i < g_scrW * g_scrH; ++i) g_scrCanvas[i] = fb::packHex(rgb); }
void scrRect(int x, int y, int w, int h, u32 rgb) { for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) scrPixelRaw(x + i, y + j, rgb); }
void scrLine(int x0, int y0, int x1, int y1, u32 rgb) {
    int dx = x1 - x0, dy = y1 - y0; int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1; int err = (ax > ay ? ax : -ay) / 2;
    for (;;) { scrPixelRaw(x0, y0, rgb); if (x0 == x1 && y0 == y1) break; int e2 = err; if (e2 > -ax) { err -= ay; x0 += sx; } if (e2 < ay) { err += ax; y0 += sy; } }
}
void scrText(int x, int y, const char* s, u32 rgb) {
    u32 fg = fb::packHex(rgb);
    int cx = x;
    for (const char* p = s; *p; ) {
        u32 cp; p += font::decodeUtf8(p, cp);
        font::blitGlyph(cp, (u64)cx, (u64)y, [&](u64 dx, u64 dy, u8 cov) {
            int px = (int)dx, py = (int)dy;
            if (!g_scrCanvas || px < 0 || py < 0 || px >= g_scrW || py >= g_scrH) return;
            u32& dst = g_scrCanvas[py * g_scrW + px];
            dst = fb::blendPacked(fg, dst, cov, fb::get().red_shift, fb::get().green_shift, fb::get().blue_shift);
        });
        cx += (int)font::width();
    }
}

void runScript(const char* src, int sink) { startScript(src, sink); }

void launchIDE(const char* name, const char* src, int len) {
    ideNew();
    if (name && name[0]) sCopy(g_ideName, name, sizeof(g_ideName));
    if (len > (int)sizeof(g_ideBuf) - 1) len = (int)sizeof(g_ideBuf) - 1;
    for (int i = 0; i < len; ++i) g_ideBuf[i] = src[i];
    g_ideLen = len; g_ideBuf[len] = 0;
    openApp(APP_IDE);
}

void ideSetLang(int lang) {
    g_ideLang = lang ? 1 : 0;
    sCopy(g_ideMsg, g_ideLang ? "Язык: Си (ЫвакCC)" : "Язык: YScript", sizeof(g_ideMsg));
}

void launchFiles() { openApp(APP_FILES); }
void launchTasks() { openApp(APP_TASKS); }
void launchSettings() { openApp(APP_SETTINGS); }
void launchRazum() { openApp(APP_RAZUM); }

int redrawsPerSec() { return (int)g_fps; }

u64 benchRedraw(int n) {
    if (n < 1) n = 1;
    if (n > 500) n = 500;
    u64 t0 = pit::ticks();
    for (int i = 0; i < n; ++i) { redrawAll(); fb::present(); }
    u64 dt = pit::ticks() - t0;
    g_needRedraw = true;                  // вернуть экран в нормальное состояние
    return dt;
}

} // namespace yvak::gui

// ---- host graphics forwarders (declared in lang/host.hpp) ----
namespace yvak::host {
bool winOpen(const char* title, int w, int h) { yvak::gui::scrOpen(title, w, h); return true; }
void winClear(u32 color) { yvak::gui::scrClear(color); }
void winRect(int x, int y, int w, int h, u32 color) { yvak::gui::scrRect(x, y, w, h, color); }
void winPixel(int x, int y, u32 color) { yvak::gui::scrPixelRaw(x, y, color); }
void winLine(int x0, int y0, int x1, int y1, u32 color) { yvak::gui::scrLine(x0, y0, x1, y1, color); }
void winText(int x, int y, const char* s, u32 color) { yvak::gui::scrText(x, y, s, color); }
void winFlush() { yvak::gui::requestScriptRedraw(); }
bool winPoll(int&, int&, int&) { return false; }   // events arrive with the threaded model (later)
} // namespace yvak::host

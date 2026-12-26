#include "../ui/locale.hpp"
// ЫвакОС - выбор режима при загрузке полной сборки.
//
// Отдельные образы сборок остаются, но на полной флешке удобнее один образ на всё:
// принёс в класс - выбрал Доску, дома - полную. Меню появляется после заставки
// Ывак Inc., когда уже живы клавиатура, мышь и сенсор. Выбор запоминается и через
// три секунды без нажатий запускается сам, так что дома меню почти не мешает.
// Рисуем прямо в кадр, как заставка: окон ещё нет.
#include "boot_menu.hpp"
#include "desk.hpp"
#include "../profile.hpp"
#include "../framebuffer.hpp"
#include "../ui/gfx.hpp"
#include "../ui/text.hpp"
#include "../ui/glow.hpp"
#include "../ui/splash.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/mouse.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/board.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../ai/service.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace yvak::ui;

namespace {
constexpr int MAX_ITEMS = profile::COUNT;
constexpr u64 AUTO_MS = 3000;          // через сколько без нажатий грузимся сами
constexpr u64 FRAME_MS = 50;
constexpr Color ACCENT = rgb(0x6FD3FF);
constexpr Color INK = rgb(0xF4F7FB);
constexpr Color DIM = rgba(0xDCE6F2, 170);

// Порядок в меню: сначала то, что выбирают чаще всего.
constexpr profile::Id ORDER[] = {
    profile::FULL, profile::AURORA, profile::ZEN, profile::MOSTECH, profile::TABLO, profile::KRUZHOK, profile::RADIO,
    profile::YVAK95, profile::LEGKAYA, profile::TEXT, profile::RAZUM,
};

struct Menu {
    profile::Id items[MAX_ITEMS];
    Rect cards[MAX_ITEMS];
    int n = 0;
    int sel = 0;
    bool touched = false;              // человек что-то нажал: таймер больше не идёт
    u64 startMs = 0;
    int curX = 0, curY = 0;
    bool showCursor = false;
    Surface bg;
};

// До планировщика sched::nap не спит: ждём тик таймера сами (hlt до прерывания).
void msleepish() { u64 t = pit::ticks(); while (pit::ticks() == t) asm volatile("sti; hlt"); }

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 100; return pit::ticks() * 1000 / hz; }

Surface screen() {
    const fb::Framebuffer& f = fb::get();
    Surface s;
    s.px = reinterpret_cast<u32*>(f.base);
    s.w = (int)f.width; s.h = (int)f.height;
    s.stride = (int)(f.pitch / 4);
    s.owned = false;
    return s;
}

bool available(profile::Id id) {
    // Разум без модели - пустая комната, в меню его не показываем.
    if (id == profile::RAZUM) return ai::service::state() != ai::service::ST_ABSENT;
    return true;
}

int defaultIndex(const Menu& m) {
    const char* want = cfg("boot.mode", "");
    for (int i = 0; i < m.n; ++i) if (!strcmp(profile::info(m.items[i]).key, want)) return i;
    // На панели Мостех первой должна стоять Доска, даже если меню видят впервые.
    if (board::mostech())
        for (int i = 0; i < m.n; ++i) if (m.items[i] == profile::MOSTECH) return i;
    return 0;
}

// Фон один раз: тёмное "стекло" с цветными пятнами под ним.
void paintBackground(Surface& s, int k) {
    Painter p(s);
    p.gradientV(Rect(0, 0, s.w, s.h), rgb(0x0A1426), rgb(0x16284A));
    glow(s, s.w * 18 / 100, s.h * 22 / 100, s.h * 60 / 100, 0x2EA8FF, 110);
    glow(s, s.w * 86 / 100, s.h * 30 / 100, s.h * 55 / 100, 0x9B6CFF, 100);
    glow(s, s.w * 62 / 100, s.h, s.h * 70 / 100, 0x2FE0C0, 80);
    p.textIn(Rect(0, imin(s.h / 12, 24 * k), s.w, 56 * k), "ЫвакОС", font(44 * k, 800), INK, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(0, imin(s.h / 12, 24 * k) + 58 * k, s.w, 28 * k), "Выберите режим. Программы везде одни и те же, меняется лицо",
             font(17 * k, 500), DIM, AL_CENTER | AL_VCENTER);
}

void layout(Menu& m, int w, int h, int k) {
    int cols = w >= 1100 * k ? 3 : 2;
    int gap = h < 850 * k ? 6 * k : 18 * k;
    int cw = (w - 2 * 48 * k - (cols - 1) * gap) / cols;
    if (cw > 380 * k) cw = 380 * k;
    int rows = (m.n + cols - 1) / cols;
    int ch = imin(104 * k, (h - 194 * k - (rows - 1) * gap) / rows);
    int totalW = cols * cw + (cols - 1) * gap, totalH = rows * ch + (rows - 1) * gap;
    int x0 = (w - totalW) / 2, y0 = (h - totalH) / 2 + 30 * k;
    for (int i = 0; i < m.n; ++i)
        m.cards[i] = Rect(x0 + (i % cols) * (cw + gap), y0 + (i / cols) * (ch + gap), cw, ch);
}

void paint(Menu& m, int k) {
    Surface s = screen();
    Painter p(s);
    p.blit(m.bg, 0, 0);
    for (int i = 0; i < m.n; ++i) {
        const profile::Info& in = profile::info(m.items[i]);
        Rect r = m.cards[i];
        bool on = i == m.sel;
        float rad = 18.0f * (float)k;
        if (on) p.shadow(r, rad, 24 * k, rgba(0x000000, 120), 6 * k);
        p.fillRound(r, rad, on ? rgba(0xFFFFFF, 52) : rgba(0xFFFFFF, 20));
        // Блик сверху: половина "жидкого стекла".
        p.fillRound4(Rect(r.x, r.y, r.w, r.h / 2), rad, rad, 0, 0, rgba(0xFFFFFF, on ? 22 : 10));
        p.strokeRound(r, rad, on ? 2.5f * (float)k : 1.0f * (float)k, on ? ACCENT : rgba(0xFFFFFF, 60));
        Rect chip(r.x + 18 * k, r.y + (r.h - 34 * k) / 2, 34 * k, 34 * k);
        p.fillRound(chip, 10.0f * (float)k, on ? ACCENT : rgba(0xFFFFFF, 34));
        char num[3] = { (char)('1' + i), 0, 0 };
        if (i >= 9) { num[0] = '1'; num[1] = (char)('0' + i - 9); }
        p.textIn(chip, num, font(18 * k, 800), on ? rgb(0x0A1426) : INK, AL_CENTER | AL_VCENTER);
        int tx = chip.x + chip.w + 16 * k, tw = r.x + r.w - tx - 14 * k;
        p.textIn(Rect(tx, r.y + (r.h - (r.h >= 64 * k ? 60 : 30) * k) / 2, tw, 30 * k), in.name, font(22 * k, 700), INK, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (r.h >= 64 * k) p.textIn(Rect(tx, r.y + (r.h + 4 * k) / 2, tw, 24 * k), in.motto, font(14 * k, 500), DIM, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    int barW = s.w / 3, barX = (s.w - barW) / 2, barY = s.h - 52 * k;
    if (!m.touched) {
        u64 left = nowMs() - m.startMs;
        if (left > AUTO_MS) left = AUTO_MS;
        p.fillRound(Rect(barX, barY, barW, 6 * k), 3.0f * (float)k, rgba(0xFFFFFF, 30));
        int done = (int)((u64)barW * (AUTO_MS - left) / AUTO_MS);
        if (done > 0) p.fillRound(Rect(barX, barY, done, 6 * k), 3.0f * (float)k, ACCENT);
    }
    p.textIn(Rect(0, barY + 14 * k, s.w, 26 * k),
             "Стрелки и Enter, цифра, мышь или палец. Выбор запомнится до следующего раза",
             font(15 * k, 500), DIM, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(s.w-168*k, 8*k, 158*k, 28*k), locale::english ? "F2 · Русский" : "F2 · English",
             font(16*k,600), INK, AL_RIGHT | AL_VCENTER);
    if (m.showCursor) {
        p.fillCircle((float)m.curX, (float)m.curY, 7.0f * (float)k, rgba(0x000000, 90));
        p.fillCircle((float)m.curX, (float)m.curY, 5.0f * (float)k, INK);
    }
    fb::markDirtyAll();
    fb::present();
}

int hit(const Menu& m, int x, int y) {
    for (int i = 0; i < m.n; ++i) if (m.cards[i].contains(x, y)) return i;
    return -1;
}

// Обработка ввода. Возвращает номер выбранного пункта или -1, пока выбора нет.
int handleKeys(Menu& m, int cols, bool& dirty) {
    keyboard::Event e;
    while (keyboard::pollEvent(e)) {
        if (!e.down) continue;
        m.touched = true; dirty = true;
        if (e.cp >= '1' && e.cp <= '9' && e.cp < (u32)('1' + m.n)) return (int)(e.cp - '1');
        switch (e.key) {
            case keyboard::K_F2:
                locale::english = !locale::english;
                setCfgInt("ui.en", locale::english);
                paintBackground(m.bg, fb::uiScale() > 1 ? fb::uiScale() : (m.bg.h >= 2000 ? 2 : 1));
                break;
            case keyboard::K_ENTER: case keyboard::K_SPACE: return m.sel;
            case keyboard::K_ESC: return 0;                 // полная, без раздумий
            case keyboard::K_LEFT:  if (m.sel > 0) --m.sel; break;
            case keyboard::K_RIGHT: if (m.sel + 1 < m.n) ++m.sel; break;
            case keyboard::K_UP:    if (m.sel - cols >= 0) m.sel -= cols; break;
            case keyboard::K_DOWN:  if (m.sel + cols < m.n) m.sel += cols; break;
            default: break;
        }
    }
    return -1;
}

int handlePointers(Menu& m, int w, int h, bool& dirty) {
    static bool s_wasDown = false;
    auto press = [&](int x, int y, bool down) -> int {
        int i = hit(m, x, y);
        if (i >= 0 && i != m.sel) { m.sel = i; dirty = true; }
        bool click = s_wasDown && !down;         // по отпусканию, как у кнопок
        s_wasDown = down;
        if (down) { m.touched = true; dirty = true; }
        return click ? i : -1;
    };
    int chosen = -1;
    mouse::Abs a;
    while (mouse::pollAbs(a)) {
        m.curX = (int)((i64)a.x * w / 65536); m.curY = (int)((i64)a.y * h / 65536);
        m.showCursor = true; dirty = true;
        int r = press(m.curX, m.curY, a.left);
        if (r >= 0) chosen = r;
    }
    mouse::Delta d;
    while (mouse::poll(d)) {
        m.curX += d.dx * 2; m.curY += d.dy * 2;
        if (m.curX < 0) m.curX = 0;
        if (m.curY < 0) m.curY = 0;
        if (m.curX >= w) m.curX = w - 1;
        if (m.curY >= h) m.curY = h - 1;
        m.showCursor = true; dirty = true;
        int r = press(m.curX, m.curY, d.left);
        if (r >= 0) chosen = r;
    }
    touch::Event t;
    while (touch::poll(t)) {
        touch::apply(t.x, t.y);
        int x = (int)((i64)t.x * (w - 1) / 65535), y = (int)((i64)t.y * (h - 1) / 65535);
        int r = press(x, y, t.pointer ? (t.buttons & 1) : t.down);
        if (r >= 0) chosen = r;
    }
    return chosen;
}
}

void bootMenu() {
    locale::english = cfgInt("ui.en", 0) == 1;
    if (!profile::is(profile::FULL) || cfgInt("boot.menu", 1) == 0) return;
    Surface s = screen();
    if (!s.px || s.w < 640 || s.h < 480) return;

    Menu m;
    for (profile::Id id : ORDER) if (available(id) && m.n < MAX_ITEMS) m.items[m.n++] = id;
    m.sel = defaultIndex(m);
    int k = fb::uiScale() > 1 ? fb::uiScale() : (s.h >= 2000 ? 2 : 1);
    if (!m.bg.alloc(s.w, s.h)) return;
    paintBackground(m.bg, k);
    layout(m, s.w, s.h, k);
    int cols = s.w >= 1100 * k ? 3 : 2;
    m.curX = s.w / 2; m.curY = s.h / 2;
    // То, что нажали во время заставки, к меню не относится.
    keyboard::Event junk;
    while (keyboard::pollEvent(junk)) {}
    m.startMs = nowMs();

    int chosen = -1;
    u64 lastPaint = 0;
    paint(m, k);
    klog::f("загрузка: меню режимов, пунктов %d, по умолчанию %s\n", m.n, profile::info(m.items[m.sel]).key);
    while (chosen < 0) {
        // Меню живёт до планировщика: потоков USB ещё нет, их работу делаем тут.
        xhci::pumpInput();
        usb2::pumpInput();
        bool dirty = false;
        chosen = handleKeys(m, cols, dirty);
        if (chosen < 0) chosen = handlePointers(m, s.w, s.h, dirty);
        if (chosen < 0 && !m.touched && nowMs() - m.startMs >= AUTO_MS) chosen = m.sel;
        u64 t = nowMs();
        if (chosen < 0 && (dirty || (!m.touched && t - lastPaint >= FRAME_MS))) { paint(m, k); lastPaint = t; }
        msleepish();
    }
    m.bg.release();

    profile::Id id = m.items[chosen];
    setCfg("boot.mode", profile::info(id).key);
    klog::f("загрузка: выбран режим %s (%s)\n", profile::info(id).name, profile::info(id).key);
    profile::set(id);
    ui::splash::repaint();
}
}

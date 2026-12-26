// ЫвакОС - приложение "О системе": шапка, обзор, компьютер, авторы. Остальные
// вкладки в about_blocks.cpp и about_info.cpp.
#include "../version.hpp"
#include "about.hpp"
#include "../names.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/xhci.hpp"
#include "../audio/audio.hpp"
#include "../mem/pmm.hpp"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../ai/service.hpp"
#include "../lib/string.h"
#include "../profile.hpp"

namespace yvak::desk {
namespace {
using namespace about;
const char* VERSION = YVAK_VERSION;
const char* CODENAME = YVAK_CODENAME;

enum Page { P_OVERVIEW, P_DEVICE, P_KERNEL, P_PC, P_DRIVERS, P_NUMBERS, P_HISTORY, P_AUTHORS, P_LICENSES };

// Шапка "Обзора": полосы плакатом едут вбок, раз в несколько секунд по ней
// проходит блик. Полосы не заходят в скруглённые углы.
void heroBackdrop(Painter& p, Rect hero, u64 ms) {
    const Theme& t = theme();
    p.fillRound(hero.offset(6, 6), RADIUS, t.hardShadow);
    p.fillRound(hero, RADIUS, t.accent);
    Painter::State st = p.save();
    p.clipRect(Rect(hero.x + RADIUS, hero.y + 3, hero.w - 2 * RADIUS, hero.h - 6));
    constexpr int PERIOD = 56, STRIPE = 22;
    int h = hero.h, off = (int)(ms / 40 % PERIOD);
    for (int sx = hero.x - h - PERIOD + off; sx < hero.right(); sx += PERIOD) {
        float xy[8] = { (float)sx, (float)hero.bottom(), (float)(sx + STRIPE), (float)hero.bottom(),
                        (float)(sx + STRIPE + h), (float)hero.y, (float)(sx + h), (float)hero.y };
        p.polygon(xy, 4, rgba(0xFFFFFF, 26));
    }
    constexpr u64 CYCLE = 6000, SWEEP = 1400;
    u64 ph = ms % CYCLE;
    if (ph < SWEEP) {
        int bx = hero.x - 160 + (int)((u64)(hero.w + 320) * ph / SWEEP);
        float xy[8] = { (float)bx, (float)hero.bottom(), (float)(bx + 70), (float)hero.bottom(),
                        (float)(bx + 70 + h / 2), (float)hero.y, (float)(bx + h / 2), (float)hero.y };
        p.polygon(xy, 4, rgba(0xFFFFFF, 60));
    }
    p.restore(st);
    p.strokeRound(hero, RADIUS, 3, t.ink);
}
}

namespace {
class About : public Form {
public:
    NavList* nav;
    int page = P_OVERVIEW;
    int scroll = 0;
    int contentH = 0;      // высота нарисованного на текущей вкладке, для прокрутки
    int selBlock = 0;      // выбранный блок на схеме
    Rect blockHits[names::COUNT];
    // Где на последнем кадре были логотип и кнопка гимна: щелчки сверяются с ними.
    Rect logoR, anthemR, authorR, kernelR, heroR;
    int logoClicks = 0;
    u64 logoFirstMs = 0;
    // Пасхалки в окне: щелчки по карточке автора (котлетка) и по карточке ядра (тукс).
    int eggClicks = 0, eggWhere = -1;
    u64 eggFirstMs = 0;

    static constexpr int NAV_W = 244;
    static constexpr int ANIM_MS = 40;

    About() : Form("О системе", 1080, 720) {
        minW = 820; minH = 500;
        nav = add(new NavList());
        nav->add("Обзор", "info");
        nav->add("Устройство", "blocks");
        nav->add("Ядро", "layers");
        nav->add("Компьютер", "cpu");
        nav->add("Драйверы", "usb");
        nav->add("Цифры", "hash");
        nav->add("История", "history");
        nav->add("Авторы", "user");
        nav->add("Лицензии", "book-open");
        About* self = this;
        nav->onSelect = [self](int i) { self->open(i); };
        open(P_OVERVIEW);
        layout();
        // Стрелки сразу листают вкладки, PgUp/PgDn и колесо прокручивают страницу.
        setFocus(nav);
    }

    // Шапка и схема живые, им нужен частый таймер. Остальным вкладкам хватает
    // раза в секунду: там меняются только часы работы и свободная память.
    void open(int i) {
        page = i; scroll = 0;
        for (Rect& r : blockHits) r = Rect();
        setTimer(i == P_OVERVIEW || i == P_DEVICE ? ANIM_MS : 1000);
        invalidate();
    }

    void layout() override { nav->r = Rect(12, 16, 220, clientH() - 32); }

    void onTimer() override {
        Form::onTimer();
        if (page == P_OVERVIEW && heroR.w) {
            static u64 lastFull = 0;
            u64 now = wm::nowMs();
            // Шапку перерисовываем часто, остальное (время работы) раз в секунду.
            if (now - lastFull >= 1000) { lastFull = now; invalidate(); }
            else invalidate(heroR);
        } else if (page == P_DEVICE || page == P_KERNEL || page == P_PC) invalidate();
    }

    Rect badge(Painter& p, int& x, int y, const char* text, Color c) {
        const Theme& t = theme();
        int w = textWidth(fonts().bold, text) + 24;
        Rect r(x, y, w, 30);
        p.fillRound(r.offset(3, 3), 6, t.hardShadow);
        p.fillRound(r, 6, c);
        p.strokeRound(r, 6, 2, t.ink);
        p.textIn(r, text, fonts().bold, rgb(0x161B26), AL_CENTER | AL_VCENTER);
        x += w + 12;
        return r;
    }

    int pageOverview(Painter& p, int x, int y, int w) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int y0 = y;
        Rect hero(x, y, w, 210);
        heroR = hero.offset(0, 0);
        heroR.w += 8; heroR.h += 8;
        heroBackdrop(p, hero, wm::nowMs());
        // Логотип в своих цветах и только на бумаге: на цвете темы он бы потерялся.
        bool wide = w >= 640;
        Rect ys(hero.x + 28, hero.y + 34, wide ? 340 : 140, 140);
        p.fillRound(ys.offset(5, 5), 18, t.hardShadow);
        p.fillRound(ys, 18, rgb(0xFBF7EE));
        p.strokeRound(ys, 18, 3, t.ink);
        bool mark = wide && drawBrand(p, ys.inset(18), BRAND_OS);
        logoR = ys;
        if (!mark && !drawLogo(p, ys.inset(12))) p.textIn(ys, "Ы", font(96, 800), rgb(0x161B26), AL_CENTER | AL_VCENTER);
        int tx = ys.right() + 32;
        if (!mark) p.text(tx, hero.y + 34, "ЫвакОС", font(56, 800), t.onAccent);
        if (mark) {
            // Главное на плакате - номер. Всё остальное мелко под ним.
            drawRelease(p, tx, hero.y + 18, 96, rgb(0xFBF7EE), t.ink);
            p.text(tx + 6, hero.y + 148, CODENAME, F.title, t.onAccent);
            p.text(tx + 6, hero.y + 178, YDRO_VERSION_FULL ", x86-64 · Ывак Inc.", F.small, t.onAccent);
        } else {
            char ver[64] = {};
            cat(ver, "Версия ", 64); cat(ver, VERSION, 64); cat(ver, " \"", 64); cat(ver, CODENAME, 64); cat(ver, "\"", 64);
            p.text(tx + 4, hero.y + 108, ver, F.sub, t.onAccent);
            p.text(tx + 4, hero.y + 142, YDRO_VERSION_FULL ", x86-64", F.bodyMed, t.onAccent);
        }
        y += 242;
        int bx = x;
        badge(p, bx, y, "Своё ядро Ыдро", rgb(0xF2B229));
        badge(p, bx, y, "x86-64, UEFI и BIOS", rgb(0x22AFC4));
        char nb[32] = {}; catNum(nb, (u64)names::COUNT, 32); cat(nb, " блоков", 32);
        badge(p, bx, y, nb, rgb(0x3DBE7E));
        anthemR = badge(p, bx, y, "Слушать гимн", rgb(0xFBF7EE));
        y += 56;
        char v[7][96];
        const char* k[7];
        const char* vv[7];
        for (int i = 0; i < 7; ++i) { v[i][0] = 0; vv[i] = v[i]; }
        const hw::Cpu& c = hw::cpu();
        k[0] = "Процессор"; scopy(v[0], c.brand[0] ? c.brand : "x86-64", 96);
        k[1] = "Память"; catSize(v[1], pmm::totalBytes(), 96); cat(v[1], ", свободно ", 96); catSize(v[1], pmm::freeBytes(), 96);
        k[2] = "Экран"; catNum(v[2], (u64)wm::screenW(), 96); cat(v[2], " × ", 96); catNum(v[2], (u64)wm::screenH(), 96);
        k[3] = "Работает"; catUptime(v[3], 96);
        k[4] = "Пользователь"; scopy(v[4], userName(), 96);
        const profile::Info& pi = profile::info();
        k[5] = "Сборка"; scopy(v[5], pi.name, 96);
        if (pi.motto && pi.motto[0]) { cat(v[5], ", ", 96); cat(v[5], pi.motto, 96); }
        k[6] = "Где стоит"; whereInstalled(v[6], 96);
        y += kvCard(p, x, y, w, "Коротко", k, vv, 7) + 24;
        return y - y0;
    }

    int pagePc(Painter& p, int x, int y, int w) {
        int y0 = y;
        char v[7][96];
        const char* k[7];
        const char* vv[7];
        for (int i = 0; i < 7; ++i) { v[i][0] = 0; vv[i] = v[i]; }
        const hw::Cpu& c = hw::cpu();
        k[0] = "Модель"; scopy(v[0], c.brand[0] ? c.brand : "?", 96);
        k[1] = "Производитель"; scopy(v[1], c.vendor, 96);
        k[2] = "Ядра / потоки"; catNum(v[2], (u64)c.cores, 96); cat(v[2], " / ", 96); catNum(v[2], (u64)c.threads, 96);
        k[3] = "Частота TSC"; catNum(v[3], c.tscHz / 1000000, 96); cat(v[3], " МГц", 96);
        k[4] = "Кэш L2 / L3"; catNum(v[4], c.l2, 96); cat(v[4], " КиБ / ", 96); catNum(v[4], c.l3 / 1024, 96); cat(v[4], " МиБ", 96);
        k[5] = "Расширения";
        if (c.sse2) cat(v[5], "SSE2 ", 96);
        if (c.sse42) cat(v[5], "SSE4.2 ", 96);
        if (c.avx) cat(v[5], "AVX ", 96);
        if (c.avx2) cat(v[5], "AVX2 ", 96);
        if (c.avx512) cat(v[5], "AVX-512 ", 96);
        if (c.aes) cat(v[5], "AES ", 96);
        k[6] = "Гипервизор"; scopy(v[6], c.hypervisor ? (c.hvVendor[0] ? c.hvVendor : "да") : "нет, настоящее железо", 96);
        y += kvCard(p, x, y, w, "Процессор", k, vv, 7) + 24;
        for (int i = 0; i < 7; ++i) v[i][0] = 0;
        k[0] = "ОЗУ всего"; catSize(v[0], pmm::totalBytes(), 96);
        k[1] = "ОЗУ свободно"; catSize(v[1], pmm::freeBytes(), 96);
        k[2] = "Куча ядра"; catSize(v[2], heap::usedBytes(), 96); cat(v[2], " из ", 96); catSize(v[2], heap::totalBytes(), 96);
        k[3] = "Диск"; scopy(v[3], blk::present() ? blk::kind() : "нет", 96); if (fs::mounted()) cat(v[3], ", раздел YVAK подключён", 96);
        k[4] = "Звук"; scopy(v[4], audio::ready() ? audio::deviceName() : "нет", 96);
        k[5] = "USB"; catNum(v[5], (u64)xhci::devices(), 96); cat(v[5], " устройств", 96);
        const hw::Gpu& g = hw::gpu();
        k[6] = "Видео"; scopy(v[6], g.found ? g.vendorName : "кадр от прошивки (GOP)", 96);
        y += kvCard(p, x, y, w, "Память и устройства", k, vv, 7) + 24;
        return y - y0;
    }

    int pageAuthors(Painter& p, int x, int y, int w) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int y0 = y;
        Rect r(x, y, w, 170);
        authorR = r;
        p.fillRound(r.offset(6, 6), RADIUS, t.hardShadow);
        p.fillRound(r, RADIUS, rgb(0xF2B229));
        p.strokeRound(r, RADIUS, 3, t.ink);
        p.text(x + 28, y + 26, "philipbox", font(40, 800), rgb(0x161B26));
        p.text(x + 30, y + 82, "архитектура и разработка", F.sub, rgb(0x161B26));
        p.text(x + 30, y + 118, "Ывак Inc.", F.body, rgb(0x161B26));
        y += 200;
        Rect inc(x, y, w, 210);
        p.fillRound(inc.offset(6, 6), RADIUS, t.hardShadow);
        p.fillRound(inc, RADIUS, rgb(0xFBF7EE));
        p.strokeRound(inc, RADIUS, 3, t.ink);
        drawBrand(p, inc.inset(20), BRAND_INC);
        y += 240;
        p.textWrap(Rect(x, y, w, 40), "История изменений: CREDITS.md и CHANGELOG.md.", F.body, t.textDim, 22);
        y += 40;
        return y - y0;
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, NAV_W, clientH()), t.sidebar);
        p.fill(Rect(NAV_W, 0, 2, clientH()), t.ink);
        int x = NAV_W + 32, y = 24 - scroll, w = clientW() - x - 32;
        Painter::State st = p.save();
        p.clipRect(Rect(NAV_W + 2, 0, clientW() - NAV_W - 2, clientH()));
        if (page != P_OVERVIEW) heroR = Rect();
        int h = 0;
        switch (page) {
        case P_OVERVIEW: h = pageOverview(p, x, y, w); break;
        case P_DEVICE:   h = pageDevice(p, x, y, w, selBlock, blockHits, wm::nowMs()); break;
        case P_KERNEL:   kernelR = Rect(x, y, w, 52); h = pageKernel(p, x, y, w); break;
        case P_PC:       h = pagePc(p, x, y, w); break;
        case P_DRIVERS:  h = pageDrivers(p, x, y, w); break;
        case P_NUMBERS:  h = pageNumbers(p, x, y, w); break;
        case P_HISTORY:  h = pageHistory(p, x, y, w); break;
        case P_AUTHORS:  h = pageAuthors(p, x, y, w); break;
        default:         h = pageLicenses(p, x, y, w); break;
        }
        contentH = h + 48;
        p.restore(st);
    }

    int maxScroll() const { return imax(0, contentH - clientH()); }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) { scroll = iclamp(scroll - e.wheel * 40, 0, maxScroll()); invalidate(); return; }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (page == P_DEVICE) {
            for (int i = 0; i < names::COUNT; ++i)
                if (blockHits[i].w && blockHits[i].contains(e.x, e.y)) { selBlock = i; invalidate(); return; }
            return;
        }
        if (page == P_AUTHORS && authorR.contains(e.x, e.y)) { eggClick(P_AUTHORS, "kotletka"); return; }
        if (page == P_KERNEL && kernelR.contains(e.x, e.y)) { eggClick(P_KERNEL, "tux"); return; }
        if (page != P_OVERVIEW) return;
        if (anthemR.contains(e.x, e.y)) { launch("audias", ANTHEM); return; }
        if (logoR.contains(e.x, e.y)) logoClick();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        int step = 0;
        if (e.key == keyboard::K_PGDN) step = clientH() - 80;
        else if (e.key == keyboard::K_PGUP) step = -(clientH() - 80);
        if (!step) return false;
        scroll = iclamp(scroll + step, 0, maxScroll());
        invalidate();
        return true;
    }

    // Пять щелчков подряд за три секунды по одному месту открывают пасхалку.
    void eggClick(int where, const char* id) {
        u64 now = pit::ticks() * 1000 / (pit::hz() ? pit::hz() : 1000);
        if (eggWhere != where || now - eggFirstMs > 3000) { eggClicks = 0; eggFirstMs = now; eggWhere = where; }
        if (++eggClicks < 5) return;
        eggClicks = 0;
        pashalka(id);
    }

    // Пасхалка: семь щелчков по логотипу за три секунды показывают, чем кормили
    // разработчика, пока писалось ядро.
    void logoClick() {
        u64 now = pit::ticks() * 1000 / (pit::hz() ? pit::hz() : 1000);
        if (!logoClicks || now - logoFirstMs > 3000) { logoClicks = 0; logoFirstMs = now; }
        if (++logoClicks < 7) return;
        logoClicks = 0;
        if (launch("photos", OBED)) notify("Обед разработчика", "Без него ядро не собиралось бы.", "info");
    }

    static constexpr const char* ANTHEM = "/usr/share/sounds/Гимн ЫвакОС.opus";
    static constexpr const char* OBED = "/usr/share/yvakos/.obed.png";
};
}

Window* launchAbout(const char*) {
    About* a = new About();
    a->centerOn(nullptr);
    wm::add(a, true);
    return a;
}
}

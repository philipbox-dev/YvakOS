// ЫвакОС - "Добро пожаловать": первая встреча с системой. Плитки запускают

#include "applist.hpp"
#include "../ui/skin.hpp"
#include "../profile.hpp"
#include "../ui/locale.hpp"
#include "../lib/string.h"

namespace yvak::desk {
const Surface* wallpaperSurface();
namespace {
struct Tile { const char* app; const char* arg; const char* title; const char* text; };
const Tile TILES[] = {
    { "tasks",    nullptr, "Задачи на день",    "\"Мой день\", сроки и напоминания" },
    { "notes",    nullptr, "Заметки",           "Цветные стикеры" },
    { "calendar", nullptr, "Календарь",         "События и сроки задач на месяц" },
    { "files",    nullptr, "Файлы",             "Документы, картинки, корзина" },
    { "terminal", nullptr, "Терминал",          "Команды, конвейеры, sudo" },
    { "ide",      nullptr, "ЫвакIDE",           "Ыпитон, Ыскрипт, Си, JS" },
    { "paint",    nullptr, "Рисование",         "Кисти, фигуры, заливка, PNG" },
    { "settings", "personal", "Оформление",     "Тема, акцент, обои" },
};
constexpr int NT = sizeof(TILES) / sizeof(TILES[0]);

struct Key { const char* keys; const char* what; };
const Key KEYS[] = {
    { "Win", "меню \"Пуск\" и поиск" },
    { "Alt+Tab", "переключить окно" },
    { "Win+стрелки", "прижать окно к краю" },
    { "Win+D", "показать рабочий стол" },
    { "Win+E", "Файлы" },
    { "Ctrl+Alt+T", "Терминал" },
    { "Win+L / Ctrl+Alt+L", "заблокировать" },
    { "PrtSc", "снимок экрана" },
    { "Ctrl+Shift+Esc", "Диспетчер задач" },
    { "Win+Пробел", "раскладка RU/EN" },
};
constexpr int NK = sizeof(KEYS) / sizeof(KEYS[0]);

class Welcome : public Form {
public:
    Rect tileR[NT];
    int hover = -1;
    Button* bClose;
    Switch* showAgain;

    Welcome() : Form("Добро пожаловать", 1100, 720) {
        minW = 900; minH = 640;
        Welcome* self = this;
        bClose = add(new Button("Начать работу", BTN_PRIMARY, "arrow-right"));
        bClose->onClick = [self]() { self->close(); };
        showAgain = add(new Switch());
        showAgain->on = cfgInt("welcome", 0) != 0;
        showAgain->onChange = [self]() { setCfgInt("welcome", self->showAgain->on ? 1 : 0); };
        layout();
    }

    void layout() override {
        int W = clientW(), H = clientH();
        int gx = 40, gy = 210, cols = 2, tw = (W - 40 - 380 - 40 - 40) / cols, th = 82;
        for (int i = 0; i < NT; ++i) tileR[i] = Rect(gx + (i % cols) * (tw + 20), gy + (i / cols) * (th + 18), tw, th);
        bClose->setRect(Rect(W - 40 - 220, H - 40 - 46, 220, 46));
        showAgain->setRect(Rect(40, H - 40 - 34, 52, 30));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();

        Rect hero(0, 0, W, 170);
        if (const Surface* wall = t.skin ? wallpaperSurface() : nullptr; wall && wall->px) {
            // Шапка - полоса настоящих обоев, а не картинка поверх картинки.
            Surface strip;
            strip.w = wall->w; strip.h = imax(1, (int)((i64)wall->w * hero.h / hero.w));
            strip.stride = wall->stride; strip.owned = false;
            strip.px = const_cast<u32*>(wall->row(imax(0, (wall->h - strip.h) * 45 / 100)));
            p.blitScaled(strip, hero);
            Color shade = t.skin == SKIN_ZEN ? 0x1F4036 : 0x031324;
            p.gradientH(Rect(0, 0, W * 2 / 3, hero.h), rgba(shade, 210), rgba(shade, 0));
            strip.px = nullptr;
        } else {
        p.fill(hero, t.dark ? rgb(0x24334D) : rgb(0x161B26));
        p.fillCircle((float)W - 120, 40, 120, t.accent);
        p.strokeCircle((float)W - 120, 40, 118, 4, rgb(0xFBF7EE));
        p.fill(Rect(W - 330, 108, 110, 26), rgb(0xF2B229));
        }
        if (!t.skin) p.fill(Rect(0, hero.bottom(), W, 4), t.accent);
        char hi[96]; int k = 0;
        for (const char* c = ui::locale::english ? "Hi, " : "Привет, "; *c; ++c) hi[k++] = *c;
        for (const char* c = userName(); *c && k < 80; ++c) hi[k++] = *c;
        hi[k++] = '!'; hi[k] = 0;
        p.text(40, 34, hi, F.headerBold, rgb(0xFBF7EE));
        p.textWrap(Rect(42, 86, W - 480, 70), "С чего начать:", F.body, rgba(0xFBF7EE, 210), 22);

        for (int i = 0; i < NT; ++i) {
            Rect r = tileR[i];
            bool hv = i == hover;
            if (t.skin) {
                if (hv) p.shadow(r, (float)RADIUS, 12, rgba(0x04202E, 60), 4);
                skin::panel(p, r, (float)RADIUS);
                if (hv) skin::row(p, r.inset(2), { true, false, false, false, true });
            } else {
                p.fillRound(r.offset(hv ? 7 : 5, hv ? 7 : 5), RADIUS, t.hardShadow);
                p.fillRound(r, RADIUS, hv ? t.card : t.window);
                p.strokeRound(r, RADIUS, hv ? 3.0f : 2.0f, t.ink);
            }
            const AppInfo* a = findApp(TILES[i].app);
            if (a) p.icon(a->icon, 48, r.x + 16, r.y + (r.h - 48) / 2);
            p.textIn(Rect(r.x + 80, r.y + 14, r.w - 96, 26), TILES[i].title, F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(r.x + 80, r.y + 42, r.w - 96, 22), TILES[i].text, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.icon("chevron-right", 16, r.right() - 28, r.y + (r.h - 16) / 2, t.textFaint);
        }

        Rect kr(W - 40 - 380, 210, 380, NK * 32 + 64);
        p.fillRound(kr.offset(6, 6), RADIUS, t.hardShadow);
        p.fillRound(kr, RADIUS, t.card);
        p.strokeRound(kr, RADIUS, 2, t.ink);
        p.icon("keyboard", 18, kr.x + 18, kr.y + 20, t.accent);
        p.text(kr.x + 46, kr.y + 18, "Горячие клавиши", F.bold, t.text);
        for (int i = 0; i < NK; ++i) {
            int y = kr.y + 56 + i * 32;
            int kw = textWidth(F.caption, KEYS[i].keys) + 16;
            Rect kb(kr.x + 18, y, kw, 24);
            p.fillRound(kb.offset(2, 2), 5, t.hardShadow);
            p.fillRound(kb, 5, t.window);
            p.strokeRound(kb, 5, 1.5f, t.ink);
            p.textIn(kb, KEYS[i].keys, F.caption, t.text, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(kb.right() + 12, y, kr.right() - kb.right() - 24, 24), KEYS[i].what, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        p.text(102, H - 40 - 28, "Показывать при входе", F.body, t.text);
        (void)W;
    }

    void onMouseContent(const MouseEvent& e) override {
        int h = -1;
        for (int i = 0; i < NT; ++i) if (tileR[i].contains(e.x, e.y)) h = i;
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) { if (e.type == MOUSE_LEAVE) h = -1; if (h != hover) { hover = h; invalidate(); } return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && h >= 0) launch(TILES[h].app, TILES[h].arg);
    }
    int cursorAt(int x, int y) override {
        for (int i = 0; i < NT; ++i) if (tileR[i].contains(x, y)) return CUR_HAND;
        return Form::cursorAt(x, y);
    }
};
}

Window* launchWelcome(const char*) {
    Welcome* w = new Welcome();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}

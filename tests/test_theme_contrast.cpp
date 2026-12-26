// Каждая встроенная тема обязана давать читаемый текст: обычный на окне и карточке,
// заголовок на своей полосе и текст панели на панели. Порог WCAG для крупного текста 3:1,
// для основного 4,5:1.
#include <cmath>
#include <cstdio>
#include <cstring>
#include "ui/theme.hpp"

using namespace yvak::ui;

static double lum(Color c) {
    auto ch = [](unsigned v) { double s = v / 255.0; return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4); };
    return 0.2126 * ch((c >> 16) & 255) + 0.7152 * ch((c >> 8) & 255) + 0.0722 * ch(c & 255);
}
static double ratio(Color a, Color b) {
    double x = lum(a), y = lum(b);
    if (x < y) { double t = x; x = y; y = t; }
    return (x + 0.05) / (y + 0.05);
}

// Полупрозрачные цвета (стекло, дерево) видны поверх окна, а окно поверх обоев:
// для них считаем то, что реально окажется на экране.
static Color flat(Color c, Color under) {
    unsigned a = c >> 24;
    if (a == 255) return c;
    Color r = 0xFF000000u;
    for (int sh = 0; sh < 24; sh += 8) r |= (((c >> sh) & 255) * a + ((under >> sh) & 255) * (255 - a)) / 255 << sh;
    return r;
}

int main() {
    int fails = 0;
    for (int i = 0; i < themePresetCount(); ++i) {
        ThemeSpec s;
        const char* txt = themePresetText(i);
        if (!themeSpecParse(txt, (int)strlen(txt), s)) { printf("ПРОВАЛ %s: не разобралась\n", themePresetId(i)); ++fails; continue; }
        Theme t{};
        themeBuild(t, s.dark == 1, 0, &s);
        Color paper = s.dark == 1 ? 0xFF000000u : 0xFFFFFFFFu;
        t.window = flat(t.window, paper);
        t.card = flat(t.card, t.window);
        t.titleActive = flat(t.titleActive, t.window);
        t.taskbar = flat(t.taskbar, paper);
        struct { const char* what; Color fg, bg; double min; } c[] = {
            { "текст на окне", t.text, t.window, 4.5 },
            { "текст на карточке", t.text, t.card, 4.5 },
            { "заголовок", t.titleText, t.titleActive, 3.0 },
            { "текст панели", t.barText, t.taskbar, 3.0 },
            { "на акценте", t.onAccent, t.accent, 3.0 },
        };
        for (auto& k : c) {
            double r = ratio(k.fg, k.bg);
            if (r < k.min) { printf("ПРОВАЛ %s: %s %.2f < %.1f\n", themePresetId(i), k.what, r, k.min); ++fails; }
        }
    }
    if (!fails) printf("контраст тем (%d): ok\n", themePresetCount());
    return fails ? 1 : 0;
}

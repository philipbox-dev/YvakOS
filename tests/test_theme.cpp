// Тест формата .ytheme: чужие темы приходят файлами, разбор обязан быть спокойным.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "ui/theme.hpp"

using namespace yvak;
using namespace yvak::ui;

static bool parseS(const std::string& s, ThemeSpec& o) { return themeSpecParse(s.data(), (int)s.size(), o); }

static void test_parse_values() {
    ThemeSpec s;
    assert(parseS("# комментарий\nname = Дуб \r\ndark=1\naccent=#ff8000\nwindow=#11223344\nborder=99\n"
                  "radius=7\nmaterial=wood\ncaption=dots\nopacity=300\n", s));
    assert(!strcmp(s.name, "Дуб"));
    assert(s.dark == 1 && s.hasAccent && s.accent == rgb(0xFF8000));
    assert(s.colorMask == 1u && s.colors[0] == rgba(0x112233, 0x44));
    assert(s.border == 6);          // зажато в разумные пределы
    assert(s.matAlpha == 255);
    assert(s.radius == 7 && s.material == MAT_WOOD && s.capStyle == CAP_DOTS);
}

static void test_garbage_is_ignored() {
    ThemeSpec s;
    assert(!parseS("", s));
    assert(!parseS("просто текст\n===\n=\n", s));   // нет имени - не тема
    assert(parseS("name=x\nfuture=1\nwindow=красный\nradius=abc\nmaterial=лава\n=#fff\n", s));
    assert(s.colorMask == 0 && s.radius == -1 && s.material == -1);
    std::string big = "name=" + std::string(5000, 'a') + "\nradius=3";
    assert(parseS(big, s));
    assert(strlen(s.name) == sizeof(s.name) - 1 && s.radius == 3);
    assert(!themeSpecParse(nullptr, 10, s));
}

static void test_roundtrip_all_presets() {
    assert(themePresetCount() >= 10);
    char buf[4096];
    for (int i = 0; i < themePresetCount(); ++i) {
        ThemeSpec a, b;
        const char* txt = themePresetText(i);
        assert(themeSpecParse(txt, (int)strlen(txt), a));
        int n = themeSpecWrite(a, buf, sizeof(buf));
        assert(n > 0 && n < (int)sizeof(buf) - 1);
        assert(themeSpecParse(buf, n, b));
        assert(!memcmp(&a, &b, sizeof(a)));
    }
}

static void test_write_never_overflows() {
    ThemeSpec s;
    const char* txt = themePresetText(2);
    themeSpecParse(txt, (int)strlen(txt), s);
    char small[16];
    memset(small, 'Z', sizeof(small));
    int n = themeSpecWrite(s, small, 8);
    assert(n == 7 && small[7] == 0 && small[8] == 'Z');
}

static void test_build_and_apply() {
    ThemeSpec s;
    const char* txt = themePresetText(2);
    themeSpecParse(txt, (int)strlen(txt), s);
    Theme t;
    themeBuild(t, false, 0, &s);
    assert(t.dark && t.accent == rgb(0x2A8FC9) && t.material != MAT_GLASS && t.capStyle == CAP_PLAIN);
    setTheme(false, 0);
    setThemeSpec(&s);
    assert(RADIUS == 8 && TITLE_H == 36 && themeDark());
    setThemeSpec(nullptr);
    assert(RADIUS == 10 && TITLE_H == 44);
    // Тема без своего dark не должна менять выбор человека.
    const char* neo = themePresetText(0);
    themeSpecParse(neo, (int)strlen(neo), s);
    setTheme(true, 0);
    setThemeSpec(&s);
    assert(themeDark());
    setThemeSpec(nullptr);
}

// Раскладка в теме: панель, Пуск и меню доходят до файла и обратно.
static void test_layout_roundtrip() {
    ThemeSpec s;
    assert(parseS("name=Сбоку\npanel=left\npanelSize=56\npanelFloat=1\nstartIcon=menu\nstartLabel=Пуск\nmenuFavorites=list\nmenuSide=right\n", s));
    assert(s.barPos == 2 && s.barSize == 56 && s.barFloat == 1);
    assert(!strcmp(s.startIcon, "menu") && !strcmp(s.startLabel, "Пуск"));
    assert(s.menuList == 1 && s.menuSideRight == 1);
    assert(themeSpecHasPanel(s));
    char buf[4096];
    int n = themeSpecWrite(s, buf, sizeof buf);
    ThemeSpec b;
    assert(themeSpecParse(buf, n, b));
    assert(b.barPos == 2 && b.barSize == 56 && b.barFloat == 1 && b.menuList == 1 && b.menuSideRight == 1);
    assert(!strcmp(b.startIcon, "menu") && !strcmp(b.startLabel, "Пуск"));
    themeSpecClearPanel(b);
    assert(!themeSpecHasPanel(b));
}

int main() {
    test_parse_values();
    test_layout_roundtrip();
    test_garbage_is_ignored();
    test_roundtrip_all_presets();
    test_write_never_overflows();
    test_build_and_apply();
    puts("theme: OK");
}

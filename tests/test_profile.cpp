// Профили сборок: разбор cmdline и список программ.
#include "profile.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace yvak::profile;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

int main() {
    CHECK(parse(nullptr) == FULL);
    CHECK(parse("") == FULL);
    CHECK(parse("profile=text") == TEXT);
    CHECK(parse("quiet profile=mostech debug") == MOSTECH);
    CHECK(parse("profile=yvak95") == YVAK95);
    CHECK(parse("profile=texts") == FULL);       // лишняя буква - не TEXT
    CHECK(parse("profile=tex") == FULL);
    CHECK(parse("xprofile=text") == FULL);       // ключ только целым словом
    CHECK(parse("profile=nonsense") == FULL);
    for (int i = 0; i < COUNT; ++i) {
        const Info& in = info(static_cast<Id>(i));
        char buf[64]; std::snprintf(buf, sizeof buf, "profile=%s", in.key);
        CHECK(parse(buf) == i);
        CHECK(!in.autologin || in.login);
        CHECK((in.shell != SHELL_HOME && in.shell != SHELL_RAZUM) || in.autologin);
    }
    init("");
    setOff("connect,share");
    CHECK(!appAllowed("connect") && !appAllowed("share") && appAllowed("files") && appAllowed("shar"));
    setOff("");
    CHECK(appAllowed("connect"));
    init("profile=mostech");
    CHECK(id() == MOSTECH);
    CHECK(appAllowed("board"));
    CHECK(appAllowed("video"));
    // С 2026-12-09 графические сборки программ не прячут: на Доске нужен и терминал.
    CHECK(appAllowed("telegram"));
    CHECK(appAllowed("terminal"));
    for (int i = 0; i < COUNT; ++i) {
        const Info& in = info(static_cast<Id>(i));
        CHECK(in.shell == SHELL_TEXT || in.apps == nullptr);
    }
    // Выбор в меню загрузки меняет профиль, мусорный номер не ломает его.
    set(TABLO);
    CHECK(id() == TABLO);
    set(static_cast<Id>(COUNT + 3));
    CHECK(id() == TABLO);
    init("profile=full");
    CHECK(appAllowed("telegram"));
    // Темы: полная не видит чужих, сборка видит только свои.
    init("profile=full");
    CHECK(themeAllowed("plazma"));
    CHECK(!themeAllowed("yvak95"));
    CHECK(!themeAllowed("radio"));
    CHECK(wallpaperAllowed("Цех"));
    CHECK(!wallpaperAllowed("НИИ"));
    init("profile=yvak95");
    CHECK(themeAllowed("yvak95"));
    CHECK(themeAllowed("win95"));
    CHECK(!themeAllowed("plazma"));
    CHECK(wallpaperAllowed("НИИ"));
    CHECK(!wallpaperAllowed("Эфир"));
    CHECK(wallpaperAllowed("Цех"));
    init("profile=text");
    CHECK(!appAllowed("terminal"));               // в тексте окон нет вообще
    init("profile=razum");
    CHECK(appAllowed("razum"));
    CHECK(appAllowed("browser"));
    // Своя тема сборки обязана быть в её же списке, иначе галерея её спрячет.
    for (int i = 0; i < COUNT; ++i) {
        const Info& in = info(static_cast<Id>(i));
        if (in.theme && in.themes) {
            init((std::string("profile=") + in.key).c_str());
            CHECK(themeAllowed(in.theme));
        }
    }
    init("profile=aurora");
    CHECK(id() == AURORA && themeAllowed("aurora") && wallpaperAllowed("Aurora"));
    CHECK(!themeAllowed("zen") && wallpaperAllowed("Zen"));
    init("profile=zen");
    CHECK(id() == ZEN && themeAllowed("zen") && wallpaperAllowed("Zen"));
    CHECK(!themeAllowed("aurora") && wallpaperAllowed("Aurora"));
    init("profile=kruzhok");
    CHECK(info().autostart && info().autostart[0] == 'i');
    if (fails) { std::printf("test_profile: %d ошибок\n", fails); return 1; }
    std::printf("test_profile: ok\n");
    return 0;
}

// ЫвакОС - что профиль сборки (profile.cpp) делает с рабочим столом.
//
// Один раз на машину: тема и настройки сборки. Дальше человек их меняет как хочет,
// повторно профиль ничего не навязывает (метка profile.applied в настройках).
#include "applist.hpp"
#include "themes.hpp"
#include "start_button.hpp"
#include "../profile.hpp"
#include "../audio/audio.hpp"
#include "settings_pages.hpp"
#include "../apps/shell.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::desk {
void tabloScreenCreate();
void radioScreenCreate();
void boardWidgetCreate();
void razumShellCreate();

namespace {
// Слабая машина: всё, что двигается и размывается, выключаем. Это не тема, а поведение,
// поэтому живёт тут, а не в .ytheme.
void lightweightDefaults() {
    setCfgInt("anim.speed", 6);       // мгновенно
    setCfgInt("anim.popFade", 0);
    setCfgInt("anim.popSlide", 0);
    setCfgInt("anim.stretch", 0);
    setCfgInt("anim.closeFx", 0);
    setCfgInt("wall.live", 0);
    setCfgInt("lock.blur", 0);
}

// Доска, Радиоточка и Табло включаются и работают: экран не гаснет и не запирается.
void applianceDefaults() {
    setCfgInt("lock.after", 0);
    setCfgInt("panel.hello", 1);
}
}

void profileFirstBoot() {
    const profile::Info& in = profile::info();
    const char* was = cfg("profile.applied", "");
    bool fullScreen = profile::is(profile::RADIO) || profile::is(profile::TABLO);
    // До 2.0 у Табло была тема Радиоточки. Кто обновился, тоже должен увидеть новое лицо.
    bool renewed = fullScreen && !cfgInt("profile.face20", 0);
    if (!strcmp(was, in.key) && !renewed) return;
    if (fullScreen) setCfgInt("profile.face20", 1);
    klog::f("профиль %s: первый запуск на этой машине, ставлю тему и настройки\n", in.key);
    // Режимы теперь меняются в меню загрузки туда и обратно. Уходя из полной, запоминаю
    // её тему, панель и замок, возвращаясь - ставлю назад, иначе дома оставалась Доска.
    bool fromFull = !was[0] || !strcmp(was, "full");
    if (fromFull && in.theme) {
        setCfg("full.theme", cfg("theme", ""));
        setCfg("full.pinned", cfg("pinned", ""));
        setCfgInt("full.lock", cfgInt("lock.after", 5));
        setCfgInt("full.saved", 1);
    }
    bool zen = profile::is(profile::ZEN);
    bool edition = zen || profile::is(profile::AURORA);
    bool wasEdition = !strcmp(was, "aurora") || !strcmp(was, "zen");
    if (edition || wasEdition) {
        const char* keys[] = {"anim.speed", "anim.open", "anim.min", "snd.theme"};
        const char* saved[] = {"prev.speed", "prev.open", "prev.min", "prev.sound"};
        int defaults[] = {3, 0, 0, 0};
        int values[] = {zen ? 2 : 4, zen ? 1 : 2, zen ? 2 : 0,
                        zen ? audio::THEME_ZEN : audio::THEME_AURORA};
        for (int i=0; i<4; ++i) {
            if (!wasEdition) setCfgInt(saved[i], cfgInt(keys[i], defaults[i]));
            setCfgInt(keys[i], edition ? values[i] : cfgInt(saved[i], defaults[i]));
        }
        applyLookSettings();
    }
    if (profile::is(profile::FULL)) {
        // Приёмник и табло прячут панель под край, дома она снова видна.
        if (!strcmp(was, "radio") || !strcmp(was, "tablo")) {
            BarLook look = taskbarLook();
            look.hide = false;
            setTaskbarLook(look);
        }
        if (cfgInt("full.saved", 0)) {
            const char* th = cfg("full.theme", "");
            if (th[0]) themeApply(th);
            setCfg("pinned", cfg("full.pinned", ""));
            setCfgInt("lock.after", cfgInt("full.lock", 5));
        }
        setCfg("profile.applied", in.key);
        return;
    }
    // Пуск и панель живут в общих настройках раздела данных. Тема сборки задаёт их не
    // всегда, и без сброса оставалось чужое: у Доски был Пуск "Спросить" от Разума.
    // У полной сборки темы нет: там Пуск и панель - то, что человек настроил сам.
    if (in.theme) {
        BarLook look;
        look.hide = fullScreen;
        setTaskbarLook(look);
        setStartLabel("");
        setStartIconByName("logo");
    }
    if (in.theme && !themeApply(in.theme)) klog::f("профиль %s: темы %s нет\n", in.key, in.theme);
    if (profile::is(profile::LEGKAYA) || profile::is(profile::TEXT)) lightweightDefaults();
    if (in.autologin) applianceDefaults();
    if (edition) setCfg("pinned", zen ? "files,notes,calendar,audias,settings" : "files,browser,photos,video,audias,settings");
    if (profile::is(profile::KRUZHOK)) setCfg("pinned", "ide,terminal,files,notepad,browser,calc,settings");
    if (profile::is(profile::RADIO)) setCfg("pinned", "audias,video,photos,browser,files,settings");
    if (profile::is(profile::TABLO)) setCfg("pinned", "notepad,files,settings");
    if (profile::is(profile::YVAK95)) setCfg("pinned", "files,notepad,terminal,calc,paint,settings");
    setCfg("profile.applied", in.key);
}

namespace {
// Первая программа кружка: открывается в ЫвакIDE сразу после входа. Не перезаписываем,
// если человек её уже поменял.
const char KRUZHOK_PY[] =
    "# Кружок информатики. F5 - запустить.\n"
    "# Поменяй что-нибудь и запусти снова: так и учатся.\n"
    "\n"
    "name = input('Как тебя зовут? ')\n"
    "print('Привет,', name + '!')\n"
    "\n"
    "# Таблица умножения: два цикла, один внутри другого.\n"
    "for i in range(1, 10):\n"
    "    row = ''\n"
    "    for j in range(1, 10):\n"
    "        row += '%4d' % (i * j)\n"
    "    print(row)\n"
    "\n"
    "# Задание: выведи только чётные числа таблицы.\n";

const char* kruzhokStarter() {
    static char path[200];
    int k = 0;
    for (const char* s = shell::userHome(); *s && k < 150; ++s) path[k++] = *s;
    for (const char* s = "/Кружок/первая.py"; *s && k < 199; ++s) path[k++] = *s;
    path[k] = 0;
    if (!fs::resolve(path, nullptr)) fs::writePath(path, KRUZHOK_PY, sizeof(KRUZHOK_PY) - 1);
    return path;
}
}

// Без экрана входа: учётная запись заводится сама, имя из таблицы профиля.
// true - сессия уже открыта и экран входа показывать не надо.
bool profileAutologin() {
    const profile::Info& in = profile::info();
    if (!in.autologin) return false;
    if (!shell::hasUser()) shell::createProfile(in.login, in.key, nullptr);
    return true;
}

// Вместо рабочего стола со значками: главный экран или сетка символов.
// false - обычный рабочий стол.
bool profileDesktop() {
    switch (profile::info().shell) {
        case profile::SHELL_HOME: tabloScreenCreate(); return true;
        case profile::SHELL_RADIO: radioScreenCreate(); return true;
        case profile::SHELL_BOARD: return false;   // стол как обычно, виджет после него (profileAfterDesktop)
        case profile::SHELL_RAZUM: razumShellCreate(); return true;
        default: return false;
    }
}

// Программа после входа (Кружок открывает ЫвакIDE, Разум - свой чат).
void profileAutostart() {
    const char* a = profile::info().autostart;
    if (!a) return;
    if (profile::is(profile::KRUZHOK)) { launch("ide", kruzhokStarter()); return; }
    launch(a);
}

// Виджет Доски в том же слое, что и стол, и выше тот, кто добавлен позже. Создавался
// раньше стола - и прозрачный стол забирал все щелчки по его кнопкам.
void profileAfterDesktop() {
    if (profile::info().shell == profile::SHELL_BOARD) boardWidgetCreate();
}
}

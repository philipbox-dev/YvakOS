"""Программы каталога: пакеты Debian, команда запуска, значок. Собирает tools/lxstore.py.

mode: x11 - окно через yx11, term - окно Терминала Linux.
"""
SDL = "SDL_AUDIODRIVER=alsa SDL_RENDER_DRIVER=software"

APPS = {
    "doom": {
        "name": "Doom (Freedoom)", "kind": "Игры", "about": "Тот самый Doom со свободными уровнями Freedoom",
        "packages": ["chocolate-doom", "freedoom"], "run": "/usr/games/yvak-doom",
        "files": {"usr/games/yvak-doom": "#!/bin/sh\nexec /usr/games/chocolate-doom -iwad /usr/share/games/doom/freedoom1.wad -window -geometry 1280x960 \"$@\"\n"},
        "icon": "chocolate-doom", "env": SDL,
    },
    "openttd": {
        "name": "OpenTTD", "kind": "Игры", "about": "Поезда, автобусы, самолёты и своя транспортная компания",
        "packages": ["openttd", "openttd-opengfx", "openttd-opensfx"], "run": "/usr/games/yvak-openttd",
        "files": {"usr/games/yvak-openttd": "#!/bin/sh\nc=/root/.config/openttd/openttd.cfg\n"
                                           "[ -f $c ] || { mkdir -p /root/.config/openttd; printf '[misc]\\nvideo_hw_accel = false\\n[network]\\nparticipate_survey = no\\n' > $c; }\n"
                                           "exec /usr/games/openttd -r 1280x800 \"$@\"\n"},
        "icon": "openttd", "env": SDL,
    },
    "dosbox": {
        "name": "DOSBox", "kind": "Игры", "about": "Запускает старые игры и программы для DOS",
        "packages": ["dosbox"], "run": "/usr/bin/dosbox", "icon": "dosbox", "env": SDL,
    },
    "gimp": {
        "name": "GIMP", "kind": "Творчество", "about": "Большой редактор фото и картинок",
        "packages": ["gimp"], "run": "/usr/bin/gimp", "icon": "gimp",
    },
    "inkscape": {
        "name": "Inkscape", "kind": "Творчество", "about": "Векторный редактор: логотипы, схемы, плакаты",
        "packages": ["inkscape"], "run": "/usr/bin/inkscape", "icon": "org.inkscape.Inkscape",
    },
    # main.xcd на место кладёт скрипт пакета, без него LibreOffice падает при запуске.
    "office": {
        "name": "LibreOffice", "kind": "Работа", "about": "Текст, таблицы и презентации, открывает файлы Word и Excel",
        "packages": ["libreoffice-writer", "libreoffice-calc", "libreoffice-impress", "libreoffice-gtk3", "libreoffice-l10n-ru",
                     "libreoffice-style-colibre", "fonts-liberation"],
        # Без этого рядом ложится вариант без окон, и программа молча работает без экрана.
        "skip": ("libreoffice-core-nogui", "libreoffice-writer-nogui", "libreoffice-calc-nogui", "libreoffice-impress-nogui",
                 "libreoffice-draw-nogui"),
        "run": "/usr/bin/yvak-office", "links": {"usr/lib/libreoffice/share/registry/main.xcd": "../.registry/main.xcd"},
        "drop": ["usr/lib/libreoffice/share/prereg/bundled", "usr/lib/libreoffice/share/uno_packages/cache"],
        "files": {"usr/bin/yvak-office": "#!/bin/sh\ncd /usr/lib/libreoffice/program || exit 1\n"
                                      "# 79 и 81 - просьба запустить себя ещё раз: первый старт и обновление профиля.\n"
                                      "while :; do\n  ./soffice.bin --nologo \"$@\"\n  c=$?\n  [ $c = 79 ] || [ $c = 81 ] || exit $c\ndone\n"}, "icon": "libreoffice-startcenter",
    },
    "geany": {
        "name": "Geany", "kind": "Разработка", "about": "Быстрый редактор кода с подсветкой и списком функций",
        "packages": ["geany"], "run": "/usr/bin/geany", "icon": "geany",
    },
    "keepassxc": {
        "name": "KeePassXC", "kind": "Работа", "about": "Хранит пароли в зашифрованном файле",
        "packages": ["keepassxc-minimal", "libqt5svg5"], "run": "/usr/bin/keepassxc", "icon": "keepassxc",
    },
    "filezilla": {
        "name": "FileZilla", "kind": "Работа", "about": "Файлы по FTP и SFTP",
        "packages": ["filezilla"], "run": "/usr/bin/filezilla", "icon": "filezilla",
    },
    "audacity": {
        "name": "Audacity", "kind": "Творчество", "about": "Запись и монтаж звука",
        "packages": ["audacity"], "run": "/usr/bin/yvak-audacity", "icon": "audacity",
        # Язык Audacity берёт из своих настроек, при первом запуске там английский.
        "files": {"usr/bin/yvak-audacity": "#!/bin/sh\nc=${XDG_CONFIG_HOME:-$HOME/.config}/audacity/audacity.cfg\n"
                                           "[ -e $c ] || { mkdir -p ${c%/*}; printf '[Locale]\\nLanguage=ru\\n' > $c; }\n"
                                           "exec /usr/bin/audacity \"$@\"\n"},
    },
    "firefox": {
        "name": "Firefox", "kind": "Работа", "about": "Ещё один браузер, со своими вкладками и расширениями",
        "packages": ["firefox-esr", "firefox-esr-l10n-ru"], "run": "/usr/bin/firefox-esr",
        "icon": "firefox-esr",
        # Звук Firefox по умолчанию ведёт через свой процесс-посредник, а тот отвечает, что
        # каналов ноль, и браузер молчит. Напрямую через ALSA всё играет и пишет.
        "files": {"usr/lib/firefox-esr/defaults/pref/yvakos.js": 'pref("media.cubeb.sandbox", false);\n'
                                                                 'pref("browser.aboutwelcome.enabled", false);\n'
                                                                 'pref("datareporting.policy.firstRunURL", "");\n'},
        "env": "MOZ_DISABLE_CONTENT_SANDBOX=1 MOZ_DISABLE_GMP_SANDBOX=1 MOZ_DISABLE_RDD_SANDBOX=1 MOZ_DISABLE_SOCKET_PROCESS_SANDBOX=1 MOZ_WEBRENDER=0",
    },
    "xournalpp": {
        "name": "Xournal++", "kind": "Работа", "about": "Рукописные заметки и пометки прямо в PDF",
        "packages": ["xournalpp"], "run": "/usr/bin/xournalpp", "icon": "com.github.xournalpp.xournalpp",
    },
    "htop": {
        "name": "htop", "kind": "Разработка", "about": "Процессы и нагрузка в терминале", "mode": "term",
        "packages": ["htop"], "run": "/usr/bin/htop", "icon": "htop",
    },
    "mc": {
        "name": "Midnight Commander", "kind": "Разработка", "about": "Две панели и функциональные клавиши", "mode": "term",
        "packages": ["mc"], "run": "/usr/bin/mc", "icon": "",
    },
    "nethack": {
        "name": "NetHack", "kind": "Игры", "about": "Подземелье из букв, которому почти сорок лет", "mode": "term",
        "packages": ["nethack-console"], "run": "/usr/games/yvak-nethack", "icon": "",
        "links": {"var/games/nethack": "/root/.nethack"},      # сохранения - в папку человека
        "files": {"usr/games/yvak-nethack": "#!/bin/sh\nmkdir -p /root/.nethack/save && cd /root/.nethack && touch perm record logfile xlogfile\n"
                                            "/usr/games/nethack-console \"$@\"\necho Enter - закрыть; read x\n"},
    },
    "gcc": {
        "name": "GCC и Python", "kind": "Разработка", "about": "Си, C++, make, gdb и Python 3 с pip для Терминала Linux", "mode": "term",
        "packages": ["gcc", "g++", "make", "gdb", "python3", "python3-pip", "python3-venv", "libc6-dev"], "run": "/bin/bash", "icon": "",
        "links": {"usr/bin/cc": "gcc", "usr/bin/c++": "g++", "usr/bin/python": "python3"},
    },
}

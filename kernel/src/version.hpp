// ЫвакОС - номер версии в одном месте. Его видят "О системе", uname, neofetch,
// /etc/os-release, отчёт о системе и браузер в User-Agent.
//
// Ветка "Брусок" идёт к релизу. Пока он не вышел, второе число растёт с каждой
// заметной вехой (история в CHANGELOG.md).
#pragma once

#define YVAK_VERSION "2.0.7"
#define YVAK_CODENAME "Брусок"
#define YVAK_VERSION_FULL "ЫвакОС " YVAK_VERSION " \"" YVAK_CODENAME "\""

// Ыдро - ядро ЫвакОС. Номер свой: система может выйти с новыми программами и
// старым ядром. Пока номера идут вместе.
#define YDRO_NAME "Ыдро"
#define YDRO_LATIN "Ydro"
#define YDRO_VERSION "2.0.7"
#define YDRO_VERSION_FULL YDRO_NAME " " YDRO_VERSION

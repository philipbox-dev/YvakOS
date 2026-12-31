// ЫвакОС - профили сборок. Таблица ниже и есть весь список "лиц" системы.
#include "profile.hpp"

namespace yvak::profile {
namespace {
// Порядок строго как в enum Id.
// Список программ (5-е поле) у графических сборок пустой: сборка меняет лицо и что
// открыто первым, но программ не прячет. Без терминала и Файлов на Доске было тесно.
const Info INFOS[COUNT] = {
    { "full", "ЫвакОС", "Индустриальная суверенная ОС",
      SHELL_DESKTOP, false, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr },
    { "text", "ЫвакОС Текст", "Только символы. Как в машинном зале",
      SHELL_TEXT, false, nullptr, nullptr, "", nullptr, "", nullptr },   // окон нет, программ из реестра тоже
    { "legkaya", "ЫвакОС Лёгкая", "Для машин, которые еле дышат",
      SHELL_DESKTOP, false, nullptr, "legkaya",
      nullptr,
      nullptr, "legkaya,ploskiy,breezelight,onedark", nullptr },
    { "yvak95", "Ывак-95", "ЭВМ коллективного пользования. ГОСТ соблюдён",
      SHELL_DESKTOP, false, nullptr, "yvak95", nullptr, nullptr, "yvak95,win95,platina,sovet", "НИИ" },
    { "mostech", "ЫвакОС Доска", "Для урока: рисуем и показываем",
      SHELL_BOARD, true, "Учитель", "doska",
      nullptr,
      nullptr, "doska,plazma,akva,myagkiy", "Доска" },
    { "kruzhok", "ЫвакОС Кружок", "Кружок информатики. Пишем на Python",
      SHELL_DESKTOP, false, nullptr, "kruzhok", nullptr, "ide", "kruzhok,onedark,dracula,gruvdark", nullptr },
    { "radio", "Радиоточка", "Ламповый приёмник: эфир, музыка и кино",
      SHELL_RADIO, true, "Слушатель", "radio",
      nullptr,
      nullptr, "radio,plazma,akva,myagkiy", "Эфир" },
    { "razum", "ЫвакОС Разум", "Машина для языковой модели и больше ни для чего",
      SHELL_RAZUM, true, "Оператор", "razum", nullptr, nullptr,
      "razum,polnoch,steklo,nord", "Разум" },
    { "tablo", "Табло", "Перекидное табло: расписание и объявления",
      SHELL_HOME, true, "Табло", "tablo",
      nullptr, nullptr, "tablo,polnoch,plazma", nullptr },
    { "aurora", "ЫвакОС Aurora", "Северное сияние и жидкое стекло",
      SHELL_DESKTOP, false, nullptr, "aurora", nullptr, nullptr, "aurora,steklo,plazma", "Aurora" },
    { "zen", "ЫвакОС Zen", "Тихий берег и минута для себя",
      SHELL_DESKTOP, false, nullptr, "zen", nullptr, nullptr, "zen,gnom,plazma", "Zen" },
};

// Темы, сделанные под конкретные сборки. В полной системе их нет: это их лицо.
const char* const SPECIAL_THEMES = "yvak95,legkaya,doska,kruzhok,radio,tablo,razum,aurora,zen";
// Обои, нарисованные кодом под сборки.
const char* const SPECIAL_WALLS[] = { "НИИ", "Доска", "Эфир", "Разум", nullptr };

Id g_id = FULL;

bool wordEq(const char* s, int n, const char* w) {
    int i = 0;
    for (; i < n && w[i]; ++i) if (s[i] != w[i]) return false;
    return i == n && !w[i];
}
}

Id parse(const char* cmdline) {
    if (!cmdline) return FULL;
    // Ищем "profile=" в начале строки или после пробела, значение до пробела.
    static constexpr char KEY[] = "profile=";
    constexpr int KL = sizeof(KEY) - 1;
    for (const char* p = cmdline; *p; ++p) {
        if (p != cmdline && p[-1] != ' ') continue;
        int k = 0;
        while (k < KL && p[k] == KEY[k]) ++k;
        if (k != KL) continue;
        const char* v = p + KL;
        int n = 0;
        while (v[n] && v[n] != ' ') ++n;
        for (int i = 0; i < COUNT; ++i)
            if (wordEq(v, n, INFOS[i].key)) return static_cast<Id>(i);
        return FULL;
    }
    return FULL;
}

bool hasWord(const char* cmdline, const char* word) {
    for (const char* p = cmdline; p && *p;) {
        while (*p == ' ') ++p;
        const char* e = p;
        while (*e && *e != ' ') ++e;
        if (e > p && wordEq(p, static_cast<int>(e - p), word)) return true;
        p = e;
    }
    return false;
}

void init(const char* cmdline) { g_id = parse(cmdline); }
void set(Id i) { if (i < COUNT) g_id = i; }
Id id() { return g_id; }
bool is(Id i) { return g_id == i; }
const Info& info() { return INFOS[g_id]; }
const Info& info(Id i) { return INFOS[i < COUNT ? i : FULL]; }

namespace {
bool inList(const char* list, const char* id) {
    for (const char* p = list; *p;) {
        const char* e = p;
        while (*e && *e != ',') ++e;
        if (wordEq(p, static_cast<int>(e - p), id)) return true;
        p = *e ? e + 1 : e;
    }
    return false;
}
bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
}

bool themeAllowed(const char* themeId) {
    if (!themeId) return false;
    const char* list = INFOS[g_id].themes;
    if (list) return inList(list, themeId);
    return !inList(SPECIAL_THEMES, themeId);
}

bool wallpaperAllowed(const char* name) {
    if (!name) return false;
    bool special = false;
    for (int i = 0; SPECIAL_WALLS[i]; ++i) if (same(SPECIAL_WALLS[i], name)) special = true;
    if (!special) return true;
    const char* own = INFOS[g_id].wallpaper;
    return own && same(own, name);
}

namespace { char g_off[200] = ""; }
void setOff(const char* list) {
    int i = 0;
    for (; list && list[i] && i < (int)sizeof(g_off) - 1; ++i) g_off[i] = list[i];
    g_off[i] = 0;
}

bool appAllowed(const char* appId) {
    if (appId && inList(g_off, appId)) return false;
    const char* list = INFOS[g_id].apps;
    if (!list || !appId) return true;
    return inList(list, appId);
}
}

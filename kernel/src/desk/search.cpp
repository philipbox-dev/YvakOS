// ЫвакОС - поиск по всему (см. search.hpp).
#include "../ui/locale.hpp"
#include "search.hpp"
#include "applist.hpp"
#include "../apps/shell.hpp"
#include "../fs/ramfs.hpp"
#include "../js/app.hpp"
#include "../lib/string.h"
#include "../ai/service.hpp"

#include "../ui/locale.hpp"
namespace yvak::desk::search {
namespace {

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }

// Разделы настроек: название как в левом списке Настроек и слова, по которым
// человек их ищет ("яркость", "пароль", "wifi").
struct Setting { const char* title; const char* icon; const char* words; };
constexpr Setting SETTINGS[] = {
    { "Оформление",        "palette",            "тема цвет акцент тёмная светлая стекло шрифт" },
    { "Анимации",          "sparkles",           "анимация эффекты скорость плавность" },
    { "Виджеты",           "blocks",             "виджет часы погода" },
    { "Курсор",            "mouse-pointer",      "курсор указатель след размер" },
    { "Блокировка экрана", "lock",               "экран блокировки заставка вход гашение" },
    { "Зима",              "snowflake",          "зима снег сугробы гирлянда огни led новый год ёлка иней кот салют снежки" },
    { "Дисплей",           "monitor",            "разрешение экран яркость масштаб монитор ночной свет частота" },
    { "Обои и экраны",     "image",              "обои фон картинка рабочего стола живые" },
    { "Звук",              "volume-2",           "громкость динамики наушники микрофон hdmi выход вход" },
    { "Батарея",           "power",              "батарея заряд аккумулятор питание крышка ноутбук" },
    { "Системные звуки",   "music",              "звуки уведомлений гимн" },
    { "Микшер",            "sliders-horizontal", "громкость программ" },
    { "Эквалайзер",        "audio-lines",        "басы частоты эквалайзер" },
    { "Мышь и тачпад",     "mouse-pointer-2",    "мышь тачпад прокрутка скорость чувствительность" },
    { "Клавиатура",        "keyboard",           "раскладка сочетания клавиши горячие повтор" },
    { "Сенсорный экран",   "hand",               "сенсор тач калибровка касание" },
    { "Сеть",              "network",            "интернет wi-fi wifi вайфай ethernet ip dns vpn прокси" },
    { "Учётная запись",    "user",               "пароль имя аватар пользователь логин" },
    { "Дата и время",      "clock",              "часы пояс дата время" },
    { "Панель задач",      "app-window",         "панель пуск трей значки" },
    { "Интерфейс",         "sliders-horizontal", "интерфейс оболочка меню" },
    { "Окна",              "layout-grid",        "окна плитки привязка заголовок" },
    { "Хранилище",         "hard-drive",         "диск место флешка память корзина" },
    { "Система",           "cpu",                "система обновление загрузка журнал профиль сборка" },
};

// Куда обход файлов не заходит: служебное и корни Linux (там сотни тысяч файлов).
bool skipDir(const char* path) {
    static const char* const SKIP[] = { "/proc", "/dev", "/sys", "/home/linux", "/home/.linux", "/linux", "/lost+found" };
    for (const char* s : SKIP) if (!strcmp(path, s)) return true;
    return false;
}

// Чужие дома закрыты (0700 у соседа): туда поиск не смотрит.
bool canEnter(const fs::Node* d) {
    if (d->uid == fs::UID_USER || d->uid == fs::UID_ROOT) return true;
    return (d->mode & 05) == 05;
}

// Без файла модели Разум не ответит: тогда и предлагать нечего.
bool razumInstalled() { return findApp("razum") != nullptr && ai::service::state() != ai::service::ST_ABSENT; }
}

bool contains(const char* hay, const char* nd) {
    if (!hay || !nd[0]) return !nd[0];
    int hl = (int)strlen(hay), nl = (int)strlen(nd);
    for (int i = 0; i < hl; i = utf8Next(hay, hl, i)) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = utf8Decode(hay + a, hl - a, ca), nb = utf8Decode(nd + b, nl - b, cb);
            if (lowerCp(ca) != lowerCp(cb)) break;
            a += na; b += nb;
        }
        if (b >= nl) return true;
    }
    return false;
}

Engine::Engine() : stack_(new Dir[STACK]) {}
Engine::~Engine() { delete[] stack_; }

const char* Engine::kindName(Kind k) {
    switch (k) {
    case K_APP: case K_PROGRAM: case K_MYAPP: return "Программа";
    case K_SETTING: return "Настройки";
    case K_COMMAND: return "Команда";
    case K_FILE: return "Файл";
    default: return "Разум";
    }
}

// Новое встаёт перед "Спросить Разум": он всегда последний.
void Engine::add(const Hit& h) {
    if (n_ >= MAX_HITS) return;
    if (ask_ && n_ > 0) { hits_[n_] = hits_[n_ - 1]; hits_[n_ - 1] = h; }
    else hits_[n_] = h;
    ++n_;
}

void Engine::setQuery(const char* q) {
    scopy(q_, q, sizeof(q_));
    n_ = 0; ask_ = false; sp_ = 0; files_ = 0;
    if (!q_[0]) return;
    findFast();
    restartWalk();
}

void Engine::findFast() {
    Hit h{};
    for (int i = 0; i < appCount(); ++i) {
        const AppInfo* a = appAt(i);
        if (!contains(ui::locale::tr(a->name), q_) && !contains(a->name, q_) && !contains(a->keywords, q_) && !contains(a->desc, q_) && !contains(ui::locale::tr(a->desc), q_)) continue;
        h = Hit{}; h.kind = K_APP; h.idx = (i16)i;
        scopy(h.title, ui::locale::tr(a->name), 64); scopy(h.sub, ui::locale::tr(a->desc), 128); scopy(h.icon, a->icon, 32);
        add(h);
    }
    for (int i = 0; i < programCount(); ++i) {
        const char* nm = programName(i);
        if (!contains(nm, q_) && !contains(programTitle(nm), q_)) continue;
        h = Hit{}; h.kind = K_PROGRAM;
        scopy(h.title, programTitle(nm), 64); scopy(h.sub, "Программа кольца 3", 128);
        scopy(h.icon, programIcon(nm), 32); scopy(h.path, nm, 200);
        add(h);
    }
    js::InstalledApp mine[48];
    int nm = js::installedApps(mine, 48);
    for (int i = 0; i < nm; ++i) {
        if (!contains(mine[i].name, q_)) continue;
        h = Hit{}; h.kind = K_MYAPP;
        scopy(h.title, mine[i].name, 64); scopy(h.sub, strncmp(mine[i].path, "/linux/", 7) ? "Моё приложение" : "Программа Linux", 128);
        scopy(h.icon, mine[i].icon, 32); scopy(h.path, mine[i].path, 200);
        add(h);
    }
    for (const Setting& s : SETTINGS) {
        if (!contains(ui::locale::tr(s.title), q_) && !contains(s.title, q_) && !contains(s.words, q_)) continue;
        h = Hit{}; h.kind = K_SETTING;
        scopy(h.title, ui::locale::tr(s.title), 64); scopy(h.sub, "Раздел Настроек", 128); scopy(h.icon, s.icon, 32);
        add(h);
    }
    int nc = 0;
    for (int i = 0; i < shell::commandCount() && nc < MAX_COMMANDS; ++i) {
        const char *name, *alias, *args, *desc;
        if (!shell::commandInfo(i, &name, &alias, &args, &desc)) continue;
        if (!contains(name, q_) && !(alias && contains(alias, q_)) && !contains(desc, q_)) continue;
        h = Hit{}; h.kind = K_COMMAND;
        scopy(h.title, name, 64);
        if (args && args[0]) { scat(h.title, " ", 64); scat(h.title, args, 64); }
        scopy(h.sub, desc, 128); scopy(h.icon, "terminal", 32);
        scopy(h.path, name, 200);
        if (args && args[0]) scat(h.path, " ", 200);
        add(h);
        ++nc;
    }
    // Двух букв мало для вопроса, а с трёх уже можно спросить.
    if (razumInstalled() && strlen(q_) >= 3 && n_ < MAX_HITS) {
        h = Hit{}; h.kind = K_ASK;
        scopy(h.title, "Спросить Разум: ", 64); scat(h.title, q_, 64);
        scopy(h.sub, "Ответ пойдёт потоком в окне Разума", 128); scopy(h.icon, "brain", 32);
        scopy(h.path, q_, 200);
        add(h);
        ask_ = true;
    }
}

void Engine::push(const char* path) {
    if (sp_ >= STACK) return;   // слишком глубоко: эту ветку пропускаем
    scopy(stack_[sp_++].path, path, 200);
}

// Сначала свой дом (там почти всегда то, что ищут), потом остальное дерево.
void Engine::restartWalk() {
    sp_ = 0;
    const char* home = shell::userHome();
    scopy(home_, home && home[0] ? home : "/", 200);
    push("/");
    if (strcmp(home_, "/")) push(home_);
}

bool Engine::step(u32 budgetMs) {
    if (!busy()) return false;
    u64 t0 = wm::nowMs();
    bool found = false;
    MutexGuard g(fs::treeLock());
    while (sp_ > 0 && files_ < MAX_FILES && wm::nowMs() - t0 < budgetMs) {
        Dir cur = stack_[--sp_];
        fs::Node* d = fs::resolve(cur.path, fs::root());
        if (!d || !d->isDir || (d->flags & fs::NF_GONE) || !canEnter(d)) continue;
        fs::list(d);
        bool rootDir = !strcmp(cur.path, "/");
        for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
            if (c->flags & (fs::NF_HIDDEN | fs::NF_GONE)) continue;
            char p[200];
            scopy(p, cur.path, 200);
            if (!rootDir) scat(p, "/", 200);
            scat(p, c->name, 200);
            if (c->isDir && !skipDir(p) && strcmp(p, home_)) push(p);
            if (!contains(c->name, q_) || files_ >= MAX_FILES) continue;
            Hit h{};
            h.kind = K_FILE; h.dir = c->isDir;
            scopy(h.title, c->name, 64);
            scopy(h.sub, rootDir ? "/" : cur.path, 128);
            scopy(h.icon, c->isDir ? "folder" : "file-text", 32);
            scopy(h.path, p, 200);
            add(h);
            ++files_;
            found = true;
        }
    }
    return found;
}

void Engine::open(const Hit& h) {
    switch (h.kind) {
    case K_APP:     launch(appAt(h.idx)->id); break;
    case K_PROGRAM: launchProgram(h.path); break;
    case K_MYAPP:   js::runApp(h.path); break;
    case K_SETTING: launch("settings", h.title); break;
    case K_COMMAND: if (terminalType) terminalType(h.path); break;
    case K_ASK:     launch("razum", h.path); break;
    case K_FILE: {
        fs::Node* n = fs::resolve(h.path, fs::root());
        if (n) openFile(n);
        else notify("Поиск", "Файла уже нет.", "search", N_WARN);
        break;
    }
    }
}

}

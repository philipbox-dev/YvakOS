// ЫвакОС - реализация командного шелла.
#include "shell.hpp"
#include "../console.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/pmm.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "program.hpp"
#include "process.hpp"
#include "virus.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/xhci.hpp"
#include "../lang/script.hpp"
#include "../lang/cc.hpp"
#include "../gui/gui.hpp"
#include "../audio/audio.hpp"
#include "../drivers/hda.hpp"
#include "../ai/service.hpp"

namespace yvak::shell {

using namespace yvak;

namespace {

constexpr u64 SB_CAP = 16384;     // буфер истории (scrollback)
constexpr int IN_MAX = 256;       // максимум кодовых точек в строке ввода

char g_sb[SB_CAP + 1];
u64  g_sbLen = 0;

u32  g_in[IN_MAX];
int  g_inLen = 0;

char g_prompt[128];
fs::Node* g_cwd = nullptr;
bool g_scriptActive = false;   // идёт YScript-программа (приглашение подавлено)

// --- пользователь / онбординг ---
char g_login[32]    = "гость";
char g_fullname[64] = "Гость";
char g_avatar[64]   = "(^_^)";
char g_home[96]     = "/";

// --- UTF-8 ---
int utf8enc(u32 cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

// --- scrollback ---
void sbAppend(const char* s, u64 len) {
    if (len >= SB_CAP) { s += (len - SB_CAP / 2); len = SB_CAP / 2; }
    if (g_sbLen + len > SB_CAP) {                 // подвинуть, отбросив старое
        u64 drop = (g_sbLen + len) - SB_CAP;
        if (drop > g_sbLen) drop = g_sbLen;
        for (u64 i = drop; i < g_sbLen; ++i) g_sb[i - drop] = g_sb[i];
        g_sbLen -= drop;
    }
    for (u64 i = 0; i < len; ++i) g_sb[g_sbLen++] = s[i];
    g_sb[g_sbLen] = 0;
}
void sbStr(const char* s) { u64 n = 0; while (s[n]) ++n; sbAppend(s, n); }

// Печать: и в консоль (живо), и в историю.
void pr(const char* s) { console::print(s); sbStr(s); }

void updatePrompt() {
    char path[100];
    fs::pathOf(g_cwd, path, sizeof(path));
    int i = 0;
    for (const char* s = g_login; *s && i < 30; ++s) g_prompt[i++] = *s;
    g_prompt[i++] = ':';
    for (const char* s = path; *s && i < 120; ++s) g_prompt[i++] = *s;
    g_prompt[i++] = '>'; g_prompt[i++] = ' '; g_prompt[i] = 0;
}

void printPrompt() {
    updatePrompt();
    console::print(g_prompt);
}

// --- разбор строки ---
char g_line[IN_MAX * 4 + 1];
char* g_argv[16];
int g_argc = 0;

void parse() {
    int li = 0;
    for (int i = 0; i < g_inLen; ++i) li += utf8enc(g_in[i], g_line + li);
    g_line[li] = 0;

    g_argc = 0;
    char* p = g_line;
    while (*p && g_argc < 16) {
        while (*p == ' ') ++p;
        if (!*p) break;
        g_argv[g_argc++] = p;
        while (*p && *p != ' ') ++p;
        if (*p) *p++ = 0;
    }
}

int streq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == 0 && *b == 0;
}

void prU64(u64 v) {
    char b[21]; int i = 20; b[i--] = 0;
    if (v == 0) b[i--] = '0';
    while (v) { b[i--] = '0' + (v % 10); v /= 10; }
    pr(&b[i + 1]);
}

// Собрать аргументы [from..] обратно в строку с пробелами.
void joinArgs(int from, char* out, int max) {
    int o = 0;
    for (int a = from; a < g_argc; ++a) {
        if (a > from && o < max - 1) out[o++] = ' ';
        for (char* s = g_argv[a]; *s && o < max - 1; ++s) out[o++] = *s;
    }
    out[o] = 0;
}

// Вывод языка Ывуля идёт в терминал.
void langOut(const char* s) { pr(s); }

// Прочитать исходник файла в NUL-терминированный буфер (heap). Освобождает вызывающий.
char* readSrc(fs::Node* f) {
    char* buf = static_cast<char*>(heap::kmalloc(f->size + 1));
    if (!buf) return nullptr;
    for (u64 i = 0; i < f->size; ++i) buf[i] = f->data[i];
    buf[f->size] = 0;
    return buf;
}

// Общий обработчик команд YScript: check/build/run.
void cmdScript(int mode) {   // 0=check, 1=build, 2=run
    if (g_argc < 2) { pr("укажите файл .ys\n"); return; }
    fs::Node* f = fs::resolve(g_argv[1], g_cwd);
    if (!f || f->isDir) { pr("файл не найден: "); pr(g_argv[1]); pr("\n"); return; }
    char* src = readSrc(f);
    if (!src) { pr("нет памяти\n"); return; }
    if (mode == 0)      lang::check(src, langOut);
    else if (mode == 1) lang::compileInfo(src, langOut);
    else { g_scriptActive = true; gui::runScript(src, 1); }   // асинхронно; приглашение вернётся по завершении
    heap::kfree(src);
}

// ------------------------------------------------------------ онбординг
void strcpyN(char* d, const char* s, int max) { int i = 0; for (; s[i] && i < max - 1; ++i) d[i] = s[i]; d[i] = 0; }

// Обрезать ведущие/хвостовые пробелы, скопировать в d.
void trimTo(char* d, const char* s, int max) {
    while (*s == ' ') ++s;
    int n = 0; while (s[n]) ++n;
    while (n > 0 && s[n - 1] == ' ') --n;
    int i = 0; for (; i < n && i < max - 1; ++i) d[i] = s[i]; d[i] = 0;
}

// Первое "слово" (до пробела), без '/', в d.
void firstTokenSafe(char* d, const char* s, int max) {
    while (*s == ' ') ++s;
    int i = 0; for (; s[i] && s[i] != ' ' && i < max - 1; ++i) d[i] = (s[i] == '/') ? '_' : s[i]; d[i] = 0;
}


// Создать /home/<login>, аватар, /etc/passwd; перейти в дом; сохранить.
void onboardApply() {
    fs::Node* homeRoot = fs::resolve("/home", nullptr);
    fs::Node* ud = nullptr;
    if (homeRoot) { ud = fs::mkdir(homeRoot, g_login); if (!ud) ud = fs::find(homeRoot, g_login); }

    // /home/<login>
    strcpyN(g_home, "/home/", sizeof(g_home));
    { int l = 0; while (g_home[l]) ++l; strcpyN(g_home + l, g_login, sizeof(g_home) - l); }

    if (ud) {
        fs::Node* av = fs::createFile(ud, "аватар.txt");
        if (av) { int n = 0; while (g_avatar[n]) ++n; fs::write(av, g_avatar, n, false); }
        g_cwd = ud;
    }

    fs::Node* etc = fs::resolve("/etc", nullptr);
    fs::Node* pw = etc ? fs::createFile(etc, "passwd") : nullptr;
    if (pw) {
        char line[256]; int o = 0;
        auto add = [&](const char* s) { for (int i = 0; s[i] && o < (int)sizeof(line) - 1; ++i) line[o++] = s[i]; };
        add(g_login); add(":"); add(g_fullname); add(":"); add(g_avatar); add(":"); add(g_home); add("\n");
        fs::write(pw, line, o, false);
    }
    fs::sync();     // сохранить на раздел YVAK (если смонтирован)
}

// Текстового мастера знакомства больше нет: первым запуском теперь занимается
// полноэкранное окно (см. gui.cpp, "Мастер первого запуска"). Оставлять здесь
// вторую, расходящуюся копию той же логики - верный способ однажды получить два
// разных профиля из одной системы.

void cmdLs() {
    // ls -a - показывать и скрытые (точечные) файлы.
    bool all = false;
    const char* pathArg = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-a")) all = true;
        else pathArg = g_argv[i];
    }
    fs::Node* d = pathArg ? fs::resolve(pathArg, g_cwd) : g_cwd;
    if (!d) { pr("ls: нет такого пути\n"); return; }
    if (!d->isDir) { pr(d->name); pr("\n"); return; }
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        if (!all && c->name[0] == '.') continue;    // скрытые файлы
        pr(c->name);
        if (c->isDir) pr("/");
        else { pr("  ("); prU64(c->size); pr(" б)"); }
        pr("\n");
    }
}

void cmdCat() {
    if (g_argc < 2) { pr("cat: укажите файл\n"); return; }
    fs::Node* f = fs::resolve(g_argv[1], g_cwd);
    if (!f || f->isDir) { pr("cat: нет такого файла\n"); return; }
    if (f->data) { console::print(f->data); sbAppend(f->data, f->size); }
    if (f->size == 0 || f->data[f->size - 1] != '\n') pr("\n");
}

void execute() {
    parse();
    if (g_argc == 0) return;
    const char* c = g_argv[0];

    if (streq(c, "help")) {
        pr("Команды ЫвакОС:\n");
        pr("  help            - это сообщение\n");
        pr("  разум [вопрос]  - окно языковой модели (она внутри ядра)\n");
        pr("  ls [путь]       - список каталога\n");
        pr("  cd <путь>       - сменить каталог\n");
        pr("  pwd             - текущий путь\n");
        pr("  cat <файл>      - показать файл\n");
        pr("  mkdir <имя>     - создать каталог\n");
        pr("  touch <имя>     - создать файл\n");
        pr("  write <ф> <текст> - записать текст в файл\n");
        pr("  append <ф> <текст> - дописать в файл\n");
        pr("  rm <имя>        - удалить\n");
        pr("  echo <текст>    - вывести текст\n");
        pr("  clear           - очистить экран\n");
        pr("  mem             - память\n");
        pr("  whoami          - текущий пользователь\n");
        pr("  ps              - потоки\n");
        pr("  uptime          - время работы\n");
        pr("  launch [имя]    - запустить встроенную программу (кольцо 3)\n");
        pr("  progs           - список установленных программ\n");
        pr("  check <ф.ys>    - проверить синтаксис YScript\n");
        pr("  build <ф.ys>    - скомпилировать в байткод\n");
        pr("  run <ф.ys>      - запустить программу YScript\n");
        pr("  ide [ф.ys]      - открыть ЫвакIDE (редактор)\n");
        pr("  файлы           - файловый менеджер\n");
        pr("  диспетчер       - диспетчер задач\n");
        pr("  настройки       - настройки (тема, масштаб, обои)\n");
        pr("  disk            - состояние диска\n");
        pr("  usb             - найденные USB HID устройства\n");
        pr("  save / load     - сохранить/загрузить ФС на диск\n");
        pr("  crash [ud|de|pf] - намеренно уронить ядро (экран паники)\n");
        pr("  звук [0..8]     - состояние звука / проиграть системный звук\n");
        pr("  (Ctrl+E         - меню 'Пуск' с клавиатуры)\n");
        pr("  bench [N]       - замер скорости отрисовки (N перерисовок)\n");
        pr("  ver             - версия\n");
    } else if (streq(c, "ver") || streq(c, "about")) {
        pr("ЫвакОС 0.4 (c) Ывак Inc.\n");
        pr("x86-64, long mode. Слава труду!\n");
    } else if (streq(c, "clear")) {
        g_sbLen = 0; g_sb[0] = 0;
        console::clear();
    } else if (streq(c, "ls")) {
        cmdLs();
    } else if (streq(c, "pwd")) {
        char p[100]; fs::pathOf(g_cwd, p, sizeof(p)); pr(p); pr("\n");
    } else if (streq(c, "cd")) {
        if (g_argc < 2) { g_cwd = fs::root(); return; }
        fs::Node* d = fs::resolve(g_argv[1], g_cwd);
        if (!d || !d->isDir) pr("cd: нет такого каталога\n");
        else g_cwd = d;
    } else if (streq(c, "cat")) {
        cmdCat();
    } else if (streq(c, "mkdir")) {
        if (g_argc < 2) { pr("mkdir: укажите имя\n"); return; }
        if (!fs::mkdir(g_cwd, g_argv[1])) pr("mkdir: ошибка (уже есть?)\n");
    } else if (streq(c, "touch")) {
        if (g_argc < 2) { pr("touch: укажите имя\n"); return; }
        if (!fs::createFile(g_cwd, g_argv[1])) pr("touch: ошибка\n");
    } else if (streq(c, "write") || streq(c, "append")) {
        if (g_argc < 3) { pr("write: <файл> <текст>\n"); return; }
        fs::Node* f = fs::createFile(g_cwd, g_argv[1]);
        if (!f) { pr("write: не файл\n"); return; }
        char text[IN_MAX * 4]; joinArgs(2, text, sizeof(text));
        u64 n = 0; while (text[n]) ++n;
        text[n++] = '\n';
        fs::write(f, text, n, streq(c, "append"));
    } else if (streq(c, "rm")) {
        if (g_argc < 2) { pr("rm: укажите имя\n"); return; }
        fs::Node* t = fs::resolve(g_argv[1], g_cwd);
        if (!t) pr("rm: нет такого\n");
        else if (!fs::remove(t)) pr("rm: нельзя удалить\n");
    } else if (streq(c, "echo")) {
        char text[IN_MAX * 4]; joinArgs(1, text, sizeof(text));
        pr(text); pr("\n");
    } else if (streq(c, "mem")) {
        pr("ОЗУ всего:   "); prU64(pmm::totalBytes() / (1024 * 1024)); pr(" МиБ\n");
        pr("ОЗУ свободно: "); prU64(pmm::freeBytes() / (1024 * 1024)); pr(" МиБ\n");
        pr("Куча:  "); prU64(heap::usedBytes() / 1024); pr(" / ");
        prU64(heap::totalBytes() / 1024); pr(" КиБ\n");
    } else if (streq(c, "ps")) {
        pr("Потоков: "); prU64((u64)sched::threadCount());
        pr(", текущий: "); prU64((u64)sched::current()); pr("\n");
    } else if (streq(c, "zvuk") || streq(c, "звук")) {
        // Проверка звука: без аргумента - что нашли, с номером - сыграть событие.
        if (g_argc < 2) {
            pr("Звук: "); pr(audio::deviceName());
            pr(audio::ready() ? " - работает\n" : " - нет вывода (играет пищалка)\n");
            pr("Громкость: "); prU64((u64)audio::volume()); pr("%\n");
            pr("Проверить: звук 0..8, звук отладка\n");
            static const char* ev[] = { "старт","вход","клик","окно-открыть","окно-закрыть",
                                        "ошибка","готово","уведомление","выключение" };
            for (int i = 0; i < audio::SND_COUNT; ++i) {
                pr("  "); prU64((u64)i); pr(" "); pr(ev[i]);
                pr(audio::fromFile((audio::Event)i) ? " - файл " : " - синтез ");
                prU64((u64)audio::lengthMs((audio::Event)i)); pr(" мс\n");
            }
        } else if (streq(g_argv[1], "отладка") || streq(g_argv[1], "dbg")) {
            static const char* dn[16] = { "GCTL","STATESTS","CORBCTL","RIRBCTL","CORBWP",
                                          "CORBRP","RIRBWP","codec+1","widgets","LPIB",
                                          "SDCTL","RIRB[1]","GCAP","writePos","peak","fills" };
            for (int i = 0; i < 16; ++i) { pr("  "); pr(dn[i]); pr("="); prU64((u64)hda::dbg(i)); pr("\n"); }
        } else {
            int n = 0; for (const char* q = g_argv[1]; *q >= '0' && *q <= '9'; ++q) n = n * 10 + (*q - '0');
            if (n < 0 || n >= audio::SND_COUNT) { pr("нет такого звука\n"); }
            else { audio::play((audio::Event)n); pr("сыграно\n"); }
        }
    } else if (streq(c, "разум") || streq(c, "ai")) {
        // Языковая модель живёт в окне "Разум" (чаты, настройки, выгрузка).
        // Терминалу остаётся открыть его и, если вопрос уже написан, задать.
        using namespace yvak::ai;
        if (g_argc > 1 && streq(g_argv[1], "стоп")) {
            service::stop();
            pr("Просим модель остановиться.\n");
        } else if (g_argc > 1 && streq(g_argv[1], "инфо")) {
            u32 la = 0, dm = 0, hd = 0, vc = 0;
            switch (service::state()) {
            case service::ST_ABSENT:
                pr("Модели нет в образе.\n");
                pr("Положи файл в models/model.ykm и пересобери:\n");
                pr("  python3 tools/model2ykm.py модель.gguf models/model.ykm\n");
                break;
            case service::ST_UNLOADED:
                pr("Модель в памяти, но не разобрана: ");
                prU64(service::weightBytes() / 1048576); pr(" МБ весов.\n");
                break;
            case service::ST_LOADING:
                pr("Разбираем модель: "); prU64((u64)service::progressPercent());
                pr("%  "); pr(service::progressPhase()); pr("\n");
                break;
            default:
                service::describe(la, dm, hd, vc);
                pr("Слоёв: ");     prU64(la);
                pr("  d_model: "); prU64(dm);
                pr("  голов: ");   prU64(hd);
                pr("  словарь: "); prU64(vc); pr("\n");
                pr("Веса: ");      prU64(service::weightBytes() / 1048576); pr(" МБ");
                pr("  рабочая память: "); prU64(service::runtimeBytes() / 1048576); pr(" МБ\n");
                pr("Контекст: ");  prU64(service::ctxUsed());
                pr("/");           prU64(service::ctxSize()); pr(" токенов");
                pr("  чатов: ");   prU64((u64)service::chatCount()); pr("\n");
                pr("Токенов сгенерировано: "); prU64(service::tokensDone());
                pr("  последний: "); prU64(service::msPerToken()); pr(" мс\n");
                break;
            }
        } else {
            gui::launchRazum();
            if (service::state() == service::ST_UNLOADED) service::requestLoad();
            if (g_argc > 1) {
                char prompt[512];
                joinArgs(1, prompt, sizeof(prompt));
                if (!service::ask(prompt)) { pr("Не сейчас: "); pr(service::error()); pr("\n"); }
                else pr("Вопрос отправлен, ответ появится в окне \"Разум\".\n");
            } else {
                pr("Открыл окно \"Разум\".\n");
            }
        }
    } else if (streq(c, "bench")) {
        // Замер скорости отрисовки: N полных перерисовок экрана подряд.
        int n = 60;
        if (g_argc > 1) { n = 0; for (const char* q = g_argv[1]; *q >= '0' && *q <= '9'; ++q) n = n * 10 + (*q - '0'); }
        if (n < 1) n = 60;
        u64 hz = pit::hz() ? pit::hz() : 100;
        u64 ticks = gui::benchRedraw(n);
        u64 ms = ticks * 1000 / hz;
        pr("Перерисовок: "); prU64((u64)n);
        pr("  время: "); prU64(ms); pr(" мс");
        pr("  на кадр: "); prU64(n ? ms * 10 / (u64)n : 0); pr(" дес. мс\n");
        if (ms) { pr("Выходит примерно "); prU64((u64)n * 1000 / ms); pr(" кадров/с\n"); }
        else pr("Быстрее, чем тикает таймер (<10 мс на всё) - увеличь N.\n");
    } else if (streq(c, "uptime")) {
        pr("Аптайм: "); prU64(pit::ticks() / (pit::hz() ? pit::hz() : 100)); pr(" с\n");
        pr("Перерисовок экрана: "); prU64((u64)gui::redrawsPerSec()); pr(" /с\n");
    } else if (streq(c, "launch")) {
        const char* pname = (g_argc > 1) ? g_argv[1] : "demo";
        const program::Prog* p = program::find(pname);
        if (!p) {
            pr("run: программа не найдена: "); pr(pname); pr("\n");
            pr("Доступные: ");
            for (int i = 0; i < program::count(); ++i) { pr(program::get(i)->name); pr(" "); }
            pr("\n");
        } else {
            int slot = process::launch(p->name, p->data, p->size);
            if (slot < 0) pr("run: нет свободных слотов (запущено максимум программ)\n");
            else { pr("Запуск '"); pr(pname); pr("' в кольце 3 (окно открыто)...\n"); }
        }
    } else if (streq(c, "whoami")) {
        pr(g_login); pr(" ("); pr(g_fullname); pr(") "); pr(g_avatar);
        pr("  дом: "); pr(g_home); pr("\n");
    } else if (streq(c, "progs")) {
        pr("Установленные программы:\n");
        for (int i = 0; i < program::count(); ++i) { pr("  "); pr(program::get(i)->name); pr("\n"); }
    } else if (streq(c, "check")) {
        cmdScript(0);
    } else if (streq(c, "build")) {
        cmdScript(1);
    } else if (streq(c, "run")) {
        cmdScript(2);
    } else if (streq(c, "иде") || streq(c, "ide")) {
        if (g_argc > 1) {
            fs::Node* f = fs::resolve(g_argv[1], g_cwd);
            if (f && !f->isDir) {
                char* s = readSrc(f);
                if (s) {
                    gui::launchIDE(f->name, s, (int)f->size);
                    int nlen = 0; while (f->name[nlen]) ++nlen;
                    bool isC = nlen >= 2 && f->name[nlen-2] == '.' && f->name[nlen-1] == 'c';
                    gui::ideSetLang(isC ? 1 : 0);
                    heap::kfree(s);
                }
            }
            else { pr("иде: файл не найден\n"); }
        } else {
            gui::launchIDE("program.ys", "", 0);
        }
        pr("ЫвакIDE открыт.\n");
    } else if (streq(c, "cc") || streq(c, "си")) {
        // Отладочная команда: прогнать ЫвакCC на встроенном тесте (лексер+
        // парсер+кодоген x86-64 + запуск через process::launch()). wait() ждёт
        // один тик таймера (~10мс) - цикл while зовёт его 300 раз, чтобы окно
        // повисело подольше и было видно (иначе программа завершается мгновенно).
        static const char* prog =
            "func main() {\n"
            "    clear(0x202020);\n"
            "    int i = 0;\n"
            "    while (i < 4) {\n"
            "        int s = square(i + 1);\n"
            "        int w = add(s, 10);\n"
            "        rect(20 + i * 70, 60, w, 40, 0xFFAA00);\n"
            "        i = i + 1;\n"
            "    }\n"
            "    text(20, 20, \"Functions work!\", 0xFFFFFF);\n"
            "    flush();\n"
            "    int j = 0;\n"
            "    while (j < 300) {\n"
            "        wait();\n"
            "        j = j + 1;\n"
            "    }\n"
            "    exit();\n"
            "}\n"
            "func add(int a, int b) {\n"
            "    return a + b;\n"
            "}\n"
            "func square(int x) {\n"
            "    return x * x;\n"
            "}\n";
        u8* bin = nullptr; u64 binSize = 0;
        if (cc::compile(prog, &bin, &binSize, [](const char* m) { pr(m); pr("\n"); })) {
            pr("ЫвакCC: скомпилировано, байт: "); prU64(binSize); pr("\n");
            int slot = process::launch("cc-test", bin, binSize);
            if (slot < 0) { pr("ЫвакCC: нет свободных слотов\n"); }
            else {
                u64 hz = pit::hz() ? pit::hz() : 100, t0 = pit::ticks();
                while (pit::ticks() - t0 < hz / 7 + 1) asm volatile("pause");   // ~150 мс
                pr("running="); pr(process::slotRunning(slot) ? "1" : "0"); pr("\n");
            }
        } else {
            pr("ЫвакCC: ошибка компиляции\n");
        }
    } else if (streq(c, "файлы") || streq(c, "files")) {
        gui::launchFiles(); pr("Файловый менеджер открыт.\n");
    } else if (streq(c, "диспетчер") || streq(c, "taskmgr") || streq(c, "tasks")) {
        gui::launchTasks(); pr("Диспетчер задач открыт.\n");
    } else if (streq(c, "настройки") || streq(c, "settings")) {
        gui::launchSettings(); pr("Настройки открыты (обои - там же).\n");
    } else if (streq(c, "оно") && g_argc > 1 && streq(g_argv[1], "пробудись-ЫВАК-666")) {
        // Скрытый деструктивный скрипт. Не значится в help/progs. Срабатывает,
        // только если раздел "взведён" вручную созданным скрытым файлом
        // /etc/.ы/да - иначе прикидываемся неизвестной командой.
        if (fs::resolve("/etc/.ы/да", g_cwd)) virus::unleash();  // не возвращается
        else { pr(c); pr(": неизвестная команда (help)\n"); }
    } else if (streq(c, "crash")) {
        const char* k = (g_argc > 1) ? g_argv[1] : "ud";
        if (streq(k, "de")) {                       // деление на ноль (#DE)
            volatile int z = 0, x = 1; x = x / z; (void)x;
        } else if (streq(k, "pf")) {                // обращение по нулевому адресу (#PF)
            volatile int* p = (volatile int*)0; *p = 0xDEAD;
        } else {                                    // неверный опкод (#UD)
            asm volatile("ud2");
        }
    } else if (streq(c, "usb")) {
        pr("USB HID устройств: "); prU64((u64)xhci::devices()); pr("\n");
        for (int i = 0; i < xhci::devices(); ++i) {
            int t = xhci::deviceType(i);
            pr("  - "); pr(t == 1 ? "клавиатура" : t == 2 ? "мышь" : "?"); pr("\n");
        }
    } else if (streq(c, "disk")) {
        pr("Диск (blk): "); pr(blk::kind());
        pr(fs::diskPresent() ? " - обнаружен\n" : " - НЕ обнаружен (нет SATA/AHCI)\n");
        pr("Раздел YVAK: "); pr(fs::mounted() ? "смонтирован (можно save)\n" : "не смонтирован\n");
        if (!fs::mounted())
            pr("Прим.: ядро пишет только на SATA/AHCI. USB-флешка (загрузочная) недоступна\n"
               "для записи - нужен драйвер USB-накопителя. В QEMU: make run-usbdisk.\n");
    } else if (streq(c, "save")) {
        if (!fs::diskPresent())      pr("Сохранение НЕ удалось: диск не обнаружен (blk не видит SATA/AHCI).\n"
                                        "Загрузочная USB-флешка ядру для записи недоступна (нет драйвера USB-накопителя).\n");
        else if (!fs::mounted())     pr("Сохранение НЕ удалось: раздел YVAK не смонтирован (не найден на видимом диске).\n");
        else if (fs::saveToDisk())   pr("Файловая система сохранена на раздел YVAK.\n");
        else                         pr("Сохранение НЕ удалось: ошибка записи или не влезло (лимит образа 1 МиБ).\n");
    } else if (streq(c, "load")) {
        pr(fs::loadFromDisk() ? "Файловая система загружена с диска.\n"
                              : "Загрузка не удалась (нет образа/диска).\n");
    } else {
        pr(c); pr(": неизвестная команда (help)\n");
    }
}

} // namespace

// Разобрать /etc/passwd (login:fullname:avatar:home) в g_login/g_fullname/g_avatar/g_home.
bool loadUser() {
    fs::Node* pw = fs::resolve("/etc/passwd", nullptr);
    if (!pw || pw->isDir || pw->size == 0) return false;
    char buf[256]; u64 n = pw->size < sizeof(buf) - 1 ? pw->size : sizeof(buf) - 1;
    for (u64 i = 0; i < n; ++i) buf[i] = pw->data[i];
    buf[n] = 0;
    // разбить по ':' (и обрезать по '\n')
    char* f[4] = { buf, nullptr, nullptr, nullptr };
    int fi = 1;
    for (char* p = buf; *p && fi < 4; ++p) {
        if (*p == ':') { *p = 0; f[fi++] = p + 1; }
        else if (*p == '\n') { *p = 0; break; }
    }
    // Обрезать перевод строки в ПОСЛЕДНЕМ поле. Раньше тут был проход от начала
    // буфера - но после разбиения по ':' там уже стоят нули, и цикл упирался в
    // первый же из них, не дойдя до '\n' в конце. В итоге домашний каталог
    // получался "/home/phil\n", не находился, и терминал открывался в корне.
    for (int k = 0; k < 4; ++k)
        if (f[k]) for (char* p = f[k]; *p; ++p) if (*p == '\n' || *p == '\r') { *p = 0; break; }
    if (f[0]) strcpyN(g_login, f[0], sizeof(g_login));
    if (f[1]) strcpyN(g_fullname, f[1], sizeof(g_fullname));
    if (f[2]) strcpyN(g_avatar, f[2], sizeof(g_avatar));
    if (f[3] && f[3][0]) strcpyN(g_home, f[3], sizeof(g_home));
    return true;
}

void init() {
    g_cwd = fs::root();
    g_sbLen = 0; g_sb[0] = 0;
    g_inLen = 0;
    if (loadUser()) {
        fs::Node* h = fs::resolve(g_home, nullptr);
        if (h && h->isDir) g_cwd = h;
        sbStr("ЫвакОС - терминал. С возвращением, ");
        sbStr(g_fullname); sbStr(" "); sbStr(g_avatar); sbStr("!\n");
        sbStr("Введите help.\n\n");
    } else {
        // Первый запуск. Знакомство теперь ведёт графический мастер (gui::setup),
        // терминал просто ждёт, пока профиль появится.
        sbStr("ЫвакОС - терминал.\n");
        sbStr("Введите help. Слава труду!\n\n");
    }
    updatePrompt();
}

void onChar(u32 cp) {
    if (cp == '\n') {
        console::putChar('\n');
        char tmp[IN_MAX * 4]; int li = 0;
        for (int i = 0; i < g_inLen; ++i) li += utf8enc(g_in[i], tmp + li);
        tmp[li] = 0;
        sbStr(g_prompt); sbStr(tmp); sbStr("\n");
        execute();
        g_inLen = 0;
        if (!g_scriptActive) printPrompt();   // если запущена программа - приглашение вернётся позже
    } else if (cp == 8) {
        if (g_inLen > 0) { --g_inLen; console::putChar(8); }
    } else if (cp >= ' ' && cp < 0xE000) {          // обычный текст (не спецклавиши PUA)
        if (g_inLen < IN_MAX) { g_in[g_inLen++] = cp; console::putChar(cp); }
    }
}

void scriptFinished() { g_scriptActive = false; printPrompt(); }

void feed(const char* s, u64 n) {
    char tmp[300];
    if (n > sizeof(tmp) - 1) n = sizeof(tmp) - 1;
    for (u64 i = 0; i < n; ++i) tmp[i] = s[i];
    tmp[n] = 0;
    console::print(tmp);
    sbAppend(s, n);
}

void render() {
    console::clear();
    console::print(g_sb);
    console::print(g_prompt);
    char tmp[IN_MAX * 4]; int li = 0;
    for (int i = 0; i < g_inLen; ++i) li += utf8enc(g_in[i], tmp + li);
    tmp[li] = 0;
    console::print(tmp);
}

bool hasUser() {
    fs::Node* pw = fs::resolve("/etc/passwd", nullptr);
    return pw && !pw->isDir && pw->size > 0;
}

void createProfile(const char* fullname, const char* login, const char* avatar) {
    trimTo(g_fullname, fullname, sizeof(g_fullname));
    if (!g_fullname[0]) strcpyN(g_fullname, "Гость", sizeof(g_fullname));
    firstTokenSafe(g_login, login, sizeof(g_login));
    if (!g_login[0]) firstTokenSafe(g_login, g_fullname, sizeof(g_login));
    if (!g_login[0]) strcpyN(g_login, "гость", sizeof(g_login));
    if (avatar && avatar[0]) strcpyN(g_avatar, avatar, sizeof(g_avatar));
    onboardApply();

    // Приветствие в терминале - чтобы он не выглядел пустым после мастера.
    sbStr("Профиль создан: "); sbStr(g_fullname); sbStr(" "); sbStr(g_avatar); sbStr("\n");
    sbStr("Введите help. Слава труду!\n\n");
    updatePrompt();
}

const char* userName()   { return g_fullname; }
const char* userLogin()  { return g_login; }
const char* userAvatar() { return g_avatar; }
const char* userHome()   { return g_home; }

} // namespace yvak::shell

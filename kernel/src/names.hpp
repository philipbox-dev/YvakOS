// ЫвакОС - имена наших блоков в одном месте. Отсюда их берут "О системе",
// neofetch, журнал загрузки и справка. Раньше ядро звалось "своё ядро",
// и люди справедливо спрашивали: а как его зовут-то?
//
// Слой Linux (Ывакс) программам по-прежнему отвечает "Linux" в uname: им так
// спокойнее, как Wine отвечает программам "Windows".
#pragma once

namespace yvak::names {

struct Block {
    const char* id;      // короткий ключ для кода
    const char* name;    // как пишем по-русски
    const char* latin;   // для сайта, GitHub и uname
    const char* what;    // одна строка: что делает
    const char* since;   // с какой версии живёт
    const char* code;    // где в исходниках
};

// Порядок - от ядра наружу: так же их рисует схема в "О системе".
inline constexpr Block BLOCKS[] = {
    { "kernel",  "Ыдро",            "Ydro",             "ядро: загрузка, прерывания, системные вызовы",            "0.1",   "kernel/src" },
    { "sched",   "ЫвакСмена",       "YvakSmena",        "потоки и ядра процессора, кто когда работает",           "0.3",   "sched, cpu/smp" },
    { "mem",     "Ыпамять",         "Ypamyat",          "страницы, куча, своё адресное пространство у программы",  "0.3",   "mem" },
    { "guard",   "ЫвакКонтроль",    "YvakKontrol",      "кольцо 3, SMEP, падение программы не роняет систему",     "0.5",   "cpu, ui/appguard, apps/process" },
    { "fs",      "ЫвакФС",          "YvakFS",           "файлы и диски: своя ФС, FAT, exFAT, разделы",             "0.4",   "fs" },
    { "journal", "Ывак-Бортжурнал", "Yvak-Bortzhurnal", "журнал ядра на флешке, переживает перезагрузку",          "1.9.5", "fs/journal" },
    { "port",    "ЫвакПорт",        "YvakPort",         "USB 3 и 2, клавиатуры, мыши, сенсорные панели",           "0.10",  "drivers/xhci, drivers/usb2" },
    { "holst",   "Ыхолст",          "Yholst",           "рисование, шрифты и вывод кадра на экраны",               "0.1",   "ui/gfx, ui/text, ui/png, ui/jpeg*, ui/image, ui/gif, ui/blit, ui/backend_cpu, framebuffer" },
    { "gpu",     "ЫвакГП",          "YvakGP",           "свой драйвер NVIDIA: GSP, копировщик, два монитора",      "1.4",   "drivers/nvidia*" },
    { "ykran",   "Ыкран",           "Ykran",            "окна, слои, анимации и композиция кадра",                 "1.0",   "ui/wm, ui/closefx, ui/launchfx, ui/parallel, ui/trail" },
    { "kit",     "ЫвакКит",         "YvakKit",          "кнопки, списки, меню, темы, стекло",                      "1.0",   "ui/widgets, ui/theme*, ui/editor, ui/richtext, ui/dialogs, ui/icons" },
    { "cabinet", "Ывак-Кабинет",    "Yvak-Kabinet",     "рабочий стол: панель, Пуск, виджеты, экран входа",        "1.0",   "desk" },
    { "zvuk",    "ЫвакЗвук",        "YvakZvuk",         "микшер, HDA, USB-звук, HDMI, микрофон",                   "0.12",  "audio, drivers/hda" },
    { "media",   "Ымедиа",          "Ymedia",           "mp3, flac, ogg, opus, mp4 и mpeg без чужих библиотек",    "1.1",   "media" },
    { "svyaz",   "Ывак-Связь",      "Yvak-Svyaz",       "TCP/IP, DNS, TLS, Wi-Fi и сетевые карты",                 "1.1",   "net" },
    { "yvaks",   "Ывакс",           "Yvaks",            "слой Linux: WebKit, Claude Code и VPN без Linux",         "1.9",   "lx" },
    { "engine",  "Ындекс-Движок",   "Yndex-Engine",     "свой разбор HTML и CSS, вёрстка страниц",                 "1.1",   "web" },
    { "js",      "Ывак-JS",         "Yvak-JS",          "JavaScript для страниц и приложений (на QuickJS)",        "1.1",   "js" },
    { "yscript", "Ыскрипт",         "Yscript",          "свой язык: окна, графика, звук",                          "0.5",   "lang/script" },
    { "cc",      "ЫвакСС",          "YvakCC",           "компилятор Си прямо в системе",                           "0.5",   "lang/cc*" },
    { "python",  "Ыпитон",          "Ypiton",           "Python в ядре (MicroPython)",                             "1.9",   "lang/python, desk/python, third_party/micropython/port" },
    { "razum",   "Ывак-Разум",      "Yvak-Razum",       "языковая модель считается прямо в ядре",                  "0.5",   "ai" },
    { "shell",   "ЫвакШелл",        "YvakShell",        "командная строка: сотни команд, конвейеры, sudo",         "0.4",   "apps/shell*, apps/vt, apps/term" },
    { "api",     "ЫвакАПИ",         "YvakAPI",          "вызовы и yvui.h для своих программ кольца 3",             "0.7",   "syscall, userland" },
    { "paket",   "Ыпакет",          "Ypaket",           "пакеты .ypk и программа Пакеты",                          "1.3",   "desk/app_pkg" },
    { "zapusk",  "Ызапуск",         "Yzapusk",          "заставка, меню режимов, сторож загрузки",                 "1.4",   "ui/splash, desk/boot_menu" },
    { "gram",    "Ывакграм",        "Yvakgram",         "свой клиент Телеграма, MTProto в ядре",                   "1.3",   "tg" },
};

inline constexpr int COUNT = sizeof(BLOCKS) / sizeof(BLOCKS[0]);

inline const Block& get(const char* id) {
    for (const Block& b : BLOCKS) {
        const char* a = b.id; const char* c = id;
        while (*a && *a == *c) { ++a; ++c; }
        if (!*a && !*c) return b;
    }
    return BLOCKS[0];
}

} // namespace yvak::names

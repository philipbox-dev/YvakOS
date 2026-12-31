// ЫвакОС - реестр приложений, запуск, открытие файлов, закреплённые и недавние.
#include "safe.hpp"
#include "../lib/klog.hpp"
#include "applist.hpp"
#include "network.hpp"
#include "archive.hpp"
#include "fileutil.hpp"
#include "../doc/office.hpp"
#include "../fs/mount.hpp"
#include "../drivers/keyboard.hpp"
#include "../apps/program.hpp"
#include "../apps/process.hpp"
#include "../audio/audio.hpp"
#include "../lib/string.h"
#include "../media/media.hpp"
#include "../media/player.hpp"
#include "../ui/image.hpp"
#include "../js/app.hpp"
#include "../profile.hpp"
#include "../update/update.hpp"

namespace yvak::desk {
namespace {
const AppInfo APPS[] = {
    { "files",    "Файлы",           "app-files",    "Документы, папки и диски",           "проводник папки документы explorer files",  CAT_WORK,   launchFiles,    false, true },
    { "find",     "Поиск в файлах",  "app-files",    "По именам и по содержимому",         "поиск найти искать внутри файлов текст содержимое grep search find", CAT_WORK, launchFind, false, false },
    { "diskmap",  "Карта диска",     "app-files",    "Что занимает место, одинаковые файлы", "карта диск место размер занято дубли одинаковые копии очистка duplicates treemap", CAT_SYSTEM, launchDiskMap, false, false },
    { "backup",   "Резервные копии", "app-backup",   "Копии файлов на другой диск, прежние версии", "резервная копия бэкап восстановить вернуть версии история backup restore time machine", CAT_SYSTEM, launchBackup, true, false },
    { "notepad",  "Редактор",        "app-notepad",  "Тексты и код, вкладками",             "текст редактор блокнот notepad kate txt editor код",         CAT_WORK,   launchNotepad,  false, true },
    { "tasks",    "Задачи",          "app-tasks",    "Список дел и напоминания",            "дела todo список задачи план напоминание",  CAT_WORK,   launchTasks,    true,  true },
    { "calendar", "Календарь",       "app-calendar", "События и встречи",                   "календарь события дата встреча calendar",   CAT_WORK,   launchCalendar, true,  true },
    { "text",     "Текст",           "app-text",      "Документы с оформлением",              "текст документ word офис писать док doc text", CAT_WORK, launchText,     false, true },
    { "docs",     "Документы",       "app-docs",      "PDF и другие документы",               "пдф pdf документ читалка просмотр docs открыть", CAT_WORK, launchDocs, false, true },
    { "notes",    "Заметки",         "app-notes",    "Быстрые записи",                       "заметки стикеры notes записи",              CAT_WORK,   launchNotes,    true,  false },
    { "calc",     "Калькулятор",     "app-calc",     "Обычный и инженерный",                "калькулятор считать calc математика",       CAT_WORK,   launchCalc,     false, true },
    { "clock",    "Часы",            "app-clock",    "Будильник, таймер, секундомер",       "часы будильник таймер секундомер время",    CAT_WORK,   launchClock,    true,  false },
    { "browser",  "Ындекс-WK",       "app-browser",  "Браузер на WebKit: сайты, видео, почта", "ындекс wk webkit браузер интернет сайт веб web browser поиск www http youtube", CAT_WORK, launchBrowser, false, true },
    { "classic",  "Ындекс классический", "app-browser", "Свой лёгкий браузер, без корня Linux", "ындекс классический лёгкий старый браузер интернет", CAT_WORK, launchClassicBrowser, false, false },
    { "terminal", "Терминал",        "app-terminal", "ЫвакШелл, командная строка",           "терминал ывакшелл консоль shell cmd командная",      CAT_SYSTEM, launchTerminal, true,  true },
    { "lxstore",  "Программы Linux", "app-lxstore", "Игры, редакторы и инструменты из Debian",      "линукс linux магазин установить программы debian gimp firefox libreoffice doom слой", CAT_SYSTEM, launchLxStore, true, false },
    { "lxterm",   "Терминал Linux",  "app-terminal", "bash и программы из корня Linux",      "терминал linux bash консоль xterm git vim nano", CAT_DEV, launchLxTerm, false, false },
    { "claude",   "Claude Code",     "app-terminal", "Помощник для кода в терминале",        "claude код ии ai помощник агент anthropic", CAT_DEV, launchClaude, false, false },
    { "widgetmaker", "Конструктор виджетов", "app-paint", "Свои виджеты для рабочего стола", "виджет конструктор дизайнер редактор designer widget форма", CAT_CREATE, launchWidgetMaker, false, false },
    { "themes",   "Редактор тем",    "app-paint",    "Цвета, рамки, материалы",               "тема оформление редактор цвета дизайн theme", CAT_SYSTEM, launchThemes, false, true },
    { "fonts",    "Шрифты",          "app-charmap",  "Образцы, свои шрифты, шрифт системы",   "шрифт шрифты буквы ttf otf font fonts hack терминал кегль", CAT_SYSTEM, launchFonts, false, true },
    { "network",  "Сетевые папки",   "app-files",    "Папки других компьютеров и хранилищ (SMB)", "сеть сетевая папка общая smb samba nas windows диск сервер network share", CAT_SYSTEM, launchNetwork, false, false },
    { "testtools", "TestTools",      "app-testtools", "Тест интернета, бенчи, проверка системы", "тест интернет скорость бенч бенчмарк speedtest benchmark проверка testtools", CAT_OTHER, launchTestTools, false, true },
    { "osk",      "Экранная клавиатура", "app-settings", "Для сенсорного экрана",          "клавиатура экранная сенсор тач touch osk keyboard", CAT_SYSTEM, launchOsk, true, false },
    { "shot",     "Снимок экрана",   "app-photos",   "Область, окно или весь экран",           "снимок скриншот экран screenshot spectacle скрин запись видео record", CAT_OTHER, launchShot, false, true },
    { "telegram", "Ывакграм",        "app-telegram", "Телеграм: чаты, группы, каналы, файлы", "ывакграм телеграм телега мессенджер чат tg telegram сообщения", CAT_OTHER, launchTelegram, false, true },
    { "packages", "Пакеты",          "app-program",  "Установить, проверить, удалить",        "пакет установка приложения ypk package",   CAT_SYSTEM, launchPackages, false, false },
    { "settings", "Настройки",       "app-settings", "Тема, обои, звук, время",              "настройки параметры тема обои settings",    CAT_SYSTEM, launchSettings, true,  true },
    { "demo",     "Показ",           "app-about",    "Система сама показывает себя (выставка, класс)", "показ демо выставка презентация demo витрина", CAT_SYSTEM, launchDemo, true, false },
    { "newyear",  "Новый год",       "app-newyear",  "Отсчёт до 2027 на весь экран",          "новый год отсчёт куранты полночь салют 2027 праздник new year countdown fireworks", CAT_OTHER, launchNewYear, true, false },
    { "pause",    "Пауза",           "app-pause",    "Минута тишины: подышать и вернуться",    "пауза отдых дыхание тишина перерыв дзен pause breathe", CAT_OTHER, launchPause, true, false },
    { "update",   "Обновление",      "app-update",   "Новая версия ЫвакОС, с сайта или с флешки", "обновление обновить версия система update upgrade iso", CAT_SYSTEM, launchUpdate, true, false },
    { "whatsnew", "Что нового",      "app-about",    "Главное в этой версии",                "что нового новое версия обновление changelog", CAT_SYSTEM, launchWhatsNew, false, false },
    { "tour",     "Экскурсия",       "app-welcome",  "Где что: Пуск, панель, окна, стол",    "экскурсия обучение тур помощь где что tour", CAT_SYSTEM, launchTour, false, false },
    { "install",  "Ыустановка",      "app-hardware", "Поставить ЫвакОС на диск компьютера",  "установка установить диск ssd hdd install ыустановка", CAT_SYSTEM, launchInstall, false, false },
    { "taskmgr",  "Диспетчер задач", "app-taskmgr",  "Программы и загрузка системы",         "диспетчер процессы потоки память cpu",      CAT_SYSTEM, launchTaskmgr,  true,  false },
    { "about",    "О системе",       "app-about",    "Версия, железо, авторы",               "о системе версия about информация",         CAT_SYSTEM, launchAbout,    true,  false },
    { "photos",   "Фото",            "app-photos",   "Просмотр картинок",                    "фото картинки изображения просмотр images", CAT_CREATE, launchPhotos,   false, false },
    { "photoedit", "Правка фото",    "app-photos",   "Кадр, поворот, яркость и цвет снимка",   "правка фото обрезать повернуть яркость контраст цвет edit photo crop", CAT_CREATE, launchPhotoEdit, false, true },
    { "weather",  "Погода",          "app-weather",  "Прогноз на неделю",                    "погода прогноз температура дождь снег ветер weather forecast", CAT_OTHER, launchWeather, false, false },
    { "share",    "На телефон",      "app-share",    "Передать файлы по Wi-Fi через QR",     "телефон qr куар передать отправить файл share phone airdrop wifi", CAT_OTHER, launchShare, false, false },
    { "vault",    "Пароли",          "app-vault",    "Пароли под одним главным",             "пароли пароль ключи логин 2fa totp код менеджер password vault keepass", CAT_OTHER, launchVault, true, false },
    { "connect",  "Ывак Connect",    "app-connect",  "Телефон: пульт, экран, файлы, звук",   "телефон connect коннект андроид android пульт kde привязать", CAT_OTHER, launchConnect, true, false },
    { "phonescreen", "Экран телефона", "app-connect", "Картинка с привязанного телефона",   "телефон экран трансляция scrcpy cast", CAT_OTHER, launchPhoneScreen, true, false },
    { "boardgames", "Игры у доски", "app-board",  "Круг, прямая, середина на глаз",     "игры доска круг прямая глазомер урок game", CAT_GAMES, launchBoardGames, true, false },
    { "board",    "Доска",           "app-board",    "Интерактивная доска для урока",        "доска рисовать мел урок openboard whiteboard board клетка", CAT_CREATE, launchBoard, true, true },
    { "touchcal", "Калибровка сенсора", "app-settings", "Чтобы касание попадало под палец",  "калибровка сенсор тач touch calibrate экран", CAT_SYSTEM, launchTouchCal, true, false },
    { "bluetooth", "Bluetooth", "app-settings", "Наушники, телефон, клавиатура, мышь", "bluetooth блютуз блютус беспроводная клавиатура мышь наушники телефон сопряжение", CAT_SYSTEM, launchBluetooth, true, false },
    { "sms", "Сообщения телефона", "app-connect", "СМС через Bluetooth: прочитать и ответить", "смс sms сообщения телефон bluetooth блютуз эсэмэс", CAT_OTHER, launchSms, true, false },
    { "vpn", "VPN", "app-settings", "VLESS и Hysteria2 по подписке", "vpn впн прокси vless hysteria подписка обход sing-box", CAT_SYSTEM, launchVpn, true, false },
    { "touchdiag", "Проверка сенсора", "app-settings", "Что нашлось на USB и видны ли касания", "проверка сенсор тач touch диагностика хаб usb отчёт", CAT_SYSTEM, launchTouchDiag, true, false },
    { "keydiag", "Проверка клавиш", "app-settings", "Сырые коды PS/2 и аппаратные кнопки", "клавиши клавиатура кнопки громкость калькулятор диагностика keydiag", CAT_SYSTEM, launchKeyDiag, true, true },
    { "audiodiag", "Проверка звука", "app-settings", "USB Audio, HDA/cAVS, тестовые тоны и подробный отчёт", "звук аудио usb hda cAVS тест тон диагностика underrun error audiodiag", CAT_SYSTEM, launchAudioDiag, true, true },
    { "convert",  "Конвертер",       "app-convert",  "Единицы измерения и системы счисления", "конвертер единицы перевести метры дюймы градусы килограммы байты hex двоичная converter", CAT_WORK, launchConverter, true, false },
    { "recorder", "Диктофон",        "app-recorder", "Запись голоса в Opus, ЫвакЛейер или WAV",      "диктофон запись голос микрофон звук recorder mic", CAT_CREATE, launchRecorder, true, false },
    { "ylayer",   "ЫвакЛейер",       "app-ylayer",   "Упаковать музыку в свой формат, и без потерь", "ывклейер ывлейер кодек сжать музыку упаковать mp3 flac ykl layer codec", CAT_CREATE, launchYLayer, false, false },
    { "audias",   "Audias",          "app-audias",   "Музыка: MP3, FLAC, WAV, флешки",       "музыка плеер audio mp3 flac песни альбомы аудио", CAT_CREATE, launchAudias, true, true },
    { "video",    "Видео",           "app-audias",   "Фильмы и ролики MP4 и MPEG-1",         "видео кино фильм ролик mp4 mpg mpeg плеер video", CAT_CREATE, launchVideo,    false, false },
    { "paint",    "Рисование",       "app-paint",    "Кисти, фигуры, заливка",               "рисование paint холст кисть",               CAT_CREATE, launchPaint,    false, false },
    { "ide",      "ЫвакIDE",         "app-ide",      "Ыпитон, Ыскрипт, Си: писать и запускать", "ide код программирование python питон ыпитон yscript ыскрипт си",       CAT_DEV,    launchIde,      false, false },
    { "razum",    "Разум",           "app-razum",    "Языковая модель в ядре",               "ии разум ai модель чат нейросеть",          CAT_DEV,    launchRazum,    true,  false },
    { "welcome",  "Добро пожаловать","app-welcome",  "Знакомство с системой",                "привет помощь справка help",                CAT_OTHER,  launchWelcome,  true,  false },
};
constexpr int NAPPS = sizeof(APPS) / sizeof(APPS[0]);

bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

Window* g_single[NAPPS];

char g_pinned[16][16];
int g_npinned = -1;

void loadPinned() {
    g_npinned = 0;
    const char* s = cfg("pinned", "files,browser,terminal,notepad,tasks,calendar,calc,settings");
    while (*s && g_npinned < 16) {
        int k = 0;
        while (*s && *s != ',' && k < 15) g_pinned[g_npinned][k++] = *s++;
        g_pinned[g_npinned][k] = 0;
        if (k) ++g_npinned;
        if (*s == ',') ++s;
    }
}

void savePinned() {
    char buf[256]; int p = 0;
    for (int i = 0; i < g_npinned; ++i) {
        if (i) buf[p++] = ',';
        for (const char* c = g_pinned[i]; *c && p < 250; ++c) buf[p++] = *c;
    }
    buf[p] = 0;
    setCfg("pinned", buf);
}

char g_recent[8][160];
int g_nrecent = 0;

struct ProgMeta { const char* name; const char* title; const char* icon; };
const ProgMeta PROGS[] = {
    { "tetris", "Тетрис", "app-tetris" }, { "snake", "Змейка", "app-snake" }, { "2048", "2048", "app-2048" },
    { "mines", "Сапёр", "app-mines" }, { "arkanoid", "Арканоид", "app-arkanoid" }, { "pong", "Понг", "app-pong" },
    { "life", "Жизнь", "app-life" }, { "mandel", "Мандельброт", "app-mandel" }, { "matrix", "Матрица", "app-matrix" },
    { "catch", "Лови!", "app-catch" }, { "hello", "Привет", "app-hello" }, { "paint", "Холст", "app-brush" },
    { "calc", "Калькулятор (кольцо 3)", "app-calc" }, { "sekundomer", "Секундомер", "app-clock" },
    { "ceh", "Цех (3D)", "app-game" }, { "labirint", "Лабиринт НИИ (3D)", "app-game" }, { "shesterni", "Шестерни 3D", "app-hardware" },
    { "trassa", "Трасса (3D)", "app-game" },
};

bool endsWith(const char* s, const char* ext) {
    int n = (int)strlen(s), m = (int)strlen(ext);
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = s[n - m + i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return false;
    }
    return true;
}
}

// Сборка видит только свои программы (profile.cpp). Меню, поиск и панель ходят через
// appCount/appAt, поэтому достаточно отфильтровать здесь, остальной код не знает.
namespace {
int g_map[NAPPS];
int g_nmap = -1;
// Пока стоит Ындекс-WK, классического в системе как будто нет: и сайты, и свои файлы
// открывает WebKit, а два одинаковых значка в Пуске только путают.
bool g_classicHidden = false;
void buildMap() {
    g_nmap = 0;
    for (int i = 0; i < NAPPS; ++i) {
        if (g_classicHidden && eq(APPS[i].id, "classic")) continue;
        if (profile::appAllowed(APPS[i].id)) g_map[g_nmap++] = i;
    }
}
int visibleIndex(int raw) {
    if (g_nmap < 0) buildMap();
    for (int i = 0; i < g_nmap; ++i) if (g_map[i] == raw) return i;
    return -1;
}
}

int appCount() { if (g_nmap < 0) buildMap(); return g_nmap; }

void setClassicBrowserHidden(bool hidden) {
    if (hidden == g_classicHidden) return;
    g_classicHidden = hidden;
    g_nmap = -1;
    taskbarChanged();
}
const AppInfo* appAt(int i) { return (i >= 0 && i < appCount()) ? &APPS[g_map[i]] : nullptr; }

const AppInfo* findApp(const char* id) {
    for (int i = 0; i < NAPPS; ++i) if (eq(APPS[i].id, id)) return visibleIndex(i) >= 0 ? &APPS[i] : nullptr;
    return nullptr;
}

Window* launch(const char* id, const char* arg) {
    if (g_classicHidden && eq(id, "classic")) id = "browser";
    int idx = -1;
    for (int i = 0; i < NAPPS; ++i) if (eq(APPS[i].id, id)) { idx = i; break; }
    if (idx < 0) return nullptr;
    if (visibleIndex(idx) < 0) {
        notify(APPS[idx].name, "Нет в этой сборке или выключено администратором.", APPS[idx].icon, N_WARN);
        return nullptr;
    }
    const AppInfo& a = APPS[idx];
    if (a.single && g_single[idx]) {
        bool alive = false;
        for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == g_single[idx] && !wm::at(i)->dead) alive = true;
        if (alive) {
            Window* w = g_single[idx];
            wm::restore(w);
            wm::focus(w);

            if (arg && a.launch && eq(a.id, "terminal")) a.launch(arg);
            return w;
        }
        g_single[idx] = nullptr;
    }
    if (!a.launch) {
        notify(a.name, "Это приложение ещё в работе.", a.icon, N_WARN);
        return nullptr;
    }
    Window* w = a.launch(arg);
    if (!w) return nullptr;
    w->appId = visibleIndex(idx);
    if (!w->icon[0]) w->setIcon(a.icon);
    if (a.single) g_single[idx] = w;
    audio::play(audio::SND_WIN_OPEN);
    return w;
}

// Видео, которое встроенный проигрыватель не читает вовсе: только через yplay.
bool isForeignVideoName(const char* n) {
    static const char* const EXT[] = { ".mkv", ".webm", ".avi", ".flv", ".wmv", ".ts", ".m2ts", ".ogv", ".3gp",
                                       ".MKV", ".WEBM", ".AVI", ".MP4", ".MOV" };
    for (const char* e : EXT) if (endsWith(n, e)) return true;
    return false;
}

bool hasImageExt(const char* n) {
    return endsWith(n, ".png") || endsWith(n, ".jpg") || endsWith(n, ".jpeg") || endsWith(n, ".bmp") || endsWith(n, ".qoi") || endsWith(n, ".gif");
}

// Ындекс-WK окна сразу не отдаёт (его попросит сама программа), поэтому пустой ответ
// запуска здесь не неудача: если WebKit не встал, Ындекс сам откроет классический.
bool openInBrowser(const char* arg) {
    if (!findApp("browser")) return launch("browser", arg) != nullptr;
    launch("browser", arg);
    return true;
}

// Образ подключается как диск и сразу открывается.
bool openDiskImage(const char* path) {
    char name[64], where[96] = "/media/"; const char* err = "";
    if (!mount::mountImage(path, name, sizeof(name), err)) { notify("Образ не открылся", err, "shield-alert", N_WARN); return false; }
    int k = (int)strlen(where); for (int i = 0; name[i] && k < 95; ++i) where[k++] = name[i];
    where[k] = 0;
    return launch("files", where) != nullptr;
}

bool unpackHere(fs::Node* f) {
    fs::Node* made = nullptr; char err[160];
    if (!unpackArchive(f, made, err, sizeof(err))) { notify("Не распаковалось", err, "shield-alert", N_WARN); return false; }
    if (err[0]) notify("Распаковано не всё", err, "archive", N_WARN);
    else notify("Распаковано", made->name, "archive", N_OK);
    if (!made->isDir) return true;
    char p[256]; fs::pathOf(made, p, sizeof(p));
    return launch("files", p) != nullptr;
}

bool openFile(fs::Node* f) {
    if (!f) return false;
    char path[256];
    fs::pathOf(f, path, sizeof(path));
    // Приложение может сначала спросить права: окна ещё нет, но запуск идёт.
    if (f->isDir && js::isAppPath(f->name)) { js::runApp(path); return true; }
    if (f->isDir) return launch("files", path) != nullptr;
    if (endsWith(f->name, ".ярлык")) return openShortcut(f);
    if (endsWith(f->name, SAFE_EXT)) return launchSafe(path) != nullptr;
    if (endsWith(f->name, ".ypk")) return launch("packages", path) != nullptr;
    if (endsWith(f->name, ".ywidget")) return launch("widgetmaker", path) != nullptr;
    if (endsWith(f->name, ".ykd")) { addRecent(path); return launch("text", path) != nullptr; }
    if (endsWith(f->name, ".pdf") || endsWith(f->name, ".PDF")) { addRecent(path); return launch("docs", path) != nullptr; }
    addRecent(path);
    if (doc::knownName(f->name)) return launch("docs", path) != nullptr;
    if (hasExt(f->name, ".iso") && update::isImage(path)) return launch("update", path) != nullptr;
    if (hasExt(f->name, ".iso") || hasExt(f->name, ".img")) return openDiskImage(path);
    if (hasExt(f->name, ".ttf") || hasExt(f->name, ".otf") || hasExt(f->name, ".TTF") || hasExt(f->name, ".OTF")) return launch("fonts", path) != nullptr;
    if (hasExt(f->name, ".ylx") || (hasExt(f->name, ".zip") && !strncmp(f->name, "yvakos-linux", 12))) return launch("lxstore", path) != nullptr;
    if (isArchiveName(f->name)) return unpackHere(f);
    const char* n = f->name;
    if (f->data && f->size >= 4 && ((f->data[0] == 'q' && f->data[1] == 'o' && f->data[2] == 'i' && f->data[3] == 'f') ||
                                    (f->data[0] == 'Y' && f->data[1] == 'K' && f->data[2] == 'T')))
        return launch("photos", path) != nullptr;
    if (endsWith(n, ".ys") || endsWith(n, ".c")) return launch("ide", path) != nullptr;
    if (endsWith(n, ".html") || endsWith(n, ".htm") || endsWith(n, ".HTML") || endsWith(n, ".HTM")) return openInBrowser(path);
    if (media::isVideoName(n)) { launch("video", path); return true; }
    if (isForeignVideoName(n) && launchLinuxPlayer(path)) return true;
    if (media::isAudioName(n)) {
        if (audiasOpenFile(path)) return launch("audias") != nullptr;
        return launch("audias", path) != nullptr;
    }
    if (hasImageExt(n) || isImageData((const u8*)f->data, f->data ? f->size : 0)) return launch("photos", path) != nullptr;
    if (endsWith(n, ".bin")) {
        for (int i = 0; i < program::count(); ++i) {
            program::Prog* p = program::get(i);
            int k = 0; while (p->name[k] && p->name[k] == n[k]) ++k;
            if (!p->name[k] && n[k] == '.') return launchProgram(p->name) != nullptr;
        }
    }
    return launch("notepad", path) != nullptr;
}

bool openPath(const char* path) { return openFile(fs::resolve(path, nullptr)); }

int programCount() { return program::count(); }
const char* programName(int i) { program::Prog* p = program::get(i); return p ? p->name : ""; }

const char* programIcon(const char* name) {
    for (const ProgMeta& m : PROGS) if (eq(m.name, name)) return m.icon;
    return "app-game";
}

const char* programTitle(const char* name) {
    for (const ProgMeta& m : PROGS) if (eq(m.name, name)) return m.title;
    return name;
}

Window* launchProgram(const char* name) {
    program::Prog* p = program::find(name);
    if (!p) { klog::f("программа %s не найдена\n", name); return nullptr; }
    int slot = process::launch(p->name, p->data, p->size);
    if (slot < 0) klog::f("программа %s: свободного места нет\n", name);
    if (slot < 0) { notify("Не запустилось", "Не хватило памяти или мест: закройте лишние программы.", "app-program", N_WARN); return nullptr; }
    return openProcessWindow(slot);
}

int pinnedCount() { if (g_npinned < 0) loadPinned(); return g_npinned; }
const char* pinnedAt(int i) { if (g_npinned < 0) loadPinned(); return (i >= 0 && i < g_npinned) ? g_pinned[i] : ""; }
bool isPinned(const char* id) { for (int i = 0; i < pinnedCount(); ++i) if (eq(g_pinned[i], id)) return true; return false; }

void setPinnedOrder(const char* const* ids, int n) {
    if (g_npinned < 0) loadPinned();
    char next[16][16]; int k = 0;
    for (int i = 0; i < n && k < 16; ++i) if (isPinned(ids[i])) scopy(next[k++], ids[i], 16);
    for (int i = 0; i < g_npinned && k < 16; ++i) {
        bool seen = false; for (int j = 0; j < k; ++j) if (eq(next[j], g_pinned[i])) seen = true;
        if (!seen) scopy(next[k++], g_pinned[i], 16);
    }
    for (int i = 0; i < k; ++i) scopy(g_pinned[i], next[i], 16);
    g_npinned = k;
    savePinned();
}

void setPinned(const char* id, bool on) {
    if (g_npinned < 0) loadPinned();
    if (on == isPinned(id)) return;
    if (on && g_npinned < 16) scopy(g_pinned[g_npinned++], id, 16);
    if (!on) {
        for (int i = 0; i < g_npinned; ++i) if (eq(g_pinned[i], id)) {
            for (int j = i; j + 1 < g_npinned; ++j) scopy(g_pinned[j], g_pinned[j + 1], 16);
            --g_npinned; break;
        }
    }
    savePinned();
    taskbarChanged();
}

void addRecent(const char* path) {
    for (int i = 0; i < g_nrecent; ++i) if (eq(g_recent[i], path)) {
        for (int j = i; j > 0; --j) scopy(g_recent[j], g_recent[j - 1], 160);
        scopy(g_recent[0], path, 160);
        return;
    }
    if (g_nrecent < 8) ++g_nrecent;
    for (int j = g_nrecent - 1; j > 0; --j) scopy(g_recent[j], g_recent[j - 1], 160);
    scopy(g_recent[0], path, 160);
}
int recentCount() { return g_nrecent; }
const char* recentAt(int i) { return (i >= 0 && i < g_nrecent) ? g_recent[i] : ""; }
}

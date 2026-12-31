// ЫвакОС - страницы настроек по образцу KDE (см. settings_pages.hpp).
#include "../ui/spell.hpp"
#include "../lib/mutex.hpp"
#include "fileutil.hpp"
#include "../ui/locale.hpp"
#include "settings_pages.hpp"
#include "newyear.hpp"
#include "settings_keys.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../audio/audio.hpp"
#include "../audio/mixer.hpp"
#include "../audio/dsp_design.hpp"
#include "../drivers/hda.hpp"
#include "../ui/wm.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/board.hpp"
#include "../acpi/acpi.hpp"
#include "battery_view.hpp"
#include "winter_desk.hpp"

namespace yvak::desk {
namespace {
using namespace ui;

enum Kind { R_CARD, R_SWITCH, R_CHOICE, R_SLIDER, R_SOUNDS, R_PERCENT, R_DB, R_LAUNCH, R_PICK, R_BATTERY, R_OWN, R_TRY };

struct Row {
    Kind kind;
    const char* label;
    const char* hint;
    const char* key;
    int def;
    const char* const* items;
    int n;
};

#define ITEMS(a) a, (int)(sizeof(a) / sizeof(a[0]))

const char* const OPEN_STYLES[] = { "Скольжение", "Растворение", "Приближение", "Нет" };
const char* const MIN_STYLES[] = { "Волшебная лампа", "Приближение", "Растворение", "Нет" };
const char* const DESK_STYLES[] = { "Сдвиг", "Растворение", "Нет" };
// Порядок как в closefx::Kind, последним "каждый раз другой" (closefx::FX_RANDOM).
const char* const CLOSE_FX[] = { "Нет", "Стекло разбивается", "Стекает водой", "Сгорает как бумага", "Взрывается", "Каждый раз другой" };
const char* const LOCK_AFTER[] = { "Никогда", "1 минута", "2 минуты", "5 минут", "10 минут", "15 минут", "30 минут" };
const int LOCK_MINUTES[] = { 0, 1, 2, 5, 10, 15, 30 };
const char* const LOCK_GRACE[] = { "Сразу", "Через 5 секунд", "Через 15 секунд", "Через 30 секунд", "Через минуту" };
const char* const LOCK_BG[] = { "Анимация", "Обои рабочего стола", "Своя картинка", "Иней на стекле" };
const char* const LOCK_LAYOUTS[] = { "Карточки", "Минимум", "Крупные часы", "Панель сбоку" };
const char* const LOCK_DIM[] = { "Нет", "Чуть темнее", "Темнее", "Совсем тёмный" };
const char* const WIDGET_STYLES[] = { "Карточка", "Стекло", "Контур", "Брутализм", "Барокко", "Лист" };
const char* const SCREEN_OFF[] = { "Никогда", "Через 15 секунд", "Через 30 секунд", "Через минуту", "Через 2 минуты", "Через 5 минут", "Через 10 минут" };
const int GRACE_SECONDS[] = { 0, 5, 15, 30, 60 };
const char* const SOUND_THEMES[] = { "Ывак", "FreeDesktop", "Ывак Legacy", "Aurora", "Zen" };
const char* const CURSOR_THEMES[] = { "Светлый", "Тёмный" };
const char* const CURSOR_SIZES[] = { "24", "32", "48", "64" };
const char* const CURSOR_TRAILS[] = { "Нет", "Точки", "Комета", "Искры", "Радуга" };
const int CURSOR_PX[] = { 24, 32, 48, 64 };
const char* const WALL_FIT[] = { "Заполнить с обрезкой", "Вписать целиком", "Растянуть", "По центру" };
// Ползунок скорости: слева медленно, справа мгновенно. Проценты длительности.
const int SPEED_PERCENT[] = { 300, 200, 140, 100, 70, 40, 0 };
constexpr int SPEED_STEPS = 7, SPEED_DEFAULT = 3;

const Row ANIM_ROWS[] = {
    { R_CARD, "Скорость анимаций", "Слева медленно, справа мгновенно", nullptr, 0, nullptr, 0 },
    { R_SLIDER, "Скорость", nullptr, "anim.speed", SPEED_DEFAULT, nullptr, SPEED_STEPS },
    { R_CARD, "Анимации рабочего стола", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Открытие и закрытие окон", nullptr, "anim.open", 0, ITEMS(OPEN_STYLES) },
    { R_CHOICE, "Эффект закрытия окна", "Последний кадр окна бьётся, стекает, горит или взрывается. Тема может выбрать свой", "anim.closeFx", 0, ITEMS(CLOSE_FX) },
    { R_SWITCH, "Звук эффекта закрытия", nullptr, "anim.closeFxSnd", 1, nullptr, 0 },
    { R_SWITCH, "Растягивать окно при разворачивании", nullptr, "anim.stretch", 1, nullptr, 0 },
    { R_CHOICE, "Сворачивание окна", "Лампа стекает в значок на панели задач", "anim.min", 0, ITEMS(MIN_STYLES) },
    { R_CHOICE, "Смена рабочего стола", nullptr, "anim.desk", 0, ITEMS(DESK_STYLES) },
    { R_SWITCH, "Меню проявляются", nullptr, "anim.popFade", 1, nullptr, 0 },
    { R_SWITCH, "Меню выезжают", nullptr, "anim.popSlide", 1, nullptr, 0 },
    { R_SWITCH, "Уведомления выезжают сбоку", nullptr, "anim.noteSlide", 1, nullptr, 0 },
    { R_SWITCH, "Вход: рабочий стол проявляется", nullptr, "anim.login", 1, nullptr, 0 },
    { R_SWITCH, "Выход: экран выключения проявляется", nullptr, "anim.logout", 1, nullptr, 0 },
};

const Row LOCK_ROWS[] = {
    { R_CARD, "Блокировка экрана", "Win+L блокирует сразу", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Блокировать автоматически", "Если не трогать мышь и клавиатуру", "lock.after", 0, ITEMS(LOCK_AFTER) },
    { R_CHOICE, "Пароль нужен", "До этого можно вернуться просто движением мыши", "lock.grace", 0, ITEMS(LOCK_GRACE) },
    { R_CHOICE, "Гасить экран", "На экране блокировки, если ничего не трогать. Esc гасит сразу, любое касание будит", "lock.screenOff", 3, ITEMS(SCREEN_OFF) },
    { R_SWITCH, "Усыплять мониторы DisplayPort", "Мониторы на видеокарте NVIDIA уходят в сон, а не просто показывают чёрное", "display.dpSleep", 1, nullptr, 0 },
    { R_CHOICE, "Фон", "Свою картинку можно выбрать здесь или в Файлах: правый щелчок, На экран блокировки", "lock.bg", 0, ITEMS(LOCK_BG) },
    { R_PICK, "Своя картинка", "JPEG, PNG или WebP. Выбор сразу включает фон \"Своя картинка\"", "lock.image", 0, nullptr, 0 },
    { R_CARD, "Вид экрана входа", "Тот же экран встречает при включении: тема может задать всё это сама", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Раскладка", nullptr, "lock.layout", 0, ITEMS(LOCK_LAYOUTS) },
    { R_SWITCH, "Размыть фон", "Картинка или обои под карточками становятся мягкими", "lock.blur", 0, nullptr, 0 },
    { R_CHOICE, "Затемнить фон", nullptr, "lock.dim", 0, ITEMS(LOCK_DIM) },
};

const Row WIDGET_ROWS[] = {
    { R_CARD, "Виджеты рабочего стола", "Рамка всех виджетов сразу. Цвета отдельного виджета: правый щелчок по нему, Вид", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Вид", "Тема может выбрать свой", "widget.style", 0, ITEMS(WIDGET_STYLES) },
    { R_CARD, "Свои виджеты", "Свой виджет собирается из часов, текста, картинок и полосок, как форма в Qt Designer", nullptr, 0, nullptr, 0 },
    { R_LAUNCH, "Конструктор виджетов", nullptr, "widgetmaker", 0, nullptr, 0 },
};

const char* const HOURS[] = { "0:00", "1:00", "2:00", "3:00", "4:00", "5:00", "6:00", "7:00", "8:00", "9:00", "10:00", "11:00",
                              "12:00", "13:00", "14:00", "15:00", "16:00", "17:00", "18:00", "19:00", "20:00", "21:00", "22:00", "23:00" };
const char* const ZOOM_ITEMS[] = { "150%", "200%", "300%", "400%", "600%", "800%" };
const Row ACCESS_ROWS[] = {
    { R_CARD, "Не беспокоить", "Уведомления копятся молча, колокольчик на панели перечёркнут. Будильник и таймер звонят всё равно", nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Включить сейчас", "Win+N", "notify.dnd", 0, nullptr, 0 },
    { R_SWITCH, "Когда программа на весь экран", "Видео, игра, показ", "notify.dndFull", 1, nullptr, 0 },
    { R_SWITCH, "По часам", nullptr, "notify.dndTime", 0, nullptr, 0 },
    { R_CHOICE, "С", nullptr, "notify.dndFrom", 22, ITEMS(HOURS) },
    { R_CHOICE, "До", nullptr, "notify.dndTo", 8, ITEMS(HOURS) },
    { R_CARD, "Чтобы лучше видеть", nullptr, nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Высокий контраст", "Белое и жёлтое на чёрном, толстые рамки", "a11y.contrast", 0, nullptr, 0 },
    { R_CHOICE, "Увеличение лупы", "Win+= включает лупу и увеличивает, Win+- уменьшает и выключает", "a11y.zoom", 1, ITEMS(ZOOM_ITEMS) },
};

const Row BT_ROWS[] = {
    { R_CARD, "Bluetooth", "Наушники, клавиатуры и мыши. С телефона: музыка, интернет и сообщения", nullptr, 0, nullptr, 0 },
    { R_LAUNCH, "Устройства", "Найти новое, подключить, отключить, забыть", "bluetooth", 0, nullptr, 0 },
    { R_LAUNCH, "Сообщения телефона", "Прочитать СМС и ответить", "sms", 0, nullptr, 0 },
};
const Row SSH_ROWS[] = {
    { R_CARD, "Вход с другого компьютера", "Терминал и файлы по SSH из домашней сети. Адрес и ключ покажет команда sshd", nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Пускать по SSH", "Входить может только тот, кто сейчас вошёл за самим компьютером. sudo по сети нет", "ssh.on", 0, nullptr, 0 },
    { R_SWITCH, "Пускать по паролю", "Без этого только по ключу, так надёжнее. Ключ добавляет ssh-copy-id или команда sshd add", "ssh.pass", 0, nullptr, 0 },
};

const Row SOUND_ROWS[] = {
    { R_CARD, "Системные звуки", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Тема звуков", "Ывак Legacy: первые звуки системы. FreeDesktop: как в KDE", "snd.theme", 0, ITEMS(SOUND_THEMES) },
    { R_SWITCH, "Звуки уведомлений и событий", nullptr, "snd.events", 1, nullptr, 0 },
    { R_CARD, "Послушать", nullptr, nullptr, 0, nullptr, 0 },
    { R_SOUNDS, nullptr, nullptr, nullptr, 0, nullptr, 0 },
};

const Row CURSOR_ROWS[] = {
    { R_CARD, "Курсор", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Тема", nullptr, "cursor.theme", 0, ITEMS(CURSOR_THEMES) },
    { R_CHOICE, "Размер", nullptr, "cursor.size", 0, ITEMS(CURSOR_SIZES) },
    { R_CHOICE, "След за курсором", "Тема может выбрать свой", "cursor.trail", 0, ITEMS(CURSOR_TRAILS) },
};

const Row WALL_ROWS[] = {
    { R_CARD, "Обои", "Картинки выбираются на странице Оформление", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Как ложится картинка", nullptr, "wallpaper.fit", 0, ITEMS(WALL_FIT) },
    { R_SWITCH, "Одни обои на все экраны", nullptr, "wallpaper.all", 0, nullptr, 0 },
};

const char* const WM_POLICIES[] = { "Плавающие (как обычно)", "Плитка: главное и стопка", "Монокль: всё на весь экран", "Сетка" };
const char* const WM_GAPS[] = { "Без зазора", "4", "8", "12", "16", "24" };
const int WM_GAP_PX[] = { 0, 4, 8, 12, 16, 24 };
const char* const WM_MASTER[] = { "40%", "50%", "55%", "60%", "70%" };
const int WM_MASTER_PERMILLE[] = { 400, 500, 550, 600, 700 };
const char* const WM_MASTERS[] = { "1", "2", "3" };

const char* const LANGUAGES[] = {"Русский", "English"};
const Row WM_ROWS[] = {
    { R_CARD, "RU / EN", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Язык интерфейса", "Открытые окна сменят язык, когда откроются заново", "ui.en", 0, ITEMS(LANGUAGES) },
    { R_CARD, "Раскладка окон", "Win+Shift+Пробел меняет раскладку, Win+F вынимает окно из плитки, Win+Enter делает его главным", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Как ставить окна", "В плитке окно, брошенное на другое, меняется с ним местами", "wm.policy", 0, ITEMS(WM_POLICIES) },
    { R_CHOICE, "Зазор между окнами", nullptr, "wm.gap", 2, ITEMS(WM_GAPS) },
    { R_CHOICE, "Ширина главного столбца", nullptr, "wm.master", 2, ITEMS(WM_MASTER) },
    { R_CHOICE, "Окон в главном столбце", nullptr, "wm.masters", 0, ITEMS(WM_MASTERS) },
};

const char* const LATENCY[] = { "5 мс", "10 мс", "20 мс", "40 мс" };
const int LATENCY_MS[] = { 5, 10, 20, 40 };
const char* const CAT_KEYS[] = { "snd.cat.system", "snd.cat.music", "snd.cat.video", "snd.cat.voice", "snd.cat.game" };

const Row MIX_ROWS[] = {
    { R_CARD, "Громкость по видам звука", "Поверх общей громкости. Программы выбирают вид сами", nullptr, 0, nullptr, 0 },
    { R_PERCENT, "Системные звуки", nullptr, "snd.cat.system", 100, nullptr, 0 },
    { R_PERCENT, "Музыка", nullptr, "snd.cat.music", 100, nullptr, 0 },
    { R_PERCENT, "Видео", nullptr, "snd.cat.video", 100, nullptr, 0 },
    { R_PERCENT, "Голос и звонки", nullptr, "snd.cat.voice", 100, nullptr, 0 },
    { R_PERCENT, "Игры", nullptr, "snd.cat.game", 100, nullptr, 0 },
    { R_CARD, "Поведение", nullptr, nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Приглушать музыку при уведомлениях", "Музыка и видео тише, пока звучит уведомление", "snd.duck", 1, nullptr, 0 },
    { R_CHOICE, "Задержка звука", "Меньше - звук быстрее отзывается, но на слабой машине может прерываться. Терминал: звук потоки", "snd.latency", 1, ITEMS(LATENCY) },
};

// Эквалайзер хранит полосы как дБ + 12 (0..24), чтобы в конфиге не было минусов.
const char* const EQ_PRESETS[] = { "Свой", "Ровно", "Бас", "Голос", "Рок", "Классика", "Электроника" };
static_assert(sizeof(EQ_PRESETS) / sizeof(EQ_PRESETS[0]) == audio::dsp::PRESETS, "пресеты эквалайзера");
const char* const FX_WIDTH[] = { "Узко", "Обычно", "Шире", "Широко" };
const int FX_WIDTH_PCT[] = { 50, 100, 150, 200 };
const char* const FX_ROOM[] = { "Комната", "Студия", "Зал" };
const char* const EQ_KEYS[audio::dsp::BANDS] = { "snd.eq.0", "snd.eq.1", "snd.eq.2", "snd.eq.3", "snd.eq.4",
                                                  "snd.eq.5", "snd.eq.6", "snd.eq.7", "snd.eq.8", "snd.eq.9" };

const Row EQ_ROWS[] = {
    { R_CARD, "Эквалайзер", "Один на весь звук системы: музыка, видео, Ывакграм", nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Включён", nullptr, "snd.eq.on", 0, nullptr, 0 },
    { R_CHOICE, "Готовые настройки", nullptr, "snd.eq.preset", 1, ITEMS(EQ_PRESETS) },
    { R_DB, "31 Гц", nullptr, "snd.eq.0", 12, nullptr, 0 },
    { R_DB, "62 Гц", nullptr, "snd.eq.1", 12, nullptr, 0 },
    { R_DB, "125 Гц", nullptr, "snd.eq.2", 12, nullptr, 0 },
    { R_DB, "250 Гц", nullptr, "snd.eq.3", 12, nullptr, 0 },
    { R_DB, "500 Гц", nullptr, "snd.eq.4", 12, nullptr, 0 },
    { R_DB, "1 кГц", nullptr, "snd.eq.5", 12, nullptr, 0 },
    { R_DB, "2 кГц", nullptr, "snd.eq.6", 12, nullptr, 0 },
    { R_DB, "4 кГц", nullptr, "snd.eq.7", 12, nullptr, 0 },
    { R_DB, "8 кГц", nullptr, "snd.eq.8", 12, nullptr, 0 },
    { R_DB, "16 кГц", nullptr, "snd.eq.9", 12, nullptr, 0 },
    { R_CARD, "Эффекты", nullptr, nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Моно", "Оба канала одинаковые: удобно с одним наушником", "snd.fx.mono", 0, nullptr, 0 },
    { R_CHOICE, "Ширина стерео", nullptr, "snd.fx.width", 1, ITEMS(FX_WIDTH) },
    { R_PERCENT, "Реверберация", nullptr, "snd.fx.reverb", 0, nullptr, 0 },
    { R_CHOICE, "Помещение", nullptr, "snd.fx.room", 1, ITEMS(FX_ROOM) },
};

const char* const PANEL_MODES[] = { "Сам (Мостех или сенсор)", "Включён", "Выключен" };

const Row TOUCH_ROWS[] = {
    { R_CARD, "Сенсорный экран", "Касание - щелчок, долгое нажатие - правая кнопка, Ctrl+Win+O - экранная клавиатура", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Режим панели", "Клавиатура выезжает сама, когда пальцем касаешься поля ввода", "touch.panel", 0, ITEMS(PANEL_MODES) },
    { R_CARD, "Калибровка", "Если касание попадает не туда: калибровка по четырём точкам или вручную ниже", nullptr, 0, nullptr, 0 },
    { R_LAUNCH, "Калибровка по точкам", "Четыре крестика по углам: оси и сдвиг найдутся сами", "touchcal", 0, nullptr, 0 },
    { R_LAUNCH, "Проверка сенсора", "Что нашлось на USB, видны ли касания, отчёт на флешку", "touchdiag", 0, nullptr, 0 },
    { R_SWITCH, "Поменять оси местами", nullptr, "touch.swap", 0, nullptr, 0 },
    { R_SWITCH, "Отразить слева направо", nullptr, "touch.invX", 0, nullptr, 0 },
    { R_SWITCH, "Отразить сверху вниз", nullptr, "touch.invY", 0, nullptr, 0 },
};

const char* const KB_SWITCH[] = { "Alt+Shift", "Ctrl+Shift", "Alt+Shift и Ctrl+Shift", "Caps Lock", "Правый Ctrl", "Только Win+Пробел" };
const char* const KB_CAPS[] = { "Большие буквы", "Ctrl", "Esc", "Backspace", "Ничего" };
const char* const KB_RALT[] = { "Как принято в раскладке", "Всегда третий знак", "Всегда Alt" };
const char* const KB_DELAY[] = { "Очень быстро", "Быстро", "Обычно", "Не спеша", "Через секунду" };
const char* const KB_RATE[] = { "Не повторять", "10 в секунду", "20 в секунду", "30 в секунду", "50 в секунду", "80 в секунду" };
const Row KEYS_ROWS[] = {
    { R_CARD, "Раскладки", "Переключаются по кругу в этом порядке. Первая включается при входе", nullptr, 0, nullptr, 0 },
    { R_OWN, nullptr, nullptr, "layouts", 0, nullptr, 0 },
    { R_CARD, "Переключение", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Чем переключать", "Win+Пробел и кнопка на панели работают всегда. Большие буквы при выборе Caps Lock включает Shift+Caps Lock", "kb.switch", 0, ITEMS(KB_SWITCH) },
    { R_SWITCH, "Своя раскладка у каждого окна", "Вернулись в окно, вернулась и раскладка", "kb.perWin", 0, nullptr, 0 },
    { R_SWITCH, "Плашка посреди экрана", "Название раскладки, когда она сменилась", "osd.layout", 1, nullptr, 0 },
    { R_CARD, "Клавиши", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Caps Lock", nullptr, "kb.caps", 0, ITEMS(KB_CAPS) },
    { R_CHOICE, "Правый Alt", "Третий знак на клавише: евро, собака в немецкой, буквы в татарской", "kb.ralt", 0, ITEMS(KB_RALT) },
    { R_SWITCH, "Num Lock включён", "Выключенный превращает цифровой блок в стрелки", "kb.num", 1, nullptr, 0 },
    { R_CHOICE, "Повтор начинается", "Когда клавишу держат", "kb.delay", 2, ITEMS(KB_DELAY) },
    { R_CHOICE, "Скорость повтора", "Встроенные клавиатуры ноутбуков быстрее 30 не умеют", "kb.rate", 3, ITEMS(KB_RATE) },
    { R_CARD, "Попробовать", nullptr, nullptr, 0, nullptr, 0 },
    { R_TRY, "Печатайте здесь", nullptr, nullptr, 0, nullptr, 0 },
    { R_LAUNCH, "Проверка клавиш", "Какой код шлёт каждая кнопка", "keydiag", 0, nullptr, 0 },
    { R_LAUNCH, "Экранная клавиатура", nullptr, "osk", 0, nullptr, 0 },
};
const Row HOTKEY_ROWS[] = {
    { R_CARD, "Сочетания клавиш", "Первые пять закреплены за окнами, остальные можно поменять", nullptr, 0, nullptr, 0 },
    { R_LAUNCH, "Изменить сочетания", nullptr, "do:hotkeys", 0, nullptr, 0 },
    { R_OWN, nullptr, nullptr, "hotkeys", 0, nullptr, 0 },
};

struct PageDef { const char* title; const char* icon; const Row* rows; int n; };
const char* const LID_ACTIONS[] = { "Выключить звук", "Ничего не делать", "Выключить компьютер", "Сон" };
const Row BATTERY_ROWS[] = {
    { R_CARD, "Состояние", "График за последние 12 часов, точка раз в минуту", nullptr, 0, nullptr, 0 },
    { R_BATTERY, nullptr, nullptr, nullptr, 0, nullptr, 0 },
    { R_CARD, "Панель задач и предупреждения", nullptr, nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Процент рядом со значком", nullptr, "bat.percent", 1, nullptr, 0 },
    { R_SWITCH, "Предупреждать на 10% и 5%", nullptr, "bat.warn", 1, nullptr, 0 },
    { R_CARD, "Крышка", nullptr, nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Когда крышку закрыли", "Сон пока лёгкий: экран, звук и процессор отдыхают, память не выключается", "lid.action", 0, ITEMS(LID_ACTIONS) },
};

const char* const WINTER_MODES[] = { "Выключена", "С ноября по февраль", "Круглый год" };
const char* const WINTER_LOOKS[] = { "Разные", "Пушистые", "Кристаллы" };
const char* const WINTER_WINDS[] = { "Штиль", "Лёгкий", "Порывы", "Метель" };
const char* const WINTER_DEPTHS[] = { "Тонкий слой", "Сугробы", "По колено" };
const char* const GARLANDS[] = { "Нет", "Сверху экрана", "Вдоль панели", "Вокруг активного окна", "Везде" };
const char* const LED_COLORS[] = { "Разноцветные", "Тёплые", "Ледяные", "Красные с зелёным", "Цвет акцента" };
const char* const LED_SHOWS[] = { "Бегущие огни", "Волна", "Мерцание", "Дыхание", "Радуга", "Горят ровно" };
const char* const WALL_SCENES[] = { "Нет", "Зимний вечер", "Северное сияние" };
const Row WINTER_ROWS[] = {
    { R_CARD, "Зима", "Снег не ложится на текст: он падает за окнами и копится на них сверху", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Зимний режим", nullptr, "winter.mode", 0, ITEMS(WINTER_MODES) },
    { R_CHOICE, "Живые обои", "Окна в домике светятся, дым идёт, сияние переливается", "wall.scene", 0, ITEMS(WALL_SCENES) },
    { R_CARD, "Снег", "Если компьютер не успевает, снежинок само становится меньше", nullptr, 0, nullptr, 0 },
    { R_PERCENT, "Сколько снега", nullptr, "winter.density", 45, nullptr, 0 },
    { R_CHOICE, "Снежинки", nullptr, "winter.look", 0, ITEMS(WINTER_LOOKS) },
    { R_CHOICE, "Ветер", nullptr, "winter.wind", 1, ITEMS(WINTER_WINDS) },
    { R_SWITCH, "Сугробы на окнах", "Потяните окно - снег осыплется. Курсором его можно смести", "winter.drifts", 1, nullptr, 0 },
    { R_CHOICE, "Глубина сугробов", nullptr, "winter.depth", 1, ITEMS(WINTER_DEPTHS) },
    { R_SWITCH, "Снежки", "Win+щелчок бросает снежок в любое место экрана", "winter.balls", 1, nullptr, 0 },
    { R_CARD, "Гирлянда", "Провод сверху качается, если задеть его курсором", nullptr, 0, nullptr, 0 },
    { R_CHOICE, "Где висит", nullptr, "winter.garland", 1, ITEMS(GARLANDS) },
    { R_CHOICE, "Цвет огней", nullptr, "winter.palette", 0, ITEMS(LED_COLORS) },
    { R_CHOICE, "Как горят", nullptr, "winter.led", 0, ITEMS(LED_SHOWS) },
    { R_SWITCH, "Гирлянда слышит музыку", "Мигает и качается в такт, вздрагивает от окон и щелчков", "winter.dance", 1, nullptr, 0 },
    { R_PERCENT, "Скорость огней", nullptr, "winter.ledSpeed", 50, nullptr, 0 },
    { R_CARD, "Сюрпризы", nullptr, nullptr, 0, nullptr, 0 },
    { R_SWITCH, "Иней на экране входа", "Замёрзшее стекло: на нём можно рисовать курсором", "winter.frost", 1, nullptr, 0 },
    { R_SWITCH, "Кот на панели", "Приходит сам раз в несколько минут и оставляет следы", "winter.cat", 1, nullptr, 0 },
    { R_LAUNCH, "Позвать кота", nullptr, "do:cat", 0, nullptr, 0 },
    { R_SWITCH, "Салют в новогоднюю ночь", nullptr, "winter.fire", 1, nullptr, 0 },
    { R_LAUNCH, "Салют сейчас", nullptr, "do:fire", 0, nullptr, 0 },
    { R_SWITCH, "Звуки", nullptr, "winter.sound", 1, nullptr, 0 },
};

const PageDef PAGES[] = {
    { "Анимации", "sparkles", ITEMS(ANIM_ROWS) },
    { "Виджеты", "blocks", ITEMS(WIDGET_ROWS) },
    { "Курсор", "mouse-pointer", ITEMS(CURSOR_ROWS) },
    { "Системные звуки", "music", ITEMS(SOUND_ROWS) },
    { "Блокировка экрана", "lock", ITEMS(LOCK_ROWS) },
    { "Обои и экраны", "image", ITEMS(WALL_ROWS) },
    { "Окна", "layout-grid", ITEMS(WM_ROWS) },
    { "Микшер", "sliders-horizontal", ITEMS(MIX_ROWS) },
    { "Эквалайзер", "audio-lines", ITEMS(EQ_ROWS) },
    { "Сенсорный экран", "mouse-pointer-2", ITEMS(TOUCH_ROWS) },
    { "Батарея", "power", ITEMS(BATTERY_ROWS) },
    { "Зима", "snowflake", ITEMS(WINTER_ROWS) },
    { "Доступность и тишина", "eye", ITEMS(ACCESS_ROWS) },
    { "Вход по SSH", "lock", ITEMS(SSH_ROWS) },
    { "Bluetooth", "bluetooth", ITEMS(BT_ROWS) },
    { "Клавиатура", "keyboard", ITEMS(KEYS_ROWS) },
    { "Сочетания клавиш", "languages", ITEMS(HOTKEY_ROWS) },
};
constexpr int PAGE_N = sizeof(PAGES) / sizeof(PAGES[0]);
static_assert(PAGE_N == EXTRA_PAGES, "EXTRA_PAGES в settings_pages.hpp должен совпадать с таблицей");
constexpr int MAX_ROWS = 26;

struct Preview { const char* label; audio::Event event; };
const Preview PREVIEWS[] = {
    { "Вход", audio::SND_LOGIN }, { "Сообщение", audio::SND_NOTIFY }, { "Готово", audio::SND_DONE },
    { "Внимание", audio::SND_WARN }, { "Флешка", audio::SND_DEVICE_IN }, { "Корзина", audio::SND_TRASH },
    { "Снимок", audio::SND_SHOT }, { "Выход", audio::SND_SHUTDOWN },
    { "Стекло", audio::SND_FX_GLASS }, { "Вода", audio::SND_FX_WATER }, { "Огонь", audio::SND_FX_FIRE }, { "Взрыв", audio::SND_FX_BOOM },
    { "Гимн ЫвакОС", audio::SND_COUNT },     // не событие: открывается в Audias
};
constexpr const char* ANTHEM_PATH = "/usr/share/sounds/Гимн ЫвакОС.opus";
constexpr int PREVIEW_N = sizeof(PREVIEWS) / sizeof(PREVIEWS[0]);

constexpr int CARD_HEAD = 64, CARD_HEAD_HINT = 80, ROW_H = 56, ROW_HINT_H = 70, CARD_GAP = 24, PAD = 24;
constexpr int SWITCH_W = 60, SWITCH_H = 36, CHOICE_W = 260, CHOICE_H = 40, SLIDER_W = 360;
constexpr int PREVIEW_W = 150, PREVIEW_H = 40, PREVIEW_GAP = 12;

Widget* g_widgets[PAGE_N][MAX_ROWS] = {};
Button* g_previews[PREVIEW_N] = {};
Form* g_form = nullptr;

int previewsPerLine(int w) { return imax(1, (w - 2 * PAD + PREVIEW_GAP) / (PREVIEW_W + PREVIEW_GAP)); }

// Сколько места остаётся подписи слева от переключателя или списка. Что не влезло,
// уходит на вторую строку, а не под список.
constexpr int HINT_LINE = 20;
int hintWidth(const Row& r, int w) {
    int taken = r.kind == R_SWITCH ? SWITCH_W : r.kind == R_CHOICE || r.kind == R_LAUNCH || r.kind == R_PICK ? CHOICE_W
              : r.kind == R_SLIDER ? imin(SLIDER_W, w - 220) : r.kind == R_PERCENT || r.kind == R_DB ? imin(SLIDER_W, w - 220) + 64 : 0;
    return imax(80, w - 2 * PAD - (taken ? taken + 16 : 0));
}
int hintExtra(const Row& r, int w) {
    if (!r.hint) return 0;
    int full = textWidth(fonts().small, locale::tr(r.hint)), room = hintWidth(r, w);
    return full > room ? HINT_LINE * (1 + full / imax(1, room * 9 / 10)) - HINT_LINE : 0;
}

int rowHeight(const Row& r, int w) {
    switch (r.kind) {
        case R_CARD: return CARD_GAP + (r.hint ? CARD_HEAD_HINT : CARD_HEAD);
        case R_OWN: return keysWidgetHeight(r.key);
        case R_BATTERY: { acpi::Battery b; acpi::battery(b); return 66 + 12 + 190 + batteryDetailsHeight(b) + PAD; }
        case R_SOUNDS: return ((PREVIEW_N + previewsPerLine(w) - 1) / previewsPerLine(w)) * (PREVIEW_H + PREVIEW_GAP) + PAD;
        default: return r.hint ? ROW_HINT_H + hintExtra(r, w) : ROW_H;
    }
}

// Карточка тянется до следующей карточки: её высоту считаю заранее.
int cardHeight(const PageDef& pg, int at, int w) {
    int h = pg.rows[at].hint ? CARD_HEAD_HINT : CARD_HEAD;
    for (int i = at + 1; i < pg.n && pg.rows[i].kind != R_CARD; ++i) h += rowHeight(pg.rows[i], w);
    return h + 8;
}

int speedSliderValue() { return iclamp(cfgInt("anim.speed", SPEED_DEFAULT), 0, SPEED_STEPS - 1); }

int eqPage() { for (int i = 0; i < PAGE_N; ++i) if (PAGES[i].rows == EQ_ROWS) return i; return -1; }

// Готовые настройки двигают ползунки; ручной ползунок переводит выбор в "Свой".
void eqSync(const char* key) {
    int pg = eqPage();
    if (pg < 0) return;
    bool preset = !strcmp(key, "snd.eq.preset");
    bool band = !strncmp(key, "snd.eq.", 7) && key[7] >= '0' && key[7] <= '9';
    if (preset) {
        int k = iclamp(cfgInt("snd.eq.preset", 1), 0, audio::dsp::PRESETS - 1);
        if (k == 0) return;
        for (int b = 0; b < audio::dsp::BANDS; ++b) setCfgInt(EQ_KEYS[b], audio::dsp::PRESET_DB[k][b] + 12);
        if (!cfgInt("snd.eq.on", 0)) setCfgInt("snd.eq.on", 1);
        for (int i = 0; i < PAGES[pg].n; ++i) {
            const Row& r = PAGES[pg].rows[i];
            if (r.kind == R_DB && g_widgets[pg][i]) static_cast<Slider*>(g_widgets[pg][i])->value = cfgInt(r.key, 12);
            if (r.kind == R_SWITCH && g_widgets[pg][i] && !strcmp(r.key, "snd.eq.on")) static_cast<Switch*>(g_widgets[pg][i])->on = true;
        }
    } else if (band && cfgInt("snd.eq.preset", 1) != 0) {
        setCfgInt("snd.eq.preset", 0);
        for (int i = 0; i < PAGES[pg].n; ++i)
            if (PAGES[pg].rows[i].kind == R_CHOICE && !strcmp(PAGES[pg].rows[i].key, "snd.eq.preset") && g_widgets[pg][i])
                static_cast<Dropdown*>(g_widgets[pg][i])->selected = 0;
    }
}

void changed(const char* key) {
    eqSync(key);
    if (!strcmp(key, "touch.swap") || !strcmp(key, "touch.invX") || !strcmp(key, "touch.invY")) setCfgInt("touch.cal", 0);
    applyLookSettings();
    if (!strcmp(key, "wall.scene")) applyWallScene();
    else if (!strncmp(key, "wall", 4)) wallpaperRedraw();
    if (g_form) g_form->invalidate();
}

Widget* makeRow(Form* f, const Row& r) {
    const char* key = r.key;
    switch (r.kind) {
        case R_SWITCH: {
            Switch* s = f->add(new Switch(cfgInt(key, r.def) != 0));
            s->onChange = [s, key]() { setCfgInt(key, s->on ? 1 : 0); changed(key); };
            return s;
        }
        case R_CHOICE: {
            Dropdown* d = f->add(new Dropdown());
            for (int i = 0; i < r.n; ++i) d->add(r.items[i]);
            d->selected = iclamp(cfgInt(key, r.def), 0, r.n - 1);
            d->onChange = [key](int i) { setCfgInt(key, i); changed(key); };
            return d;
        }
        case R_PERCENT: {
            Slider* s = f->add(new Slider(0, 100, iclamp(cfgInt(key, r.def), 0, 100)));
            s->wheelAlways = false;
            s->onChange = [s, key]() { setCfgInt(key, s->value); changed(key); };
            return s;
        }
        case R_PICK: {
            Button* b = f->add(new Button("Выбрать", BTN_SECONDARY, "image"));
            b->onClick = [key]() {
                fileDialog(g_form, FD_OPEN, "Картинка для экрана входа", "~/Картинки", nullptr, [key](const char* path) {
                    if (!path || !path[0]) return;
                    setCfg(key, path);
                    setCfgInt("lock.bg", 2);
                    changed(key);
                });
            };
            return b;
        }
        case R_LAUNCH: {
            if (!strcmp(key, "do:hotkeys")) {
                Button* b = f->add(new Button("Изменить", BTN_PRIMARY, "pencil"));
                b->onClick = []() { openHotkeyEditor(); };
                return b;
            }
            if (!strncmp(key, "do:", 3)) {
                Button* b = f->add(new Button("Запустить", BTN_SECONDARY, "play"));
                b->onClick = [key]() { winterAction(key + 3); };
                return b;
            }
            bool cal = !strcmp(key, "touchcal");
            Button* b = f->add(new Button(cal ? "Откалибровать" : "Открыть", BTN_PRIMARY, cal ? "mouse-pointer-2" : "search"));
            b->onClick = [key]() { launch(key); };
            return b;
        }
        case R_OWN: return keysWidget(f, key);
        case R_TRY: return f->add(new TextField(r.label));
        case R_DB: {
            Slider* s = f->add(new Slider(0, 2 * audio::dsp::MAX_DB, iclamp(cfgInt(key, r.def), 0, 2 * audio::dsp::MAX_DB)));
            s->wheelAlways = false;
            s->onChange = [s, key]() { setCfgInt(key, s->value); changed(key); };
            return s;
        }
        case R_SLIDER: {
            Slider* s = f->add(new Slider(0, r.n - 1, speedSliderValue()));
            s->wheelAlways = false;
            s->onChange = [s, key]() { setCfgInt(key, s->value); changed(key); };
            return s;
        }
        default:
            return nullptr;
    }
}

void playPreview(audio::Event e) {
    // Проба звучит, даже если события выключены: человек как раз выбирает тему.
    bool was = audio::eventsOn();
    audio::setEventsOn(true);
    audio::play(e);
    audio::setEventsOn(was);
}
}

int extraPageCount() { return PAGE_N; }
const char* extraPageTitle(int page) { return page >= 0 && page < PAGE_N ? PAGES[page].title : ""; }
const char* extraPageIcon(int page) { return page >= 0 && page < PAGE_N ? PAGES[page].icon : "info"; }

void extraPagesBuild(Form* form) {
    g_form = form;
    for (int p = 0; p < PAGE_N; ++p)
        for (int i = 0; i < MAX_ROWS; ++i) g_widgets[p][i] = i < PAGES[p].n ? makeRow(form, PAGES[p].rows[i]) : nullptr;
    for (int i = 0; i < PREVIEW_N; ++i) {
        g_previews[i] = form->add(new Button(PREVIEWS[i].label, BTN_SECONDARY, "play"));
        audio::Event e = PREVIEWS[i].event;
        if (e == audio::SND_COUNT) g_previews[i]->onClick = []() { launch("audias", ANTHEM_PATH); };
        else g_previews[i]->onClick = [e]() { playPreview(e); };
    }
    extraPagesShow(-1);
}

void extraPagesShow(int page) {
    for (int p = 0; p < PAGE_N; ++p)
        for (int i = 0; i < MAX_ROWS; ++i) if (g_widgets[p][i]) g_widgets[p][i]->visible = p == page;
    bool sounds = page >= 0 && page < PAGE_N && PAGES[page].rows == SOUND_ROWS;
    for (Button* b : g_previews) if (b) b->visible = sounds;
}

int extraPageHeight(int page) {
    if (page < 0 || page >= PAGE_N) return 0;
    int h = 0;
    for (int i = 0; i < PAGES[page].n; ++i) h += rowHeight(PAGES[page].rows[i], 600);
    return h + PAD;
}

void extraPagesLayout(int page, int x, int y, int w) {
    if (page < 0 || page >= PAGE_N) return;
    const PageDef& pg = PAGES[page];
    int sliderW = imin(SLIDER_W, w - 220);
    for (int i = 0; i < pg.n; ++i) {
        const Row& r = pg.rows[i];
        int h = rowHeight(r, w);
        if (Widget* wd = g_widgets[page][i]) {
            if (r.kind == R_SWITCH) wd->r = Rect(x + w - PAD - SWITCH_W, y + (h - SWITCH_H) / 2, SWITCH_W, SWITCH_H);
            if (r.kind == R_CHOICE || r.kind == R_LAUNCH || r.kind == R_PICK) wd->r = Rect(x + w - PAD - CHOICE_W, y + (h - CHOICE_H) / 2, CHOICE_W, CHOICE_H);
            if (r.kind == R_OWN) wd->r = Rect(x + PAD, y, w - 2 * PAD, h);
            if (r.kind == R_TRY) wd->r = Rect(x + PAD, y + 6, w - 2 * PAD, 44);
            if (r.kind == R_SLIDER) wd->r = Rect(x + w - PAD - sliderW, y + 4, sliderW, 36);
            if (r.kind == R_PERCENT || r.kind == R_DB) wd->r = Rect(x + w - PAD - 64 - sliderW, y + (h - 36) / 2, sliderW, 36);
        }
        if (r.kind == R_SOUNDS) {
            int perLine = previewsPerLine(w);
            for (int k = 0; k < PREVIEW_N; ++k)
                g_previews[k]->r = Rect(x + PAD + (k % perLine) * (PREVIEW_W + PREVIEW_GAP),
                                        y + (k / perLine) * (PREVIEW_H + PREVIEW_GAP), PREVIEW_W, PREVIEW_H);
        }
        y += h;
    }
}

void extraPagesPaint(Painter& p, int page, int x, int y, int w) {
    if (page < 0 || page >= PAGE_N) return;
    const Theme& t = theme();
    const Fonts& F = fonts();
    const PageDef& pg = PAGES[page];
    int sliderW = imin(SLIDER_W, w - 220);
    for (int i = 0; i < pg.n; ++i) {
        const Row& r = pg.rows[i];
        int h = rowHeight(r, w);
        if (r.kind == R_CARD) {
            Rect c(x, y + CARD_GAP, w, cardHeight(pg, i, w));
            p.fillRound(c.offset(5, 5), RADIUS_S, t.hardShadow);
            p.fillRound(c, RADIUS_S, t.card);
            p.strokeRound(c, RADIUS_S, 2, t.ink);
            p.text(c.x + PAD, c.y + 18, r.label, F.sub, t.text);
            if (r.hint) p.text(c.x + PAD, c.y + 46, r.hint, F.small, t.textDim);
        } else if (r.kind == R_BATTERY) {
            acpi::Battery b;
            if (!acpi::battery(b)) p.text(x + PAD, y + 20, "Батарея не найдена", F.body, t.textDim);
            else {
                int hy = y + 4;
                hy += paintBatteryHeader(p, Rect(x + PAD, hy, w - 2 * PAD, 60), b) + 12;
                paintBatteryGraph(p, Rect(x + PAD, hy, w - 2 * PAD, 180));
                paintBatteryDetails(p, Rect(x + PAD, hy + 190, w - 2 * PAD, 140), b);
            }
        } else if (r.label && r.kind != R_TRY) {
            int ty = r.hint ? y + 12 : y + (h - 22) / 2;
            p.text(x + PAD, ty, r.label, F.body, t.text);
            if (r.hint) p.textWrap(Rect(x + PAD, ty + 26, hintWidth(r, w), HINT_LINE + hintExtra(r, w)), r.hint, F.small, t.textDim, HINT_LINE);
            if (r.kind == R_SLIDER) {
                p.text(x + w - PAD - sliderW, y + 38, "Медленно", F.caption, t.textDim);
                p.textIn(Rect(x + w - PAD - 160, y + 38, 160, 16), "Мгновенно", F.caption, t.textDim, AL_RIGHT);
            }
            if (r.kind == R_PERCENT) {
                char pct[8]; int v = iclamp(cfgInt(r.key, r.def), 0, 100), k = 0;
                if (v >= 100) pct[k++] = '1';
                if (v >= 10) pct[k++] = (char)('0' + v / 10 % 10);
                pct[k++] = (char)('0' + v % 10); pct[k++] = '%'; pct[k] = 0;
                p.textIn(Rect(x + w - PAD - 56, y, 56, h), pct, F.body, t.text, AL_RIGHT | AL_VCENTER);
            }
            if (r.kind == R_DB) {
                char db[12]; int v = iclamp(cfgInt(r.key, r.def), 0, 24) - 12, k = 0;
                if (v > 0) db[k++] = '+';
                if (v < 0) { db[k++] = '-'; v = -v; }
                if (v >= 10) db[k++] = (char)('0' + v / 10);
                db[k++] = (char)('0' + v % 10);
                for (const char* c = " дБ"; *c; ++c) db[k++] = *c;
                db[k] = 0;
                p.textIn(Rect(x + w - PAD - 60, y, 60, h), db, F.body, t.text, AL_RIGHT | AL_VCENTER);
            }
        }
        y += h;
    }
}

// Звук под эффект закрытия: номера closefx::Kind по порядку, 0 - эффекта нет.
void closeFxSound(int kind) {
    static const audio::Event EV[] = { audio::SND_COUNT, audio::SND_FX_GLASS, audio::SND_FX_WATER, audio::SND_FX_FIRE, audio::SND_FX_BOOM };
    if (kind <= 0 || kind >= (int)(sizeof(EV) / sizeof(EV[0])) || !cfgInt("anim.closeFxSnd", 1)) return;
    audio::play(EV[kind]);
}

// Свои слова лежат в домашней папке, у каждого пользователя свои.
constexpr const char* OWN_WORDS = ".slovar.txt";
void applySpelling() {
    ui::spelling::enabled = cfgInt("spell.on", 1) != 0;
    ui::spelling::setSave([](const char* text, int len) { writeAll(homeDir(), OWN_WORDS, text, (u64)len); });
    MutexGuard g(fs::treeLock());
    fs::Node* f = homeDir() ? fs::lookup(OWN_WORDS, homeDir()) : nullptr;
    u64 n = f && !f->isDir ? fs::sizeOf(f) : 0;
    char* b = n && n < 64 * 1024 ? static_cast<char*>(allocBytes(n)) : nullptr;
    if (b && fs::readAt(f, 0, b, n) == (i64)n) ui::spelling::setOwn(b, (int)n);
    else ui::spelling::setOwn("", 0);
    if (b) freeBytes(b);
}
void applyLookSettings() {
    ui::setHighContrast(cfgInt("a11y.contrast", 0) != 0);
    ui::locale::english = cfgInt("ui.en", 0) == 1;
    applySpelling();
    applyKeyboard();
    wm::AnimConfig a;
    a.speed = SPEED_PERCENT[speedSliderValue()];
    a.open = iclamp(cfgInt("anim.open", wm::ANIM_GLIDE), 0, wm::ANIM_NONE);
    a.minimize = iclamp(cfgInt("anim.min", wm::MIN_LAMP), 0, wm::MIN_NONE);
    a.desk = iclamp(cfgInt("anim.desk", wm::DESK_SLIDE), 0, wm::DESK_NONE);
    a.stretch = cfgInt("anim.stretch", 1) != 0;
    a.popupFade = cfgInt("anim.popFade", 1) != 0;
    a.popupSlide = cfgInt("anim.popSlide", 1) != 0;
    a.notifySlide = cfgInt("anim.noteSlide", 1) != 0;
    a.closeFx = iclamp(cfgInt("anim.closeFx", 0), 0, (int)(sizeof(CLOSE_FX) / sizeof(CLOSE_FX[0])) - 1);
    wm::setAnimConfig(a);
    wm::setCloseFxHook(closeFxSound);
    wmpolicy::Params wp;
    wp.gap = WM_GAP_PX[iclamp(cfgInt("wm.gap", 2), 0, 5)];
    wp.masterPermille = WM_MASTER_PERMILLE[iclamp(cfgInt("wm.master", 2), 0, 4)];
    wp.masters = iclamp(cfgInt("wm.masters", 0), 0, 2) + 1;
    wm::setPolicyParams(wp);
    wm::setPolicy((wmpolicy::Kind)iclamp(cfgInt("wm.policy", 0), 0, wmpolicy::KIND_COUNT - 1));
    wm::setCursorStyle(cfgInt("cursor.theme", 0) == 1, CURSOR_PX[iclamp(cfgInt("cursor.size", 0), 0, 3)]);
    applyWinter();
    applyWallScene();
    wm::setCursorTrail(iclamp(cfgInt("cursor.trail", 0), 0, (int)(sizeof(CURSOR_TRAILS) / sizeof(CURSOR_TRAILS[0])) - 1));
    audio::setTheme(cfgInt("snd.theme", audio::THEME_YVAK));
    audio::setEventsOn(cfgInt("snd.events", 1) != 0);
    for (int c = 0; c < 5; ++c) audio::setCategoryVolume(c, cfgInt(CAT_KEYS[c], 100));
    audio::setDucking(cfgInt("snd.duck", 1) != 0);
    hda::setLatencyMs((u32)LATENCY_MS[iclamp(cfgInt("snd.latency", 1), 0, 3)]);
    if (audio::output() != audio::OUT_BT) audio::setOutput(cfgInt("snd.out", 0));
    {
        audio::dsp::Params dp;
        dp.eq = cfgInt("snd.eq.on", 0) != 0;
        for (int b = 0; b < audio::dsp::BANDS; ++b) dp.gainDb[b] = iclamp(cfgInt(EQ_KEYS[b], 12), 0, 24) - 12;
        dp.mono = cfgInt("snd.fx.mono", 0) != 0;
        dp.width = FX_WIDTH_PCT[iclamp(cfgInt("snd.fx.width", 1), 0, 3)];
        dp.reverb = iclamp(cfgInt("snd.fx.reverb", 0), 0, 100);
        dp.room = iclamp(cfgInt("snd.fx.room", 1), 0, 2);
        audio::dsp::Biquad coef[audio::dsp::BANDS];
        audio::dsp::design(dp, coef);
        audio::mixer::setDsp(dp, coef);
    }
    touch::setTransform(cfgInt("touch.swap", 0) != 0, cfgInt("touch.invX", 0) != 0, cfgInt("touch.invY", 0) != 0);
    touch::setCalibration(cfgInt("touch.cal", 0) != 0,
                          (u16)iclamp(cfgInt("touch.cal.x10", 6554), 0, 65535), (u16)iclamp(cfgInt("touch.cal.x90", 58982), 0, 65535),
                          (u16)iclamp(cfgInt("touch.cal.y10", 6554), 0, 65535), (u16)iclamp(cfgInt("touch.cal.y90", 58982), 0, 65535));
}

void autoLockTick() {
    int minutes = LOCK_MINUTES[iclamp(cfgInt("lock.after", 0), 0, 6)];
    if (!minutes || locked() || newyearBusy()) return;
    if (wm::idleMs() < (u64)minutes * 60000) return;
    lockAfterIdle(GRACE_SECONDS[iclamp(cfgInt("lock.grace", 0), 0, 4)] * 1000);
}
}

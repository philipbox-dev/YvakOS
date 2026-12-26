/* ЫвакОС - окно для программ Linux: устройство /dev/yvak/window.
 * Общий заголовок ядра и запускателей (linux/ywpe). Всё в little-endian, без выравнивания
 * сверх естественного.
 *
 * Программа пишет сообщения, каждое начинается с типа (u32):
 *   YW_OPEN  { тип, ширина, высота, флаги }             - завести окно (YW_CHROME - строка адреса)
 *   YW_FRAME { тип, ширина, высота, шаг строки } + кадр - пиксели BGRA (как ARGB8888)
 *   YW_TITLE { тип, длина } + UTF-8                     - заголовок окна
 *   YW_URL   { тип, длина } + UTF-8                     - текущий адрес (для строки адреса)
 *   YW_STATE { тип, флаги YW_ST_*, загрузка 0..1000 }    - назад, вперёд, идёт загрузка
 *   YW_CURSOR { тип, вид YW_CUR_* }                     - указатель мыши над окном
 *   YW_TAB   { тип, сведения, длина } + UTF-8           - вкладка браузера: заголовок и
 *            сведения = номер | всего << 8 | активная << 16 | флаги YW_TAB_* << 24.
 *            Шлётся на каждую вкладку после любой перемены; URL и STATE - об активной.
 *   YW_FULLSCREEN { тип, 1 или 0 }                      - страница просит весь экран или выходит
 *   YW_OPTIONS { тип, x | y << 16, ширина | высота << 16, длина } + пункты - выпадающий
 *            список страницы (<select>) под прямоугольником в точках кадра. Пункт: символ
 *            '@' + флаги YW_OPT_*, UTF-8, перевод строки. Длина 0 - список убрать.
 *            Ответ: YW_EV_OPTION, key - номер пункта или YW_OPT_NONE.
 *   YW_BLANK { тип, 0 }                                 - прежний кадр больше не показывать
 *
 * Страницы самого браузера (yvak://home и другие) программа читает из файла
 * /dev/yvak/page/<страница>?<запрос>: что прочитала, то и страница.
 * Читает события фиксированного размера (struct yw_event), poll - есть ли события.
 */
#ifndef YVAKWIN_H
#define YVAKWIN_H
#include <stdint.h>

enum { YW_OPEN = 1, YW_FRAME = 2, YW_TITLE = 3, YW_URL = 4, YW_STATE = 5, YW_CURSOR = 6, YW_TAB = 7, YW_FULLSCREEN = 8,
       YW_OPTIONS = 9, YW_BLANK = 10 };
enum { YW_OPT_SELECTED = 1, YW_OPT_DISABLED = 2, YW_OPT_GROUP = 4, YW_OPT_CHILD = 8 };
#define YW_OPT_NONE 0xFFFFFFFFu
#define YW_OPT_BYTES 65536
enum { YW_TAB_LOADING = 1 };
enum { YW_TAB_NEW = 1, YW_TAB_SELECT = 2, YW_TAB_CLOSE = 3 };
#define YW_MAX_TABS 16
/* YW_SELFCLOSE: крестик только просит (YW_EV_CLOSE), окно закрывается, когда программа
 * закроет устройство - чтобы были видны её вопросы вроде "сохранить?". */
enum { YW_CHROME = 1, YW_SELFCLOSE = 2 };
/* Как CursorKind рабочего стола. */
enum { YW_CUR_ARROW, YW_CUR_TEXT, YW_CUR_HAND, YW_CUR_EW, YW_CUR_NS, YW_CUR_NWSE, YW_CUR_NESW, YW_CUR_MOVE };
enum { YW_ST_BACK = 1, YW_ST_FORWARD = 2, YW_ST_LOADING = 4 };
enum { YW_TOUCH_DOWN = 1, YW_TOUCH_MOVE = 2, YW_TOUCH_UP = 3 };
enum { YW_ZOOM_BEGIN = 1, YW_ZOOM_UPDATE = 2, YW_ZOOM_IN = 3, YW_ZOOM_OUT = 4, YW_ZOOM_RESET = 5 };

struct yw_open { uint32_t type, width, height, flags; };
struct yw_state { uint32_t type, flags, progress; };
struct yw_frame { uint32_t type, width, height, stride; };
struct yw_title { uint32_t type, len; };
struct yw_cursor { uint32_t type, kind; };
struct yw_tab { uint32_t type, info, len; };
struct yw_fullscreen { uint32_t type, on; };
struct yw_options { uint32_t type, pos, size, len; };

enum {
    YW_EV_MOTION = 1, YW_EV_BUTTON = 2, YW_EV_WHEEL = 3, YW_EV_KEY = 4, YW_EV_RESIZE = 5,
    YW_EV_NAVIGATE = 6, YW_EV_BACK = 7, YW_EV_FORWARD = 8, YW_EV_RELOAD = 9, YW_EV_CLOSE = 10,
    YW_EV_TEXT = 11,    /* кусок текста (адрес): len и text вместо полей x..dy; NAVIGATE - перейти по собранному */
    YW_EV_STOP = 12,
    YW_EV_TOUCH = 13,   /* касание: x, y; key - номер пальца; pressed - YW_TOUCH_* */
    YW_EV_ZOOM = 14,    /* масштаб страницы: key - YW_ZOOM_*; x - множитель к началу щипка, тысячные */
    YW_EV_TAB = 15,     /* вкладки: key - YW_TAB_NEW/SELECT/CLOSE, x - номер вкладки */
    YW_EV_LEAVE_FULLSCREEN = 16,   /* окно вышло из полного экрана само (F11): странице тоже выйти */
    YW_EV_OPTION = 17,  /* выбор в списке YW_OPTIONS: key - номер пункта или YW_OPT_NONE */
};

/* Модификаторы как у libwpe: Ctrl 1, Shift 2, Alt 4, Meta 8; кнопки мыши 1 левая, 2 правая, 3 средняя. */
struct yw_event {
    uint32_t type;
    uint32_t time;      /* мс */
    union {
        struct {
            int32_t x, y;       /* точка в окне; у RESIZE - новый размер */
            uint32_t key;       /* KEY: keysym XKB; BUTTON: номер кнопки */
            uint32_t code;      /* KEY: аппаратный код (scancode + 8) */
            uint32_t mods;
            uint32_t pressed;
            int32_t dx, dy;     /* WHEEL: щелчки колеса, плюс - вверх (dy) и влево (dx) */
        };
        struct {
            uint32_t len;       /* TEXT: сколько байт в text */
            char text[28];
        };
    };
};

#endif

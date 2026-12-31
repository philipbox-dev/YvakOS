// ЫвакОС - API пользовательских программ (кольцо 3). Системные вызовы через int 0x80.
#ifndef YVAKOS_H
#define YVAKOS_H

typedef unsigned long  u64;
typedef unsigned int   u32;
typedef unsigned char  u8;

#define YV_CANVAS_W 640
#define YV_CANVAS_H 400

#define YV_EV_NONE   0
#define YV_EV_KEY    1
#define YV_EV_MOUSE  2
#define YV_EV_CLICK  3   // нажатие: code 0 левая, 2 правая
#define YV_EV_CLOSE  4
#define YV_EV_RESIZE 5   // окно поменяло размер: x, y - ширина и высота
#define YV_EV_KEYUP  6   // клавишу отпустили
#define YV_EV_WHEEL  7   // колесо мыши: x - шаги, плюс от себя
#define YV_EV_MOVE   8   // мышь захвачена (yv_mouse_lock): x, y - на сколько сдвинулась
#define YV_EV_UNLOCK 9   // захват мыши снят: Esc или другое окно
// У событий клавиш в x лежит физическая клавиша: латинская буква в нижнем регистре
// или код стрелки. Она одна при нажатии и отпускании, в любой раскладке и с Shift.
// У событий мыши в code кнопки битами: 1 левая, 2 правая.

#define YV_KEY_LEFT  0xE000
#define YV_KEY_RIGHT 0xE001
#define YV_KEY_UP    0xE002
#define YV_KEY_DOWN  0xE003

typedef struct { int type; unsigned code; int x; int y; } yv_event;

#ifdef YV_HOST      // проверка на обычном компьютере: вызовы подменяет тест
long yv_syscall(long n, long a, long b, long c, long d, long e);
#else
static inline long yv_syscall(long n, long a, long b, long c, long d, long e) {
    long ret;
    register long r10 asm("r10") = d;
    register long r8  asm("r8")  = e;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8)
                 : "rcx", "r11", "memory");
    return ret;
}
#endif

static inline void yv_exit(void)                  { yv_syscall(0, 0, 0, 0, 0, 0); }
static inline void yv_print(const char* s, u64 n) { yv_syscall(1, (long)s, (long)n, 0, 0, 0); }
static inline long yv_getpid(void)                { return yv_syscall(2, 0, 0, 0, 0, 0); }

static inline void yv_clear(u32 color)            { yv_syscall(11, color, 0, 0, 0, 0); }
static inline void yv_rect(int x, int y, int w, int h, u32 color) { yv_syscall(12, x, y, w, h, color); }
static inline void yv_text(int x, int y, const char* s, u32 color){ yv_syscall(13, x, y, (long)s, color, 0); }
static inline void yv_pixel(int x, int y, u32 color){ yv_syscall(14, x, y, color, 0, 0); }
static inline void yv_flush(void)                 { yv_syscall(15, 0, 0, 0, 0, 0); }
// Кадр целиком одним вызовом: w*h точек 0xRRGGBB в позицию (x, y) холста.
static inline long yv_blit(const u32* px, int w, int h, int x, int y) { return yv_syscall(19, (long)px, w, h, x, y); }
// Свой размер холста (до 3840x2160), заголовок окна, размер окна (ширина << 32 | высота).
static inline long yv_canvas(int w, int h)        { return yv_syscall(16, w, h, 0, 0, 0); }
static inline void yv_title(const char* s)        { u64 n = 0; while (s[n]) ++n; yv_syscall(17, (long)s, (long)n, 0, 0, 0); }
static inline u64  yv_window_size(void)           { return (u64)yv_syscall(18, 0, 0, 0, 0, 0); }

static inline int  yv_poll(yv_event* e)           { return (int)yv_syscall(20, (long)e, 0, 0, 0, 0); }
static inline void yv_wait(void)                  { yv_syscall(21, 0, 0, 0, 0, 0); }
// Время: миллисекунды с загрузки и сон (не дольше минуты за раз).
static inline u64  yv_ticks_ms(void)              { return (u64)yv_syscall(22, 0, 0, 0, 0, 0); }
static inline void yv_sleep_ms(u32 ms)            { yv_syscall(23, ms, 0, 0, 0, 0); }

#define YV_KEY_ENTER 10
#define YV_KEY_BKSP  8
#define YV_KEY_SPACE 32
#define YV_KEY_TAB   9

// WASD в любой раскладке и стрелки (коды стрелок ниже, YV_KEY_LEFT и соседи).
static inline int yv_up(unsigned c)    { return c=='w'||c=='W'||c==0x446||c==0x426||c==0xE002; }
static inline int yv_down(unsigned c)  { return c=='s'||c=='S'||c==0x44B||c==0x42B||c==0xE003; }
static inline int yv_left(unsigned c)  { return c=='a'||c=='A'||c==0x444||c==0x424||c==0xE000; }
static inline int yv_right(unsigned c) { return c=='d'||c=='D'||c==0x432||c==0x412||c==0xE001; }
// Заново: R, К (та же клавиша в русской раскладке), Enter.
static inline int yv_restart(unsigned c) { return c=='r'||c=='R'||c==0x43A||c==0x41A||c==10; }

static inline long yv_fs_write(const char* name, const void* data, u64 len) {
    u64 n = 0; while (name[n]) ++n;
    return yv_syscall(30, (long)name, (long)n, (long)data, (long)len, 0);
}
static inline long yv_fs_read(const char* name, void* buf, u64 cap) {
    u64 n = 0; while (name[n]) ++n;
    return yv_syscall(31, (long)name, (long)n, (long)buf, (long)cap, 0);
}

static inline void yv_utoa(unsigned v, char* out) {
    char t[12]; int i = 0;
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    while (v) { t[i++] = '0' + (v % 10); v /= 10; }
    int j = 0;
    while (i) out[j++] = t[--i];
    out[j] = 0;
}

// Текст шрифтом стола (Inter). Стиль: размер | насыщенность << 16 | YV_MONO.
// yv_text - 15 точек средней насыщенности в строке высотой 21 точка.
#define YV_CHAR_W 9             // средняя ширина буквы, для грубой раскладки
#define YV_CHAR_H 21
#define YV_W_REGULAR (4u << 16)
#define YV_W_MEDIUM  (5u << 16)
#define YV_W_BOLD    (7u << 16)
#define YV_MONO      (1u << 24)
#define YV_STYLE(size, weight) ((u32)(size) | (weight))
static inline int yv_text_width_ex(const char* s, u32 style) { return (int)yv_syscall(36, (long)s, (long)style, 0, 0, 0); }
static inline int yv_text_width(const char* s) { return yv_text_width_ex(s, 0); }
// Вернёт x сразу за текстом. y - верх строки.
static inline int yv_text_ex(int x, int y, const char* s, u32 color, u32 style) { return (int)yv_syscall(37, x, y, (long)s, color, (long)style); }
static inline void yv_text_center(int cx, int y, const char* s, u32 color) { yv_text(cx - yv_text_width(s) / 2, y, s, color); }
// Надпись и число за ней: "Счёт: 120", число начинается сразу после надписи.
static inline int yv_label_num(int x, int y, const char* label, unsigned v, u32 lc, u32 vc) {
    char num[12];
    yv_text(x, y, label, lc);
    x += yv_text_width(label) + YV_CHAR_W / 2;
    yv_utoa(v, num);
    yv_text(x, y, num, vc);
    return x + yv_text_width(num);
}
// Рекорд в файле: вернёт лучший результат и сохранит новый, если он больше.
static inline unsigned yv_best(const char* file, unsigned score) {
    unsigned best = 0;
    if (yv_fs_read(file, &best, sizeof best) != (long)sizeof best) best = 0;
    if (score > best) { best = score; yv_fs_write(file, &best, sizeof best); }
    return best;
}

// Рекорд для цикла игры: файл читается один раз, пишется в момент проигрыша.
typedef struct { unsigned best; int loaded, wasOver; } yv_record;
static inline unsigned yv_record_tick(yv_record* r, const char* file, int over, unsigned score) {
    if (!r->loaded) { r->best = yv_best(file, 0); r->loaded = 1; }
    if (over && !r->wasOver) r->best = yv_best(file, score);
    r->wasOver = over;
    return score > r->best ? score : r->best;
}

// ---- Система: время, случайные числа, тема, стол, файлы ----
typedef struct { int year, month, day, hour, minute, second, weekday; } yv_time;
// Цвета текущей темы стола (0xRRGGBB): программа выглядит как остальные окна.
typedef struct { u32 dark, accent, on_accent, window, card, text, text_dim, border, danger, success, warning; } yv_theme_info;
typedef struct { u64 mem_total, mem_free, uptime_ms; u32 cpus, screen_w, screen_h, reserved; char version[64]; } yv_sysinfo;

// Местное время; вернёт секунды с 1970 года.
static inline u64  yv_now(yv_time* t)              { return (u64)yv_syscall(24, (long)t, 0, 0, 0, 0); }
static inline long yv_random(void* buf, u64 n)     { return yv_syscall(25, (long)buf, (long)n, 0, 0, 0); }
static inline u32  yv_random32(void)               { u32 v = 0; yv_random(&v, sizeof v); return v; }
static inline long yv_theme(yv_theme_info* t)      { return yv_syscall(26, (long)t, 0, 0, 0, 0); }
// Уведомление в углу экрана.
static inline long yv_notify(const char* title, const char* text) { return yv_syscall(27, (long)title, (long)text, 0, 0, 0); }
// Открыть приложение стола по имени ("notes", "browser", "files"...) с аргументом или 0.
static inline long yv_launch(const char* app, const char* arg)     { return yv_syscall(28, (long)app, (long)arg, 0, 0, 0); }
// Буфер обмена: положить текст и взять (вернёт длину, строка с нулём на конце).
static inline long yv_clip_set(const char* s, u64 n)  { return yv_syscall(29, (long)s, (long)n, 0, 0, 0); }
static inline long yv_clip_get(char* buf, u64 cap)    { return yv_syscall(33, (long)buf, (long)cap, 0, 0, 0); }
// Файлы программ в корне: имена через перевод строки, вернёт их число.
static inline long yv_fs_list(char* buf, u64 cap)     { return yv_syscall(32, (long)buf, (long)cap, 0, 0, 0); }
static inline long yv_sysinfo_get(yv_sysinfo* s)      { return yv_syscall(34, (long)s, 0, 0, 0, 0); }
// Ещё памяти (нули), до 64 МБ за всю жизнь программы. 0 - не дали.
static inline void* yv_grow(u64 bytes)                { return (void*)yv_syscall(35, (long)bytes, 0, 0, 0, 0); }

// ---- Потоки ----
// Помощник считает на свободном ядре в той же памяти. Из вызовов ему доступны только
// yv_wait_on, yv_wake, yv_sleep_ms, yv_ticks_ms и yv_exit (закончить поток): окно, файлы
// и события ведёт главный поток. До 15 помощников, вернёт номер или -1.
static inline int  yv_thread(void (*fn)(void*), void* arg) { return (int)yv_syscall(41, (long)fn, (long)arg, 0, 0, 0); }
// Уснуть, если в *p всё ещё лежит value, пока другой поток не вызовет yv_wake(p) или не
// пройдёт ms миллисекунд. Просыпается и просто так: условие проверяют заново.
static inline long yv_wait_on(const u32* p, u32 value, u32 ms) { return yv_syscall(42, (long)p, value, ms, 0, 0); }
static inline long yv_wake(const u32* p, int n)       { return yv_syscall(43, (long)p, n, 0, 0, 0); }
// Захватить мышь (1) или отпустить (0): указатель прячется, вместо места приходят сдвиги
// YV_EV_MOVE. Esc и переход в другое окно снимают захват сами.
static inline long yv_mouse_lock(int on)              { return yv_syscall(44, on, 0, 0, 0, 0); }

#endif

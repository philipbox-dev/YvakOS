// ЫвакОС - API пользовательских программ (кольцо 3). Системные вызовы через int 0x80.
#ifndef YVAKOS_H
#define YVAKOS_H

typedef unsigned long  u64;
typedef unsigned int   u32;
typedef unsigned char  u8;

// Размер холста окна программы.
#define YV_CANVAS_W 640
#define YV_CANVAS_H 400

// Типы событий.
#define YV_EV_NONE   0
#define YV_EV_KEY    1   // code = кодовая точка Unicode
#define YV_EV_MOUSE  2   // x,y = позиция в холсте
#define YV_EV_CLICK  3   // x,y = позиция, нажата левая кнопка
#define YV_EV_CLOSE  4   // окно закрывают

typedef struct { int type; unsigned code; int x; int y; } yv_event;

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

// Базовые.
static inline void yv_exit(void)                  { yv_syscall(0, 0, 0, 0, 0, 0); }
static inline void yv_print(const char* s, u64 n) { yv_syscall(1, (long)s, (long)n, 0, 0, 0); }
static inline long yv_getpid(void)                { return yv_syscall(2, 0, 0, 0, 0, 0); }

// Графика (рисование в холст окна).
static inline void yv_clear(u32 color)            { yv_syscall(11, color, 0, 0, 0, 0); }
static inline void yv_rect(int x, int y, int w, int h, u32 color) { yv_syscall(12, x, y, w, h, color); }
static inline void yv_text(int x, int y, const char* s, u32 color){ yv_syscall(13, x, y, (long)s, color, 0); }
static inline void yv_pixel(int x, int y, u32 color){ yv_syscall(14, x, y, color, 0, 0); }
static inline void yv_flush(void)                 { yv_syscall(15, 0, 0, 0, 0, 0); }

// События и ожидание.
// Для YV_EV_MOUSE поле code = 1, если зажата левая кнопка (для рисования).
static inline int  yv_poll(yv_event* e)           { return (int)yv_syscall(20, (long)e, 0, 0, 0, 0); }
static inline void yv_wait(void)                  { yv_syscall(21, 0, 0, 0, 0, 0); }

// Коды спец-клавиш (приходят как code в событии YV_EV_KEY).
#define YV_KEY_ENTER 10
#define YV_KEY_BKSP  8
#define YV_KEY_SPACE 32
#define YV_KEY_TAB   9

// Направления WASD - принимаем латиницу И кириллицу (та же физ. клавиша при любой раскладке).
static inline int yv_up(unsigned c)    { return c=='w'||c=='W'||c==0x446||c==0x426; }
static inline int yv_down(unsigned c)  { return c=='s'||c=='S'||c==0x44B||c==0x42B; }
static inline int yv_left(unsigned c)  { return c=='a'||c=='A'||c==0x444||c==0x424; }
static inline int yv_right(unsigned c) { return c=='d'||c=='D'||c==0x432||c==0x412; }

// Файлы: сохранить/прочитать файл в корне ФС. Возвращают число байт или -1.
static inline long yv_fs_write(const char* name, const void* data, u64 len) {
    u64 n = 0; while (name[n]) ++n;
    return yv_syscall(30, (long)name, (long)n, (long)data, (long)len, 0);
}
static inline long yv_fs_read(const char* name, void* buf, u64 cap) {
    u64 n = 0; while (name[n]) ++n;
    return yv_syscall(31, (long)name, (long)n, (long)buf, (long)cap, 0);
}

// Беззнаковое число -> строка.
static inline void yv_utoa(unsigned v, char* out) {
    char t[12]; int i = 0;
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    while (v) { t[i++] = '0' + (v % 10); v /= 10; }
    int j = 0;
    while (i) out[j++] = t[--i];
    out[j] = 0;
}

#endif

// ЫвакОС: модуль yvak для MicroPython - окно с холстом, рисование и события.
// Рисование идёт в задний буфер, на экран кадр попадает по yvak.show().
// Сами окна, шрифты и очередь событий живут в ядре (kernel/src/lang/python.cpp).
#include "py/runtime.h"
#include "py/obj.h"
#include "py/objstr.h"

extern int  yvak_py_win_open(int w, int h, const char *title);
extern void yvak_py_win_clear(unsigned c);
extern void yvak_py_win_rect(int x, int y, int w, int h, unsigned c);
extern void yvak_py_win_pixel(int x, int y, unsigned c);
extern void yvak_py_win_line(int x0, int y0, int x1, int y1, unsigned c);
extern void yvak_py_win_circle(int x, int y, int r, unsigned c, int fill);
extern void yvak_py_win_text(int x, int y, const char *s, unsigned c, int size);
extern int  yvak_py_win_show(void);
extern int  yvak_py_win_poll(int *kind, int *a, int *b);
extern void yvak_py_win_size(int *w, int *h);
extern int  yvak_py_win_mouse(int *x, int *y);
extern void yvak_py_notify(const char *title, const char *text);

static unsigned color_of(mp_obj_t o) {
    if (mp_obj_is_type(o, &mp_type_tuple) || mp_obj_is_type(o, &mp_type_list)) {
        size_t n; mp_obj_t *it;
        mp_obj_get_array(o, &n, &it);
        if (n < 3) mp_raise_ValueError(MP_ERROR_TEXT("цвет: нужно (r, g, b)"));
        unsigned r = mp_obj_get_int(it[0]) & 255, g = mp_obj_get_int(it[1]) & 255, b = mp_obj_get_int(it[2]) & 255;
        return (r << 16) | (g << 8) | b;
    }
    return (unsigned)mp_obj_get_int_truncated(o) & 0xFFFFFF;
}

static mp_obj_t yv_window(size_t n_args, const mp_obj_t *pos, mp_map_t *kw) {
    enum { ARG_w, ARG_h, ARG_title };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_w, MP_ARG_INT, {.u_int = 640} },
        { MP_QSTR_h, MP_ARG_INT, {.u_int = 480} },
        { MP_QSTR_title, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, a);
    const char *t = a[ARG_title].u_obj == mp_const_none ? "Python" : mp_obj_str_get_str(a[ARG_title].u_obj);
    if (!yvak_py_win_open(a[ARG_w].u_int, a[ARG_h].u_int, t)) mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("окно не открылось"));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(yv_window_obj, 0, yv_window);

static mp_obj_t yv_clear(size_t n, const mp_obj_t *a) {
    yvak_py_win_clear(n ? color_of(a[0]) : 0x101828);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_clear_obj, 0, 1, yv_clear);

static mp_obj_t yv_rect(size_t n, const mp_obj_t *a) {
    yvak_py_win_rect(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_get_int(a[2]), mp_obj_get_int(a[3]), color_of(a[4]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_rect_obj, 5, 5, yv_rect);

static mp_obj_t yv_pixel(mp_obj_t x, mp_obj_t y, mp_obj_t c) {
    yvak_py_win_pixel(mp_obj_get_int(x), mp_obj_get_int(y), color_of(c));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(yv_pixel_obj, yv_pixel);

static mp_obj_t yv_line(size_t n, const mp_obj_t *a) {
    yvak_py_win_line(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_get_int(a[2]), mp_obj_get_int(a[3]), color_of(a[4]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_line_obj, 5, 5, yv_line);

static mp_obj_t yv_circle(size_t n, const mp_obj_t *a) {
    int fill = n > 4 ? mp_obj_is_true(a[4]) : 1;
    yvak_py_win_circle(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_get_int(a[2]), color_of(a[3]), fill);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_circle_obj, 4, 5, yv_circle);

static mp_obj_t yv_text(size_t n, const mp_obj_t *a) {
    unsigned c = n > 3 ? color_of(a[3]) : 0xEDE6D6;
    int size = n > 4 ? mp_obj_get_int(a[4]) : 0;
    mp_obj_t s = mp_obj_is_str(a[2]) ? a[2] : mp_obj_str_make_new(&mp_type_str, 1, 0, &a[2]);
    yvak_py_win_text(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_str_get_str(s), c, size);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_text_obj, 3, 5, yv_text);

static mp_obj_t yv_show(void) {
    // Окно закрыли: программу останавливаем, как в YScript.
    if (!yvak_py_win_show()) mp_raise_type(&mp_type_SystemExit);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(yv_show_obj, yv_show);

static const qstr kind_names[] = { MP_QSTR_, MP_QSTR_key, MP_QSTR_move, MP_QSTR_click, MP_QSTR_close, MP_QSTR_up };

static mp_obj_t yv_event(void) {
    int k, a, b;
    if (!yvak_py_win_poll(&k, &a, &b)) return mp_const_none;
    if (k < 1 || k > 5) k = 0;
    mp_obj_t t[3] = { MP_OBJ_NEW_QSTR(kind_names[k]), mp_obj_new_int(a), mp_obj_new_int(b) };
    return mp_obj_new_tuple(3, t);
}
static MP_DEFINE_CONST_FUN_OBJ_0(yv_event_obj, yv_event);

static mp_obj_t yv_size(void) {
    int w, h;
    yvak_py_win_size(&w, &h);
    mp_obj_t t[2] = { mp_obj_new_int(w), mp_obj_new_int(h) };
    return mp_obj_new_tuple(2, t);
}
static MP_DEFINE_CONST_FUN_OBJ_0(yv_size_obj, yv_size);

static mp_obj_t yv_mouse(void) {
    int x, y;
    int b = yvak_py_win_mouse(&x, &y);
    mp_obj_t t[3] = { mp_obj_new_int(x), mp_obj_new_int(y), mp_obj_new_bool(b) };
    return mp_obj_new_tuple(3, t);
}
static MP_DEFINE_CONST_FUN_OBJ_0(yv_mouse_obj, yv_mouse);

static mp_obj_t yv_rgb(mp_obj_t r, mp_obj_t g, mp_obj_t b) {
    return mp_obj_new_int(((mp_obj_get_int(r) & 255) << 16) | ((mp_obj_get_int(g) & 255) << 8) | (mp_obj_get_int(b) & 255));
}
static MP_DEFINE_CONST_FUN_OBJ_3(yv_rgb_obj, yv_rgb);

static mp_obj_t yv_notify(mp_obj_t title, mp_obj_t text) {
    yvak_py_notify(mp_obj_str_get_str(title), mp_obj_str_get_str(text));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(yv_notify_obj, yv_notify);

static const mp_rom_map_elem_t yvak_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_yvak) },
    { MP_ROM_QSTR(MP_QSTR_window), MP_ROM_PTR(&yv_window_obj) },
    { MP_ROM_QSTR(MP_QSTR_clear), MP_ROM_PTR(&yv_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_rect), MP_ROM_PTR(&yv_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_pixel), MP_ROM_PTR(&yv_pixel_obj) },
    { MP_ROM_QSTR(MP_QSTR_line), MP_ROM_PTR(&yv_line_obj) },
    { MP_ROM_QSTR(MP_QSTR_circle), MP_ROM_PTR(&yv_circle_obj) },
    { MP_ROM_QSTR(MP_QSTR_text), MP_ROM_PTR(&yv_text_obj) },
    { MP_ROM_QSTR(MP_QSTR_show), MP_ROM_PTR(&yv_show_obj) },
    { MP_ROM_QSTR(MP_QSTR_event), MP_ROM_PTR(&yv_event_obj) },
    { MP_ROM_QSTR(MP_QSTR_size), MP_ROM_PTR(&yv_size_obj) },
    { MP_ROM_QSTR(MP_QSTR_mouse), MP_ROM_PTR(&yv_mouse_obj) },
    { MP_ROM_QSTR(MP_QSTR_rgb), MP_ROM_PTR(&yv_rgb_obj) },
    { MP_ROM_QSTR(MP_QSTR_notify), MP_ROM_PTR(&yv_notify_obj) },
    // Коды клавиш в событии ("key", код, символ): у букв код = символ.
    { MP_ROM_QSTR(MP_QSTR_LEFT), MP_ROM_INT(0xE000) },
    { MP_ROM_QSTR(MP_QSTR_RIGHT), MP_ROM_INT(0xE001) },
    { MP_ROM_QSTR(MP_QSTR_UP), MP_ROM_INT(0xE002) },
    { MP_ROM_QSTR(MP_QSTR_DOWN), MP_ROM_INT(0xE003) },
    { MP_ROM_QSTR(MP_QSTR_HOME), MP_ROM_INT(0xE004) },
    { MP_ROM_QSTR(MP_QSTR_END), MP_ROM_INT(0xE005) },
    { MP_ROM_QSTR(MP_QSTR_DELETE), MP_ROM_INT(0xE006) },
    { MP_ROM_QSTR(MP_QSTR_PGUP), MP_ROM_INT(0xE007) },
    { MP_ROM_QSTR(MP_QSTR_PGDN), MP_ROM_INT(0xE008) },
};
static MP_DEFINE_CONST_DICT(yvak_globals, yvak_globals_table);

const mp_obj_module_t mp_module_yvak = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&yvak_globals,
};
MP_REGISTER_MODULE(MP_QSTR_yvak, mp_module_yvak);

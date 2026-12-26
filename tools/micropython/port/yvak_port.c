// ЫвакОС: порт MicroPython - HAL, сборка мусора, импорт из папки проекта, запуск.
// Сторона ядра (потоки, окна, файлы) в kernel/src/lang/python.cpp, здесь только C.
#include <string.h>
#include "py/builtin.h"
#include "py/compile.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/objexcept.h"
#include "py/persistentcode.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "py/cstack.h"
#include "shared/runtime/gchelper.h"
#include "shared/readline/readline.h"

// --- со стороны ядра ---
extern void yvak_py_out(const char *s, size_t n);
extern int  yvak_py_getchar(void);                 // -1: ввода не будет (остановили)
extern void yvak_py_sleep_ms(unsigned ms);
extern unsigned long long yvak_py_ticks_us(void);
extern long long yvak_py_unix_time(void);
extern int  yvak_py_file_kind(const char *path);   // 0 нет, 1 файл, 2 папка
extern char *yvak_py_file_load(const char *path, size_t *len);   // malloc, освобождает вызвавший
extern void yvak_py_file_free(char *p);
extern int  yvak_py_file_save(const char *path, const void *data, size_t len);
extern void yvak_py_fatal(const char *why);

// --- HAL ---
void mp_hal_stdout_tx_strn_cooked(const char *str, size_t len) { yvak_py_out(str, len); }
mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len) { yvak_py_out(str, len); return len; }
void mp_hal_stdout_tx_str(const char *str) { yvak_py_out(str, strlen(str)); }
int mp_hal_stdin_rx_chr(void) {
    int c = yvak_py_getchar();
    if (c < 0) { mp_handle_pending(true); return CHAR_CTRL_D; }
    return c;
}
uintptr_t mp_hal_stdio_poll(uintptr_t f) { (void)f; return 0; }

void mp_hal_delay_ms(mp_uint_t ms) {
    // Спим кусками: Стоп должен прерывать и долгий time.sleep.
    while (ms) {
        unsigned step = ms > 20 ? 20 : (unsigned)ms;
        yvak_py_sleep_ms(step);
        ms -= step;
        mp_handle_pending(true);
    }
}
void mp_hal_delay_us(mp_uint_t us) { mp_hal_delay_ms((us + 999) / 1000); }
mp_uint_t mp_hal_ticks_ms(void) { return (mp_uint_t)(yvak_py_ticks_us() / 1000); }
mp_uint_t mp_hal_ticks_us(void) { return (mp_uint_t)yvak_py_ticks_us(); }
mp_uint_t mp_hal_ticks_cpu(void) { return (mp_uint_t)yvak_py_ticks_us(); }
uint64_t mp_hal_time_ns(void) { return (uint64_t)yvak_py_unix_time() * 1000000000ull + (yvak_py_ticks_us() % 1000000ull) * 1000ull; }

// --- сборка мусора: регистры и стек потока Python ---
void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

void nlr_jump_fail(void *val) {
    (void)val;
    yvak_py_fatal("MicroPython: исключение вне обработчика");
    for (;;) {}
}

#ifndef NDEBUG
void __assert_func(const char *file, int line, const char *func, const char *expr) {
    (void)file; (void)line; (void)func; (void)expr;
    yvak_py_fatal("MicroPython: assert");
    for (;;) {}
}
#endif

// --- импорт: файлы .py рядом с программой (путь собирает ядро) ---
mp_import_stat_t mp_import_stat(const char *path) {
    int k = yvak_py_file_kind(path);
    return k == 2 ? MP_IMPORT_STAT_DIR : k == 1 ? MP_IMPORT_STAT_FILE : MP_IMPORT_STAT_NO_EXIST;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    size_t len = 0;
    char *data = yvak_py_file_load(qstr_str(filename), &len);
    if (!data) mp_raise_OSError(MP_ENOENT);
    // Лексер читает из памяти, которую держит сборщик мусора: копируем и отпускаем.
    char *copy = m_new(char, len + 1);
    memcpy(copy, data, len);
    copy[len] = 0;
    yvak_py_file_free(data);
    return mp_lexer_new_from_str_len(filename, copy, len, len + 1);
}

// --- open(): чтение и запись целого файла ---
typedef struct {
    mp_obj_base_t base;
    char path[MICROPY_ALLOC_PATH_MAX];
    vstr_t buf;
    size_t pos;
    int writing;
    int closed;
} yv_file_t;

static const mp_obj_type_t yv_file_type;

static void yv_file_flush(yv_file_t *f) {
    if (f->writing && !f->closed && !yvak_py_file_save(f->path, f->buf.buf, f->buf.len))
        mp_raise_OSError(MP_EIO);
}

static mp_obj_t yv_file_read(size_t n, const mp_obj_t *a) {
    yv_file_t *f = MP_OBJ_TO_PTR(a[0]);
    if (f->closed) mp_raise_ValueError(MP_ERROR_TEXT("файл закрыт"));
    size_t left = f->buf.len - f->pos;
    mp_int_t want = n > 1 ? mp_obj_get_int(a[1]) : -1;
    size_t take = (want < 0 || (size_t)want > left) ? left : (size_t)want;
    mp_obj_t s = mp_obj_new_str(f->buf.buf + f->pos, take);
    f->pos += take;
    return s;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_file_read_obj, 1, 2, yv_file_read);

static mp_obj_t yv_file_readline(mp_obj_t self) {
    yv_file_t *f = MP_OBJ_TO_PTR(self);
    size_t s = f->pos, e = s;
    while (e < f->buf.len && f->buf.buf[e] != '\n') ++e;
    if (e < f->buf.len) ++e;
    f->pos = e;
    return mp_obj_new_str(f->buf.buf + s, e - s);
}
static MP_DEFINE_CONST_FUN_OBJ_1(yv_file_readline_obj, yv_file_readline);

static mp_obj_t yv_file_readlines(mp_obj_t self) {
    mp_obj_t lst = mp_obj_new_list(0, NULL);
    for (;;) {
        mp_obj_t l = yv_file_readline(self);
        if (!mp_obj_is_true(l)) break;
        mp_obj_list_append(lst, l);
    }
    return lst;
}
static MP_DEFINE_CONST_FUN_OBJ_1(yv_file_readlines_obj, yv_file_readlines);

static mp_obj_t yv_file_write(mp_obj_t self, mp_obj_t data) {
    yv_file_t *f = MP_OBJ_TO_PTR(self);
    if (f->closed || !f->writing) mp_raise_OSError(MP_EBADF);
    size_t l;
    const char *s = mp_obj_str_get_data(data, &l);
    vstr_add_strn(&f->buf, s, l);
    return mp_obj_new_int(l);
}
static MP_DEFINE_CONST_FUN_OBJ_2(yv_file_write_obj, yv_file_write);

static mp_obj_t yv_file_close(mp_obj_t self) {
    yv_file_t *f = MP_OBJ_TO_PTR(self);
    if (!f->closed) { yv_file_flush(f); f->closed = 1; }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(yv_file_close_obj, yv_file_close);

static mp_obj_t yv_file_exit(size_t n, const mp_obj_t *a) { (void)n; return yv_file_close(a[0]); }
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(yv_file_exit_obj, 4, 4, yv_file_exit);

static mp_obj_t yv_file_iternext(mp_obj_t self) {
    mp_obj_t l = yv_file_readline(self);
    return mp_obj_is_true(l) ? l : MP_OBJ_STOP_ITERATION;
}

static const mp_rom_map_elem_t yv_file_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&yv_file_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_readline), MP_ROM_PTR(&yv_file_readline_obj) },
    { MP_ROM_QSTR(MP_QSTR_readlines), MP_ROM_PTR(&yv_file_readlines_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&yv_file_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_close), MP_ROM_PTR(&yv_file_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___enter__), MP_ROM_PTR(&mp_identity_obj) },
    { MP_ROM_QSTR(MP_QSTR___exit__), MP_ROM_PTR(&yv_file_exit_obj) },
};
static MP_DEFINE_CONST_DICT(yv_file_locals, yv_file_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    yv_file_type, MP_QSTR_TextIOWrapper, MP_TYPE_FLAG_ITER_IS_ITERNEXT,
    iter, yv_file_iternext,
    locals_dict, &yv_file_locals
    );

static mp_obj_t yv_open(size_t n, const mp_obj_t *a, mp_map_t *kw) {
    (void)kw;
    const char *path = mp_obj_str_get_str(a[0]);
    const char *mode = n > 1 ? mp_obj_str_get_str(a[1]) : "r";
    if (strlen(path) >= MICROPY_ALLOC_PATH_MAX) mp_raise_OSError(MP_EINVAL);
    yv_file_t *f = mp_obj_malloc(yv_file_t, &yv_file_type);
    strcpy(f->path, path);
    f->pos = 0; f->closed = 0;
    f->writing = strchr(mode, 'w') || strchr(mode, 'a');
    vstr_init(&f->buf, 64);
    if (!strchr(mode, 'w')) {
        size_t len = 0;
        char *data = yvak_py_file_load(path, &len);
        if (!data && !strchr(mode, 'a')) mp_raise_OSError(MP_ENOENT);
        if (data) { vstr_add_strn(&f->buf, data, len); yvak_py_file_free(data); }
        if (strchr(mode, 'a')) f->pos = f->buf.len;
    }
    return MP_OBJ_FROM_PTR(f);
}
MP_DEFINE_CONST_FUN_OBJ_KW(mp_builtin_open_obj, 1, yv_open);

// --- запуск ---
static mp_obj_t g_exc = MP_OBJ_NULL;

// Строка с ошибкой в формате ЫвакIDE: "строка N: Тип: сообщение" (панель "Проблемы").
static void print_problem(mp_obj_t exc, qstr main_file) {
    size_t n = 0, *v = NULL;
    mp_obj_exception_get_traceback(exc, &n, &v);
    size_t line = 0;
    for (size_t i = 0; i + 2 < n; i += 3) {
        if ((qstr)v[i] == main_file) { line = v[i + 1]; break; }
    }
    if (!line && n >= 3) line = v[1];
    if (!line) return;
    mp_printf(&mp_plat_print, "строка %u: ", (unsigned)line);
    mp_printf(&mp_plat_print, "%q", (qstr)mp_obj_get_type(exc)->name);
    mp_obj_t msg = mp_obj_exception_get_value(exc);
    if (msg != mp_const_none) {
        mp_printf(&mp_plat_print, ": ");
        mp_obj_print_helper(&mp_plat_print, msg, PRINT_STR);
    }
    mp_printf(&mp_plat_print, "\n");
}

// 0 - закончилась, 1 - ошибка, 2 - остановлена (Стоп или sys.exit)
static int report(mp_obj_t exc, qstr name) {
    const mp_obj_type_t *t = mp_obj_get_type(exc);
    if (mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(t), MP_OBJ_FROM_PTR(&mp_type_SystemExit))) {
        mp_obj_t v = mp_obj_exception_get_value(exc);
        if (v != mp_const_none && !(mp_obj_is_small_int(v) && MP_OBJ_SMALL_INT_VALUE(v) == 0)) {
            mp_obj_print_helper(&mp_plat_print, v, PRINT_STR);
            mp_printf(&mp_plat_print, "\n");
        }
        return 2;
    }
    if (mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(t), MP_OBJ_FROM_PTR(&mp_type_KeyboardInterrupt))) return 2;
    mp_obj_print_exception(&mp_plat_print, exc);
    print_problem(exc, name);
    return 1;
}

void yvak_py_exec_reset(void);

void yvak_py_init(void *heap, size_t heap_size, void *stack_top, size_t stack_size) {
    yvak_py_exec_reset();
    mp_cstack_init_with_top(stack_top, stack_size);
    gc_init(heap, (uint8_t *)heap + heap_size);
    mp_init();
}

void yvak_py_deinit(void) {
    gc_sweep_all();
    mp_deinit();
}

void yvak_py_set_path(const char *dir) {
    mp_obj_list_init(MP_OBJ_TO_PTR(mp_sys_path), 0);
    mp_obj_list_append(mp_sys_path, mp_obj_new_str(dir, strlen(dir)));
}

void yvak_py_set_argv(const char *name) {
    mp_obj_list_init(MP_OBJ_TO_PTR(mp_sys_argv), 0);
    mp_obj_list_append(mp_sys_argv, mp_obj_new_str(name, strlen(name)));
}

void yvak_py_interrupt(void) { mp_sched_keyboard_interrupt(); }

// Выполнить исходник. native=1: функции собираются в машинный код x86-64.

// ---- Отладка в ЫвакIDE: точки останова и шаги через sys.settrace ----
// Трассировщик свой, на C: на строке с точкой (или в пошаговом режиме) он отдаёт ядру
// номер строки и глобальные переменные и ждёт команды. Смотрим только главный файл
// программы: в модулях из папки и встроенном коде не останавливаемся.
#if MICROPY_PY_SYS_SETTRACE
#include "py/profile.h"
#include "py/bc.h"
#include "py/objfun.h"
extern int yvak_py_debug_is_break(int line);                       // 1 - тут точка останова
extern int yvak_py_debug_pause(int line, const char *vars);        // 0 дальше, 1 шаг, 2 стоп
static int yv_dbg = 0, yv_step = 0;
static qstr yv_dbg_file = MP_QSTRnull;

typedef struct { char *b; size_t n, cap; } yv_cap_t;
static void yv_cap_strn(void *env, const char *s, size_t len) {
    yv_cap_t *c = (yv_cap_t *)env;
    while (len-- && c->n + 1 < c->cap) c->b[c->n++] = *s++;
    c->b[c->n] = 0;
}

// Глобальные переменные строками "имя = значение". Модули, функции и классы не
// показываем: в окне нужны данные. Значение режем, чтобы список на 10000 элементов
// не печатался целиком.
static void yv_vars(mp_obj_dict_t *g, char *out, size_t cap) {
    out[0] = 0;
    size_t n = 0;
    mp_map_t *m = &g->map;
    for (size_t i = 0; i < m->alloc && n + 80 < cap; ++i) {
        if (!mp_map_slot_is_filled(m, i)) continue;
        mp_obj_t k = m->table[i].key, v = m->table[i].value;
        if (!mp_obj_is_qstr(k)) continue;
        const char *name = qstr_str(MP_OBJ_QSTR_VALUE(k));
        if (name[0] == '_') continue;
        const mp_obj_type_t *t = mp_obj_get_type(v);
        if (t == &mp_type_module || t == &mp_type_type || mp_obj_is_callable(v)) continue;
        char val[160];
        yv_cap_t c = { val, 0, sizeof val - 4 };
        mp_print_t pr = { &c, yv_cap_strn };
        nlr_buf_t nlr;
        if (nlr_push(&nlr) == 0) { mp_obj_print_helper(&pr, v, PRINT_REPR); nlr_pop(); }
        else yv_cap_strn(&c, "?", 1);
        if (c.n + 1 >= c.cap) { val[c.n] = 0; strcat(val, "..."); }
        size_t ln = strlen(name), lv = strlen(val);
        if (n + ln + lv + 5 >= cap) break;
        memcpy(out + n, name, ln); n += ln;
        memcpy(out + n, " = ", 3); n += 3;
        memcpy(out + n, val, lv); n += lv;
        out[n++] = '\n';
        out[n] = 0;
    }
}

static mp_obj_t yv_trace(mp_obj_t frame_in, mp_obj_t event, mp_obj_t arg);
static MP_DEFINE_CONST_FUN_OBJ_3(yv_trace_obj, yv_trace);

static mp_obj_t yv_trace(mp_obj_t frame_in, mp_obj_t event, mp_obj_t arg) {
    (void)arg;
    mp_obj_t self = MP_OBJ_FROM_PTR(&yv_trace_obj);
    if (!mp_obj_is_qstr(event) || MP_OBJ_QSTR_VALUE(event) != MP_QSTR_line) return self;
    mp_obj_frame_t *f = (mp_obj_frame_t *)MP_OBJ_TO_PTR(frame_in);
    const mp_module_context_t *ctx = f->code_state->fun_bc->context;
    if (MP_CODE_QSTR_MAP(ctx, 0) != yv_dbg_file) return self;
    int line = (int)f->lineno;
    if (!yv_step && !yvak_py_debug_is_break(line)) return self;
    static char vars[3072];
    yv_vars(ctx->module.globals, vars, sizeof vars);
    int cmd = yvak_py_debug_pause(line, vars);
    yv_step = cmd == 1;
    if (cmd == 2) mp_raise_type(&mp_type_KeyboardInterrupt);
    return self;
}
#endif

void yvak_py_set_debug(int on) {
    #if MICROPY_PY_SYS_SETTRACE
    yv_dbg = on; yv_step = 0;
    #else
    (void)on;
    #endif
}

int yvak_py_exec_str(const char *src, size_t len, const char *name, int native) {
    qstr qn = qstr_from_str(name);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qn, src, len, 0);
        mp_parse_tree_t pt = mp_parse(lex, MP_PARSE_FILE_INPUT);
        #if MICROPY_EMIT_NATIVE
        MP_STATE_VM(default_emit_opt) = native ? MP_EMIT_OPT_NATIVE_PYTHON : MP_EMIT_OPT_BYTECODE;
        #endif
        mp_obj_t fun = mp_compile(&pt, qn, false);
        #if MICROPY_PY_SYS_SETTRACE
        // Машинный код (native) трассировку не зовёт: под отладкой он и не нужен.
        if (yv_dbg) { yv_dbg_file = qn; yv_step = 0; mp_prof_settrace(MP_OBJ_FROM_PTR(&yv_trace_obj)); }
        #endif
        mp_call_function_0(fun);
        #if MICROPY_PY_SYS_SETTRACE
        if (yv_dbg) mp_prof_settrace(mp_const_none);
        #endif
        nlr_pop();
        return 0;
    }
    #if MICROPY_PY_SYS_SETTRACE
    if (yv_dbg) mp_prof_settrace(mp_const_none);
    #endif
    return report(MP_OBJ_FROM_PTR(nlr.ret_val), qn);
}

// Только проверка: разбор и компиляция без запуска.
int yvak_py_check(const char *src, size_t len, const char *name) {
    qstr qn = qstr_from_str(name);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qn, src, len, 0);
        mp_parse_tree_t pt = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_compile(&pt, qn, false);
        nlr_pop();
        return 0;
    }
    return report(MP_OBJ_FROM_PTR(nlr.ret_val), qn);
}

static void vstr_out(void *env, const char *s, size_t n) { vstr_add_strn((vstr_t *)env, s, n); }

// Компиляция в .mpy (байт-код или машинный код). Результат кладёт ядро через save.
int yvak_py_compile_mpy(const char *src, size_t len, const char *name, const char *out_path, int native) {
    qstr qn = qstr_from_str(name);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qn, src, len, 0);
        mp_parse_tree_t pt = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_compiled_module_t cm;
        memset(&cm, 0, sizeof(cm));
        cm.context = m_new_obj(mp_module_context_t);
        #if MICROPY_EMIT_NATIVE
        MP_STATE_VM(default_emit_opt) = native ? MP_EMIT_OPT_NATIVE_PYTHON : MP_EMIT_OPT_BYTECODE;
        #endif
        mp_compile_to_raw_code(&pt, qn, false, &cm);
        vstr_t vs;
        vstr_init(&vs, 1024);
        mp_print_t pr = { &vs, vstr_out };
        mp_raw_code_save(&cm, &pr);
        int ok = yvak_py_file_save(out_path, vs.buf, vs.len);
        vstr_clear(&vs);
        nlr_pop();
        return ok ? 0 : 3;
    }
    return report(MP_OBJ_FROM_PTR(nlr.ret_val), qn);
}

// Запуск готового .mpy.
int yvak_py_exec_mpy(const unsigned char *data, size_t len, const char *name) {
    qstr qn = qstr_from_str(name);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_module_context_t *ctx = m_new_obj(mp_module_context_t);
        ctx->module.globals = mp_globals_get();
        mp_compiled_module_t cm;
        memset(&cm, 0, sizeof(cm));
        cm.context = ctx;
        mp_raw_code_load_mem(data, len, &cm);
        mp_obj_t f = mp_make_function_from_proto_fun(cm.rc, ctx, MP_OBJ_NULL);
        mp_call_function_0(f);
        nlr_pop();
        return 0;
    }
    return report(MP_OBJ_FROM_PTR(nlr.ret_val), qn);
}

// input(): строка целиком из поля ввода ЫвакIDE или терминала.
#include "shared/readline/readline.h"
int yvak_py_readline(vstr_t *line, const char *prompt) {
    if (prompt && *prompt) mp_hal_stdout_tx_str(prompt);
    for (;;) {
        int c = yvak_py_getchar();
        if (c < 0) return CHAR_CTRL_C;
        if (c == '\r') continue;
        if (c == '\n') return 0;
        vstr_add_byte(line, (byte)c);
    }
}

// --- исполняемая память для машинного кода ---
extern void *yvak_py_exec_arena(size_t *size);   // ядро или тест: память без NX
static unsigned char *g_exec;
static size_t g_execSize, g_execUsed;

void yvak_py_exec_reset(void) { g_execUsed = 0; }

void *yvak_py_alloc_exec(size_t min_size, size_t *got) {
    if (!g_exec) g_exec = yvak_py_exec_arena(&g_execSize);
    size_t n = (min_size + 15) & ~(size_t)15;
    if (!g_exec || g_execUsed + n > g_execSize) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("кончилась память под машинный код"));
    }
    void *p = g_exec + g_execUsed;
    g_execUsed += n;
    *got = min_size;
    return p;
}

// ЫвакОС: HAL MicroPython. Ввод строки целиком, без редактора readline.
#include <stddef.h>
struct _vstr_t;
int yvak_py_readline(struct _vstr_t *line, const char *prompt);
#define mp_hal_readline yvak_py_readline
static inline void mp_hal_set_interrupt_char(int c) { (void)c; }
// Define so there's no dependency on extmod/virtpin.h
#define mp_hal_pin_obj_t

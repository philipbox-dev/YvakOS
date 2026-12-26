// ЫвакОС: время для модуля time. Часы берутся из ядра (RTC + тики).
#include "py/obj.h"
#include "shared/timeutils/timeutils.h"

extern long long yvak_py_unix_time(void);

static void mp_time_localtime_get(timeutils_struct_time_t *tm) {
    timeutils_seconds_since_epoch_to_struct_time((mp_uint_t)yvak_py_unix_time(), tm);
}

static mp_obj_t mp_time_time_get(void) {
    return mp_obj_new_int_from_ll(yvak_py_unix_time());
}

// ЫвакОС: MicroPython в ядре. Конфигурация порта.
#include <port/mpconfigport_common.h>

// В libc ядра нет ssize_t. На хосте (тест test_python) всё это есть своё.
#ifdef YVAK_KERNEL_MPY
typedef long ssize_t;
#define SSIZE_MAX 0x7fffffffffffffffL
#endif

#define MICROPY_CONFIG_ROM_LEVEL                (MICROPY_CONFIG_ROM_LEVEL_EXTRA_FEATURES)

#define MICROPY_ENABLE_COMPILER                 (1)
#define MICROPY_ENABLE_GC                       (1)
#define MICROPY_PY_GC                           (1)
#define MICROPY_HELPER_REPL                     (1)
#define MICROPY_LONGINT_IMPL                    (MICROPY_LONGINT_IMPL_MPZ)
#define MICROPY_FLOAT_IMPL                      (MICROPY_FLOAT_IMPL_DOUBLE)
#define MICROPY_ENABLE_SOURCE_LINE              (1)
#define MICROPY_ERROR_REPORTING                 (MICROPY_ERROR_REPORTING_DETAILED)
#define MICROPY_STACK_CHECK                     (1)
#define MICROPY_KBD_EXCEPTION                   (1)
#define MICROPY_ENABLE_SCHEDULER                (1)
#define MICROPY_PERSISTENT_CODE_LOAD            (1)
#define MICROPY_PERSISTENT_CODE_SAVE            (1)
#define MICROPY_PERSISTENT_CODE_SAVE_FUN        (1)
#define MICROPY_PY_SYS_SETTRACE                 (1)     // отладчик ЫвакIDE (yvak_port.c)
#define MICROPY_EMIT_X64                        (1)
#define MICROPY_READER_POSIX                    (0)
#define MICROPY_ENABLE_EXTERNAL_IMPORT          (1)
#define MICROPY_PY_SYS                          (1)
#define MICROPY_PY_SYS_STDFILES                 (0)
#define MICROPY_PY_SYS_EXIT                     (1)
#define MICROPY_PY_IO                           (1)
#define MICROPY_PY_OS                           (0)
#define MICROPY_PY_MATH                         (1)
#define MICROPY_PY_CMATH                        (1)
#define MICROPY_PY_JSON                         (1)
#define MICROPY_PY_RE                           (1)
#define MICROPY_PY_RANDOM                       (1)
#define MICROPY_PY_RANDOM_EXTRA_FUNCS           (1)
#define MICROPY_PY_RANDOM_SEED_INIT_FUNC        (yvak_py_seed())
#define MICROPY_PY_TIME                         (1)
#define MICROPY_PY_TIME_TIME_TIME_NS            (1)
#define MICROPY_PY_TIME_GMTIME_LOCALTIME_MKTIME (1)
#define MICROPY_PY_TIME_INCLUDEFILE             "port/modtime_yvak.h"
#define MICROPY_PY_HEAPQ                        (1)
#define MICROPY_PY_BINASCII                     (1)
#define MICROPY_PY_STRUCT                       (1)
#define MICROPY_PY_ARRAY                        (1)
#define MICROPY_PY_COLLECTIONS                  (1)
#define MICROPY_PY_COLLECTIONS_DEQUE            (1)
#define MICROPY_PY_COLLECTIONS_ORDEREDDICT      (1)
#define MICROPY_PY_BUILTINS_INPUT               (1)
#define MICROPY_PY_BUILTINS_HELP                (1)
#define MICROPY_PY_BUILTINS_STR_UNICODE         (1)
#define MICROPY_PY_BUILTINS_SET                 (1)
#define MICROPY_PY_BUILTINS_FROZENSET           (1)
#define MICROPY_PY_BUILTINS_PROPERTY            (1)
#define MICROPY_PY_BUILTINS_SLICE_ATTRS         (1)
#define MICROPY_PY_BUILTINS_ROUND_INT           (1)
#define MICROPY_PY_ALL_SPECIAL_METHODS          (1)
#define MICROPY_PY_REVERSE_SPECIAL_METHODS      (1)
#define MICROPY_PY_FSTRINGS                     (1)
#define MICROPY_PY_ASYNC_AWAIT                  (1)
#define MICROPY_PY_ASYNCIO                      (0)
#define MICROPY_PY_THREAD                       (0)
#define MICROPY_PY_MACHINE                      (0)
#define MICROPY_PY_SELECT                       (0)
#define MICROPY_PY_SOCKET                       (0)
#define MICROPY_PY_PLATFORM                     (0)
#define MICROPY_PY_DEFLATE                      (0)
#define MICROPY_PY_HASHLIB                      (0)
#define MICROPY_PY_CRYPTOLIB                    (0)
#define MICROPY_PY_UCTYPES                      (0)
#define MICROPY_PY_FRAMEBUF                     (0)
#define MICROPY_PY_VFS                          (0)
#define MICROPY_VFS                             (0)
#define MICROPY_PY_ERRNO                        (1)
#define MICROPY_USE_INTERNAL_ERRNO              (1)
#define MICROPY_PY_MATH_SPECIAL_FUNCTIONS       (0)
#define MICROPY_USE_INTERNAL_PRINTF             (0)
#define MICROPY_ALLOC_PATH_MAX                  (256)
#define MICROPY_NLR_X64                         (1)
#define MICROPY_GCREGS_SETJMP                   (0)

// Ядро: нет errno из libc и нет файлов, импорт из ФС ЫвакОС делаем сами.
extern unsigned yvak_py_seed(void);
#define MICROPY_HW_BOARD_NAME "YvakOS"
#define MICROPY_HW_MCU_NAME   "x86-64"
#define MICROPY_PY_SYS_PLATFORM "yvakos"

#define MP_STATE_PORT MP_STATE_VM
#define MICROPY_FLOAT_USE_NATIVE_FLT16 (0)
// В math.h ядра нет nan().
#ifdef YVAK_KERNEL_MPY
static inline double nan(const char *tag) { (void)tag; return __builtin_nan(""); }
#endif

// Машинный код (@micropython.native, .mpy x86-64) - в отдельной исполняемой области:
// куча ядра и куча хоста помечены NX. Область сбрасывается при каждом запуске.
#include <stddef.h>
extern void *yvak_py_alloc_exec(size_t min_size, size_t *got);
#define MP_PLAT_ALLOC_EXEC(min_size, ptr, size) do { *(ptr) = yvak_py_alloc_exec((min_size), (size)); } while (0)
#define MP_PLAT_FREE_EXEC(ptr, size) do { (void)(ptr); (void)(size); } while (0)

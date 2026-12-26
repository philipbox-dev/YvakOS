#ifndef YVAK_ASSERT_H
#define YVAK_ASSERT_H
#ifdef __cplusplus
extern "C" {
#endif
void yvak_assert_fail(const char* expr, const char* file, int line) __attribute__((noreturn));
#ifdef __cplusplus
}
#endif
#ifdef NDEBUG
#define assert(x) ((void)0)
#else
#define assert(x) ((x) ? (void)0 : yvak_assert_fail(#x, __FILE__, __LINE__))
#endif
#ifndef __cplusplus
#define static_assert _Static_assert
#endif
#endif

// Маленькая libc юзерленда (userland/yvlib.h) на хосте: системные вызовы тут не
// трогаются, проверяются строки, форматирование и куча.
#define YV_HEAP_SIZE 4096
extern "C" {
#include "../userland/yvlib.h"
}
#include <cstdio>
#include <cstring>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool fmt(const char* want, const char* f, ...) {
    char b[128];
    va_list ap; va_start(ap, f);
    yv_vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    if (strcmp(b, want)) { printf("  [%s] ждали [%s]\n", b, want); return false; }
    return true;
}

int main() {
    CHECK(fmt("-42 ок A ff 00007|1  |", "%d %s %c %x %05d|%-3d|", -42, "ок", 'A', 255, 7, 1));
    CHECK(fmt("4294967295 FF 100%", "%u %X 100%%", 0xFFFFFFFFu, 255));
    CHECK(fmt("-9223372036854775808", "%ld", (long)(-9223372036854775807L - 1)));
    CHECK(fmt("  -5|", "%4d|", -5));
    CHECK(fmt("-005", "%04d", -5));
    char small[6];
    CHECK(yv_snprintf(small, sizeof small, "%s", "длинная") == 14 && strlen(small) == 5);

    char s[32];
    yv_strlcpy(s, "привет", sizeof s);
    yv_strcat(s, "!");
    CHECK(!strcmp(s, "привет!") && yv_strlen(s) == 13);
    CHECK(yv_strcmp("a", "b") < 0 && yv_strncmp("abc", "abd", 2) == 0);
    CHECK(yv_atoi("  -123x") == -123);
    char m[8] = "abcdef";
    yv_memmove(m + 1, m, 5);
    CHECK(!memcmp(m, "aabcde", 6));

    // Куча 4 КБ: выделить, освободить, снова получить то же место, склейка соседей.
    void* a = yv_malloc(1000);
    void* b = yv_malloc(1000);
    void* c = yv_malloc(1000);
    CHECK(a && b && c && yv_malloc(2000) == nullptr);
    yv_free(a); yv_free(b);
    void* d = yv_malloc(1900);              // влезает только в склеенные a+b
    CHECK(d == a);
    int* z = (int*)yv_calloc(10, sizeof(int));
    CHECK(z == nullptr || z[9] == 0);
    yv_free(c); yv_free(d); yv_free(z);
    char* r = (char*)yv_malloc(10);
    yv_strlcpy(r, "123456789", 10);
    r = (char*)yv_realloc(r, 3000);
    CHECK(r && !strcmp(r, "123456789"));

    yv_srand(7);
    int x1 = yv_rand(), x2 = yv_rand();
    CHECK(x1 != x2 && x1 <= YV_RAND_MAX);

    if (!fails) printf("yvlib: ok\n");
    return fails ? 1 : 0;
}

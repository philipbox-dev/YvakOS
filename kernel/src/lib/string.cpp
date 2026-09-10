// ЫвакОС - реализация freestanding string.h
#include "string.h"

using yvak::usize;
using yvak::u8;

// На x86-64 отдаём копирование самому процессору: `rep movsb`/`rep stosb` на
// Zen 3 (ERMS) обгоняют любой цикл, который можно написать без SSE, а SSE в
// ядре отключён флагами сборки. На других архитектурах остаётся честный цикл.
#if defined(__x86_64__)
extern "C" void* memcpy(void* dst, const void* src, usize n) {
    void* ret = dst;
    asm volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) :: "memory");
    return ret;
}

extern "C" void* memset(void* dst, int value, usize n) {
    void* ret = dst;
    asm volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"((u8)value) : "memory");
    return ret;
}

extern "C" void* memmove(void* dst, const void* src, usize n) {
    auto* d = static_cast<u8*>(dst);
    const auto* s = static_cast<const u8*>(src);
    if (d == s || n == 0) return dst;
    if (d < s) return memcpy(dst, src, n);
    // Перекрытие "справа налево": rep movsb с DF=1 трогает флаг направления,
    // а его состояние ожидают все остальные - проще честный обратный цикл.
    for (usize i = n; i > 0; --i) d[i - 1] = s[i - 1];
    return dst;
}
#else
extern "C" void* memcpy(void* dst, const void* src, usize n) {
    auto* d = static_cast<u8*>(dst);
    const auto* s = static_cast<const u8*>(src);
    for (usize i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

extern "C" void* memset(void* dst, int value, usize n) {
    auto* d = static_cast<u8*>(dst);
    for (usize i = 0; i < n; ++i) d[i] = static_cast<u8>(value);
    return dst;
}

extern "C" void* memmove(void* dst, const void* src, usize n) {
    auto* d = static_cast<u8*>(dst);
    const auto* s = static_cast<const u8*>(src);
    if (d == s || n == 0) return dst;
    if (d < s) {
        for (usize i = 0; i < n; ++i) d[i] = s[i];
    } else {
        for (usize i = n; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dst;
}
#endif

extern "C" int memcmp(const void* a, const void* b, usize n) {
    const auto* pa = static_cast<const u8*>(a);
    const auto* pb = static_cast<const u8*>(b);
    for (usize i = 0; i < n; ++i) {
        if (pa[i] != pb[i]) return static_cast<int>(pa[i]) - static_cast<int>(pb[i]);
    }
    return 0;
}

extern "C" usize strlen(const char* s) {
    usize n = 0;
    while (s[n]) ++n;
    return n;
}

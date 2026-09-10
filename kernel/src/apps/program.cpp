// ЫвакОС - реализация реестра программ.
#include "program.hpp"

namespace yvak::program {

namespace {
constexpr int MAX_PROGS = 32;   // с запасом: модулей теперь может быть до 64
Prog g_progs[MAX_PROGS];
int  g_count = 0;

int streq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == 0 && *b == 0;
}
}

void registerProg(const char* name, const yvak::u8* data, yvak::u64 size) {
    if (g_count >= MAX_PROGS) return;
    g_progs[g_count++] = { name, data, size, false };
}
int   count() { return g_count; }
Prog* get(int i) { return (i >= 0 && i < g_count) ? &g_progs[i] : nullptr; }
Prog* find(const char* name) {
    for (int i = 0; i < g_count; ++i)
        if (streq(g_progs[i].name, name)) return &g_progs[i];
    return nullptr;
}
void setInstalled(int i) { if (i >= 0 && i < g_count) g_progs[i].installed = true; }

} // namespace yvak::program

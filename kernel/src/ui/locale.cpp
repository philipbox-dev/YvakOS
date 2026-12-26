#include "locale.hpp"
#include "../lib/string.h"

namespace yvak::ui::locale {
namespace {
struct Entry { const char *ru, *en; };
constexpr Entry messages[] = {
#include "en.inc"
};
}

namespace {
const char* find(const char* label) {
    int first = 0, end = sizeof(messages)/sizeof(messages[0]);
    while (first < end) {
        int mid = (first+end)/2;
        int order = strcmp(label, messages[mid].ru);
        if (!order) return messages[mid].en;
        if (order < 0) end = mid;
        else first = mid+1;
    }
    return nullptr;
}

// Подписи с пробелами по краям лежат в словаре без них. Готовый перевод с пробелами
// запоминается по адресу исходной строки: она в ядре постоянная, второй раз не считается.
struct Padded { const char* key; char text[232]; };
constexpr int PADDED = 1024;
Padded g_padded[PADDED];
bool g_busy = false;

bool space(char c) { return c == ' ' || c == '\n'; }

const char* findPadded(const char* label) {
    int n = (int)strlen(label), a = 0, b = n;
    while (a < n && space(label[a])) ++a;
    while (b > a && space(label[b - 1])) --b;
    if (a == b || (!a && b == n) || b - a >= 220) return nullptr;
    auto at = reinterpret_cast<unsigned long long>(label);
    int slot = (int)((at * 0x9E3779B97F4A7C15ull) >> 54);
    for (int i = 0; i < 8; ++i) {
        const Padded& p = g_padded[(slot + i) % PADDED];
        const char* key = __atomic_load_n(&p.key, __ATOMIC_ACQUIRE);
        if (key == label) return p.text[0] ? p.text : nullptr;
        if (!key) break;
    }
    if (__atomic_test_and_set(&g_busy, __ATOMIC_ACQUIRE)) return nullptr;    // занято: этот кадр по-русски
    Padded* free = nullptr;
    for (int i = 0; i < 8 && !free; ++i) if (!g_padded[(slot + i) % PADDED].key) free = &g_padded[(slot + i) % PADDED];
    const char* out = nullptr;
    if (free) {
        char core[224];
        for (int i = a; i < b; ++i) core[i - a] = label[i];
        core[b - a] = 0;
        const char* en = find(core);
        int len = en ? (int)strlen(en) : 0, k = 0;
        if (en && a + len + (n - b) < (int)sizeof(free->text)) {
            for (int i = 0; i < a; ++i) free->text[k++] = label[i];
            for (int i = 0; i < len; ++i) free->text[k++] = en[i];
            for (int i = b; i < n; ++i) free->text[k++] = label[i];
        }
        free->text[k] = 0;
        __atomic_store_n(&free->key, label, __ATOMIC_RELEASE);
        if (k) out = free->text;
    }
    __atomic_clear(&g_busy, __ATOMIC_RELEASE);
    return out;
}
}

const char* lookup(const char* label) {
    if (!label || !*label) return label;
    if (const char* en = find(label)) return en;
    const char* en = findPadded(label);
    return en ? en : label;
}

bool isPart(const char* s) {
    int n = (int)strlen(s);
    if (!n) return false;
    char a = s[0], b = s[n - 1];
    return space(a) || space(b) || a == ',' || a == '.' || a == ':' || a == '(' || a == ')' || a == '"' || b == ':' || b == ')' || b == '.' || b == '"';
}
}

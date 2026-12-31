// ЫвакОС - словари орфографии и слова, добавленные человеком (см. spell.hpp).
#include "spell.hpp"
#include "core.hpp"
#include "packed.hpp"
#include "text.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_spell_ru_start[], yvak_spell_ru_end[], yvak_spell_en_start[], yvak_spell_en_end[];

namespace yvak::ui::spelling {
namespace {
constexpr int OWN_CAP = 64 * 1024;
spell::Dicts g_dicts;
bool g_tried = false;
char g_own[OWN_CAP] = "\n";                      // "\nслово\nслово\n"
int g_ownLen = 1;
void (*g_save)(const char*, int) = nullptr;

int encode(const spell::Word& w, char* out) {    // "\nслово\n"
    int n = 0;
    out[n++] = '\n';
    for (int i = 0; i < w.n; ++i) { u32 c = spell::lower(w.c[i]); n += utf8Encode(c == 0x451 ? 0x435 : c == 0x2019 ? '\'' : c, out + n); }
    out[n++] = '\n';
    return n;
}
bool isOwn(const spell::Word& w) {
    char key[spell::WORD_MAX * 4 + 2];
    int n = encode(w, key);
    for (int i = 0; i + n <= g_ownLen; ++i) if (g_own[i] == '\n' && !memcmp(g_own + i, key, (u64)n)) return true;
    return false;
}
}

const spell::Dicts* dicts() {
    if (!g_tried) {
        g_tried = true;
        u64 n = 0;
        const u8* d = unpackAsset(yvak_spell_ru_start, yvak_spell_ru_end, n);
        bool ok = g_dicts.ru.load(d, n);
        d = unpackAsset(yvak_spell_en_start, yvak_spell_en_end, n);
        ok = g_dicts.en.load(d, n) && ok;
        g_dicts.own = isOwn;
        if (!ok) klog::f("орфография: словарь не прочитался\n");
    }
    return g_dicts.ru.ready() || g_dicts.en.ready() ? &g_dicts : nullptr;
}

void setOwn(const char* text, int len) {
    g_ownLen = 1;
    for (int i = 0; i < len && g_ownLen < OWN_CAP - 1; ++i) if (text[i] != '\r') g_own[g_ownLen++] = text[i];
    if (g_own[g_ownLen - 1] != '\n') g_own[g_ownLen++] = '\n';
}
void setSave(void (*save)(const char*, int)) { g_save = save; }
void addOwn(const spell::Word& w) {
    char key[spell::WORD_MAX * 4 + 2];
    int n = encode(w, key);
    if (isOwn(w) || g_ownLen + n >= OWN_CAP) return;
    memcpy(g_own + g_ownLen, key + 1, (u64)(n - 1));
    g_ownLen += n - 1;
    if (g_save) g_save(g_own + 1, g_ownLen - 1);
}
}

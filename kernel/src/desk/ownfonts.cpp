// ЫвакОС - выбор шрифта и свои шрифты (см. ownfonts.hpp).
#include "ownfonts.hpp"
#include "bgjob.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../ui/theme.hpp"

namespace yvak::desk {
namespace {
constexpr const char* DIR = "шрифты";
constexpr int MAX_OWN = 48;
volatile u32 g_seq = 1;
bool g_gone[MAX_VEC_FAMILIES];

bool fontName(const char* n) { return hasExt(n, ".ttf") || hasExt(n, ".otf") || hasExt(n, ".ttc") || hasExt(n, ".TTF") || hasExt(n, ".OTF"); }

int addFile(fs::Node* f, const char** why) {
    u64 len = 0;
    char* d = fs::readTemp(f, len);
    if (!d) { *why = "Файл не прочитался."; return -1; }
    int fam = vecAddFont((const u8*)d, len, why);
    heap::kfree(d);
    if (fam >= 0) g_gone[fam - VEC_FAMILY] = false;
    return fam;
}

struct LoadJob : BgJob {
    char path[MAX_OWN][320];
    void run() override {
        // Имена снимаются под замком дерева, сами файлы читаются уже без него.
        int n = 0;
        {
            MutexGuard g(fs::treeLock());
            fs::Node* d = appDataDir(DIR);
            if (d) fs::list(d);                            // папка на диске читается по просьбе
            for (fs::Node* f = d ? d->firstChild : nullptr; f && n < MAX_OWN; f = f->nextSibling)
                if (!f->isDir && fontName(f->name)) fs::pathOf(f, path[n++], sizeof(path[0]));
        }
        if (n) klog::f("шрифты: своих файлов %d\n", n);
        for (int i = 0; i < n; ++i) {
            const char* why = "";
            fs::Node* f = fs::resolve(path[i], nullptr);
            if (!f || addFile(f, &why) < 0) klog::f("шрифты: %s не подключился. %s\n", path[i], why);
        }
        setUiFont(fontChosen("ui.font", 0));
        g_seq = g_seq + 1;
    }
};
}

void ownFontsTick() {
    static LoadJob* last = nullptr;                        // прошлый вход: работа могла и не закончиться
    static char seen[128] = "";
    const char* home = shell::userHome();
    if (strncmp(home, "/home/", 6) || !strncmp(home, seen, sizeof(seen) - 1)) return;
    int k = 0; for (; home[k] && k < (int)sizeof(seen) - 1; ++k) seen[k] = home[k];
    seen[k] = 0;
    bgRelease(last);
    last = new LoadJob();
    if (last && !bgStart(last)) { delete last; last = nullptr; }
}

int fontInstall(const char* path, const char** why) {
    *why = "";
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) { *why = "Файл не найден."; return -1; }
    int fam = addFile(f, why);
    if (fam < 0) return -1;
    u64 len = 0;
    char* d = fs::readTemp(f, len);
    fs::Node* dir = appDataDir(DIR);
    if (d && dir && f->parent != dir && !writeAll(dir, f->name, d, (int)len)) *why = "Шрифт работает, но не сохранился на диск.";
    heap::kfree(d);
    g_seq = g_seq + 1;
    return fam;
}

bool fontForget(int family) {
    if (!vecFamilyOwn(family)) return false;
    fs::Node* dir = appDataDir(DIR);
    if (dir) fs::list(dir);
    for (fs::Node* f = dir ? dir->firstChild : nullptr; f;) {
        fs::Node* next = f->nextSibling;
        u64 len = 0; const char* why;
        char* d = !f->isDir && fontName(f->name) ? fs::readTemp(f, len) : nullptr;
        // Уже поставленный файл возвращает своё семейство, новых записей не появляется.
        if (d && vecAddFont((const u8*)d, len, &why) == family) fs::remove(f);
        heap::kfree(d);
        f = next;
    }
    g_gone[family - VEC_FAMILY] = true;
    static const char* const KEYS[] = { "ui.font", "term.family", "editor.family" };
    for (const char* key : KEYS)
        if (fontChosen(key, 0) == family) fontChoose(key, 0);
    g_seq = g_seq + 1;
    return true;
}

bool fontHidden(int family) { int i = family - VEC_FAMILY; return i >= 0 && i < MAX_VEC_FAMILIES && g_gone[i]; }

int fontChosen(const char* key, int def) {
    const char* n = cfg(key);
    int f = n[0] ? vecFamilyByName(n) : -1;
    return f < 0 ? def : f;
}

void fontChoose(const char* key, int family) {
    setCfg(key, family >= VEC_FAMILY ? vecFamilyName(family) : "");
    if (!strcmp(key, "ui.font")) setUiFont(family >= VEC_FAMILY ? family : 0);
    g_seq = g_seq + 1;
}

u32 fontsChanged() { return g_seq; }

int fontMenuItems(MenuItem* out, int cap, int base, int current, bool monoOnly) {
    int k = 0;
    out[k++] = { "Обычный шрифт", nullptr, nullptr, base, false, current < VEC_FAMILY };
    for (int i = 0, n = vecFamilies(); i < n && k < cap; ++i) {
        int f = VEC_FAMILY + i;
        if (!vecFamilyName(f)[0] || fontHidden(f) || (monoOnly && !vecFamilyMono(f))) continue;
        out[k++] = { vecFamilyName(f), nullptr, nullptr, base + 1 + i, false, current == f };
    }
    return k;
}
}

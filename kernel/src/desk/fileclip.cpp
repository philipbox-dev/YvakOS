// ЫвакОС - буфер файлов и "Свойства" (см. fileclip.hpp).
#include "../ui/locale.hpp"
#include "fileclip.hpp"
#include "fileutil.hpp"
#include "copyjob.hpp"
#include "fileundo.hpp"
#include "applist.hpp"
#include "../apps/shell.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int CLIP_MAX = 1024;
fs::Node* g_clip[CLIP_MAX];
int g_count = 0;
bool g_cut = false;

// Узел мог исчезнуть, пока лежал в буфере: удалили, отключили флешку.
bool alive(fs::Node* n) {
    if (!n || fs::gone(n)) return false;
    for (fs::Node* p = n; p; p = p->parent) if (p == fs::root()) return true;
    return false;
}

void scopyN(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

void clipFiles(fs::Node* n, bool cut) { clipFiles(&n, n ? 1 : 0, cut); }

void clipFiles(fs::Node* const* list, int n, bool cut) {
    g_count = 0;
    for (int i = 0; i < n && g_count < CLIP_MAX; ++i) if (list[i]) g_clip[g_count++] = list[i];
    g_cut = cut;
}

// Заодно выбрасывает исчезнувшее.
int clipCount() {
    int k = 0;
    for (int i = 0; i < g_count; ++i) if (alive(g_clip[i])) g_clip[k++] = g_clip[i];
    g_count = k;
    return k;
}

fs::Node* clipNode() { return clipCount() ? g_clip[0] : nullptr; }

bool clipHas(const fs::Node* n) {
    for (int i = 0; i < g_count; ++i) if (g_clip[i] == n) return true;
    return false;
}

bool clipIsCut() { return clipNode() && g_cut; }

fs::Node* clipPaste(Window* owner, fs::Node* dir) {
    if (!clipNode() || !dir) return nullptr;
    if (fs::readOnly(dir)) {
        messageBox(owner, "Только чтение", "Этот раздел только для чтения: загрузочный EFI или диск с необычным размером сектора. Файлы можно открыть и скопировать.", "ОК", DLG_INFO, nullptr);
        return nullptr;
    }
    if (!fs::canCreateIn(dir, fs::UID_USER)) {
        messageBox(owner, "Нет прав", "Здесь хозяин root. Поменять можно в Терминале через sudo.", "ОК", DLG_INFO, nullptr);
        return nullptr;
    }
    for (int i = 0; i < g_count; ++i)
        if (g_clip[i]->isDir && fs::isAncestor(g_clip[i], dir)) {
            messageBox(owner, "Нельзя", "Папку нельзя вставить внутрь неё самой.", "ОК", DLG_WARN, nullptr);
            return nullptr;
        }
    // Совпало имя - спросит, большое поедет в фоне. Вырезанное с другого диска
    // копируется и удаляется только после удачной копии.
    fs::Node* got = nullptr;
    int n = g_count;
    if (g_cut) g_count = 0;
    UndoGroup undo(g_cut ? "Перенос" : "Копирование");
    for (int i = 0; i < n; ++i) {
        fs::Node* c = g_clip[i];
        bool cut = g_cut && fs::canChange(c, fs::UID_USER);
        if (cut && c->parent == dir) continue;
        fs::Node* r = transfer(owner, c, dir, cut);
        if (r) got = r;
    }
    return got;
}

void copyPathOf(fs::Node* n) {
    if (!n) return;
    char p[256]; fs::pathOf(n, p, sizeof(p));
    clipboard::set(p, (int)strlen(p));
    notify("Путь скопирован", p, "copy", N_INFO);
}

void showProperties(Window* owner, fs::Node* f) {
    if (!f) return;
    char msg[400]; int k = 0;
    auto add = [&](const char* s) { s = ui::locale::part(s); for (; *s && k < 390; ++s) msg[k++] = *s; };
    char b[64], p[256];
    fs::pathOf(f, p, sizeof(p));
    add("Путь: "); add(p); add("\n");
    add("Тип: "); add(fileType(f)); add("\n");
    sizeText(f->isDir ? fs::subtreeBytes(f) : fs::sizeOf(f), b);
    add("Размер: "); add(b); add("\n");
    dateText(f->ctime, b); add("Создан: "); add(b); add("\n");
    dateText(f->mtime, b); add("Изменён: "); add(b); add("\n");
    char m[11]; fs::modeString(f, m);
    add("Права: "); add(m + 1); add(", владелец "); add(f->uid == fs::UID_USER ? shell::userLogin() : f->uid == 0 ? "root" : "другой");
    msg[k] = 0;
    messageBox(owner, f->name, msg, "ОК", DLG_INFO, nullptr);
}
}

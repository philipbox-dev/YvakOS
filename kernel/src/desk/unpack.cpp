// ЫвакОС - "Распаковать" (см. archive.hpp). Архив читается в память целиком.
#include "archive.hpp"
#include "fileutil.hpp"
#include "../lib/codepage.hpp"
#include "../lib/untar.hpp"
#include "../mem/heap.hpp"

namespace yvak::desk {
namespace {
constexpr u64 MAX_ARCHIVE = 512ull << 20;

struct Buf { u8* d = nullptr; ~Buf() { if (d) heap::kfree(d); } u8* room(u64 n) { if (d) heap::kfree(d); return d = static_cast<u8*>(heap::kmalloc(n + 1)); } };

void put(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Target {
    fs::Node* root;
    int files = 0, skipped = 0;
    const char* why = nullptr;
    bool stop = false;

    void skip(const char* reason) { ++skipped; if (!why) why = reason; }
    static bool safe(const char* s) {                   // имя не должно выводить из папки
        if (*s == '/' || !*s) return false;
        for (const char* p = s; *p;) { const char* e = p; while (*e && *e != '/') ++e; if (e - p == 2 && p[0] == '.' && p[1] == '.') return false; p = *e ? e + 1 : e; }
        return true;
    }
    void add(const char* name, bool isDir, const char* d, u64 n) {
        if (!safe(name)) { skip("опасные имена"); return; }
        fs::Node* at = root; char part[256];
        for (const char* p = name; *p;) {
            const char* e = p; while (*e && *e != '/') ++e;
            int l = (int)(e - p); if (l > 255) l = 255;
            memcpy(part, p, (u64)l); part[l] = 0;
            bool last = !*e || !e[1];
            if (l && strcmp(part, ".")) {
                fs::Node* c = fs::find(at, part);
                if (last && !isDir) {
                    if (c && c->isDir) { skip("имя занято папкой"); return; }
                    if (!c) c = fs::createFile(at, part);
                    if (!c || !fs::write(c, d ? d : "", n, false)) { skip("не записались, нет места"); stop = true; return; }
                    ++files; return;
                }
                if (!c) c = fs::mkdir(at, part);
                if (!c || !c->isDir) { skip("не создаётся папка"); return; }
                at = c;
            }
            if (last) return;
            p = e + 1;
        }
    }
};

// Имена без пометки UTF-8 в архивах из Windows лежат в cp866.
void zipName(const unzip::Entry& e, char* out, int cap) {
    const u8* s = reinterpret_cast<const u8*>(e.name); int n = (int)strlen(e.name);
    if (e.utf8 || codepage::isUtf8(s, n)) { put(out, e.name, cap); return; }
    int k = codepage::toUtf8(s, n, codepage::CP866, out, cap - 1);
    out[k] = 0;
}

void fromZip(unzip::Archive& z, Target& t) {
    unzip::Entry e; z.rewind();
    while (!t.stop && z.next(e)) {
        char name[700]; zipName(e, name, sizeof(name));
        if (e.dir) { t.add(name, true, nullptr, 0); continue; }
        if (e.encrypted) { t.skip("под паролем"); continue; }
        Buf b;
        if (e.size > MAX_ARCHIVE || !b.room(e.size)) { t.skip("не хватает памяти"); continue; }
        if (!z.extract(e, b.d)) { t.skip("испорчены или сжаты незнакомым способом"); continue; }
        t.add(name, false, reinterpret_cast<char*>(b.d), e.size);
    }
}

bool cutExt(char* name) {
    static const char* const E[] = { ".tar.gz", ".tar.zst", ".tgz", ".tar", ".zip", ".gz", ".zst" };
    int n = (int)strlen(name);
    for (const char* e : E) if (hasExt(name, e)) { name[n - (int)strlen(e)] = 0; return true; }
    return false;
}
}

bool isArchiveName(const char* name) {
    static const char* const E[] = { ".zip", ".tar", ".tgz", ".gz", ".zst" };
    for (const char* e : E) if (hasExt(name, e)) return true;
    return false;
}

bool unpackArchive(fs::Node* src, fs::Node*& made, char* err, int errCap) {
    made = nullptr; err[0] = 0;
    auto fail = [&](const char* m) { put(err, m, errCap); return false; };
    fs::Node* dir = src ? src->parent : nullptr;
    if (!dir || src->isDir) return fail("это не архив");
    if (fs::readOnly(dir) || !fs::canCreateIn(dir, fs::UID_USER)) dir = userDir("Загрузки");
    if (!dir) return fail("сюда нельзя писать, скопируйте архив к себе");
    u64 n = fs::sizeOf(src);
    if (n > MAX_ARCHIVE) return fail("архив больше 512 МБ");
    Buf raw, plain;
    if (!raw.room(n)) return fail("не хватает памяти");
    if (fs::readAt(src, 0, raw.d, n) != (i64)n) return fail("архив не читается");

    const u8* d = raw.d; const char* e = nullptr; u64 got = 0;
    auto room = [&](u64 k) { return plain.room(k); };
    bool gz = untar::isGzip(d, n), zs = untar::isZstd(d, n);
    if (gz) e = untar::gunzip(d, n, room, got); else if (zs) e = untar::unzstd(d, n, room, got);
    if (e) return fail(e);
    if (gz || zs) { d = plain.d; n = got; }

    char base[200]; put(base, src->name, sizeof(base)); cutExt(base);
    if (!base[0]) put(base, "Архив", sizeof(base));
    char name[256]; unzip::Archive z;
    bool zip = !gz && !zs && z.open(d, n), tar = !zip && untar::Reader::looks(reinterpret_cast<const char*>(d), n);
    if (!zip && !tar) {
        if (!gz && !zs) return fail("не похоже на архив");
        // Один сжатый файл: имя у него то же, без .gz.
        if (!fs::find(dir, base)) put(name, base, sizeof(name)); else fs::uniqueName(dir, base, "", name, sizeof(name));
        made = fs::createFile(dir, name);
        return made && fs::write(made, reinterpret_cast<const char*>(d), n, false) ? true : fail("не записалось, нет места");
    }
    fs::uniqueName(dir, base, "", name, sizeof(name));
    made = fs::mkdir(dir, name);
    if (!made) return fail("не создаётся папка");
    Target t{ made };
    if (zip) fromZip(z, t);
    else {
        untar::Reader r(reinterpret_cast<const char*>(d), n); untar::Item it;
        while (!t.stop && r.next(it)) { if (it.isDir() || it.isFile()) t.add(it.name, it.isDir(), it.body, it.size); else t.skip("ссылки"); }
        if (r.error) t.skip(r.error);
    }
    if (t.skipped) {
        char num[12]; int k = 0, v = t.skipped; do num[k++] = (char)('0' + v % 10); while (v /= 10);
        char m[160]; int l = 0; for (const char* s = "Пропущено: "; *s;) m[l++] = *s++;
        while (k) m[l++] = num[--k];
        m[l++] = ' '; m[l++] = '('; put(m + l, t.why, (int)sizeof(m) - l - 2); l = (int)strlen(m); m[l++] = ')'; m[l] = 0;
        put(err, m, errCap);
    }
    return true;
}
}

// ЫвакОС - "Распаковать" (см. archive.hpp). Архив читается в память целиком.
#include "archive.hpp"
#include "fileutil.hpp"
#include "../lib/codepage.hpp"
#include "../lib/untar.hpp"
#include "../mem/heap.hpp"
#include "../../third_party/lzma/ya_7z.h"
#include "rarread.hpp"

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

const char* from7z(const u8* d, u64 n, Target& t) {
    const char* why = nullptr;
    ya_7z* z = ya_7z_open(d, n, MAX_ARCHIVE, &why);
    if (!z) return why;
    for (unsigned i = 0; i < ya_7z_count(z) && !t.stop; ++i) {
        char name[700]; uint64_t size; int dir; size_t got = 0;
        ya_7z_info(z, i, name, sizeof(name), &size, &dir);
        if (dir) { t.add(name, true, nullptr, 0); continue; }
        const void* p = ya_7z_data(z, i, &got, &why);
        if (p) t.add(name, false, static_cast<const char*>(p), got); else t.skip(why);
    }
    ya_7z_close(z);
    return nullptr;
}

const char* fromRar(const u8* d, u64 n, Target& t) {
    rar::Reader r(d, n);
    if (!r.ok()) return "архив повреждён";
    rar::Item it;
    int k;
    while (!t.stop && (k = r.next(it)) == 1) {
        if (it.dir) { t.add(it.name, true, nullptr, 0); continue; }
        if (it.link) { t.skip("ссылки"); continue; }
        if (it.encrypted) { t.skip("под паролем"); continue; }
        Buf b;
        if (it.size > MAX_ARCHIVE || !b.room(it.size)) { t.skip("не хватает памяти"); continue; }
        if (!r.read(b.d, it.size)) { t.skip("испорчены или сжаты незнакомым способом"); continue; }
        t.add(it.name, false, reinterpret_cast<char*>(b.d), it.size);
    }
    if (!t.stop && k < 0) {
        const char* why = it.encrypted ? "архив под паролем" : "архив повреждён или без остальных томов";
        if (!t.files) return why;
        t.skip(why);
    }
    return nullptr;
}

// Тома имя.part1.rar, part2 и дальше читаются подряд как один архив. path - любой из них.
bool joinParts(fs::Node* src, Buf& raw, u64& n, const char*& why) {
    char name[256]; put(name, src->name, sizeof(name));
    int at = -1, digits = 0;
    for (int i = 0; name[i]; ++i) if (!strncmp(name + i, ".part", 5)) at = i + 5;
    if (at < 0) return false;
    while (name[at + digits] >= '0' && name[at + digits] <= '9') ++digits;
    if (!digits || digits > 5 || !hasExt(name, ".rar")) return false;
    auto part = [&](int k) { for (int i = digits; i-- > 0; k /= 10) name[at + i] = (char)('0' + k % 10); return k ? nullptr : fs::find(src->parent, name); };
    u64 total = 0; int count = 0;
    while (fs::Node* p = part(count + 1)) { total += fs::sizeOf(p); ++count; }
    if (!count) { why = "нет первого тома"; return false; }
    if (total > MAX_ARCHIVE) { why = "архив больше 512 МБ"; return false; }
    if (!raw.room(total)) { why = "не хватает памяти"; return false; }
    n = 0;
    for (int k = 1; k <= count; ++k) {
        fs::Node* p = part(k); u64 s = p ? fs::sizeOf(p) : 0;
        if (!p || n + s > total || fs::readAt(p, 0, raw.d + n, s) != (i64)s) { why = "архив не читается"; return false; }
        n += s;
    }
    return true;
}

bool is7z(const u8* d, u64 n) { return n > 32 && !memcmp(d, "7z\xBC\xAF\x27\x1C", 6); }
bool isRar(const u8* d, u64 n) { return n > 8 && !memcmp(d, "Rar!\x1A\x07", 6); }

bool cutExt(char* name) {
    static const char* const E[] = { ".tar.gz", ".tar.zst", ".tgz", ".tar", ".zip", ".gz", ".zst", ".7z", ".rar" };
    int n = (int)strlen(name);
    for (const char* e : E) if (hasExt(name, e)) {
        n -= (int)strlen(e);
        name[n] = 0;
        // Папка тома имя.part2.rar - просто имя.
        int k = n;
        while (k > 0 && name[k - 1] >= '0' && name[k - 1] <= '9') --k;
        if (!strcmp(e, ".rar") && k < n && k > 5 && !strncmp(name + k - 5, ".part", 5)) name[k - 5] = 0;
        return true;
    }
    return false;
}
}

bool isArchiveName(const char* name) {
    static const char* const E[] = { ".zip", ".tar", ".tgz", ".gz", ".zst", ".7z", ".rar" };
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
    const char* why = nullptr;
    if (!joinParts(src, raw, n, why)) {
        if (why) return fail(why);
        if (!raw.room(n)) return fail("не хватает памяти");
        if (fs::readAt(src, 0, raw.d, n) != (i64)n) return fail("архив не читается");
    }

    const u8* d = raw.d; const char* e = nullptr; u64 got = 0;
    auto room = [&](u64 k) { return plain.room(k); };
    bool gz = untar::isGzip(d, n), zs = untar::isZstd(d, n);
    if (gz) e = untar::gunzip(d, n, room, got); else if (zs) e = untar::unzstd(d, n, room, got);
    if (e) return fail(e);
    if (gz || zs) { d = plain.d; n = got; }

    char base[200]; put(base, src->name, sizeof(base)); cutExt(base);
    if (!base[0]) put(base, "Архив", sizeof(base));
    char name[256]; unzip::Archive z;
    bool seven = is7z(d, n), rars = isRar(d, n);
    bool zip = !gz && !zs && !seven && !rars && z.open(d, n), tar = !zip && untar::Reader::looks(reinterpret_cast<const char*>(d), n);
    if (!zip && !tar && !seven && !rars) {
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
    if (seven || rars) {
        why = seven ? from7z(d, n, t) : fromRar(d, n, t);
        if (why) { fs::remove(made); made = nullptr; return fail(why); }
    } else if (zip) fromZip(z, t);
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

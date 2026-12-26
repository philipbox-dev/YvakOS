// ЫвакОС - "Сжать" в Файлах и на рабочем столе (см. archive.hpp).
// Всё собирается в памяти: файлы читаются, архив строится одним куском и пишется рядом.
#include "archive.hpp"
#include "../ui/zipwrite.hpp"
#include "../ui/core.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int MAX_ENTRIES = 4096;
constexpr u64 MAX_TOTAL = 256ull << 20;     // больше в память не берём
constexpr int PATH_CAP = 256;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Collect {
    zip::Entry* e;
    char (*names)[PATH_CAP];
    char** bufs;
    int n = 0;
    u64 total = 0;
    const char* err = nullptr;
};

// Время файла (секунды Unix) в дату и время MS-DOS.
void dosStamp(u32 unix, u16& time, u16& date) {
    i64 days = unix / 86400, secs = unix % 86400;
    // Дни от 1970 в год, месяц и день (алгоритм Хиннанта).
    days += 719468;
    i64 era = days / 146097, doe = days - era * 146097;
    i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i64 mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) ++y;
    if (y < 1980) { time = 0; date = (1 << 5) | 1; return; }
    time = (u16)(((secs / 3600) << 11) | (((secs / 60) % 60) << 5) | ((secs % 60) / 2));
    date = (u16)(((y - 1980) << 9) | (m << 5) | d);
}

void add(Collect& c, fs::Node* n, const char* prefix) {
    if (c.err) return;
    if (c.n >= MAX_ENTRIES) { c.err = "больше 4096 файлов"; return; }
    int i = c.n++;
    char* name = c.names[i];
    scopy(name, prefix, PATH_CAP);
    if (prefix[0]) { int l = (int)strlen(name); if (l < PATH_CAP - 1) { name[l] = '/'; name[l + 1] = 0; } }
    int l = (int)strlen(name);
    scopy(name + l, n->name, PATH_CAP - l);
    zip::Entry& e = c.e[i];
    e = zip::Entry{ name, nullptr, 0, n->isDir, 0, 0 };
    dosStamp(n->mtime, e.dosTime, e.dosDate);
    c.bufs[i] = nullptr;
    if (n->isDir) {
        fs::list(n);
        for (fs::Node* k = n->firstChild; k && !c.err; k = k->nextSibling) add(c, k, name);
        return;
    }
    u64 len = 0;
    char* data = fs::readTemp(n, len);
    if (!data && len) { c.err = "файл не прочитался"; return; }
    c.total += len;
    if (c.total > MAX_TOTAL) { if (data) heap::kfree(data); c.err = "больше 256 МБ"; return; }
    c.bufs[i] = data;
    e.data = reinterpret_cast<const u8*>(data);
    e.len = len;
}
}

bool compressToZip(fs::Node* src, char* outName, int outCap, char* err, int errCap) {
    if (err) err[0] = 0;
    fs::Node* dir = src ? src->parent : nullptr;
    auto fail = [&](const char* msg) { if (err) scopy(err, msg, errCap); return false; };
    if (!dir) return fail("нечего сжимать");
    if (!fs::canCreateIn(dir, fs::UID_USER)) return fail("в эту папку нельзя писать");

    Collect c;
    c.e = static_cast<zip::Entry*>(heap::kmalloc(sizeof(zip::Entry) * MAX_ENTRIES));
    c.names = static_cast<char (*)[PATH_CAP]>(heap::kmalloc((u64)PATH_CAP * MAX_ENTRIES));
    c.bufs = static_cast<char**>(heap::kmalloc(sizeof(char*) * MAX_ENTRIES));
    i32* scratch = static_cast<i32*>(heap::kmalloc(sizeof(i32) * deflate::HASH_N));
    bool ok = false;
    u8* out = nullptr;
    if (c.e && c.names && c.bufs && scratch) {
        add(c, src, "");
        if (c.err) fail(c.err);
        else {
            u64 cap = zip::bound(c.e, c.n);
            out = static_cast<u8*>(ui::allocBytes(cap));
            u64 len = out ? zip::build(c.e, c.n, out, cap, scratch) : 0;
            if (!len) fail(out ? "архив не собрался" : "мало памяти");
            else {
                char base[96]; scopy(base, src->name, sizeof(base));
                if (!src->isDir) {   // заметка.txt -> заметка.zip
                    for (int k = (int)strlen(base) - 1; k > 0; --k) if (base[k] == '.') { base[k] = 0; break; }
                }
                char name[128];
                fs::uniqueName(dir, base, ".zip", name, sizeof(name));
                fs::Node* f = fs::createFile(dir, name);
                ok = f && fs::write(f, reinterpret_cast<const char*>(out), len, false);
                if (!ok) fail("архив не записался");
                else if (outName) scopy(outName, name, outCap);
            }
        }
    } else fail("мало памяти");
    for (int i = 0; c.bufs && i < c.n; ++i) if (c.bufs[i]) heap::kfree(c.bufs[i]);
    if (out) ui::freeBytes(out);
    if (scratch) heap::kfree(scratch);
    if (c.bufs) heap::kfree(c.bufs);
    if (c.names) heap::kfree(c.names);
    if (c.e) heap::kfree(c.e);
    return ok;
}
}

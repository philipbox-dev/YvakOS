// ЫвакОС - постоянный журнал (см. journal.hpp).
// Текущий кусок загрузки держится в памяти и при каждом сбросе пишется целиком: так
// файл на флешке не читается обратно, а переписывается не больше PART_BYTES.
#include "journal.hpp"
#include "mount.hpp"
#include "ramfs.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../sched/sched.hpp"
#include "../version.hpp"

namespace yvak::journal {
namespace {
constexpr u32 FLUSH_MS = 3000;
// После запуска пишем чаще: если машина замрёт, последние строки уже на флешке.
constexpr u32 START_MS = 500, START_FLUSHES = 60;
constexpr u32 CHUNK = 16 * 1024;

Mutex g_lock;
bool g_on = false, g_full = false, g_dirty = false;
int g_number = 0, g_part = 1;
rtc::DateTime g_started{};
char g_path[160] = "";
u64 g_cursor = 0;
char g_part_buf[PART_BYTES];
u32 g_len = 0;
char g_chunk[CHUNK];

void partPath(int part, char* out, int cap) {
    char name[64];
    makeName(name, sizeof name, g_number, g_started.year, g_started.month, g_started.day,
             g_started.hour, g_started.minute, part);
    int k = 0;
    for (const char* p = DIR; *p && k < cap - 2; ++p) out[k++] = *p;
    out[k++] = '/';
    for (const char* p = name; *p && k < cap - 1; ++p) out[k++] = *p;
    out[k] = 0;
}

// Данные идут на флешку без общего замка ФС: под ним их ждал бы рабочий стол, а журнал пишется
// каждые несколько секунд. Том так не умеет (FAT32) - обычная запись.
bool rewrite(fs::Node* f) {
    fs::BigWrite b;
    if (!g_len || !fs::bigBegin(f, g_len, b)) return fs::write(f, g_part_buf, g_len, false);
    if (fs::bigPart(b, 0, g_part_buf, g_len)) return fs::bigCommit(f, b);
    fs::bigAbort(b);
    return false;
}

// Файл ищется по пути каждый раз: его могли удалить руками, и старый узел уже не жив.
bool writePart() {
    fs::Node* f = fs::lookup(g_path, nullptr);           // прежнее содержимое читать незачем
    if (!f) f = fs::writePath(g_path, g_part_buf, g_len);
    else if (!rewrite(f)) f = nullptr;
    if (f) g_dirty = false;
    // Один раз за загрузку: иначе каждая неудачная запись сама плодила бы строки журнала.
    static bool noted = false;
    if (!f && !noted) { noted = true; klog::f("журнал: запись в %s не прошла\n", g_path); }
    return f != nullptr;
}

void add(const char* data, u32 n) {
    while (n && !g_full) {
        u32 room = PART_BYTES - g_len;
        u32 k = n < room ? n : room;
        for (u32 i = 0; i < k; ++i) g_part_buf[g_len + i] = data[i];
        g_len += k;
        data += k;
        n -= k;
        g_dirty = true;
        if (g_len < PART_BYTES) break;
        // Кусок полон: дописываем его до конца строки и переносим хвост в следующий.
        u32 cut = cutAt(g_part_buf, g_len);
        u32 tail = g_len - cut;
        g_len = cut;
        writePart();
        if (g_part >= MAX_PARTS) {
            g_full = true;
            klog::f("журнал: загрузка достигла %d кусков, дальше только dmesg\n", MAX_PARTS);
            return;
        }
        ++g_part;
        partPath(g_part, g_path, sizeof g_path);
        for (u32 i = 0; i < tail; ++i) g_part_buf[i] = g_part_buf[cut + i];
        g_len = tail;
        g_dirty = true;
    }
}

void addLost(u64 lost) {
    char b[96];
    int k = 0;
    for (const char* p = "\n[журнал: "; *p; ++p) b[k++] = *p;
    char d[24];
    int n = 0;
    do { d[n++] = (char)('0' + lost % 10); lost /= 10; } while (lost);
    while (n) b[k++] = d[--n];
    for (const char* p = " байт вытеснено из кольца раньше записи]\n"; *p && k < 94; ++p) b[k++] = *p;
    add(b, (u32)k);
}

void flushLocked() {
    if (!g_on || g_full) return;
    for (;;) {
        u64 lost = 0;
        u32 n = klog::copySince(g_cursor, g_chunk, CHUNK, lost);
        g_cursor += lost + n;
        if (lost) addLost(lost);
        if (n) add(g_chunk, n);
        if (n < CHUNK || g_full) break;
    }
    if (g_dirty) writePart();
}

[[noreturn]] void thread() {
    for (u32 n = 0;; ++n) {
        sched::nap(n < START_FLUSHES ? START_MS : FLUSH_MS);
        MutexGuard g(g_lock);
        flushLocked();
    }
}

// Номер новой загрузки и уборка старых файлов.
int nextNumber(fs::Node* dir) {
    fs::list(dir);
    int newest = -1;
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
        int k = bootNumber(c->name);
        if (k > newest) newest = k;
    }
    int number = newest + 1;
    for (fs::Node* c = dir->firstChild; c;) {
        fs::Node* next = c->nextSibling;
        if (!c->isDir && shouldPrune(bootNumber(c->name), number)) fs::remove(c);
        c = next;
    }
    return number;
}
}

void start() {
    MutexGuard g(g_lock);
    if (g_on) return;
    if (!mount::homeOnDisk()) {
        klog::f("журнал: /home в памяти, постоянного журнала нет, только dmesg\n");
        return;
    }
    fs::Node* dir = fs::mkdirs(DIR);
    if (!dir) { klog::f("журнал: не создать %s\n", DIR); return; }
    {
        MutexGuard tree(fs::treeLock());
        g_number = nextNumber(dir);
    }
    g_started = rtc::local();
    g_part = 1;
    partPath(g_part, g_path, sizeof g_path);
    g_len = 0;
    const char* head = YVAK_VERSION_FULL " - журнал загрузки\n";
    u32 hl = 0;
    while (head[hl]) ++hl;
    add(head, hl);
    if (!writePart()) { klog::f("журнал: не создать %s\n", g_path); return; }
    g_on = true;
    // Всё, что ядро успело написать до этого, тоже попадает в файл: курсор с нуля.
    g_cursor = 0;
    flushLocked();
    int id = sched::create(thread, 32 * 1024);
    if (id >= 0) sched::setName(id, "Журнал");
    klog::f("журнал: пишу в %s\n", g_path);
}

void flush() {
    MutexGuard g(g_lock);
    flushLocked();
}

bool active() { return g_on; }
const char* currentPath() { return g_path; }
int currentBoot() { return g_on ? g_number : -1; }

int list(Entry* out, int cap) {
    MutexGuard tree(fs::treeLock());
    fs::Node* dir = fs::resolve(DIR, nullptr);
    if (!dir || !dir->isDir) return 0;
    fs::list(dir);
    int n = 0;
    for (fs::Node* c = dir->firstChild; c && n < cap; c = c->nextSibling) {
        int k = bootNumber(c->name);
        if (k < 0 || c->isDir) continue;
        Entry& e = out[n++];
        int i = 0;
        for (; c->name[i] && i < 63; ++i) e.name[i] = c->name[i];
        e.name[i] = 0;
        e.number = k;
        e.size = fs::sizeOf(c);
    }
    // Вставками по имени: в имени номер загрузки и номер куска, оба с нулями впереди.
    auto less = [](const Entry& a, const Entry& b) {
        for (int i = 0;; ++i) {
            if (a.name[i] != b.name[i]) return (unsigned char)a.name[i] < (unsigned char)b.name[i];
            if (!a.name[i]) return false;
        }
    };
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && less(out[j], out[j - 1]); --j) {
            Entry tmp = out[j];
            out[j] = out[j - 1];
            out[j - 1] = tmp;
        }
    return n;
}
}

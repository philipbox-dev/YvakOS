// ЫвакОС - Audias: музыкальный плеер и медиатека.

#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "spectrum.hpp"
#include "../audio/audio.hpp"
#include "../sched/sched.hpp"
#include "../lib/mutex.hpp"
#include "../ui/locale.hpp"
#include "../cpu/smp.hpp"
#include "../media/media.hpp"
#include "../fs/mount.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/image.hpp"
#include "../ai/mathf.hpp"
#include "music_cache.hpp"
#include "now_playing.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x435;
    if (c == 0x451) return 0x435;
    return c;
}
int cmpCi(const char* a, const char* b) {
    for (;;) {
        u32 ca = 0, cb = 0;
        if (!*a || !*b) return (int)(u8)*a - (int)(u8)*b;
        a += utf8Decode(a, -1, ca); b += utf8Decode(b, -1, cb);
        ca = lowerCp(ca); cb = lowerCp(cb);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
}
bool eqCi(const char* a, const char* b) { return cmpCi(a, b) == 0; }
bool containsCi(const char* hay, const char* nd) {
    if (!nd[0]) return true;
    int hl = (int)strlen(hay), nl = (int)strlen(nd);
    for (int i = 0; i < hl; i = utf8Next(hay, hl, i)) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = utf8Decode(hay + a, hl - a, ca), nb = utf8Decode(nd + b, nl - b, cb);
            if (lowerCp(ca) != lowerCp(cb)) break;
            a += na; b += nb;
        }
        if (b >= nl) return true;
    }
    return false;
}
u32 hashCi(const char* s) {
    u32 h = 2166136261u;
    while (*s) { u32 c; s += utf8Decode(s, -1, c); h = (h ^ lowerCp(c)) * 16777619u; }
    return h;
}
void timeText(u64 ms, char* out) {
    u64 s = ms / 1000;
    u64 h = s / 3600, m = (s / 60) % 60, ss = s % 60;
    char* o = out;
    auto num = [&](u64 v, bool pad) { if (pad && v < 10) *o++ = '0'; char b[12]; int n = 0; do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) *o++ = b[--n]; };
    if (h) { num(h, false); *o++ = ':'; num(m, true); } else num(m, false);
    *o++ = ':'; num(ss, true); *o = 0;
}

void countText(int n, const char* one, const char* few, const char* many, char* out) {
    char b[12]; int k = 0, v = n; do { b[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    char* o = out; while (k) *o++ = b[--k]; *o++ = ' ';
    int d = n % 10, dd = n % 100;
    const char* w = (d == 1 && dd != 11) ? one : (d >= 2 && d <= 4 && (dd < 12 || dd > 14)) ? few : many;
    scopy(o, w, 32);
}
void cat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }

template <typename C> void sortIdx(int* a, int n, C less) {
    static const int gaps[] = { 1750, 701, 301, 132, 57, 23, 10, 4, 1 };
    for (int g : gaps) {
        if (g >= n) continue;
        for (int i = g; i < n; ++i) {
            int x = a[i], j = i;
            while (j >= g && less(x, a[j - g])) { a[j] = a[j - g]; j -= g; }
            a[j] = x;
        }
    }
}

constexpr int MAX_TRK = 4096, MAX_ALB = 1024, MAX_ART = 1024, MAX_DIRS = 1024, MAX_ROOT = 12, MAX_COVERS = 400;
constexpr int THUMB = 160;

struct Trk {
    fs::Node* node;
    fs::Node* dir;
    char title[112];
    char artist[80];
    char album[80];
    u32 durMs;
    u16 no, year;
    i16 alb, art, folder;
    i8 root;
};
struct Alb {
    char name[80];
    char artist[80];
    u32 key;
    fs::Node* dir;
    int n, first;
    u32 durMs;
    u16 year;
    i16 cover;
    i8 root;
};
struct Art { char name[80]; int n, albums; i8 root; };
struct Folder { fs::Node* dir; int n; i8 root; };
struct Cover { u32 key; fs::Node* dir; Surface s; u8 state; };
constexpr int DISK_BASE = 100;      // в списке источников: диск, который ещё не просматривали
struct Root { bool used; fs::Node* node; char name[48]; const char* icon; bool removable; int tracks; };

struct Library {
    Trk* trk = nullptr; int ntrk = 0;
    Alb* alb = nullptr; int nalb = 0;
    Art* art = nullptr; int nart = 0;
    Folder* fold = nullptr; int nfold = 0;
    Cover* cov = nullptr; int ncov = 0;
    Root roots[MAX_ROOT];

    struct Pending { fs::Node* n; i8 root; u8 depth; };
    Pending stack[512]; int nstack = 0;
    Pending files[512]; int nfiles = 0;
    bool scanning = false, known = false, quiet = false;    // known - кеш уже показан, quiet - из него что-то взяли
    int sinceIndex = 0;
    int gen = 0;
    u32 mountSig = 0;
    bool ready = false;
};
Library L;

bool libInit() {
    if (L.ready) return true;
    L.trk = static_cast<Trk*>(allocBytes(sizeof(Trk) * MAX_TRK));
    L.alb = static_cast<Alb*>(allocBytes(sizeof(Alb) * MAX_ALB));
    L.art = static_cast<Art*>(allocBytes(sizeof(Art) * MAX_ART));
    L.fold = static_cast<Folder*>(allocBytes(sizeof(Folder) * MAX_DIRS));
    L.cov = static_cast<Cover*>(allocBytes(sizeof(Cover) * MAX_COVERS));
    if (!L.trk || !L.alb || !L.art || !L.fold || !L.cov) return false;
    memset(L.cov, 0, sizeof(Cover) * MAX_COVERS);
    memset(L.roots, 0, sizeof(L.roots));
    L.ready = true;
    return true;
}

u32 mountSig() {
    u32 h = 2166136261u;
    for (int i = 0; i < mount::count(); ++i) {
        const mount::Mounted* m = mount::at(i);
        h = (h ^ (u32)(m ? (u64)m->root : 0)) * 16777619u;
    }
    return h;
}

void pushDir(fs::Node* d, int root, int depth) {
    if (L.nstack < 512) L.stack[L.nstack++] = { d, (i8)root, (u8)depth };
    L.scanning = true;
}

int addRoot(fs::Node* n, const char* name, const char* icon, bool removable) {
    if (!n) return -1;
    for (int i = 0; i < MAX_ROOT; ++i) if (L.roots[i].used && L.roots[i].node == n) return i;
    for (int i = 0; i < MAX_ROOT; ++i)
        if (!L.roots[i].used) {
            Root& r = L.roots[i];
            r.used = true; r.node = n; scopy(r.name, name, sizeof(r.name)); r.icon = icon; r.removable = removable; r.tracks = 0;
            pushDir(n, i, 0);
            return i;
        }
    return -1;
}

void rebuildIndex();

void syncRoots() {
    L.mountSig = mountSig();
    L.known = false;
    bool removed = false;
    for (int i = 0; i < MAX_ROOT; ++i) {
        Root& r = L.roots[i];
        if (r.used && fs::gone(r.node)) { r.used = false; removed = true; }
    }
    if (removed) {
        int k = 0;
        for (int i = 0; i < L.ntrk; ++i) if (L.trk[i].root >= 0 && L.roots[L.trk[i].root].used && !fs::gone(L.trk[i].node)) L.trk[k++] = L.trk[i];
        L.ntrk = k;
        int s = 0;
        for (int i = 0; i < L.nstack; ++i) if (L.roots[L.stack[i].root].used) L.stack[s++] = L.stack[i];
        L.nstack = s;
        s = 0;
        for (int i = 0; i < L.nfiles; ++i) if (L.roots[L.files[i].root].used) L.files[s++] = L.files[i];
        L.nfiles = s;
        for (int i = 0; i < L.ncov; ++i)
            if (L.cov[i].dir && fs::gone(L.cov[i].dir)) { L.cov[i].s.release(); L.cov[i].dir = nullptr; L.cov[i].key = 0; L.cov[i].state = 2; }
    }
    addRoot(userDir("Музыка"), "Моя музыка", "music", false);
    if (fs::Node* m = fs::lookup("/Музыка", nullptr)) if (m->isDir) addRoot(m, "Общая музыка", "folder", false);
    for (int i = 0; i < mount::count(); ++i) {
        const mount::Mounted* m = mount::at(i);
        // Флешки просматриваем сами, а диски компьютера только по щелчку в "Источниках":
        // на них системы и исходники, а не музыка. Сетевые папки тоже: их обход занял бы сеть.
        if (m && m->used && m->root && m->removable && !m->remote) addRoot(m->root, m->name, "usb", true);
    }
    rebuildIndex();
}

void fromCache(fs::Node* f, int root, const musiccache::Entry& e, Trk& t) {
    memset(&t, 0, sizeof(t));
    t.node = f; t.dir = f->parent; t.root = (i8)root;
    scopy(t.title, e.title, sizeof(t.title));
    scopy(t.artist, e.artist, sizeof(t.artist));
    scopy(t.album, e.album, sizeof(t.album));
    t.durMs = e.ms; t.no = e.no; t.year = e.year;
}

bool readTrack(fs::Node* f, int root, Trk& t) {
    static musiccache::Entry e;                  // только поток поиска
    if (!musiccache::read(f, e)) return false;
    fromCache(f, root, e, t);
    return true;
}

// Поиск музыки. Диск читает отдельный поток: он берёт заявку (папка или файл), читает и
// отдаёт готовое. Медиатеку меняет только окно. Раньше всё шло прямо в цикле интерфейса, и
// на жёстком диске со сборками и исходниками стол стоял минуту.
enum JobState { JOB_FREE, JOB_ASKED, JOB_DONE };
struct ScanJob { volatile int state = JOB_FREE; fs::Node* node = nullptr; int root = 0, depth = 0; bool dir = false, ok = false; Trk trk; };
constexpr int SCAN_JOBS = 16;
ScanJob g_jobs[SCAN_JOBS];
// Известное с прошлых раз отдаём пачками: список появляется сразу, а диски досматриваются потом.
constexpr int KNOWN = 128;
struct KnownJob { volatile int state = JOB_FREE; int at = 0, n = 0; bool end = false; Trk trk[KNOWN]; };
KnownJob g_known;
bool g_scanThread = false;

// Обложку читает и разбирает тот же поток: с флешки это доли секунды, а то и секунды.
bool loadCover(fs::Node* track, Surface& out, int size);
void audiasStep(int dir);
struct ArtJob { volatile int state = JOB_FREE; fs::Node* node = nullptr; int size = 0, cover = -1; u32 key = 0; bool ok = false; Surface s; };
ArtJob g_albumArt, g_nowArt;
void doArt(ArtJob& j) {
    if (__atomic_load_n(&j.state, __ATOMIC_ACQUIRE) != JOB_ASKED) return;
    j.ok = loadCover(j.node, j.s, j.size);
    __atomic_store_n(&j.state, JOB_DONE, __ATOMIC_RELEASE);
}
bool artReady(ArtJob& j) { return __atomic_load_n(&j.state, __ATOMIC_ACQUIRE) == JOB_DONE; }
void askArt(ArtJob& j, fs::Node* node, int size) {
    j.node = node; j.size = size; j.ok = false; j.s = Surface();
    __atomic_store_n(&j.state, JOB_ASKED, __ATOMIC_RELEASE);
}

void doKnown() {
    KnownJob& j = g_known;
    if (__atomic_load_n(&j.state, __ATOMIC_ACQUIRE) != JOB_ASKED) return;
    static musiccache::Entry e;
    fs::Node* f = nullptr;
    j.n = 0;
    while (j.n < KNOWN && !(j.end = !musiccache::next(j.at, e, f))) fromCache(f, -1, e, j.trk[j.n++]);
    __atomic_store_n(&j.state, JOB_DONE, __ATOMIC_RELEASE);
}

[[noreturn]] void scanThread() {
    constexpr int SAVE_AFTER = 100;              // две секунды без дела - записать кеш
    int idle = 0;
    for (;;) {
        bool worked = false;
        doKnown();
        for (ScanJob& j : g_jobs) {
            doArt(g_nowArt); doArt(g_albumArt);
            if (__atomic_load_n(&j.state, __ATOMIC_ACQUIRE) != JOB_ASKED) continue;
            j.ok = !fs::gone(j.node) && (j.dir ? fs::list(j.node) : readTrack(j.node, j.root, j.trk));
            __atomic_store_n(&j.state, JOB_DONE, __ATOMIC_RELEASE);
            worked = true;
        }
        idle = worked ? 0 : idle + 1;
        if (idle == SAVE_AFTER) musiccache::save();
        if (!worked) sched::nap(20);
    }
}

bool startScanThread() {
    if (g_scanThread) return true;
    int id = sched::create(scanThread, 256 * 1024);
    if (id < 0) return false;
    sched::setName(id, "Поиск музыки");
    int cpus = smp::count();
    if (cpus > 1) sched::setCpuMask(id, (cpus >= 32 ? ~0u : (1u << cpus) - 1) & ~1u);
    return g_scanThread = true;
}

void addTrack(const Trk& t) {
    if (L.ntrk >= MAX_TRK) return;
    for (int i = 0; i < L.ntrk; ++i) if (L.trk[i].node == t.node) return;
    L.trk[L.ntrk++] = t;
    ++L.sinceIndex;
}

int findCover(u32 key, fs::Node* dir) {
    for (int i = 0; i < L.ncov; ++i) if (L.cov[i].key == key && L.cov[i].dir == dir) return i;
    if (L.ncov < MAX_COVERS) {
        Cover& c = L.cov[L.ncov];
        memset(&c, 0, sizeof(c));
        c.key = key; c.dir = dir;
        return L.ncov++;
    }
    return -1;
}

void rebuildIndex() {
    L.nalb = L.nart = L.nfold = 0;
    for (int i = 0; i < MAX_ROOT; ++i) L.roots[i].tracks = 0;
    for (int i = 0; i < L.ntrk; ++i) {
        Trk& t = L.trk[i];
        if (t.root >= 0) L.roots[t.root].tracks++;

        u32 key = hashCi(t.album);
        int a = -1;
        for (int k = 0; k < L.nalb; ++k)
            if (L.alb[k].key == key && (L.alb[k].dir == t.dir || eqCi(L.alb[k].artist, t.artist)) && eqCi(L.alb[k].name, t.album)) { a = k; break; }
        if (a < 0 && L.nalb < MAX_ALB) {
            a = L.nalb++;
            Alb& al = L.alb[a];
            memset(&al, 0, sizeof(al));
            scopy(al.name, t.album, sizeof(al.name));
            scopy(al.artist, t.artist, sizeof(al.artist));
            al.key = key; al.dir = t.dir; al.first = i; al.root = t.root;
            al.cover = (i16)findCover(key, t.dir);
        }
        if (a >= 0) {
            Alb& al = L.alb[a];
            if (al.n && !eqCi(al.artist, t.artist) && t.artist[0]) scopy(al.artist, "Разные исполнители", sizeof(al.artist));
            if (!al.artist[0] && t.artist[0]) scopy(al.artist, t.artist, sizeof(al.artist));
            al.n++; al.durMs += t.durMs;
            if (t.year && (!al.year || t.year < al.year)) al.year = t.year;

            if (t.no && (!L.trk[al.first].no || t.no < L.trk[al.first].no)) al.first = i;
        }
        t.alb = (i16)a;

        const char* an = t.artist[0] ? t.artist : "Неизвестный исполнитель";
        int r = -1;
        for (int k = 0; k < L.nart; ++k) if (eqCi(L.art[k].name, an)) { r = k; break; }
        if (r < 0 && L.nart < MAX_ART) { r = L.nart++; scopy(L.art[r].name, an, sizeof(L.art[r].name)); L.art[r].n = 0; L.art[r].albums = 0; L.art[r].root = t.root; }
        if (r >= 0) L.art[r].n++;
        t.art = (i16)r;

        int f = -1;
        for (int k = 0; k < L.nfold; ++k) if (L.fold[k].dir == t.dir) { f = k; break; }
        if (f < 0 && L.nfold < MAX_DIRS) { f = L.nfold++; L.fold[f].dir = t.dir; L.fold[f].n = 0; L.fold[f].root = t.root; }
        if (f >= 0) L.fold[f].n++;
        t.folder = (i16)f;
    }
    for (int a = 0; a < L.nalb; ++a) {
        const Trk& t = L.trk[L.alb[a].first];
        if (t.art >= 0) L.art[t.art].albums++;
    }
    L.sinceIndex = 0;
    ++L.gen;
}

bool isAudioFile(fs::Node* c) { return !c->isDir && media::isAudioName(c->name); }

void takeFolder(const ScanJob& j) {
    MutexTry tree(fs::treeLock());
    if (!tree.ok) { pushDir(j.node, j.root, j.depth); return; }     // замок занят: папка уже прочитана, зайдём ещё раз
    for (fs::Node* c = j.node->firstChild; c; c = c->nextSibling) {
        if (c->name[0] == '.' || (j.depth == 0 && !strcmp(c->name, "linux"))) continue;
        if (c->isDir) { if (j.depth < 10 && L.nstack < 512) L.stack[L.nstack++] = { c, (i8)j.root, (u8)(j.depth + 1) }; }
        else if (isAudioFile(c) && L.nfiles < 512) L.files[L.nfiles++] = { c, (i8)j.root, 0 };
    }
}

int rootOf(fs::Node* n) {
    int best = -1;
    for (int i = 0; i < MAX_ROOT; ++i)
        if (L.roots[i].used && fs::isAncestor(L.roots[i].node, n) && (best < 0 || fs::isAncestor(L.roots[best].node, L.roots[i].node))) best = i;
    return best;
}

void takeKnown() {
    KnownJob& j = g_known;
    const int state = __atomic_load_n(&j.state, __ATOMIC_ACQUIRE);
    if (state == JOB_ASKED) return;
    if (state == JOB_DONE) {
        for (int i = 0; i < j.n; ++i) {
            Trk& t = j.trk[i];
            if (fs::gone(t.node) || (t.root = (i8)rootOf(t.node)) < 0) continue;
            addTrack(t);
            L.quiet = true;
        }
        j.state = JOB_FREE;
        if (L.sinceIndex) rebuildIndex();
        if (j.end) { j.at = 0; j.end = false; L.known = true; return; }
    } else { j.at = 0; j.end = false; }
    __atomic_store_n(&j.state, JOB_ASKED, __ATOMIC_RELEASE);
}

void scanStep() {
    if (!L.scanning || !startScanThread()) return;
    if (!L.known) { takeKnown(); return; }
    bool busy = false;
    for (ScanJob& j : g_jobs) {
        int state = __atomic_load_n(&j.state, __ATOMIC_ACQUIRE);
        if (state == JOB_ASKED) { busy = true; continue; }
        if (state == JOB_DONE) {
            if (j.ok && L.roots[j.root].used && !fs::gone(j.node)) { if (j.dir) takeFolder(j); else addTrack(j.trk); }
            j.state = JOB_FREE;
        }
        // Файлы вперёд папок: очередь файлов не переполняется, и треки появляются сразу.
        bool dir = !L.nfiles;
        if (dir && !L.nstack) continue;
        Library::Pending p = dir ? L.stack[--L.nstack] : L.files[--L.nfiles];
        if (!L.roots[p.root].used || fs::gone(p.n)) continue;
        j.node = p.n; j.root = p.root; j.depth = p.depth; j.dir = dir; j.ok = false;
        __atomic_store_n(&j.state, JOB_ASKED, __ATOMIC_RELEASE);
        busy = true;
    }
    if (!busy && !L.nfiles && !L.nstack) { L.scanning = false; rebuildIndex(); return; }
    if (L.sinceIndex >= 48) rebuildIndex();
}

bool decodeScaled(const u8* data, u64 len, Surface& out, int size) {
    Surface full;
    if (!decodeImage(data, len, full)) return false;
    bool ok = out.alloc(size, size);
    if (ok) scaleInto(full, out, true);
    full.release();
    return ok;
}

bool isCoverName(const char* n) {
    static const char* names[] = { "cover", "folder", "front", "albumart", "album", "обложка" };
    char base[64]; int k = 0;
    for (; n[k] && n[k] != '.' && k < 63; ++k) base[k] = n[k];
    base[k] = 0;
    for (const char* x : names) {
        int l = (int)strlen(x);
        char pre[64]; scopy(pre, base, l + 1);
        if (eqCi(pre, x)) return true;
    }
    return false;
}
bool isImageName(const char* n) { return hasExt(n, ".jpg") || hasExt(n, ".jpeg") || hasExt(n, ".png") || hasExt(n, ".JPG") || hasExt(n, ".PNG") || hasExt(n, ".JPEG"); }

bool loadImageFile(fs::Node* f, Surface& out, int size) {
    u64 n = fs::sizeOf(f);
    if (!n || n > 12u * 1024 * 1024) return false;
    u8* buf = static_cast<u8*>(allocBytes(n));
    if (!buf) return false;
    bool ok = fs::readAt(f, 0, buf, n) == (i64)n && decodeScaled(buf, n, out, size);
    freeBytes(buf);
    return ok;
}

bool loadCover(fs::Node* track, Surface& out, int size) {
    if (!track || fs::gone(track)) return false;
    media::Source* s = media::fsrc::openNode(track);
    media::Tags tg;
    bool ok = false;
    if (s && media::readTags(s, track->name, tg, true) && tg.cover) ok = decodeScaled(tg.cover, tg.coverLen, out, size);
    if (tg.cover) freeBytes(tg.cover);
    delete s;
    if (ok) return true;

    fs::Node* dir = track->parent;
    if (!dir) return false;
    constexpr int MAX_NAMED = 8;
    fs::Node *any = nullptr, *named[MAX_NAMED];
    int nimg = 0, nnamed = 0;
    fs::list(dir);
    {
        MutexGuard tree(fs::treeLock());
        for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
            if (c->isDir || !isImageName(c->name)) continue;
            if (nnamed < MAX_NAMED && isCoverName(c->name)) named[nnamed++] = c;
            any = c; ++nimg;
        }
    }
    for (int i = 0; i < nnamed; ++i) if (loadImageFile(named[i], out, size)) return true;
    return nimg == 1 && !nnamed && loadImageFile(any, out, size);
}

const u32 kArtColors[] = { 0xF0729A, 0xF2B229, 0x5B95E8, 0x3CBFA2, 0xF29155, 0xA27BEA, 0x6CCB6A, 0x45B3D1 };

void paintArt(Painter& p, Rect r, const Surface* s, u32 seed, float rad) {
    const Theme& t = theme();
    if (s && s->px) p.blitScaledRound(*s, r, rad);
    else {
        p.fillRound(r, rad, rgb(kArtColors[seed % 8]));
        int is = r.w >= 120 ? 48 : r.w >= 60 ? 32 : r.w >= 40 ? 20 : 16;
        p.iconCentered("disc-3", is, r, rgb(0x161B26));
    }
    p.strokeRound(r, rad, r.w >= 100 ? 3.0f : 2.0f, t.ink);
}

Spectrum g_spec;

void paintSpectrum(Painter& p, Rect r, int bands, bool big) {
    const Theme& t = theme();
    if (!g_spec.init) g_spec.setup();
    int gap = big ? 6 : 3;
    int bw = (r.w - gap * (bands - 1)) / bands;
    if (bw < 2) return;
    int x = r.x + (r.w - (bw * bands + gap * (bands - 1))) / 2;
    for (int i = 0; i < bands; ++i, x += bw + gap) {
        int b0 = i * BANDS / bands, b1 = (i + 1) * BANDS / bands;
        float lv = 0, pk = 0;
        for (int b = b0; b < b1; ++b) { if (g_spec.level[b] > lv) lv = g_spec.level[b]; if (g_spec.peak[b] > pk) pk = g_spec.peak[b]; }
        int h = (int)(lv * (r.h - 6));
        if (h < 3) continue;
        Rect bar(x, r.bottom() - h, bw, h);
        p.fill(bar, t.textDim);
        (void)pk;
    }
}

enum Page { P_NOW, P_TRACKS, P_ALBUMS, P_ARTISTS, P_FOLDERS, P_QUEUE, P_ALBUM, P_ARTIST, P_FOLDER };
enum Ctl { C_NONE, C_SHUFFLE, C_PREV, C_PLAY, C_NEXT, C_REPEAT, C_SEEK, C_COVER, C_MUTE };
constexpr int MAX_Q = 4096;

class Audias;
Audias* g_inst = nullptr;

class Audias : public Form {
public:
    static constexpr int NAV_W = 236, TOP_H = 72, BAR_H = 112, DETAIL_H = 214;
    NavList* nav;
    TextField* search;
    ListView* list;
    Slider* vol;
    Button *bPlayAll, *bShuffleAll, *bQueueAll, *bBack, *bOpenDir;
    int page = P_ALBUMS, prevPage = P_ALBUMS;
    int rootFilter = -1;
    int sel = -1;

    u32 selKey = 0; fs::Node* selDir = nullptr; char selName[80] = "";
    int navRootBase = 0;
    int navRootMap[MAX_ROOT];
    int* order = nullptr; int norder = 0;
    int* albOrder = nullptr; int nalbOrder = 0;
    int sortCol = -1; bool sortDesc = false;
    int libGen = -1;

    fs::Node** q = nullptr; int qn = 0, qpos = -1;
    bool shuffle = false; int repeat = 0;

    int plGen = -1; fs::Node* plCur = nullptr;
    Surface nowArt; fs::Node* nowArtFor = nullptr; bool nowArtTried = false;

    ScrollBar gsb;
    int gHover = -1;
    int wantCover = -1;

    Rect ctl[10]; int hoverCtl = C_NONE, pressCtl = C_NONE;
    Rect seekR, coverR;
    bool seekDrag = false; u64 seekPreview = 0;
    u64 lastMountCheck = 0;
    char status[96];

    Audias(const char* arg) : Form("Audias", 1240, 780) {
        minW = 760; minH = 520;
        Audias* self = this;
        libInit();
        order = static_cast<int*>(allocBytes(sizeof(int) * MAX_TRK));
        albOrder = static_cast<int*>(allocBytes(sizeof(int) * MAX_ALB));
        q = static_cast<fs::Node**>(allocBytes(sizeof(fs::Node*) * MAX_Q));
        status[0] = 0;

        nav = add(new NavList());
        nav->itemH = 38;
        nav->onSelect = [self](int i) { self->navPick(i); };

        search = add(new TextField("Поиск: название, исполнитель, альбом"));
        scopy(search->icon, "search", sizeof(search->icon));
        search->onChange = [self]() { self->rebuild(); };

        list = add(new ListView());
        list->rowH = 44;
        list->paintRow = [self](Painter& p, int i, Rect r, bool s, bool h) { self->paintRow(p, i, r, s, h); };
        list->count = [self]() { return self->norder; };
        list->paintHeader = [self](Painter& p, Rect r) { self->paintHeader(p, r); };
        list->onHeaderClick = [self](int x) { self->headerClick(x); };
        list->onActivate = [self](int i) { self->activate(i); };
        list->onContext = [self](int i, int x, int y) { self->context(i, x, y); };
        list->onKeyExtra = [self](const KeyEvent& e) { return self->playerKey(e); };

        vol = add(new Slider(0, 100, cfgInt("audias.vol", 80)));
        vol->onChange = [self]() { audio::streamSetVolume(self->vol->value); setCfgInt("audias.vol", self->vol->value); self->invalidate(self->barRect()); };
        audio::streamSetVolume(vol->value);

        bPlayAll = add(new Button("Слушать", BTN_PRIMARY, "play"));
        bPlayAll->onClick = [self]() { self->playList(0, false); };
        bShuffleAll = add(new Button("Перемешать", BTN_SECONDARY, "shuffle"));
        bShuffleAll->onClick = [self]() { self->playList(-1, true); };
        bQueueAll = add(new Button("В очередь", BTN_SECONDARY, "list-plus"));
        bQueueAll->onClick = [self]() { for (int i = 0; i < self->norder; ++i) self->enqueue(L.trk[self->order[i]].node, false); self->invalidate(); };
        bBack = add(new Button("Назад", BTN_GHOST, "arrow-left"));
        bBack->onClick = [self]() { self->go(self->prevPage); };
        bOpenDir = add(new Button("Открыть папку \"Музыка\"", BTN_SECONDARY, "folder-open"));
        bOpenDir->onClick = []() { fs::Node* m = userDir("Музыка"); if (m) { char p[256]; fs::pathOf(m, p, sizeof(p)); launch("files", p); } };

        shuffle = cfgInt("audias.shuffle", 0) != 0;
        repeat = cfgInt("audias.repeat", 0);
        syncRoots();
        buildNav();
        setTimer(33);
        go(P_ALBUMS);
        layout();
        setFocus(list);
        if (arg && arg[0]) openArg(arg);
        g_inst = this;
    }

    ~Audias() override {
        if (g_inst == this) g_inst = nullptr;
        nowArt.release();
        if (order) freeBytes(order);
        if (albOrder) freeBytes(albOrder);
        if (q) freeBytes(q);
    }

    // Голосовое из Ывакграма или звук другой программы закрытие окна не трогает.
    bool onCloseRequest() override { if (mine()) player::stop(); return true; }
    bool mine() const { return player::stepper() == audiasStep; }

    void buildNav() {
        int keepPage = page, keepRoot = rootFilter;
        nav->n = 0;
        nav->add("Медиатека", "", true);
        nav->add("Сейчас играет", "audio-lines");
        nav->add("Треки", "list-music");
        nav->add("Альбомы", "disc-3");
        nav->add("Исполнители", "mic-vocal");
        nav->add("Папки", "folder");
        nav->add("Очередь", "list-end");
        nav->add("Источники", "", true);
        navRootBase = nav->n;
        nav->add("Везде", "library");
        int k = 0;
        for (int i = 0; i < MAX_ROOT; ++i) {
            if (!L.roots[i].used) continue;
            int idx = nav->add(L.roots[i].name, L.roots[i].icon);
            char b[12]; int v = L.roots[i].tracks, n = 0; char tt[12]; do { tt[n++] = (char)('0' + v % 10); v /= 10; } while (v); int o = 0; while (n) b[o++] = tt[--n]; b[o] = 0;
            scopy(nav->items[idx].badge, b, sizeof(nav->items[idx].badge));
            navRootMap[k++] = i;
        }
        for (int i = 0; i < mount::count() && k < MAX_ROOT; ++i) {
            const mount::Mounted* m = mount::at(i);
            if (!m || m->removable || !m->root) continue;
            bool known = false;
            for (const Root& r : L.roots) known = known || (r.used && r.node == m->root);
            if (known) continue;
            int idx = nav->add(m->name, "hard-drive");
            if (idx < 0) break;
            scopy(nav->items[idx].badge, ui::locale::english ? "scan" : "найти", sizeof(nav->items[idx].badge));
            navRootMap[k++] = DISK_BASE + i;
        }
        for (; k < MAX_ROOT; ++k) navRootMap[k] = -1;
        page = keepPage; rootFilter = keepRoot;
        if (rootFilter >= 0 && !L.roots[rootFilter].used) rootFilter = -1;
        syncNavSel();
    }
    void syncNavSel() {
        int pg = page == P_ALBUM ? P_ALBUMS : page == P_ARTIST ? P_ARTISTS : page == P_FOLDER ? P_FOLDERS : page;
        nav->selected = 1 + pg;
        nav->invalidate();
    }
    void navPick(int i) {
        if (i >= 1 && i <= 6) { go(i - 1); return; }
        if (i >= navRootBase) {
            int k = i - navRootBase;
            int root = k == 0 ? -1 : navRootMap[k - 1];
            if (root >= DISK_BASE) {
                const mount::Mounted* m = mount::at(root - DISK_BASE);
                root = m && m->root ? addRoot(m->root, m->name, "hard-drive", false) : -1;
                buildNav();
            }
            rootFilter = root;
            if (page == P_NOW || page == P_QUEUE) page = P_ALBUMS;
            if (page >= P_ALBUM) page = page == P_ALBUM ? P_ALBUMS : page == P_ARTIST ? P_ARTISTS : P_FOLDERS;
            go(page);
            nav->selected = i;
            nav->invalidate();
        }
    }
    void go(int pg) {
        if (pg < P_ALBUM && page < P_ALBUM) prevPage = pg;
        page = pg;
        sortCol = -1; sortDesc = false;
        gsb.pos = 0;
        list->reset();
        rebuild();
        syncNavSel();
        layout();
        invalidate();
    }
    void openDetail(int pg, int idx) {
        prevPage = page < P_ALBUM ? page : prevPage;
        page = pg; sel = idx;
        if (pg == P_ALBUM) { selKey = L.alb[idx].key; selDir = L.alb[idx].dir; scopy(selName, L.alb[idx].artist, sizeof(selName)); }
        else if (pg == P_ARTIST) scopy(selName, L.art[idx].name, sizeof(selName));
        else if (pg == P_FOLDER) selDir = L.fold[idx].dir;
        sortCol = -1; list->reset();
        rebuild(); syncNavSel(); layout(); invalidate();
    }
    void openArg(const char* path) {
        fs::Node* f = fs::lookup(path, nullptr);
        if (!f) return;
        if (f->isDir) return;

        qn = 0;
        if (f->parent) { fs::list(f->parent); for (fs::Node* c = f->parent->firstChild; c && qn < MAX_Q; c = c->nextSibling) if (isAudioFile(c)) q[qn++] = c; }

        for (int i = 1; i < qn; ++i) {
            fs::Node* x = q[i]; int j = i - 1;
            while (j >= 0 && cmpCi(q[j]->name, x->name) > 0) { q[j + 1] = q[j]; --j; }
            q[j + 1] = x;
        }
        qpos = -1;
        for (int i = 0; i < qn; ++i) if (q[i] == f) qpos = i;
        if (qpos < 0) { q[0] = f; qn = 1; qpos = 0; }
        startCurrent();
        go(P_NOW);
    }

    bool rowVisible(const Trk& t, const char* qs) const {
        if (rootFilter >= 0 && t.root != rootFilter) return false;
        if (qs[0] && !containsCi(t.title, qs) && !containsCi(t.artist, qs) && !containsCi(t.album, qs)) return false;
        return true;
    }

    bool resolveSel() {
        sel = -1;
        if (page == P_ALBUM) { for (int a = 0; a < L.nalb; ++a) if (L.alb[a].key == selKey && (L.alb[a].dir == selDir || eqCi(L.alb[a].artist, selName))) { sel = a; break; } }
        else if (page == P_ARTIST) { for (int a = 0; a < L.nart; ++a) if (eqCi(L.art[a].name, selName)) { sel = a; break; } }
        else if (page == P_FOLDER) { for (int f = 0; f < L.nfold; ++f) if (L.fold[f].dir == selDir) { sel = f; break; } }
        return sel >= 0;
    }

    void rebuild() {
        if (libGen != L.gen && detailPage() && !resolveSel()) { libGen = L.gen; go(prevPage); return; }
        libGen = L.gen;
        gHover = -1;
        const char* qs = search->value();
        norder = 0; nalbOrder = 0;
        switch (page) {
            case P_TRACKS: case P_ALBUM: case P_ARTIST: case P_FOLDER:
                for (int i = 0; i < L.ntrk; ++i) {
                    const Trk& t = L.trk[i];
                    if (page == P_ALBUM && t.alb != sel) continue;
                    if (page == P_ARTIST && t.art != sel) continue;
                    if (page == P_FOLDER && t.folder != sel) continue;
                    if (rowVisible(t, page == P_TRACKS ? qs : "")) order[norder++] = i;
                }
                sortTracks();
                break;
            case P_ALBUMS:
                for (int a = 0; a < L.nalb; ++a) {
                    const Alb& al = L.alb[a];
                    if (rootFilter >= 0 && al.root != rootFilter) continue;
                    if (qs[0] && !containsCi(al.name, qs) && !containsCi(al.artist, qs)) continue;
                    albOrder[nalbOrder++] = a;
                }
                sortIdx(albOrder, nalbOrder, [](int a, int b) {
                    int c = cmpCi(L.alb[a].artist, L.alb[b].artist);
                    if (c) return c < 0;
                    if (L.alb[a].year != L.alb[b].year) return L.alb[a].year < L.alb[b].year;
                    return cmpCi(L.alb[a].name, L.alb[b].name) < 0;
                });
                break;
            case P_ARTISTS:
                for (int a = 0; a < L.nart; ++a) {
                    if (rootFilter >= 0 && L.art[a].root != rootFilter) continue;
                    if (qs[0] && !containsCi(L.art[a].name, qs)) continue;
                    order[norder++] = a;
                }
                sortIdx(order, norder, [](int a, int b) { return cmpCi(L.art[a].name, L.art[b].name) < 0; });
                break;
            case P_FOLDERS:
                for (int f = 0; f < L.nfold; ++f) {
                    if (rootFilter >= 0 && L.fold[f].root != rootFilter) continue;
                    if (qs[0] && !containsCi(L.fold[f].dir->name, qs)) continue;
                    order[norder++] = f;
                }
                sortIdx(order, norder, [](int a, int b) { return cmpCi(L.fold[a].dir->name, L.fold[b].dir->name) < 0; });
                break;
            case P_QUEUE:
                for (int i = 0; i < qn; ++i) order[norder++] = i;
                break;
            default: break;
        }
        if (list->selected >= norder) list->selected = norder - 1;
        gsb.content = 0;
        invalidate();
    }

    void sortTracks() {
        int col = sortCol;
        bool desc = sortDesc;
        auto natural = [this](int a, int b) {
            const Trk& x = L.trk[a]; const Trk& y = L.trk[b];
            if (page == P_TRACKS) { int c = cmpCi(x.title, y.title); if (c) return c < 0; return a < b; }
            if (page == P_ARTIST) { int c = cmpCi(x.album, y.album); if (c) return c < 0; }
            if (x.no != y.no) return (x.no ? x.no : 9999) < (y.no ? y.no : 9999);
            return cmpCi(x.node->name, y.node->name) < 0;
        };
        if (col < 0) { sortIdx(order, norder, natural); return; }
        sortIdx(order, norder, [col, desc](int a, int b) {
            const Trk& x = L.trk[a]; const Trk& y = L.trk[b];
            int c = 0;
            if (col == 0) c = (int)x.no - (int)y.no;
            else if (col == 1) c = cmpCi(x.title, y.title);
            else if (col == 2) c = cmpCi(x.artist, y.artist);
            else if (col == 3) c = cmpCi(x.album, y.album);
            else c = x.durMs < y.durMs ? -1 : x.durMs > y.durMs ? 1 : 0;
            if (!c) c = a - b;
            return desc ? c > 0 : c < 0;
        });
    }

    bool trackPage() const { return page == P_TRACKS || page == P_ALBUM || page == P_ARTIST || page == P_FOLDER || page == P_QUEUE; }
    bool detailPage() const { return page == P_ALBUM || page == P_ARTIST || page == P_FOLDER; }

    int findTrack(fs::Node* n) const { for (int i = 0; i < L.ntrk; ++i) if (L.trk[i].node == n) return i; return -1; }

    void playList(int from, bool shuf) {
        if (!norder || !trackPage()) return;
        qn = 0;
        for (int i = 0; i < norder && qn < MAX_Q; ++i) q[qn++] = page == P_QUEUE ? q[order[i]] : L.trk[order[i]].node;
        if (from < 0) from = shuf ? (int)(pit::ticks() % (u64)qn) : 0;
        qpos = from;
        if (shuf || shuffle) { shuffle = true; setCfgInt("audias.shuffle", 1); shuffleRest(true); }
        startCurrent();
    }

    void shuffleRest(bool moveCurFirst) {
        if (qn < 2) return;
        if (moveCurFirst && qpos > 0) { fs::Node* t = q[0]; q[0] = q[qpos]; q[qpos] = t; qpos = 0; }
        u32 s = (u32)pit::ticks() * 2654435761u + 12345;
        for (int i = qn - 1; i > qpos + 1; --i) {
            s = s * 1103515245u + 12345u;
            int j = qpos + 1 + (int)((s >> 8) % (u32)(i - qpos));
            fs::Node* t = q[i]; q[i] = q[j]; q[j] = t;
        }
    }
    void enqueue(fs::Node* n, bool next) {
        if (qn >= MAX_Q || !n) return;
        int at = next && qpos >= 0 ? qpos + 1 : qn;
        for (int i = qn; i > at; --i) q[i] = q[i - 1];
        q[at] = n; ++qn;
        if (qpos < 0 && !player::active()) { qpos = at; startCurrent(); }
        updateNext();
        if (page == P_QUEUE) rebuild();
    }
    void startCurrent() {
        if (qpos < 0 || qpos >= qn) return;
        if (!player::play(q[qpos])) {
            notify("Audias", player::lastError(), "app-audias", N_WARN);
            return;
        }
        player::setStep(audiasStep);
        if (player::speed() != 100) player::setSpeed(100);
        plCur = q[qpos]; plGen = player::gen();
        updateNext();
        invalidate();
    }
    int nextIndex() const {
        if (qn == 0 || qpos < 0) return -1;
        if (repeat == 2) return qpos;
        if (qpos + 1 < qn) return qpos + 1;
        return repeat == 1 ? 0 : -1;
    }
    void updateNext() {
        if (!mine()) return;
        int n = nextIndex();
        player::setNext(n >= 0 ? q[n] : nullptr);
    }
    void step(int d) {
        if (!qn) return;
        if (d < 0 && player::posMs() > 3000) { player::seekMs(0); return; }
        int n = qpos + d;
        if (n < 0) n = repeat == 1 ? qn - 1 : 0;
        if (n >= qn) { if (repeat == 1) n = 0; else return; }
        qpos = n;
        startCurrent();
    }
    void togglePlay() {
        if (player::active()) player::pause(!player::paused());
        else if (qn) { if (qpos < 0 || qpos >= qn) qpos = 0; startCurrent(); }
        else if (trackPage() && norder) playList(list->selected >= 0 ? list->selected : 0, false);
        else if (page == P_ALBUMS && nalbOrder) { openDetail(P_ALBUM, albOrder[0]); playList(0, false); }
        invalidate(barRect());
    }

    void syncPlayer() {
        if (player::gen() == plGen) return;
        plGen = player::gen();
        fs::Node* cur = player::current();
        if (cur && cur != plCur && mine()) {
            int n = nextIndex();
            if (n >= 0 && q[n] == cur) qpos = n;
            else for (int i = 0; i < qn; ++i) if (q[i] == cur) { qpos = i; break; }
            updateNext();
        }
        plCur = cur;
        invalidate();
    }

    Rect barRect() const { return Rect(0, clientH() - BAR_H, clientW(), BAR_H); }
    Rect contentR() const { return Rect(NAV_W + 2, TOP_H, clientW() - NAV_W - 2, clientH() - TOP_H - BAR_H); }

    void layout() override {
        int W = clientW(), H = clientH();
        nav->setRect(Rect(0, 64, NAV_W, H - 64 - BAR_H - 44));
        search->setRect(Rect(W - 16 - imin(340, W / 3), 18, imin(340, W / 3), 36));
        search->visible = page != P_NOW && page != P_QUEUE && !detailPage();
        Rect c = contentR();
        bool det = detailPage();
        bool lst = trackPage() || page == P_ARTISTS || page == P_FOLDERS;
        list->visible = lst && (L.ntrk || page == P_QUEUE);
        list->headerH = trackPage() ? 36 : 0;
        list->rowH = page == P_ARTISTS || page == P_FOLDERS ? 56 : 44;
        if (det) list->setRect(Rect(c.x + 8, c.y + DETAIL_H - TOP_H + 10, c.w - 16, c.h - (DETAIL_H - TOP_H) - 10));
        else list->setRect(Rect(c.x + 8, c.y + 4, c.w - 16, c.h - 4));
        scopy(list->emptyText, page == P_QUEUE ? "Очередь пуста." : "Ничего не найдено", sizeof(list->emptyText));
        bBack->visible = det;
        bBack->setRect(Rect(c.x + 16, 18, 104, 36));
        bPlayAll->visible = bShuffleAll->visible = bQueueAll->visible = det || page == P_TRACKS;
        int by = det ? DETAIL_H - 52 : 18;
        int bx = det ? NAV_W + 2 + 24 + (page == P_ALBUM ? 140 + 24 : 0) : headerEnd() + 24;

        if (page == P_TRACKS && bx + 3 * 150 > search->r.x - 12) { bQueueAll->visible = false; if (bx + 2 * 150 > search->r.x - 12) bShuffleAll->visible = false; if (bx + 140 > search->r.x - 12) bPlayAll->visible = false; }
        bPlayAll->setRect(Rect(bx, by, 132, 38));
        bShuffleAll->setRect(Rect(bx + 144, by, 150, 38));
        bQueueAll->setRect(Rect(bx + 306, by, 140, 38));
        bOpenDir->visible = !L.ntrk && !L.scanning && page != P_NOW && page != P_QUEUE;
        bOpenDir->setRect(Rect(c.x + (c.w - 280) / 2, c.y + c.h / 2 + 40, 280, 40));

        Rect b = barRect();
        vol->setRect(Rect(W - 16 - 130, b.y + 66, 130, 28));
    }

    int headerEnd() const {
        static const char* titles[] = { "Сейчас играет", "Треки", "Альбомы", "Исполнители", "Папки", "Очередь" };
        if (page > P_QUEUE) return NAV_W + 2;
        const Fonts& F = fonts();
        char sub[48] = "";
        if (page == P_TRACKS || page == P_QUEUE) countText(norder, "трек", "трека", "треков", sub);
        return contentR().x + 24 + textWidth(F.headerBold, titles[page]) + 14 + textWidth(F.body, sub);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (libGen != L.gen) rebuild();
        int W = clientW(), H = clientH();

        p.fill(Rect(0, 0, NAV_W, H - BAR_H), t.sidebar);
        p.fill(Rect(NAV_W, 0, 2, H - BAR_H), t.ink);
        p.icon("app-audias", 32, 20, 18);
        p.text(62, 22, "Audias", F.title, t.text);

        {
            char s[96];
            countText(L.ntrk, "трек", "трека", "треков", s);
            if (L.scanning && !L.quiet) cat(s, " · ищу…", sizeof(s));
            p.textIn(Rect(20, H - BAR_H - 40, NAV_W - 30, 30), s, F.small, L.scanning && !L.quiet ? t.accent : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        Rect c = contentR();
        if (!detailPage()) {
            static const char* titles[] = { "Сейчас играет", "Треки", "Альбомы", "Исполнители", "Папки", "Очередь" };
            int tx = p.text(c.x + 24, 16, titles[page], F.headerBold, t.text);
            char sub[48] = "";
            if (page == P_TRACKS || page == P_QUEUE) countText(norder, "трек", "трека", "треков", sub);
            else if (page == P_ALBUMS) countText(nalbOrder, "альбом", "альбома", "альбомов", sub);
            else if (page == P_ARTISTS) countText(norder, "исполнитель", "исполнителя", "исполнителей", sub);
            else if (page == P_FOLDERS) countText(norder, "папка", "папки", "папок", sub);
            if (sub[0]) p.text(tx + 14, 30, sub, F.body, t.textDim);
            if (rootFilter >= 0 && page != P_NOW && page != P_QUEUE) {
                int sx = tx + 14 + (sub[0] ? textWidth(F.body, sub) + 14 : 0);
                Rect chip(sx, 26, textWidth(F.small, L.roots[rootFilter].name) + 40, 26);
                if (chip.right() < search->r.x - 10) {
                    p.fillRound(chip, 13, rgb(0xF2B229));
                    p.strokeRound(chip, 13, 2, t.ink);
                    p.icon(L.roots[rootFilter].icon, 14, chip.x + 10, chip.y + 6, rgb(0x161B26));
                    p.textIn(Rect(chip.x + 28, chip.y, chip.w - 32, chip.h), L.roots[rootFilter].name, F.small, rgb(0x161B26), AL_LEFT | AL_VCENTER);
                }
            }
        } else paintDetailHeader(p, c);
        p.fill(Rect(NAV_W + 2, TOP_H - 2, W - NAV_W - 2, 2), detailPage() ? 0 : t.ink);

        if (page == P_NOW) paintNow(p, c);
        else if (page == P_ALBUMS) paintGrid(p, c);
        if (!L.ntrk && page != P_NOW && page != P_QUEUE) paintEmpty(p, c);
        paintBar(p);
    }

    void paintEmpty(Painter& p, Rect c) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(c, t.window);
        Rect ib(c.x + (c.w - 96) / 2, c.y + c.h / 2 - 150, 96, 96);
        p.fillRound(ib.offset(6, 6), 18, t.hardShadow);
        p.fillRound(ib, 18, rgb(0xF0729A));
        p.strokeRound(ib, 18, 3, t.ink);
        p.iconCentered(L.scanning ? "refresh-cw" : "music", 48, ib, rgb(0x161B26));
        p.textIn(Rect(c.x, ib.bottom() + 18, c.w, 36), L.scanning ? "Ищу музыку…" : "Музыки пока нет", F.title, t.text, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(c.x + 40, ib.bottom() + 56, c.w - 80, 24),
                 L.scanning ? "Читаю названия в папке \"Музыка\" и на флешках" : "Положите MP3, FLAC или WAV в папку \"Музыка\" или вставьте флешку.",
                 F.body, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    }

    // Готовые обложки забрать, следующую попросить.
    void coverStep() {
        if (artReady(g_albumArt)) {
            const int i = g_albumArt.cover;
            if (i >= 0 && i < L.ncov && L.cov[i].key == g_albumArt.key && L.cov[i].state == 0) {
                L.cov[i].state = g_albumArt.ok ? 1 : 2;
                L.cov[i].s = g_albumArt.s;
                invalidate();
            } else g_albumArt.s.release();
            g_albumArt.state = JOB_FREE;
        }
        if (artReady(g_nowArt)) {
            if (g_nowArt.ok && g_nowArt.node == plCur && nowArtFor == plCur) { nowArt.release(); nowArt = g_nowArt.s; invalidate(contentR()); }
            else g_nowArt.s.release();
            g_nowArt.state = JOB_FREE;
        }
        if (wantCover >= 0 && g_albumArt.state == JOB_FREE && startScanThread()) {
            const int c = wantCover < L.nalb ? L.alb[wantCover].cover : -1;
            if (c >= 0 && L.cov[c].state == 0) {
                g_albumArt.cover = c; g_albumArt.key = L.cov[c].key;
                askArt(g_albumArt, L.trk[L.alb[wantCover].first].node, THUMB);
            }
            wantCover = -1;
        }
        if (page == P_NOW && plCur && !nowArtTried && nowArtFor == plCur && g_nowArt.state == JOB_FREE && startScanThread()) {
            nowArtTried = true;
            askArt(g_nowArt, plCur, 320);
        }
    }

    const Surface* albumCover(int a) {
        if (a < 0 || a >= L.nalb) return nullptr;
        int ci = L.alb[a].cover;
        if (ci < 0) return nullptr;
        Cover& cv = L.cov[ci];
        if (cv.state == 0 && wantCover < 0) wantCover = a;
        return cv.state == 1 ? &cv.s : nullptr;
    }

    int gridCols(Rect c) const { return imax(1, (c.w - 32 + 22) / (THUMB + 22 + 18)); }
    Rect gridCell(Rect c, int i) const {
        int cols = gridCols(c);
        int cw = (c.w - 48 - 22 * (cols - 1)) / cols;
        int ch = cw + 64;
        return Rect(c.x + 24 + (i % cols) * (cw + 22), c.y + 20 + (i / cols) * (ch + 22) - gsb.pos, cw, ch);
    }

    void paintGrid(Painter& p, Rect c) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Painter::State st = p.save();
        p.clipRect(c);
        wantCover = -1;
        for (int i = 0; i < nalbOrder; ++i) {
            Rect r = gridCell(c, i);
            if (r.bottom() < c.y || r.y > c.bottom()) continue;
            int a = albOrder[i];
            const Alb& al = L.alb[a];
            bool hov = gHover == i;
            Rect art(r.x, r.y, r.w, r.w);
            p.fillRound(art.offset(hov ? 7 : 5, hov ? 7 : 5), RADIUS, t.hardShadow);
            paintArt(p, art, albumCover(a), al.key, RADIUS);
            bool playingHere = plCur && player::active() && findTrack(plCur) >= 0 && L.trk[findTrack(plCur)].alb == a;
            if (hov || playingHere) {
                Rect pb(art.right() - 58, art.bottom() - 58, 44, 44);
                p.fillCircle(pb.x + 24, pb.y + 24, 22, t.hardShadow);
                p.fillCircle(pb.x + 22, pb.y + 22, 22, t.accent);
                p.strokeCircle(pb.x + 22, pb.y + 22, 22, 2.5f, t.ink);
                p.iconCentered(playingHere && !player::paused() ? "audio-lines" : "play", 20, pb, rgb(0x161B26));
            }
            p.textIn(Rect(r.x + 2, art.bottom() + 12, r.w - 4, 22), al.name, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char sub[120]; scopy(sub, al.artist[0] ? al.artist : "Неизвестный исполнитель", sizeof(sub));
            if (al.year) { char y[8]; int v = al.year, k = 4; y[4] = 0; while (k) { y[--k] = (char)('0' + v % 10); v /= 10; } cat(sub, " · ", sizeof(sub)); cat(sub, y, sizeof(sub)); }
            p.textIn(Rect(r.x + 2, art.bottom() + 34, r.w - 4, 20), sub, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        int rows = (nalbOrder + gridCols(c) - 1) / gridCols(c);
        Rect c0 = gridCell(c, 0);
        gsb.track = Rect(c.right() - 12, c.y + 6, 8, c.h - 12);
        gsb.view = c.h;
        gsb.content = rows * (c0.h + 22) + 40;
        gsb.clamp();
        if (gsb.needed()) gsb.paint(p);
        p.restore(st);
    }

    void paintDetailHeader(Painter& p, Rect c) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect hd(c.x, 0, c.w, DETAIL_H);
        p.fill(hd, mix(t.window, t.accent, 22));
        p.fill(Rect(hd.x, hd.bottom() - 2, hd.w, 2), t.ink);
        int x = c.x + 24;
        char title[112] = "", sub[160] = "", meta[96] = "";
        u64 dur = 0;
        for (int i = 0; i < norder; ++i) dur += L.trk[order[i]].durMs;
        char cnt[32]; countText(norder, "трек", "трека", "треков", cnt);
        char dt[24]; timeText(dur, dt);
        scopy(meta, cnt, sizeof(meta)); cat(meta, " · ", sizeof(meta)); cat(meta, dt, sizeof(meta));
        const char* kind = "";
        if (page == P_ALBUM && sel >= 0 && sel < L.nalb) {
            const Alb& al = L.alb[sel];
            Rect art(x, 62, 140, 140);
            p.fillRound(art.offset(6, 6), RADIUS, t.hardShadow);
            paintArt(p, art, albumCover(sel), al.key, RADIUS);
            x = art.right() + 24;
            kind = "АЛЬБОМ";
            scopy(title, al.name, sizeof(title));
            scopy(sub, al.artist[0] ? al.artist : "Неизвестный исполнитель", sizeof(sub));
            if (al.year) { char y[8]; int v = al.year, k = 4; y[4] = 0; while (k) { y[--k] = (char)('0' + v % 10); v /= 10; } cat(meta, " · ", sizeof(meta)); cat(meta, y, sizeof(meta)); }
        } else if (page == P_ARTIST && sel >= 0 && sel < L.nart) {
            kind = "ИСПОЛНИТЕЛЬ";
            scopy(title, L.art[sel].name, sizeof(title));
            countText(L.art[sel].albums, "альбом", "альбома", "альбомов", sub);
        } else if (page == P_FOLDER && sel >= 0 && sel < L.nfold) {
            kind = "ПАПКА";
            scopy(title, L.fold[sel].dir->name, sizeof(title));
            fs::pathOf(L.fold[sel].dir, sub, sizeof(sub));
        }
        int maxW = c.right() - x - 24;
        p.text(x, 70, kind, F.bold, t.accent);
        p.textIn(Rect(x, 90, maxW, 40), title, F.headerBold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        int sx = x;
        if (sub[0]) { p.textIn(Rect(x, 128, maxW, 24), sub, F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS); sx = x + imin(maxW, textWidth(F.sub, sub)) + 12; }
        if (sx < c.right() - 100) p.textIn(Rect(sx, 128, c.right() - sx - 24, 24), meta, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintNow(Painter& p, Rect c) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int ti = plCur ? findTrack(plCur) : -1;
        if (!player::active() && !plCur) {
            Rect ib(c.x + (c.w - 96) / 2, c.y + c.h / 2 - 120, 96, 96);
            p.fillRound(ib.offset(6, 6), 18, t.hardShadow);
            p.fillRound(ib, 18, rgb(0xF2B229));
            p.strokeRound(ib, 18, 3, t.ink);
            p.iconCentered("audio-lines", 48, ib, rgb(0x161B26));
            p.textIn(Rect(c.x, ib.bottom() + 18, c.w, 36), "Тишина", F.title, t.text, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(c.x, ib.bottom() + 56, c.w, 24), "Пробел: играть всё подряд.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        int side = imin(320, imin(c.w / 2 - 40, c.h - 200));
        if (side < 120) side = 120;
        Rect art(c.x + 40, c.y + 32, side, side);
        if (nowArtFor != plCur) { nowArt.release(); nowArtFor = plCur; nowArtTried = false; }
        p.fillRound(art.offset(10, 10), RADIUS_L, t.hardShadow);
        u32 seed = ti >= 0 && L.trk[ti].alb >= 0 ? L.alb[L.trk[ti].alb].key : 7;
        paintArt(p, art, nowArt.px ? &nowArt : nullptr, seed, RADIUS_L);
        int x = art.right() + 40, w = c.right() - x - 32;
        const char* title = ti >= 0 ? L.trk[ti].title : (plCur ? plCur->name : "");
        p.text(x, art.y + 4, player::paused() ? "НА ПАУЗЕ" : "СЕЙЧАС ИГРАЕТ", F.bold, t.accent);
        int ty = art.y + 30;
        ty += p.textWrap(Rect(x, ty, w, 120), title, F.headerBold, t.text, 40) + 6;
        if (ti >= 0) {
            p.textIn(Rect(x, ty, w, 26), L.trk[ti].artist[0] ? L.trk[ti].artist : "Неизвестный исполнитель", F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            ty += 28;
            char al[120]; scopy(al, L.trk[ti].album, sizeof(al));
            if (L.trk[ti].year) { char y[8]; int v = L.trk[ti].year, k = 4; y[4] = 0; while (k) { y[--k] = (char)('0' + v % 10); v /= 10; } cat(al, " · ", sizeof(al)); cat(al, y, sizeof(al)); }
            p.textIn(Rect(x, ty, w, 24), al, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            ty += 26;
        }

        const char* fmt = player::format();
        if (fmt[0]) {
            Rect chip(x, ty + 6, textWidth(F.small, fmt) + 24, 26);
            p.fillRound(chip, 6, t.card);
            p.strokeRound(chip, 6, 2, t.ink);
            p.textIn(chip, fmt, F.small, t.text, AL_CENTER | AL_VCENTER);
            ty += 40;
        }

        int nx = nextIndex();
        if (nx >= 0 && ty + 60 < art.bottom()) {
            p.text(x, ty + 14, "ДАЛЕЕ", F.bold, t.textDim);
            ty += 38;
            for (int k = 0; k < 4 && ty + 24 <= art.bottom(); ++k) {
                int qi = (qpos + 1 + k);
                if (qi >= qn) { if (repeat == 1) qi %= qn; else break; }
                int tj = findTrack(q[qi]);
                char line[200]; scopy(line, tj >= 0 ? L.trk[tj].title : q[qi]->name, sizeof(line));
                if (tj >= 0 && L.trk[tj].artist[0]) { cat(line, " - ", sizeof(line)); cat(line, L.trk[tj].artist, sizeof(line)); }
                p.textIn(Rect(x, ty, w, 24), line, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                ty += 26;
            }
        }

        Rect sp(c.x + 40, art.bottom() + 36, c.w - 80, c.bottom() - art.bottom() - 60);
        if (sp.h >= 60) paintSpectrum(p, sp, imin(BANDS, imax(8, sp.w / 30)), true);
    }

    void paintHeader(Painter& p, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        static const char* COLS[] = { "#", "Название", "Исполнитель", "Альбом", "Время" };
        int xs[6]; colX(r, xs);
        for (int c = 0; c < 5; ++c) {
            if (xs[c + 1] - xs[c] < 8) continue;
            Rect cr(xs[c], r.y, xs[c + 1] - xs[c], r.h);
            int al = c == 4 ? AL_RIGHT : AL_LEFT;
            p.textIn(cr, COLS[c], F.bold, sortCol == c ? t.text : t.textDim, al | AL_VCENTER);
            if (sortCol == c && page != P_QUEUE) {
                int tw = textWidth(F.bold, COLS[c]);
                int ax = c == 4 ? cr.right() - tw - 18 : cr.x + tw + 6;
                p.icon(sortDesc ? "chevron-down" : "chevron-up", 14, ax, r.y + (r.h - 14) / 2, t.accent);
            }
        }
        p.fill(Rect(r.x, r.bottom() - 2, r.w, 2), t.ink);
    }
    void colX(Rect r, int* xs) const {
        xs[0] = r.x + 12;
        xs[5] = r.right() - 16;
        xs[4] = xs[5] - 70;
        bool showAlbum = page != P_ALBUM && r.w > 640;
        bool showArtist = r.w > 480;
        int flex = xs[4] - (xs[0] + 46);
        xs[1] = xs[0] + 46;
        int colW = flex / (showAlbum ? 4 : 3);
        xs[3] = showAlbum ? xs[4] - colW - 12 : xs[4];
        xs[2] = showArtist ? xs[3] - colW - (showAlbum ? 12 : 12) : xs[3];
    }
    void headerClick(int x) {
        if (page == P_QUEUE) return;
        int xs[6]; colX(list->r, xs);
        int c = 4;
        for (int i = 0; i < 5; ++i) if (x >= xs[i] && x < xs[i + 1]) { c = i; break; }
        if (sortCol == c) { if (sortDesc) { sortCol = -1; sortDesc = false; } else sortDesc = true; }
        else { sortCol = c; sortDesc = false; }
        sortTracks();
        list->invalidate();
    }

    void paintRow(Painter& p, int i, Rect r, bool s, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect rr = r.inset(2, 2);
        if (s) { p.fillRound(rr, RADIUS_S, mix(t.window, t.accent, 60)); p.strokeRound(rr, RADIUS_S, 2, t.ink); }
        else if (hov) p.fillRound(rr, RADIUS_S, t.hover);
        if (page == P_ARTISTS || page == P_FOLDERS) {
            int idx = order[i];
            const char* name = page == P_ARTISTS ? L.art[idx].name : L.fold[idx].dir->name;
            Rect ib(r.x + 12, r.y + 8, 40, 40);
            u32 seed = hashCi(name);
            p.fillRound(ib, page == P_ARTISTS ? 20 : 9, rgb(kArtColors[seed % 8]));
            p.strokeRound(ib, page == P_ARTISTS ? 20 : 9, 2, t.ink);
            p.iconCentered(page == P_ARTISTS ? "mic-vocal" : "folder", 18, ib, rgb(0x161B26));
            p.textIn(Rect(r.x + 66, r.y + 8, r.w - 200, 22), name, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char sub[160] = "";
            if (page == P_ARTISTS) {
                countText(L.art[idx].albums, "альбом", "альбома", "альбомов", sub);
                char b[32]; countText(L.art[idx].n, "трек", "трека", "треков", b); cat(sub, " · ", sizeof(sub)); cat(sub, b, sizeof(sub));
            } else { fs::pathOf(L.fold[idx].dir, sub, sizeof(sub)); }
            p.textIn(Rect(r.x + 66, r.y + 30, r.w - 200, 18), sub, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (page == P_FOLDERS) { char b[32]; countText(L.fold[idx].n, "трек", "трека", "треков", b); p.textIn(Rect(r.right() - 130, r.y, 114, r.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER); }
            else p.icon("chevron-right", 16, r.right() - 32, r.y + (r.h - 16) / 2, t.textDim);
            return;
        }
        fs::Node* node = page == P_QUEUE ? q[order[i]] : L.trk[order[i]].node;
        int ti = page == P_QUEUE ? findTrack(node) : order[i];
        bool cur = node == plCur && player::active();
        if (page == P_QUEUE && order[i] == qpos && !cur && plCur == node) cur = true;
        int xs[6]; colX(r, xs);
        Color tc = cur ? t.accent : t.text;
        if (cur) p.icon(player::paused() ? "pause" : "audio-lines", 18, xs[0] + 2, r.y + (r.h - 18) / 2, t.accent);
        else if (hov) p.icon("play", 16, xs[0] + 3, r.y + (r.h - 16) / 2, t.text);
        else {
            char b[12] = "";
            int v = page == P_QUEUE ? order[i] + 1 : (ti >= 0 && L.trk[ti].no && page != P_TRACKS ? L.trk[ti].no : i + 1);
            int k = 0; char tt[12]; do { tt[k++] = (char)('0' + v % 10); v /= 10; } while (v); int o = 0; while (k) b[o++] = tt[--k]; b[o] = 0;
            p.textIn(Rect(xs[0], r.y, xs[1] - xs[0] - 6, r.h), b, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        }
        const char* title = ti >= 0 ? L.trk[ti].title : node->name;
        p.textIn(Rect(xs[1], r.y, xs[2] - xs[1] - 12, r.h), title, cur || s ? F.bold : F.bodyMed, tc, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (ti >= 0) {
            if (xs[3] > xs[2]) p.textIn(Rect(xs[2], r.y, xs[3] - xs[2] - 12, r.h), L.trk[ti].artist[0] ? L.trk[ti].artist : "-", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (xs[4] > xs[3]) p.textIn(Rect(xs[3], r.y, xs[4] - xs[3] - 12, r.h), L.trk[ti].album, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char d[16] = "-";
            if (L.trk[ti].durMs) timeText(L.trk[ti].durMs, d);
            p.textIn(Rect(xs[4], r.y, xs[5] - xs[4], r.h), d, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        }
    }

    void paintBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect b = barRect();
        int W = clientW();
        p.fill(b, t.sidebar);
        p.fill(Rect(0, b.y, W, 3), t.ink);
        int ti = plCur ? findTrack(plCur) : -1;
        bool act = player::active();

        coverR = Rect(18, b.y + 18, 76, 76);
        const NowPlaying& now = nowPlaying();     // у трека бывает своя обложка, не та, что у альбома
        const Surface* cs = act && now.art.px ? &now.art : ti >= 0 ? albumCover(L.trk[ti].alb) : nullptr;
        if (!act && !plCur) {
            p.fillRound(coverR, RADIUS_S, t.card);
            p.strokeRound(coverR, RADIUS_S, 2, t.ink);
            p.iconCentered("music", 28, coverR, t.textDim);
        } else {
            p.fillRound(coverR.offset(4, 4), RADIUS_S, t.hardShadow);
            paintArt(p, coverR, cs, ti >= 0 && L.trk[ti].alb >= 0 ? L.alb[L.trk[ti].alb].key : 3, RADIUS_S);
        }
        int cx = W / 2;
        int leftW = imax(120, cx - 230 - 110);
        if (act || plCur) {
            const char* title = ti >= 0 ? L.trk[ti].title : plCur->name;
            p.textIn(Rect(110, b.y + 22, leftW, 24), title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(110, b.y + 46, leftW, 22), ti >= 0 && L.trk[ti].artist[0] ? L.trk[ti].artist : "Неизвестный исполнитель", F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(110, b.y + 70, leftW, 20), act ? player::format() : "остановлено", F.caption, t.textFaint, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        } else {
            p.textIn(Rect(110, b.y + 30, leftW, 24), "Ничего не играет", F.bold, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(110, b.y + 54, leftW, 22), "Пробел - играть", F.small, t.textFaint, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        int by = b.y + 14;
        auto btn = [&](int id, int x, int size, const char* icon, bool on, bool main) {
            Rect r(x - size / 2, by + (52 - size) / 2, size, size);
            ctl[id] = r;
            bool hv = hoverCtl == id, pr = pressCtl == id;
            if (main) {
                int sh = pr ? 1 : 4;
                p.fillRound(r.offset(sh, sh), size / 2, t.hardShadow);
                Rect rr = pr ? r.offset(2, 2) : r;
                p.fillRound(rr, size / 2, hv ? t.accentHover : t.accent);
                p.strokeRound(rr, size / 2, 2.5f, t.ink);
                p.iconCentered(icon, 24, rr, t.onAccent);
            } else {
                if (on) { p.fillRound(r, 9, rgb(0xF2B229)); p.strokeRound(r, 9, 2, t.ink); }
                else if (hv) { p.fillRound(r, 9, t.hover); p.strokeRound(r, 9, 2, t.ink); }
                p.iconCentered(icon, 20, r, on ? rgb(0x161B26) : t.text);
            }
        };
        btn(C_SHUFFLE, cx - 124, 38, "shuffle", shuffle, false);
        btn(C_PREV, cx - 64, 40, "skip-back", false, false);
        btn(C_PLAY, cx, 52, act && !player::paused() ? "pause" : "play", false, true);
        btn(C_NEXT, cx + 64, 40, "skip-forward", false, false);
        btn(C_REPEAT, cx + 124, 38, repeat == 2 ? "repeat-1" : "repeat", repeat != 0, false);

        int sw = imin(520, W - 2 * (110 + 160) - 120);
        if (sw < 200) sw = 200;
        seekR = Rect(cx - sw / 2, b.y + 84, sw, 10);
        u64 pos = seekDrag ? seekPreview : player::posMs(), dur = player::durMs();
        char a[16], d[16];
        timeText(pos, a);
        if (dur) timeText(dur, d); else scopy(d, "--:--", 8);
        p.textIn(Rect(seekR.x - 64, seekR.y - 6, 56, 22), a, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        p.textIn(Rect(seekR.right() + 8, seekR.y - 6, 56, 22), d, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        p.fillRound(seekR, 5, t.card);
        int fx = dur ? (int)((i64)seekR.w * (i64)(pos > dur ? dur : pos) / (i64)dur) : 0;
        if (fx > 0) p.fillRound(Rect(seekR.x, seekR.y, imax(10, fx), seekR.h), 5, t.accent);
        p.strokeRound(seekR, 5, 2, t.ink);
        if (act && (hoverCtl == C_SEEK || seekDrag)) {
            Rect kn(seekR.x + fx - 8, seekR.y - 6, 16, 22);
            p.fillRound(kn.offset(2, 2), 4, t.hardShadow);
            p.fillRound(kn, 4, t.card);
            p.strokeRound(kn, 4, 2, t.ink);
        }

        Rect vr = vol->r;
        ctl[C_MUTE] = Rect(vr.x - 38, vr.y, 32, 28);
        int v = vol->value;
        p.iconCentered(audio::muted() || v == 0 ? "volume-x" : v < 50 ? "volume-1" : "volume-2", 20, ctl[C_MUTE], t.text);

    }

    int ctlAt(int x, int y) const {
        for (int id = C_SHUFFLE; id <= C_REPEAT; ++id) if (ctl[id].contains(x, y)) return id;
        if (ctl[C_MUTE].contains(x, y)) return C_MUTE;
        Rect sr = seekR.inset(-4, -10);
        if (sr.contains(x, y)) return C_SEEK;
        if (coverR.contains(x, y)) return C_COVER;
        return C_NONE;
    }
    u64 seekAt(int x) const {
        u64 dur = player::durMs();
        int px = iclamp(x - seekR.x, 0, seekR.w);
        return dur * (u64)px / (u64)imax(1, seekR.w);
    }

    void onMouseContent(const MouseEvent& e) override {
        Rect b = barRect();
        Rect c = contentR();
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? C_NONE : ctlAt(e.x, e.y);
            if (seekDrag) { seekPreview = seekAt(e.x); invalidate(b); }
            if (h != hoverCtl) { hoverCtl = h; invalidate(b); }
            if (page == P_ALBUMS) {
                if (gsb.drag) { gsb.mouse(e); invalidate(c); return; }
                int g = -1;
                if (e.type == MOUSE_MOVE && c.contains(e.x, e.y))
                    for (int i = 0; i < nalbOrder; ++i) { Rect r = gridCell(c, i); if (Rect(r.x, r.y, r.w, r.w + 56).contains(e.x, e.y)) { g = i; break; } }
                if (g != gHover) { gHover = g; invalidate(c); }
            }
            return;
        }
        if (e.type == MOUSE_WHEEL) {
            if (page == P_ALBUMS && c.contains(e.x, e.y)) { gsb.pos -= e.wheel * 80; gsb.clamp(); invalidate(c); }
            else if (b.contains(e.x, e.y) && vol->r.unite(ctl[C_MUTE]).contains(e.x, e.y)) { vol->value = iclamp(vol->value + e.wheel * 5, 0, 100); if (vol->onChange) vol->onChange(); vol->invalidate(); }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            int h = ctlAt(e.x, e.y);
            if (h == C_SEEK && player::active() && player::durMs()) { seekDrag = true; seekPreview = seekAt(e.x); invalidate(b); return; }
            if (h != C_NONE) { pressCtl = h; invalidate(b); return; }
            if (page == P_ALBUMS && c.contains(e.x, e.y)) {
                if (gsb.needed() && gsb.mouse(e)) { invalidate(c); return; }
                for (int i = 0; i < nalbOrder; ++i) {
                    Rect r = gridCell(c, i);
                    Rect art(r.x, r.y, r.w, r.w);
                    if (!Rect(r.x, r.y, r.w, r.w + 56).contains(e.x, e.y)) continue;
                    int a = albOrder[i];
                    Rect pb(art.right() - 58, art.bottom() - 58, 44, 44);
                    openDetail(P_ALBUM, a);
                    if (pb.contains(e.x, e.y) || e.clicks >= 2) playList(0, false);
                    return;
                }
            }
            return;
        }
        if (e.type == MOUSE_UP) {
            if (gsb.drag) { gsb.mouse(e); return; }
            if (seekDrag) { seekDrag = false; player::seekMs(seekAt(e.x)); invalidate(b); return; }
            int h = ctlAt(e.x, e.y);
            int pr = pressCtl;
            pressCtl = C_NONE;
            invalidate(b);
            if (h != pr) return;
            switch (h) {
                case C_PLAY: togglePlay(); break;
                case C_PREV: step(-1); break;
                case C_NEXT: step(1); break;
                case C_SHUFFLE:
                    shuffle = !shuffle; setCfgInt("audias.shuffle", shuffle ? 1 : 0);
                    if (shuffle) { shuffleRest(false); updateNext(); if (page == P_QUEUE) rebuild(); }
                    break;
                case C_REPEAT: repeat = (repeat + 1) % 3; setCfgInt("audias.repeat", repeat); updateNext(); break;
                case C_MUTE: audio::setMuted(!audio::muted()); break;
                case C_COVER: if (plCur) go(P_NOW); break;
                default: break;
            }
        }
    }

    void activate(int i) {
        if (i < 0 || i >= norder) return;
        if (page == P_ARTISTS) { openDetail(P_ARTIST, order[i]); return; }
        if (page == P_FOLDERS) { openDetail(P_FOLDER, order[i]); return; }
        if (page == P_QUEUE) { qpos = order[i]; startCurrent(); return; }
        bool sh = shuffle;
        playList(i, false);
        (void)sh;
    }

    void context(int i, int x, int y) {
        if (i < 0 || i >= norder || !trackPage()) return;
        list->select(i);
        static const MenuItem m[] = {
            { "Играть", "play", "Enter", 1, false, false },
            { "Играть следующим", "list-end", nullptr, 2, false, false },
            { "В конец очереди", "list-plus", nullptr, 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Показать в Файлах", "folder-open", nullptr, 5, false, false },
        };
        static const MenuItem mq[] = {
            { "Играть", "play", "Enter", 1, false, false },
            { "Убрать из очереди", "x", "Del", 4, false, false },
            { "Очистить очередь", "trash-2", nullptr, 6, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Показать в Файлах", "folder-open", nullptr, 5, false, false },
        };
        Point sp = toScreen(x, y);
        Audias* self = this;
        showMenu(this, sp.x, sp.y, page == P_QUEUE ? mq : m, 5, [self, i](int id) { self->menuPick(i, id); });
    }
    fs::Node* rowNode(int i) const { return page == P_QUEUE ? q[order[i]] : L.trk[order[i]].node; }
    void menuPick(int i, int id) {
        if (i >= norder) return;
        fs::Node* n = rowNode(i);
        switch (id) {
            case 1: activate(i); break;
            case 2: enqueue(n, true); break;
            case 3: enqueue(n, false); break;
            case 4: removeFromQueue(order[i]); break;
            case 5: if (n->parent) { char p[256]; fs::pathOf(n->parent, p, sizeof(p)); launch("files", p); } break;
            case 6: qn = 0; qpos = -1; updateNext(); rebuild(); break;
        }
    }
    void removeFromQueue(int qi) {
        if (qi < 0 || qi >= qn) return;
        for (int k = qi; k + 1 < qn; ++k) q[k] = q[k + 1];
        --qn;
        if (qi < qpos) --qpos;
        else if (qi == qpos) qpos = qpos < qn ? qpos : qn - 1;
        updateNext();
        rebuild();
    }

    void enqueueTree(fs::Node* n, int depth) {
        if (!n || depth > 6) return;
        if (!n->isDir) { if (isAudioFile(n)) enqueue(n, false); return; }
        fs::list(n);
        fs::Node* kids[256]; int k = 0;
        for (fs::Node* c = n->firstChild; c && k < 256; c = c->nextSibling) kids[k++] = c;
        for (int i = 1; i < k; ++i) { fs::Node* x = kids[i]; int j = i - 1; while (j >= 0 && cmpCi(kids[j]->name, x->name) > 0) { kids[j + 1] = kids[j]; --j; } kids[j + 1] = x; }
        for (int i = 0; i < k; ++i) enqueueTree(kids[i], depth + 1);
    }
    int onDragOver(int, int, const DragData& d) override {
        for (int k = 0; k < d.count; ++k) { fs::Node* f = fs::lookup(d.paths[k], nullptr); if (f && (f->isDir || isAudioFile(f))) return DROP_OPEN; }
        return DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override {
        bool idle = !player::active();
        int before = qn;
        for (int k = 0; k < d.count; ++k) enqueueTree(fs::lookup(d.paths[k], nullptr), 0);
        if (idle && qn > before) { if (!player::active()) { qpos = before; startCurrent(); } go(P_NOW); }
        else if (page == P_QUEUE) rebuild();
        requestFocus();
    }

    bool playerKey(const KeyEvent& e) {
        if (!e.down) return false;
        bool ctrl = e.mods & keyboard::M_CTRL;
        if (e.key == keyboard::K_SPACE && !search->focused()) { togglePlay(); return true; }
        if (ctrl && e.key == keyboard::K_RIGHT) { step(1); return true; }
        if (ctrl && e.key == keyboard::K_LEFT) { step(-1); return true; }
        if (e.key == keyboard::K_RIGHT && !search->focused()) { if (player::active()) player::seekMs(player::posMs() + 10000); return true; }
        if (e.key == keyboard::K_LEFT && !search->focused()) { if (player::active()) { u64 p = player::posMs(); player::seekMs(p > 10000 ? p - 10000 : 0); } return true; }
        if (ctrl && e.key == keyboard::K_UP) { vol->value = iclamp(vol->value + 5, 0, 100); vol->onChange(); vol->invalidate(); return true; }
        if (ctrl && e.key == keyboard::K_DOWN) { vol->value = iclamp(vol->value - 5, 0, 100); vol->onChange(); vol->invalidate(); return true; }
        if (ctrl && (e.key == 'f' || e.key == 'F')) { if (search->visible) setFocus(search); return true; }
        if (e.key == keyboard::K_DELETE && page == P_QUEUE && list->selected >= 0) { removeFromQueue(order[list->selected]); return true; }
        if (e.key == keyboard::K_BACKSPACE && detailPage() && !search->focused()) { go(prevPage); return true; }
        return false;
    }
    bool onKeyContent(const KeyEvent& e) override { return playerKey(e); }
    void onEscape() override { if (detailPage()) go(prevPage); else if (search->value()[0]) { search->setText(""); rebuild(); } }

    void onTimer() override {
        Form::onTimer();
        u64 now = pit::ticks() * 1000 / (pit::hz() ? pit::hz() : 1000);
        if (now - lastMountCheck > 500) {
            lastMountCheck = now;
            if (mountSig() != L.mountSig) {
                syncRoots();

                int k = 0;
                for (int i = 0; i < qn; ++i) {
                    if (fs::gone(q[i])) { if (i < qpos) --qpos; else if (i == qpos) qpos = -1; continue; }
                    q[k++] = q[i];
                }
                qn = k;
                if (plCur && fs::gone(plCur)) { player::stop(); plCur = nullptr; }
                updateNext();
                buildNav(); rebuild(); layout(); invalidate();
            }
        }
        bool wasScanning = L.scanning;
        int g0 = L.gen;
        scanStep();
        if (L.gen != g0) { buildNav(); rebuild(); layout(); invalidate(); }
        else if (wasScanning) invalidate(Rect(0, clientH() - BAR_H - 44, NAV_W, 44));
        syncPlayer();

        coverStep();

        bool playing = player::active() && !player::paused();
        if (playing || !g_spec.idle()) {
            g_spec.update(playing);
            invalidate(barRect());
            if (page == P_NOW) invalidate(contentR());
        }
    }
};
}

namespace { void audiasStep(int dir) { if (g_inst && !g_inst->dead) g_inst->step(dir); } }
bool trackCover(fs::Node* track, Surface& out, int size) { return loadCover(track, out, size); }

bool audiasOpenFile(const char* path) {
    if (!g_inst || g_inst->dead) return false;
    g_inst->openArg(path);
    return true;
}

Window* launchAudias(const char* arg) {
    Audias* w = new Audias(arg);
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}

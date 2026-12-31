// ЫвакОС - сетевые папки (см. smbvol.hpp).
#include "smbvol.hpp"
#include "mount.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../net/net.hpp"
#include "../net/smb.hpp"
#include "../net/smb_find.hpp"
#include "../net/tls.hpp"

namespace yvak::smbvol {
namespace {
using namespace net::smb;
constexpr int CONNECT_MS = 4000, SILENCE_MS = 8000, IDLE_MS = 20000, SPACE_MS = 60000;
constexpr u32 PAGE = 256 * 1024, AHEAD = 256 * 1024, SMALL = 64 * 1024;
constexpr u64 AHEAD_FRESH_MS = 3000;
constexpr int HANDLES = 6, PENDING = 6, PATH = 2048, DEPTH = 64;
constexpr u64 EPOCH_GAP = 12591158400ull, TICKS = 10000000ull;          // время Windows идёт с 1601 года, наше с 2000
constexpr u32 MDNS_IP = 0xE00000FB, WSD_IP = 0xEFFFFFFA;
constexpr u16 MDNS_PORT = 5353, WSD_PORT = 3702, NB_PORT = 137;

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
void copy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void join(char* d, const char* s, int cap) { int n = (int)strlen(d); copy(d + n, s, cap - n); }

struct Link final : Wire {
    int s = -1;
    ~Link() { if (s >= 0) net::tcpClose(s); }
    bool send(const u8* d, int n) override {
        while (n > 0) { int k = net::tcpSend(s, d, n, SILENCE_MS); if (k <= 0) return false; d += k; n -= k; }
        return true;
    }
    bool recv(u8* d, int n) override {
        while (n > 0) { int k = net::tcpRecv(s, d, n, SILENCE_MS); if (k <= 0) return false; d += k; n -= k; }
        return true;
    }
    void random(u8* d, int n) override { net::tls::randomBytes(d, n); }
    u64 stamp() override { return (rtc::epoch() + EPOCH_GAP) * TICKS; }
};

// Имя в адрес: DNS, потом NetBIOS и mDNS, потому что домашние компьютеры в DNS не записаны.
struct Seek { const char* host; u32 ip; };
bool findHost(const char* host, u32& ip) {
    bool dotted = false;
    int n = 0;
    for (; host[n]; ++n) dotted |= host[n] == '.';
    const bool local = n > 6 && !strcmp(host + n - 6, ".local");
    if (!local && net::resolve(host, ip, 2000)) return true;
    u8 q[160];
    Seek s{ host, 0 };
    if (!dotted && n <= 15) {
        net::udpAskAll(0xFFFFFFFF, NB_PORT, q, nbQuery(host, q), 700,
                       [](void* c, u32, const u8* d, int len) { Seek& k = *static_cast<Seek*>(c); u32 a; if (!k.ip && nbAddress(d, len, a)) k.ip = a; }, &s);
        if (s.ip) { ip = s.ip; return true; }
    }
    if (dotted && !local) return false;
    char full[110]; copy(full, host, sizeof(full)); if (!local) join(full, ".local", sizeof(full));
    s.host = full;
    n = localQuery(full, q, sizeof(q));
    if (n > 0) net::udpAskAll(MDNS_IP, MDNS_PORT, q, n, 900,
                              [](void* c, u32, const u8* d, int len) { Seek& k = *static_cast<Seek*>(c); u32 a; if (!k.ip && localAddress(d, len, k.host, a)) k.ip = a; }, &s);
    ip = s.ip;
    return ip != 0;
}

struct Session {
    Link link;
    u8* mem;
    Client c;
    explicit Session(u8* m) : mem(m), c(link, m) {}
    ~Session() { heap::kfree(mem); }
};

// Подключиться и открыть папку share. nullptr - отказ, причина в why.
Session* dial(const Place& p, const char* share, const char*& why) {
    u32 ip = 0;
    why = "Компьютер с таким именем не нашёлся";
    if (!findHost(p.host, ip)) return nullptr;
    u8* m = static_cast<u8*>(heap::kmalloc(Client::BUF));
    Session* s = m ? new Session(m) : nullptr;
    if (!s) { if (m) heap::kfree(m); why = "Не хватило памяти"; return nullptr; }
    s->link.s = net::tcpConnect(ip, p.port, CONNECT_MS);
    why = "Компьютер не отвечает или не раздаёт папки";
    if (s->link.s < 0) { delete s; return nullptr; }
    char path[256] = "\\\\";
    join(path, p.host, sizeof(path)); join(path, "\\", sizeof(path)); join(path, share, sizeof(path));
    if (s->c.login(p.user, p.domain, p.pass) && s->c.openShare(path)) return s;
    why = whyText(s->c.why);
    klog::f("smb: %s: %s (%x)\n", p.host, why, s->c.lastStatus);
    delete s;
    return nullptr;
}

struct Item { char* name; u32 parent, next; };
constexpr u32 BUCKETS = 4096, ROOT = 1;

class SmbVol final : public vol::Volume {
public:
    Mutex m;
    Place place;
    Session* ses = nullptr;
    volatile bool dead = false, gone = false;
    const char* why = "";
    u64 lastUse = 0, lastTry = 0, lastSpace = 0, tryGap = 2000;
    char title[64] = {};

    explicit SmbVol(const Place& p, Session* s) : place(p), ses(s) {
        type = vol::FS_NET; clusterBytes = 4096;
        page_ = static_cast<u8*>(heap::kmalloc(PAGE));
        ahead_ = static_cast<u8*>(heap::kmalloc(AHEAD));
        heads_ = static_cast<u32*>(heap::kmalloc(BUCKETS * 4));
        if (heads_) memset(heads_, 0, BUCKETS * 4);
        ro_ = s->c.readOnly;
        if (ok()) { item(0, ""); item(0, ""); }                          // номер 0 пустой, 1 - сама папка
        lastUse = nowMs();
        space();
    }
    ~SmbVol() override {
        delete ses;
        for (u32 i = 0; i < n_; ++i) heap::kfree(items_[i].name);
        if (items_) heap::kfree(items_);
        if (page_) heap::kfree(page_);
        if (ahead_) heap::kfree(ahead_);
        if (heads_) heap::kfree(heads_);
    }
    bool ok() const { return page_ && ahead_ && heads_; }

    bool remote() override { return true; }
    void detached() override { gone = true; }
    bool writable() override { return !ro_; }
    u64 rootLoc() override { return ROOT; }
    u64 totalBytes() override { return total_; }
    u64 freeBytes() override { return free_; }

    // Поток связи: раз в секунду.
    void keep() {
        const u64 now = nowMs();
        if (gone) { MutexGuard g(m); drop(); return; }
        if (dead) {
            if (now - lastTry < tryGap) return;
            const char* w = "";
            Session* s = dial(place, place.share, w);
            MutexGuard g(m);
            lastTry = nowMs();
            why = w;
            if (!s) { if (tryGap < 30000) tryGap *= 2; return; }
            drop();
            ses = s; dead = false; why = ""; tryGap = 2000; lastUse = nowMs();
            klog::f("smb: %s снова на связи\n", title);
            return;
        }
        if (now - lastUse < IDLE_MS && now - lastSpace < SPACE_MS) return;
        MutexTry g(m);
        if (!g.ok || !ses) return;
        if (now - lastSpace >= SPACE_MS) space(); else ses->c.ping();
        after();
    }

    bool list(u64 loc, u64, vol::EntryFn fn, void* ctx) override {
        MutexGuard g(m);
        char p[PATH];
        if (!ready() || !path((u32)loc, p)) return false;
        struct Ctx { SmbVol* v; u32 dir; vol::EntryFn fn; void* ctx; } c{ this, (u32)loc, fn, ctx };
        const bool ok = ses->c.list(p, [](void* x, const char* name, const Info& i) {
            Ctx& k = *static_cast<Ctx*>(x);
            if (isDir(i.attr) && isLink(i.attr)) return true;            // ссылки на папки бывают по кругу
            const u32 id = k.v->item(k.dir, name);
            if (!id) return false;
            vol::Entry e;
            e.name[0] = 0;
            if (strlen(name) < sizeof(e.name)) copy(e.name, name, sizeof(e.name));
            else return true;
            e.dir = isDir(i.attr); e.hidden = i.attr & 2; e.size = e.dir ? 0 : i.size; e.loc = id; e.slot = id;
            e.mtime = i.mtime / TICKS > EPOCH_GAP ? (u32)(i.mtime / TICKS - EPOCH_GAP) : 0;
            return k.fn(k.ctx, e);
        }, &c, page_, PAGE);
        return after(ok);
    }

    i64 read(u64 loc, u64 size, u64 off, void* out, u64 len, vol::Cursor*) override {
        MutexGuard g(m);
        if (off >= size) return 0;
        if (len > size - off) len = size - off;
        u8* d = static_cast<u8*>(out);
        const u32 id = (u32)loc;
        u64 done = 0;
        while (done < len) {
            const u64 at = off + done, left = len - done;
            // Программы читают мелко, а каждый запрос идёт по сети: берём с запасом.
            if (aheadId_ == id && at >= aheadOff_ && at < aheadOff_ + aheadN_ && nowMs() - aheadAt_ < AHEAD_FRESH_MS) {
                u64 k = aheadOff_ + aheadN_ - at; if (k > left) k = left;
                memcpy(d + done, ahead_ + (at - aheadOff_), k);
                done += k;
                continue;
            }
            const bool small = left < SMALL;
            i64 k = get(id, at, small ? ahead_ : d + done, small ? AHEAD : left > Client::STEP ? Client::STEP : (u32)left);
            if (k < 0) return -1;
            if (!k) break;
            if (small) { aheadId_ = id; aheadOff_ = at; aheadN_ = (u64)k; aheadAt_ = nowMs(); } else done += (u64)k;
        }
        return (i64)done;
    }

    bool create(vol::Dir& dir, const char* name, bool isDirectory, u64& loc, u64& size, u32& slot) override {
        MutexGuard g(m);
        const u32 id = ready() ? item((u32)dir.loc, name) : 0;
        char p[PATH]; FileId f;
        if (!id || !path(id, p) || !after(ses->c.open(p, isDirectory ? Client::NEW_DIR : Client::NEW_FILE, f))) return false;
        after(ses->c.close(f));
        loc = id; size = 0; slot = id;
        return true;
    }
    bool writeFile(vol::Dir& dir, u32 slot, u64& loc, const void* data, u64 len) override {
        struct Mem { const u8* d; } s{ static_cast<const u8*>(data) };
        return writeStream(dir, slot, loc, len, [](void* c, u64 off, void* b, u64 n) { memcpy(b, static_cast<Mem*>(c)->d + off, n); return true; }, &s);
    }
    bool writeStream(vol::Dir& dir, u32 slot, u64& loc, u64 len, vol::ReadFn fn, void* ctx) override {
        MutexGuard g(m);
        u64 at = 0;
        if (!reserveIn(dir, slot, len, at)) return false;
        const u64 step = len < Client::STEP ? len : Client::STEP;
        u8* b = static_cast<u8*>(heap::kmalloc(step ? step : 1));
        bool ok = b != nullptr;
        for (u64 off = 0; ok && off < len; off += step) {
            const u64 k = len - off < step ? len - off : step;
            ok = fn(ctx, off, b, k) && writePart(at, off, b, k);
        }
        if (b) heap::kfree(b);
        if (!ok || !commit(dir, slot, at, len)) { unreserve(at, len); return false; }
        loc = slot;
        return true;
    }

    // Новое содержимое пишется рядом и встаёт на место переименованием: оборвётся связь - старый
    // файл цел. Где рядом писать нельзя, пишем прямо в файл.
    bool reserveIn(vol::Dir& dir, u32 slot, u64, u64& loc) override {
        MutexGuard g(m);
        if (!ready()) return false;
        int k = 0;
        while (k < PENDING && pend_[k].used) ++k;
        if (k == PENDING) return false;
        Pend& q = pend_[k];
        char p[PATH];
        if (!path((u32)dir.loc, p)) return false;
        u8 r[4]; net::tls::randomBytes(r, 4);
        char nm[16] = ".~yvak";
        for (int i = 0; i < 4; ++i) { nm[6 + i * 2] = "0123456789abcdef"[r[i] >> 4]; nm[7 + i * 2] = "0123456789abcdef"[r[i] & 15]; }
        nm[14] = 0;
        if (p[0]) join(p, "\\", PATH);
        join(p, nm, PATH);
        q.direct = false;
        if (!after(ses->c.open(p, Client::NEW_FILE, q.f))) {
            if (dead || ses->c.why != NO_ACCESS || !path(slot, p) || !after(ses->c.open(p, Client::REPLACE, q.f))) return false;
            q.direct = true;
        }
        copy(q.path, p, PATH);
        q.used = true;
        loc = slot | (u64)(k + 1) << 32;
        return true;
    }
    bool writePart(u64 loc, u64 off, const void* data, u64 n) override {
        MutexGuard g(m);
        Pend* q = pending(loc);
        return q && ready() && after(ses->c.write(q->f, off, data, n));
    }
    bool commit(vol::Dir&, u32 slot, u64 loc, u64) override {
        MutexGuard g(m);
        Pend* q = pending(loc);
        char p[PATH];
        if (!q || !ready() || !path(slot, p)) return false;
        forget(slot);
        if (!after(ses->c.close(q->f))) return false;
        q->closed = true;
        if (!q->direct && !after(ses->c.rename(q->path, p, true))) return false;
        *q = Pend{};
        return true;
    }
    void unreserve(u64 loc, u64) override {
        MutexGuard g(m);
        Pend* q = pending(loc);
        if (!q) return;
        if (ready()) { if (!q->closed) after(ses->c.close(q->f)); if (!q->direct) after(ses->c.remove(q->path)); }
        *q = Pend{};
    }
    bool remove(vol::Dir&, u32 slot) override {
        MutexGuard g(m);
        char p[PATH];
        if (slot <= ROOT || !ready() || !path(slot, p)) return false;
        forget(slot);
        return after(ses->c.remove(p));
    }
    bool rename(vol::Dir&, u32 slot, vol::Dir& to, const char* name, u32& newSlot) override {
        MutexGuard g(m);
        char a[PATH], b[PATH];
        if (slot <= ROOT || !ready() || !path(slot, a) || !path((u32)to.loc, b)) return false;
        if (b[0]) join(b, "\\", PATH);
        if (strlen(b) + strlen(name) >= PATH) return false;
        join(b, name, PATH);
        dropHandles();                                                   // в папке могли быть открыты файлы
        if (!after(ses->c.rename(a, b, false))) return false;
        char* nm = dup(name);
        if (!nm) return false;
        const u32 old = findItem((u32)to.loc, name);
        if (old && old != slot) unhash(old);
        unhash(slot);
        heap::kfree(items_[slot].name);
        items_[slot].name = nm; items_[slot].parent = (u32)to.loc;
        hash(slot);
        newSlot = slot;
        return true;
    }

private:
    struct Handle { u32 id = 0; FileId f; u64 used = 0; };
    struct Pend { bool used = false, direct = false, closed = false; FileId f; char path[PATH]; };
    Item* items_ = nullptr;
    u32 n_ = 0, cap_ = 0;
    u32* heads_ = nullptr;
    u8 *page_ = nullptr, *ahead_ = nullptr;
    u32 aheadId_ = 0;
    u64 aheadOff_ = 0, aheadN_ = 0, aheadAt_ = 0, total_ = 0, free_ = 0;
    Handle open_[HANDLES];
    Pend pend_[PENDING];
    bool ro_ = false;

    bool ready() { if (gone || dead || !ses) return false; lastUse = nowMs(); return true; }
    bool after(bool ok = true) {
        if (ses && !ses->c.alive && !dead) {
            dead = true; why = whyText(ses->c.why); lastTry = 0; tryGap = 2000;
            klog::f("smb: %s: связь пропала (%s)\n", title, why);
        }
        return ok && !dead;
    }
    void drop() {                                                        // старое соединение со всем, что на нём открыто
        delete ses; ses = nullptr;
        for (Handle& h : open_) h = Handle{};
        for (Pend& q : pend_) q = Pend{};
        aheadId_ = 0;
    }
    void space() { lastSpace = nowMs(); u64 t = 0, f = 0; if (ses->c.space(t, f)) { total_ = t; free_ = f; } }
    Pend* pending(u64 loc) { const u64 k = loc >> 32; return k >= 1 && k <= PENDING && pend_[k - 1].used ? &pend_[k - 1] : nullptr; }

    static char* dup(const char* s) { const u64 n = strlen(s) + 1; char* d = static_cast<char*>(heap::kmalloc(n)); if (d) memcpy(d, s, n); return d; }
    static u32 bucket(u32 parent, const char* s) { u32 h = 2166136261u ^ parent * 2654435761u; for (; *s; ++s) h = (h ^ (u8)*s) * 16777619u; return h % BUCKETS; }
    u32 findItem(u32 parent, const char* name) const {
        for (u32 i = heads_[bucket(parent, name)]; i; i = items_[i].next) if (items_[i].parent == parent && !strcmp(items_[i].name, name)) return i;
        return 0;
    }
    void hash(u32 id) { u32& h = heads_[bucket(items_[id].parent, items_[id].name)]; items_[id].next = h; h = id; }
    void unhash(u32 id) { for (u32* p = &heads_[bucket(items_[id].parent, items_[id].name)]; *p; p = &items_[*p].next) if (*p == id) { *p = items_[id].next; return; } }
    u32 item(u32 parent, const char* name) {
        if (n_ > ROOT) if (u32 id = findItem(parent, name)) return id;
        if (n_ == cap_) {
            const u32 cap = cap_ ? cap_ * 2 : 256;
            Item* p = static_cast<Item*>(heap::kmalloc((u64)cap * sizeof(Item)));
            if (!p) return 0;
            if (n_) memcpy(p, items_, (u64)n_ * sizeof(Item));
            if (items_) heap::kfree(items_);
            items_ = p; cap_ = cap;
        }
        char* nm = dup(name);
        if (!nm) return 0;
        items_[n_] = Item{ nm, parent, 0 };
        if (n_ > ROOT) hash(n_);
        return n_++;
    }
    // Путь от корня папки через обратную косую, у самой папки пустой.
    bool path(u32 id, char* out) const {
        u32 chain[DEPTH]; int n = 0;
        for (; id != ROOT; id = items_[id].parent) { if (!id || id >= n_ || n == DEPTH) return false; chain[n++] = id; }
        u64 k = 0;
        while (n--) {
            const char* s = items_[chain[n]].name; const u64 l = strlen(s);
            if (k + l + 2 > PATH) return false;
            if (k) out[k++] = '\\';
            memcpy(out + k, s, l); k += l;
        }
        out[k] = 0;
        return true;
    }
    void forget(u32 id) {
        if (aheadId_ == id) aheadId_ = 0;
        for (Handle& h : open_) if (h.id == id) { h.id = 0; after(ses->c.close(h.f)); }
    }
    void dropHandles() { aheadId_ = 0; for (Handle& h : open_) if (h.id) { h.id = 0; if (!dead) after(ses->c.close(h.f)); } }
    i64 get(u32 id, u64 off, void* out, u32 n) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!ready()) return -1;
            Handle* h = nullptr; Handle* old = &open_[0];
            for (Handle& x : open_) { if (x.id == id) h = &x; if (x.used < old->used) old = &x; }
            if (!h) {
                char p[PATH];
                if (!path(id, p)) return -1;
                h = old;
                if (h->id) { h->id = 0; if (!after(ses->c.close(h->f)) && dead) return -1; }
                if (!after(ses->c.open(p, Client::READING, h->f))) return -1;
                h->id = id;
            }
            h->used = nowMs() + 1;
            i64 k = ses->c.read(h->f, off, out, n);
            after();
            if (k >= 0) return k;
            h->id = 0;                                                   // сервер мог закрыть файл сам: откроем ещё раз
        }
        return -1;
    }
};

Mutex g_lock;
SmbVol* g_vols[MAX_VOLUMES] = {};
bool g_running = false;

void keeper() {
    for (;;) {
        sched::nap(1000);
        for (int i = 0; i < MAX_VOLUMES; ++i) {
            SmbVol* v;
            { MutexGuard g(g_lock); v = g_vols[i]; }
            if (!v) continue;
            v->keep();
            // Сам том остаётся: его ещё может держать начатое чтение. Соединение уже закрыто.
            if (v->gone) { MutexGuard g(g_lock); g_vols[i] = nullptr; }
        }
    }
}
struct Got { Computer* out; int cap, n; u32 ip[32]; };
void addFound(Got& k, u32 ip, const char* name) {
    int i = 0;
    while (i < k.n && k.ip[i] != ip) ++i;
    if (i == k.cap) return;
    if (i == k.n) { ++k.n; k.ip[i] = ip; k.out[i].name[0] = 0; net::ipStr(ip, k.out[i].host); }
    if (name[0]) copy(k.out[i].name, name, sizeof(Computer::name));
}
bool samePlace(const Place& a, const Place& b) { return a.port == b.port && !strcmp(a.host, b.host) && !strcmp(a.share, b.share) && !strcmp(a.user, b.user); }
}

int shares(const Place& p, Share* out, int cap, const char*& why) {
    Session* s = dial(p, "IPC$", why);
    if (!s) return -1;
    struct Ctx { Share* out; int cap, n; } c{ out, cap, 0 };
    u8* page = static_cast<u8*>(heap::kmalloc(PAGE));
    char server[110] = "\\\\"; join(server, p.host, sizeof(server));
    const bool ok = page && s->c.shares(server, [](void* x, const char* name, const char* note, u32 kind) {
        Ctx& k = *static_cast<Ctx*>(x);
        const int n = (int)strlen(name);
        if (kind & 0x0FFFFFFF || k.n == k.cap || !n || name[n - 1] == '$') return;      // только папки, без служебных
        copy(k.out[k.n].name, name, sizeof(Share::name)); copy(k.out[k.n].note, note, sizeof(Share::note)); ++k.n;
    }, &c, page, PAGE);
    if (page) heap::kfree(page);
    why = ok ? "" : whyText(s->c.why);
    delete s;
    return ok ? c.n : -1;
}

bool attached(const Place& p) {
    MutexGuard g(g_lock);
    for (SmbVol* v : g_vols) if (v && !v->gone && samePlace(v->place, p)) return true;
    return false;
}

bool attach(const Place& p, char* mountName, int cap, const char*& why) {
    if (attached(p)) { why = "Эта папка уже подключена"; return false; }
    Session* s = dial(p, p.share, why);
    if (!s) return false;
    char title[64]; copy(title, p.share, sizeof(title)); join(title, " (", sizeof(title));
    u32 ip;
    join(title, net::parseIp(p.host, ip) && s->c.computer[0] ? s->c.computer : p.host, sizeof(title) - 1); join(title, ")", sizeof(title));
    for (char* q = title; *q; ++q) if (*q == '/' || *q == '\\' || (u8)*q < 32) *q = '-';
    klog::f("smb: %s: версия %x%s%s\n", title, s->c.dialect, s->c.encrypted ? ", шифрование" : "", s->c.guest ? ", без имени" : "");
    SmbVol* v = new SmbVol(p, s);
    if (!v) { delete s; why = "Не хватило памяти"; return false; }
    copy(v->title, title, sizeof(v->title));
    MutexGuard g(g_lock);
    int i = 0;
    while (i < MAX_VOLUMES && g_vols[i]) ++i;
    why = "Подключено слишком много папок";
    if (i == MAX_VOLUMES || !v->ok()) { delete v; return false; }
    if (!g_running) {
        const int tid = sched::create(keeper, 64 * 1024);
        if (tid < 0) { delete v; why = "Не хватило памяти"; return false; }
        sched::setName(tid, "Сетевые папки"); sched::setAnyCpu(tid);
        g_running = true;
    }
    const int k = mount::attachRemote(title, v);
    if (k < 0) { delete v; return false; }
    copy(mountName, mount::at(k)->name, cap);
    g_vols[i] = v;
    why = "";
    return true;
}

int rows(Row* out, int cap) {
    MutexGuard g(g_lock);
    int n = 0;
    for (SmbVol* v : g_vols) {
        if (!v || v->gone || n == cap) continue;
        Row& r = out[n++];
        copy(r.name, v->title, sizeof(r.name)); copy(r.host, v->place.host, sizeof(r.host)); copy(r.share, v->place.share, sizeof(r.share));
        r.alive = !v->dead; r.why = v->why;
    }
    return n;
}

void detachAll() {
    for (int i = 0; i < mount::count(); ++i) { const mount::Mounted* m = mount::at(i); if (m && m->remote) mount::eject(i); }
}

int discover(Computer* out, int cap, int ms) {
    Got g{ out, cap > 32 ? 32 : cap, 0, {} };
    u8 q[1400];
    int n = net::ipp::mdnsQuery(q, "_smb._tcp.local");
    net::udpAskAll(MDNS_IP, MDNS_PORT, q, n, ms, [](void* c, u32 ip, const u8* d, int len) {
        net::ipp::Found f[4];
        if (net::ipp::mdnsParse(d, len, f, 4, "_smb._tcp.local") > 0) addFound(*static_cast<Got*>(c), ip, f[0].name);
    }, &g);
    u8 r[16]; net::tls::randomBytes(r, 16);
    n = wsdProbe(r, (char*)q, sizeof(q));
    net::udpAskAll(WSD_IP, WSD_PORT, q, n, ms, [](void* c, u32 ip, const u8* d, int len) { if (wsdComputer(d, len)) addFound(*static_cast<Got*>(c), ip, ""); }, &g);
    // Windows по WS-Discovery имени не называет, спрашиваем отдельно.
    for (int i = 0; i < g.n; ++i) {
        if (out[i].name[0]) continue;
        u8 a[1024]; char nm[16];
        const int k = net::udpAsk(g.ip[i], NB_PORT, q, nbQuery(nullptr, q), a, sizeof(a), 400);
        copy(out[i].name, k > 0 && nbName(a, k, nm) ? nm : out[i].host, sizeof(Computer::name));
    }
    return g.n;
}
}

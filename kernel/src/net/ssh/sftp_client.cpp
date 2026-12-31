// ЫвакОС - SFTP: сторона клиента (см. sftp.hpp). Читает и пишет пачкой запросов, иначе на
// далёком сервере каждые 32 КБ ждали бы целый круг по сети.
#include "sftp_wire.hpp"

namespace yvak::net::ssh::sftp {
namespace {
constexpr u32 PIECE = 32 * 1024, AHEAD = 32;
constexpr u32 DIR_NAMES_MAX = 100000;
}

bool Remote::failed(const char* what) { if (!error_[0]) scopy(error_, what, sizeof(error_)); return false; }

bool Remote::reply(u8& type, u32& id, Buf& body) {
    while (in_.size() < 4 || in_.size() - 4 < rd32(in_.p())) {
        if (in_.size() >= 4 && rd32(in_.p()) > PACKET_MAX + 1024) return failed("сервер прислал что-то не то");
        if (!p_.wait(in_)) return failed("связь оборвалась");
    }
    u32 n = rd32(in_.p());
    if (n < 5) return failed("сервер прислал что-то не то");
    Reader r(in_.p() + 4, n);
    type = r.byte();
    id = r.num();
    body.clear();
    body.put(r.p, r.n);
    in_.drop(4 + (u64)n);
    return !body.bad || failed("не хватило памяти");
}
bool Remote::statusOk(u8 type, Buf& body, const char* path) {
    if (type != P_STATUS) return failed("сервер прислал что-то не то");
    Reader r(body.p(), body.size());
    u32 s = r.num();
    if (r.ok && s == S_OK) return true;
    if (error_[0]) return false;
    scopy(error_, path, sizeof(error_));
    scat(error_, s == S_NO_FILE ? ": нет такого файла или папки" : s == S_DENIED ? ": нет прав" : ": сервер отказал", sizeof(error_));
    return false;
}

bool Remote::hello() {
    Buf b, p;
    b.byte(P_INIT); b.num(3);
    p.str(b);
    if (!p_.send(p)) return failed("связь оборвалась");
    u8 type; u32 ver; Buf body;
    return reply(type, ver, body) && ((type == P_VERSION && ver >= 3) || failed("сервер не знает нужную версию SFTP"));
}
bool Remote::stat(const char* path, Attr& a, bool quiet) {
    Buf b, p, body;
    b.byte(P_STAT); b.num(++id_); b.str(path);
    p.str(b);
    if (!p_.send(p)) return failed("связь оборвалась");
    u8 type; u32 id;
    if (!reply(type, id, body)) return false;
    if (type != P_ATTRS) { bool r = statusOk(type, body, path); if (quiet) error_[0] = 0; return r && false; }
    Reader r(body.p(), body.size());
    getAttr(r, a);
    return r.ok || failed("сервер прислал что-то не то");
}
bool Remote::openHandle(u8 op, const char* path, u32 flags, u32 mode, Buf& handle) {
    Buf b, p, body;
    b.byte(op); b.num(++id_); b.str(path);
    if (op == P_OPEN) { b.num(flags); b.num(A_PERM); b.num(mode); }
    p.str(b);
    if (!p_.send(p)) return failed("связь оборвалась");
    u8 type; u32 id;
    if (!reply(type, id, body)) return false;
    if (type != P_HANDLE) { statusOk(type, body, path); return failed("сервер прислал что-то не то"); }
    Reader r(body.p(), body.size());
    Span h = r.str();
    handle.clear();
    handle.put(h.p, h.n);
    return r.ok || failed("сервер прислал что-то не то");
}
void Remote::closeHandle(const Buf& handle, bool* ok) {
    Buf b, p, body;
    b.byte(P_CLOSE); b.num(++id_); b.str(handle);
    p.str(b);
    u8 type; u32 id;
    if (!p_.send(p) || !reply(type, id, body)) { *ok = failed("связь оборвалась"); return; }
    if (*ok) *ok = statusOk(type, body, "файл");  // сервер мог не дописать на диск
}

bool Remote::get(const char* path, Sink sink, void* ctx) {
    error_[0] = 0;
    Attr a;
    Buf h, body;
    if (!stat(path, a) || !openHandle(P_OPEN, path, F_READ, 0, h)) return false;
    // Запросы по порядку: off[i] и want[i] ждут ответа с номером first + i.
    struct Ask { u64 off; u32 want, id; bool used; } asks[AHEAD] = {};
    u64 next = 0, done = 0;
    bool end = false, ok = true;
    int waiting = 0;
    auto ask = [&](Ask& s, u64 off, u32 want) {
        s = { off, want, ++id_, true };
        Buf b, p;
        b.byte(P_READ); b.num(s.id); b.str(h); b.num64(off); b.num(want);
        p.str(b);
        ++waiting;
        if (!p_.send(p)) ok = failed("связь оборвалась");
    };
    for (;;) {
        for (Ask& s : asks) {
            // За известным размером спрашиваем по одному: файл мог вырасти или быть без размера.
            if (!ok || end || s.used || (next >= a.size && waiting)) continue;
            ask(s, next, PIECE);
            next += PIECE;
        }
        if (!waiting) break;
        u8 type; u32 id;
        if (!reply(type, id, body)) return false;
        Ask* s = nullptr;
        for (Ask& x : asks) if (x.used && x.id == id) s = &x;
        if (!s) return failed("сервер прислал что-то не то");
        s->used = false;
        --waiting;
        if (type == P_STATUS) {
            Reader r(body.p(), body.size());
            if (r.num() == S_EOF) end = true; else ok = statusOk(type, body, path);
            continue;
        }
        Reader r(body.p(), body.size());
        Span d = r.str();
        if (type != P_DATA || !r.ok || !d.n || d.n > s->want) { ok = failed("сервер прислал что-то не то"); continue; }
        if (ok && !sink(ctx, s->off, d.p, d.n)) ok = failed("не записалось на наш диск");
        done += d.n;
        p_.progress(done, a.size);
        if (ok && d.n < s->want) ask(*s, s->off + d.n, s->want - (u32)d.n);   // короткий ответ: дочитать кусок
    }
    closeHandle(h, &ok);
    return ok;
}

bool Remote::put(const char* path, u64 size, u32 mode, Source source, void* ctx) {
    error_[0] = 0;
    Buf h, body;
    if (!openHandle(P_OPEN, path, F_WRITE | F_CREATE | F_TRUNC, mode, h)) return false;
    u64 off = 0;
    u32 waiting = 0;
    bool ok = true;
    while (waiting || (ok && off < size)) {
        while (ok && off < size && waiting < AHEAD) {
            u32 k = size - off < PIECE ? (u32)(size - off) : PIECE;
            Buf p;
            u32 body_ = 1 + 4 + 4 + (u32)h.size() + 8 + 4 + k;
            p.num(body_); p.byte(P_WRITE); p.num(++id_); p.str(h); p.num64(off); p.num(k);
            u8* t = p.room(k);
            if (!t) { ok = failed("не хватило памяти"); break; }
            i64 got = source(ctx, off, t, k);
            if (got != (i64)k) { ok = failed("наш файл не читается"); break; }
            p.n += k;
            if (!p_.send(p)) return failed("связь оборвалась");
            off += k;
            ++waiting;
            p_.progress(off, size);
        }
        if (!waiting) break;
        u8 type; u32 id;
        if (!reply(type, id, body)) return false;
        --waiting;
        if (!statusOk(type, body, path)) ok = false;
    }
    closeHandle(h, &ok);
    return ok;
}
bool Remote::mkdir(const char* path) {
    error_[0] = 0;
    Attr a;
    if (stat(path, a, true)) return a.dir || failed("на сервере уже есть файл с таким именем");
    if (error_[0]) return false;
    Buf b, p, body;
    b.byte(P_MKDIR); b.num(++id_); b.str(path); b.num(0);
    p.str(b);
    if (!p_.send(p)) return failed("связь оборвалась");
    u8 type; u32 id;
    return reply(type, id, body) && statusOk(type, body, path);
}
bool Remote::list(const char* path, Each each, void* ctx) {
    error_[0] = 0;
    Buf h, body;
    if (!openHandle(P_OPENDIR, path, 0, 0, h)) return false;
    bool ok = true;
    for (u32 seen = 0; ok;) {
        Buf b, p;
        b.byte(P_READDIR); b.num(++id_); b.str(h);
        p.str(b);
        u8 type; u32 id;
        if (!p_.send(p) || !reply(type, id, body)) return failed("связь оборвалась");
        Reader r(body.p(), body.size());
        u32 n = r.num();
        if (type == P_STATUS) { if (n != S_EOF) ok = statusOk(type, body, path); break; }
        if (type != P_NAME) { ok = failed("сервер прислал что-то не то"); break; }
        for (; n && ok; --n) {
            char name[300];
            Attr a;
            bool named = r.str().text(name, sizeof(name));
            r.str();
            getAttr(r, a);
            if (!r.ok || ++seen > DIR_NAMES_MAX) { ok = failed("сервер прислал что-то не то"); break; }
            // Имя с чертой или ".." увело бы запись из нашей папки.
            bool bad = !named || !name[0] || (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2])));
            for (const char* c = name; *c; ++c) if (*c == '/') bad = true;
            if (!bad && !each(ctx, name, a)) ok = failed("остановлено");
        }
    }
    closeHandle(h, &ok);
    return ok;
}
}

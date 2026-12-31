// ЫвакОС - SFTP: сторона сервера (см. sftp.hpp).
#include "sftp.hpp"
#include "sftp_wire.hpp"

namespace yvak::net::ssh::sftp {
namespace {
constexpr u64 OUT_MAX = 1024 * 1024;
constexpr int LIST_AT_ONCE = 100;

bool handleOf(Span s, int& h) {
    if (s.n != 4) return false;
    u32 v = rd32(s.p);
    h = (int)v;
    return v < 0x10000;
}
void two(char* d, u32 v) { d[0] = (char)('0' + v / 10 % 10); d[1] = (char)('0' + v % 10); }

// Строка как у ls -l: её показывает sftp, программы смотрят на поля.
void longName(const char* name, const Attr& a, char* out, int cap) {
    char m[11] = "----------";
    if (a.dir) m[0] = 'd';
    for (int i = 0; i < 9; ++i) if (a.mode >> (8 - i) & 1) m[1 + i] = "rwx"[i % 3];
    scopy(out, m, cap);
    scat(out, " 1 ", cap); scatNum(out, a.uid, cap); scat(out, " ", cap); scatNum(out, a.gid, cap);
    scat(out, " ", cap); scatNum(out, a.size, cap);
    // День по григорианскому календарю из числа суток с 1970 года.
    u32 z = a.mtime / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
    u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u32 mp = (5 * doy + 2) / 153, day = doy - (153 * mp + 2) / 5 + 1, mon = mp < 10 ? mp + 3 : mp - 9;
    u32 year = yoe + era * 400 + (mon <= 2);
    static const char* MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    char d[4] = " 00";
    two(d + 1, day);
    scat(out, " ", cap); scat(out, MON[mon - 1], cap); scat(out, d, cap); scat(out, "  ", cap);
    scatNum(out, year, cap); scat(out, " ", cap); scat(out, name, cap);
}
}

bool fullPath(const char* home, const char* path, char out[PATH]) {
    char t[PATH * 2];
    scopy(t, path[0] == '/' ? "" : home, sizeof(t));
    if (len(t) + len(path) + 2 > sizeof(t)) return false;
    scat(t, "/", sizeof(t));
    scat(t, path, sizeof(t));
    int n = 0;
    for (const char* p = t; *p;) {
        while (*p == '/') ++p;
        const char* e = p;
        while (*e && *e != '/') ++e;
        int k = (int)(e - p);
        if (!k || (k == 1 && p[0] == '.')) { p = e; continue; }
        if (k == 2 && p[0] == '.' && p[1] == '.') { while (n && out[--n] != '/') {} p = e; continue; }
        if (n + k + 2 > PATH) return false;
        out[n++] = '/';
        copy(out + n, p, (u64)k);
        n += k;
        p = e;
    }
    if (!n) out[n++] = '/';
    out[n] = 0;
    return true;
}

void Service::status(u32 id, Status s) {
    static const char* TEXT[] = { "ok", "end of file", "no such file", "permission denied", "failure", "bad message" };
    Buf b;
    b.byte(P_STATUS); b.num(id); b.num(s); b.str(s <= S_BAD ? TEXT[s] : "not supported"); b.str("");
    out.str(b);
}
void Service::attrs(u32 id, const Attr& a) {
    Buf b;
    b.byte(P_ATTRS); b.num(id); putAttr(b, a);
    out.str(b);
}
void Service::names(Buf& b, const char* name, const Attr& a) {
    char l[PATH + 100];
    longName(name, a, l, sizeof(l));
    b.str(name); b.str(l); putAttr(b, a);
}
void Service::list(u32 id, int h) {
    Buf b, body;
    char name[300];
    Attr a;
    u32 n = 0;
    Status s = S_OK;
    while (n < LIST_AT_ONCE && (s = f_.next(h, name, sizeof(name), a)) == S_OK) { names(body, name, a); ++n; a = Attr{}; }
    if (!n) { status(id, s); return; }
    b.byte(P_NAME); b.num(id); b.num(n); b.put(body.p(), body.size());
    out.str(b);
}

bool Service::feed(const void* d, u64 n) {
    in_.put(d, n);
    while (in_.size() >= 4 && out.size() < OUT_MAX) {
        u32 k = rd32(in_.p());
        if (k < 1 || k > PACKET_MAX) return false;
        if (in_.size() - 4 < k) break;
        one(Reader(in_.p() + 4, k));
        in_.drop(4 + (u64)k);
    }
    return !in_.bad && !out.bad;
}

void Service::one(Reader r) {
    u8 type = r.byte();
    if (type == P_INIT) {
        Buf b;
        b.byte(P_VERSION); b.num(3); b.str("posix-rename@openssh.com"); b.str("1");
        out.str(b);
        return;
    }
    u32 id = r.num();
    char raw[PATH], path[PATH], to[PATH];
    int h = -1;
    Attr a;
    auto takePath = [&](char* p) { return r.str().text(raw, sizeof(raw)) && fullPath(f_.home(), raw, p); };
    Status s = S_BAD;
    switch (type) {
        case P_OPEN:
            if (takePath(path)) {
                u32 flags = r.num();
                s = r.ok ? f_.open(path, flags, h) : S_BAD;
                if (s == S_OK) { Buf b; b.byte(P_HANDLE); b.num(id); b.num(4); b.num((u32)h); out.str(b); return; }
            }
            break;
        case P_OPENDIR:
            if (takePath(path) && (s = f_.openDir(path, h)) == S_OK) { Buf b; b.byte(P_HANDLE); b.num(id); b.num(4); b.num((u32)h); out.str(b); return; }
            break;
        case P_CLOSE: if (handleOf(r.str(), h)) s = f_.close(h); break;
        case P_READ: {
            bool ok = handleOf(r.str(), h);
            u64 off = r.num64();
            u32 want = r.num(), got = 0;
            if (!ok || !r.ok) break;
            if (want > READ_MAX) want = READ_MAX;
            Buf b;
            b.byte(P_DATA); b.num(id); b.num(0);
            u8* t = b.room(want);
            s = t ? f_.read(h, off, t, want, got) : S_FAILURE;
            if (s != S_OK) break;
            b.n += got;
            be32(b.p() + 5, got);
            out.str(b);
            return;
        }
        case P_WRITE: {
            bool ok = handleOf(r.str(), h);
            u64 off = r.num64();
            Span d = r.str();
            if (ok && r.ok) s = f_.write(h, off, d.p, (u32)d.n);
            break;
        }
        case P_LSTAT: case P_STAT:
            if (takePath(path) && (s = f_.stat(path, a)) == S_OK) { attrs(id, a); return; }
            break;
        case P_FSTAT:
            if (handleOf(r.str(), h) && (s = f_.handleStat(h, a)) == S_OK) { attrs(id, a); return; }
            break;
        case P_SETSTAT:
            if (takePath(path)) {
                u32 mask = getAttr(r, a);
                s = !r.ok ? S_BAD : mask & A_PERM ? f_.chmod(path, a.mode & 0777) : S_OK;
            }
            break;
        // Права и время уже открытого файла ставит scp -p. Время у нас своё, права даёт open.
        case P_FSETSTAT: s = S_OK; break;
        case P_READDIR: if (handleOf(r.str(), h)) { list(id, h); return; } break;
        case P_REMOVE: case P_RMDIR: if (takePath(path)) s = f_.remove(path, type == P_RMDIR); break;
        case P_MKDIR: if (takePath(path)) s = f_.mkdir(path); break;
        case P_REALPATH:
            if (takePath(path)) { Buf b; b.byte(P_NAME); b.num(id); b.num(1); f_.stat(path, a); names(b, path, a); out.str(b); return; }
            break;
        case P_RENAME: if (takePath(path) && takePath(to)) s = f_.rename(path, to, false); break;
        case P_EXTENDED:
            s = S_UNSUPPORTED;
            if (r.str().is("posix-rename@openssh.com")) s = takePath(path) && takePath(to) ? f_.rename(path, to, true) : S_BAD;
            break;
        default: s = S_UNSUPPORTED; break;
    }
    status(id, s);
}
}

// ЫвакОС - SSH: файлы ключей (см. keyfile.hpp).
#include "keyfile.hpp"
extern "C" {
#include "bearssl.h"
}

namespace yvak::net::ssh {
namespace {
constexpr const char* ABC = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr const char* HEAD = "-----BEGIN OPENSSH PRIVATE KEY-----";
constexpr const char* TAIL = "-----END OPENSSH PRIVATE KEY-----";
constexpr int LINE = 70;

int digit(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}
struct Text { const char* p; u64 n; };
bool eq(Text a, const char* b) { return a.n == len(b) && !__builtin_memcmp(a.p, b, a.n); }

// Следующая строка без пробелов по краям. false - текст кончился.
bool nextLine(Text& t, Text& line) {
    if (!t.n) return false;
    u64 e = 0;
    while (e < t.n && t.p[e] != '\n') ++e;
    line = { t.p, e };
    u64 used = e < t.n ? e + 1 : e;
    t.p += used; t.n -= used;
    while (line.n && (*line.p == ' ' || *line.p == '\t')) { ++line.p; --line.n; }
    while (line.n && (u8)line.p[line.n - 1] <= ' ') --line.n;
    return true;
}
Text word(Text& l) {
    while (l.n && (*l.p == ' ' || *l.p == '\t')) { ++l.p; --l.n; }
    u64 e = 0;
    while (e < l.n && l.p[e] != ' ' && l.p[e] != '\t') ++e;
    Text w{ l.p, e };
    l.p += e; l.n -= e;
    return w;
}
bool keyIs(Text b64, Span key) {
    Buf b;
    return unbase64(b64.p, b64.n, b) && b.size() == key.n && same(b.p(), key.p, key.n);
}
char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

// Скрытое имя: |1|соль|HMAC-SHA1 от имени.
bool hashedIs(Text m, const char* name) {
    u64 bar = 3;
    while (bar < m.n && m.p[bar] != '|') ++bar;
    Buf salt, sum;
    if (bar >= m.n || !unbase64(m.p + 3, bar - 3, salt) || !unbase64(m.p + bar + 1, m.n - bar - 1, sum) || sum.size() != 20) return false;
    br_hmac_key_context kc;
    br_hmac_context h;
    u8 out[20];
    br_hmac_key_init(&kc, &br_sha1_vtable, salt.p(), salt.size());
    br_hmac_init(&h, &kc, 0);
    br_hmac_update(&h, name, len(name));
    br_hmac_out(&h, out);
    return same(out, sum.p(), 20);
}
// Образец с * и ?.
bool glob(const char* p, u64 pn, const char* s) {
    if (!pn) return !*s;
    if (*p == '*') { do if (glob(p + 1, pn - 1, s)) return true; while (*s++); return false; }
    return *s && (*p == '?' || low(*p) == low(*s)) && glob(p + 1, pn - 1, s + 1);
}
bool hostsMatch(Text list, const char* name) {
    if (list.n > 3 && !__builtin_memcmp(list.p, "|1|", 3)) return hashedIs(list, name);
    bool hit = false;
    for (u64 at = 0; at < list.n;) {
        u64 e = at;
        while (e < list.n && list.p[e] != ',') ++e;
        bool no = list.p[at] == '!';
        u64 from = at + no;
        int stars = 0;
        for (u64 i = from; i < e; ++i) stars += list.p[i] == '*';
        if (stars <= 4 && glob(list.p + from, e - from, name)) { if (no) return false; hit = true; }
        at = e + 1;
    }
    return hit;
}
void hostName(const char* host, int port, char* out, int cap) {
    out[0] = 0;
    if (port != 22) scat(out, "[", cap);
    scat(out, host, cap);
    if (port != 22) { scat(out, "]:", cap); scatNum(out, (u64)port, cap); }
    for (char* c = out; *c; ++c) *c = low(*c);
}
}

void base64(const void* d, u64 n, Buf& out) {
    const u8* p = static_cast<const u8*>(d);
    for (u64 i = 0; i < n; i += 3) {
        u32 v = (u32)p[i] << 16 | (i + 1 < n ? (u32)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        out.byte((u8)ABC[v >> 18]); out.byte((u8)ABC[v >> 12 & 63]);
        out.byte(i + 1 < n ? (u8)ABC[v >> 6 & 63] : '='); out.byte(i + 2 < n ? (u8)ABC[v & 63] : '=');
    }
}
bool unbase64(const char* s, u64 n, Buf& out) {
    u32 v = 0;
    int bits = 0;
    while (n && s[n - 1] == '=') --n;
    for (u64 i = 0; i < n; ++i) {
        int x = digit(s[i]);
        if (x < 0) return false;
        v = v << 6 | (u32)x;
        bits += 6;
        if (bits >= 8) { bits -= 8; out.byte((u8)(v >> bits)); }
    }
    return !out.bad && bits < 6;
}

void publicLine(const Key& k, char out[PUBLIC_LINE]) {
    Buf blob, b64;
    blob.str("ssh-ed25519"); blob.str(k.pub, 32);
    base64(blob.p(), blob.size(), b64);
    b64.byte(0);
    scopy(out, "ssh-ed25519 ", PUBLIC_LINE);
    if (!b64.bad) scat(out, reinterpret_cast<const char*>(b64.p()), PUBLIC_LINE);
    if (k.note[0]) { scat(out, " ", PUBLIC_LINE); scat(out, k.note, PUBLIC_LINE); }
}
void fingerprint(Span key, char out[FINGERPRINT]) {
    u8 h[HASH];
    Buf b;
    sha256(key.p, key.n, h);
    base64(h, HASH, b);
    scopy(out, "SHA256:", FINGERPRINT);
    if (b.size() < 44) return;
    b.p()[43] = 0;                                // без = в конце, как у OpenSSH
    scat(out, reinterpret_cast<const char*>(b.p()), FINGERPRINT);
}

KeyRead readPrivate(const char* text, u64 n, Key& k) {
    Text t{ text, n }, l;
    Buf b64, b;
    bool in = false, end = false;
    while (!end && nextLine(t, l)) {
        if (eq(l, HEAD)) in = true;
        else if (in && eq(l, TAIL)) end = true;
        else if (in) b64.put(l.p, l.n);
    }
    if (!end) return in || n < 10 || __builtin_memcmp(text, "-----BEGIN", 10) ? KeyRead::BROKEN : KeyRead::OTHER;
    if (!unbase64(reinterpret_cast<const char*>(b64.p()), b64.size(), b)) return KeyRead::BROKEN;
    Reader r(b.p(), b.size());
    Span magic = r.take(15), cipher = r.str(), kdf = r.str();
    r.str();
    u32 count = r.num();
    r.str();
    Span body = r.str();
    if (!r.ok || __builtin_memcmp(magic.p, "openssh-key-v1", 15) || count != 1) return KeyRead::BROKEN;
    if (!cipher.is("none") || !kdf.is("none")) return KeyRead::LOCKED;
    Reader q(body);
    u32 a = q.num(), c = q.num();
    Span kind = q.str();
    if (!q.ok || a != c) return KeyRead::BROKEN;
    if (!kind.is("ssh-ed25519")) return KeyRead::OTHER;
    Span pub = q.str(), sec = q.str(), note = q.str();
    if (!q.ok || pub.n != 32 || sec.n != 64 || !same(sec.p + 32, pub.p, 32)) return KeyRead::BROKEN;
    copy(k.pub, pub.p, 32);
    copy(k.secret, sec.p, 64);
    if (!note.text(k.note, sizeof(k.note))) k.note[0] = 0;
    return KeyRead::OK;
}
void writePrivate(const Key& k, Buf& out) {
    Buf blob, body, b, b64;
    blob.str("ssh-ed25519"); blob.str(k.pub, 32);
    u8 chk[4];
    randomBytes(chk, 4);
    body.put(chk, 4); body.put(chk, 4);
    body.str("ssh-ed25519"); body.str(k.pub, 32); body.str(k.secret, 64); body.str(k.note);
    for (u8 i = 1; body.size() % 8; ++i) body.byte(i);
    b.put("openssh-key-v1", 15);
    b.str("none"); b.str("none"); b.str(""); b.num(1);
    b.str(blob); b.str(body);
    base64(b.p(), b.size(), b64);
    out.text(HEAD); out.text("\n");
    for (u64 at = 0; at < b64.size(); at += LINE) {
        u64 left = b64.size() - at;
        out.put(b64.p() + at, left < LINE ? left : LINE);
        out.text("\n");
    }
    out.text(TAIL); out.text("\n");
}

Known knownHost(const char* text, u64 n, const char* host, int port, Span key, char* kind, int cap) {
    char name[300];
    hostName(host, port, name, sizeof(name));
    if (cap) kind[0] = 0;
    Text t{ text, n }, l;
    Known got = Known::NEW;
    while (nextLine(t, l)) {
        if (!l.n || *l.p == '#') continue;
        Text w = word(l);
        bool revoked = eq(w, "@revoked");
        if (*w.p == '@') { if (!revoked) continue; w = word(l); }
        if (!hostsMatch(w, name)) continue;
        Text type = word(l), b64 = word(l);
        bool same = key.n && keyIs(b64, key);
        if (revoked) { if (same) return Known::REVOKED; continue; }
        if (cap && !kind[0] && type.n < (u64)cap) { copy(kind, type.p, type.n); kind[type.n] = 0; }
        if (same) got = Known::SAME;
        else if (got == Known::NEW) got = Known::CHANGED;
    }
    return got;
}
void knownLine(const char* host, int port, Span key, Buf& out) {
    char name[300], kind[40];
    hostName(host, port, name, sizeof(name));
    if (!keyKind(key, kind, sizeof(kind))) return;
    out.text(name); out.text(" "); out.text(kind); out.text(" ");
    base64(key.p, key.n, out);
    out.text("\n");
}

namespace {
bool plainKeyLine(Text l, Text& b64) {
    if (!l.n || *l.p == '#') return false;
    Text type = word(l);
    b64 = word(l);
    return b64.n && (eq(type, "ssh-ed25519") || eq(type, "ssh-rsa") || eq(type, "ecdsa-sha2-nistp256"));
}
}
bool authorized(const char* text, u64 n, Span key) {
    Text t{ text, n }, l, b64;
    char kind[40];
    if (!keyKind(key, kind, sizeof(kind))) return false;
    while (nextLine(t, l)) if (plainKeyLine(l, b64) && keyIs(b64, key)) return true;
    return false;
}
int authorizedCount(const char* text, u64 n) {
    Text t{ text, n }, l, b64;
    int k = 0;
    while (nextLine(t, l)) k += plainKeyLine(l, b64);
    return k;
}
}

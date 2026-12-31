// ЫвакОС - клиент сетевых папок: SMB 2.0.2, 2.1, 3.0, 3.0.2, 3.1.1.
//
// Старого SMB1 нет намеренно. Вход NTLMv2, каждое сообщение подписано, шифрование включается,
// когда его просит сервер. Ответы сервера считаются чужими данными: любая длина и смещение
// сверяются с границами пакета. Без зависимостей от ядра (tests/test_smb.cpp).
#pragma once
#include "smb_crypt.hpp"

namespace yvak::net::smb {
// Соединение, которым клиент пользуется. recv либо даёт ровно n байт, либо отказ.
struct Wire {
    virtual bool send(const u8* d, int n) = 0;
    virtual bool recv(u8* d, int n) = 0;
    virtual void random(u8* d, int n) = 0;
    virtual u64 stamp() = 0;                       // время Windows: сотни наносекунд с 1601 года
};

enum Why { FINE, NO_LINK, BAD_ANSWER, BAD_LOGIN, NO_ACCESS, NO_SHARE, NOT_FOUND, EXISTS, BUSY, FULL, NOT_EMPTY, OLD_SERVER, NO_SIGN, READ_ONLY, FAILED };
inline const char* whyText(Why w) {
    switch (w) {
    case FINE: return "";
    case NO_LINK: return "Сервер не отвечает";
    case BAD_ANSWER: return "Ответ сервера не разобрать";
    case BAD_LOGIN: return "Имя или пароль не подошли";
    case NO_ACCESS: return "Нет доступа";
    case NO_SHARE: return "На сервере нет такой папки";
    case NOT_FOUND: return "Файл не найден";
    case EXISTS: return "Такое имя уже есть";
    case BUSY: return "Файл занят другой программой";
    case FULL: return "На сервере кончилось место";
    case NOT_EMPTY: return "Папка не пустая";
    case OLD_SERVER: return "Сервер умеет только старый SMB1, он небезопасен";
    case NO_SIGN: return "Подпись сервера не сошлась, соединение закрыто";
    case READ_ONLY: return "Папка только для чтения";
    default: return "Сервер отказал";
    }
}

struct Info { u64 size; u64 mtime; u32 attr; };                         // mtime - время Windows
inline bool isDir(u32 attr) { return attr & 0x10; }
inline bool isLink(u32 attr) { return attr & 0x400; }
struct FileId { u8 b[16]; };
using ListFn = bool (*)(void* ctx, const char* name, const Info& i);
using ShareFn = void (*)(void* ctx, const char* name, const char* note, u32 kind);

class Client {
    enum Cmd { NEGOTIATE = 0, SETUP = 1, TREE = 3, CREATE = 5, CLOSE = 6, READ = 8, WRITE = 9, IOCTL = 11, ECHO = 13, LISTDIR = 14, QUERY = 16, SET = 17 };
    static constexpr int H = 64, SEAL = 52, BODY = 4 + SEAL;             // место перед сообщением: длина и шифровка
    static constexpr u32 PENDING = 0x103, MORE = 0xC0000016, OVERFLOW_ = 0x80000005, NO_MORE = 0x80000006, END = 0xC0000011;
public:
    static constexpr u32 STEP = 1u << 20;                                // больше за раз не просим
    static constexpr int BUF = (int)STEP + 4096;                         // столько памяти нужно буферу

    Client(Wire& w, u8* memory) : wire(w), buf(memory) {}
    ~Client() { wipe(signKey, 16); wipe(sealKey, 16); wipe(openKey, 16); }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    bool alive = false;
    Why why = FINE;
    u32 lastStatus = 0;
    u32 dialect = 0;
    bool encrypted = false, guest = false;
    bool readOnly = false;
    char computer[64] = {};

    // Знакомство и вход. Пустое имя - без имени (открытые папки).
    bool login(const char* user, const char* domain, const char* pass) {
        anon = !user[0];
        if (!negotiate()) return false;
        u8 hello[NTLM_NEGOTIATE], ans[NTLM_CAP], chal[2048], key[16] = {};
        const int hn = ntlmHello(hello);
        int n = 0;
        if (!setup(hello, hn)) return false;
        if (lastStatus != MORE || !blob(4, 6, n) || n > (int)sizeof(chal)) return fail(lastStatus && lastStatus != MORE ? reason(lastStatus) : BAD_ANSWER);
        // Сервер мог завернуть NTLM в SPNEGO: нужна сама запись.
        const u8* b = msg + blobAt; int at = 0;
        while (at + 8 <= n && __builtin_memcmp(b + at, "NTLMSSP\0", 8)) ++at;
        Challenge c;
        n -= at;
        put(chal, b + at, (u64)(n > 0 ? n : 0));
        if (!ntlmChallenge(chal, n, c)) return fail(BAD_ANSWER);
        put(computer, c.computer, sizeof(computer));
        u8 rnd[24];
        wire.random(rnd, 24);
        const int an = ntlmAnswer(c, hello, hn, chal, n, user, domain, pass, rnd, wire.stamp(), ans, sizeof(ans), key);
        wipe(rnd, 24);
        if (an < 0) return fail(BAD_LOGIN);
        // Ключи нужны раньше ответа: он уже подписан.
        pendingKey = key;
        const bool ok = setup(ans, an);
        pendingKey = nullptr;
        wipe(ans, sizeof(ans)); wipe(key, 16);
        if (!ok) return false;
        if (lastStatus) return fail(reason(lastStatus));
        if (msgN < H + 8) return fail(BAD_ANSWER);
        const u32 fl = g16(msg + H + 2);
        guest = (fl & 3) || !signing;
        if (guest && user[0]) return fail(BAD_LOGIN);                    // имя назвали, а пустили как гостя
        if (!guest && !signedReply) return fail(NO_SIGN);
        if (fl & 4) { if (!canSeal || guest) return fail(NO_ACCESS); encrypted = true; }
        return alive = true;
    }

    // path вида \\сервер\папка.
    bool openShare(const char* path) {
        u8* b = begin(TREE);
        int n = utf16(path, b + 8, 1024);
        if (n < 0) return fail(NO_SHARE, false);
        p16(b, 9); p16(b + 4, H + 8); p16(b + 6, (u32)n);
        if (!call(TREE, 8 + n)) return false;
        if (lastStatus) return fail(lastStatus == 0xC00000CC || lastStatus == 0xC0000034 ? NO_SHARE : reason(lastStatus), false);
        if (msgN < H + 16) return fail(BAD_ANSWER);
        tree = g32(msg + 36);
        if (g32(msg + H + 4) & 0x8000) { if (!canSeal || guest) return fail(NO_ACCESS, false); encrypted = true; }
        readOnly = !(g32(msg + H + 12) & 0x2);                           // права на запись данных
        return dialect >= 0x311 || guest || validate();
    }

    bool ping() { u8* b = begin(ECHO); p16(b, 4); return call(ECHO, 4) && !lastStatus; }

    enum Open { READING, WRITING, NEW_FILE, REPLACE, LIST, NEW_DIR, REMOVING, CHANGING, PIPE };
    bool open(const char* path, Open how, FileId& id, Info* info = nullptr) {
        struct Mode { u32 access, dispose, options; };
        static const Mode M[] = {
            { 0x00120089, 1, 0x40 }, { 0x00120196, 1, 0x40 }, { 0x00130196, 2, 0x40 }, { 0x00130196, 5, 0x40 }, { 0x00120089, 1, 0x1 },
            { 0x00120089, 2, 0x1 }, { 0x00010080, 1, 0x200000 }, { 0x00110080, 1, 0x200000 }, { 0x0012019F, 1, 0 } };
        const Mode& m = M[how];
        u8* b = begin(CREATE);
        int n = utf16(path, b + 56, 4000);
        if (n < 0) return fail(NOT_FOUND, false);
        p16(b, 57); p32(b + 4, 2); p32(b + 24, m.access); p32(b + 28, how == NEW_DIR ? 0x10 : 0x80);
        p32(b + 32, 7); p32(b + 36, m.dispose); p32(b + 40, m.options);
        p16(b + 44, H + 56); p16(b + 46, (u32)n);
        if (!n) p16(b + 56, 0);
        if (!call(CREATE, 56 + (n ? n : 2))) return false;
        if (lastStatus) return fail(reason(lastStatus), false);
        if (msgN < H + 88) return fail(BAD_ANSWER);
        put(id.b, msg + H + 64, 16);
        if (info) { info->mtime = g64(msg + H + 24); info->size = g64(msg + H + 48); info->attr = g32(msg + H + 56); }
        return true;
    }
    bool close(const FileId& id) {
        u8* b = begin(CLOSE);
        p16(b, 24); put(b + 8, id.b, 16);
        return call(CLOSE, 24) && (!lastStatus || fail(reason(lastStatus), false));
    }

    // Сколько прочитано, 0 - конец файла, -1 - отказ.
    i64 read(const FileId& id, u64 off, void* out, u32 n) {
        n = clip(n, maxRead);
        u8* b = begin(READ);
        p16(b, 49); b[2] = H + 16; p32(b + 4, n); p64(b + 8, off); put(b + 16, id.b, 16);
        if (!call(READ, 49, n)) return -1;
        if (lastStatus == END) return 0;
        if (lastStatus && lastStatus != OVERFLOW_) { fail(reason(lastStatus), false); return -1; }
        if (msgN < H + 16) { fail(BAD_ANSWER); return -1; }
        const u32 at = msg[H + 2], got = g32(msg + H + 4);
        if (got > n || at < (u32)H + 16 || at > (u32)msgN || got > (u32)msgN - at) { fail(BAD_ANSWER); return -1; }
        put(out, msg + at, got);
        return got;
    }
    bool write(const FileId& id, u64 off, const void* data, u64 len) {
        for (u64 done = 0; done < len;) {
            const u32 n = clip(len - done > STEP ? STEP : (u32)(len - done), maxWrite);
            u8* b = begin(WRITE);
            p16(b, 49); p16(b + 2, H + 48); p32(b + 4, n); p64(b + 8, off + done); put(b + 16, id.b, 16);
            put(b + 48, (const u8*)data + done, n);
            if (!call(WRITE, 48 + (int)n, n)) return false;
            if (lastStatus) return fail(reason(lastStatus), false);
            const u32 got = msgN >= H + 16 ? g32(msg + H + 4) : 0;
            if (!got || got > n) return fail(BAD_ANSWER);
            done += got;
        }
        return true;
    }

    bool list(const char* path, ListFn fn, void* ctx, u8* page, u32 pageN) {
        FileId id;
        if (!open(path, LIST, id)) return false;
        bool ok = true, go = true;
        for (bool first = true; go; first = false) {
            u8* b = begin(LISTDIR);
            const u32 want = clip(pageN, maxTransact);
            p16(b, 33); b[2] = 2; b[3] = first ? 1 : 0; put(b + 8, id.b, 16); p16(b + 24, H + 32); p16(b + 26, 2); p32(b + 28, want);
            p16(b + 32, '*');
            if (!call(LISTDIR, 34, want)) return false;
            if (lastStatus == NO_MORE || lastStatus == 0xC000000F) break;
            int n = 0;
            if (lastStatus) { ok = fail(reason(lastStatus), false); break; }
            if (!blob32(2, 4, n) || (u32)n > pageN) return fail(BAD_ANSWER);
            if (!n) break;
            put(page, msg + blobAt, (u64)n);                             // дальше fn может сама звать клиента
            for (u32 at = 0;;) {
                if (at + 68 > (u32)n) return fail(BAD_ANSWER);
                const u8* e = page + at;
                const u32 next = g32(e), nl = g32(e + 60);
                if (nl > (u32)n - at - 68) return fail(BAD_ANSWER);
                char name[768];
                Info i{ g64(e + 40), g64(e + 24), g32(e + 56) };
                if (utf8(e + 68, (int)nl, name, sizeof(name)) > 0 && plain(name) && !fn(ctx, name, i)) { go = false; break; }
                if (!next) break;
                if (next < 68 || next > (u32)n - at) return fail(BAD_ANSWER);
                at += next;
            }
        }
        const Why was = why;
        close(id);
        if (!ok) why = was;
        return ok && alive;
    }

    bool rename(const char* from, const char* to, bool replace) {
        FileId id;
        if (!open(from, CHANGING, id)) return false;
        u8* b = begin(SET);
        int n = utf16(to, b + 32 + 20, 4000);
        bool ok = n > 0;
        if (ok) {
            p16(b, 33); b[2] = 1; b[3] = 10; p32(b + 4, (u32)(20 + n)); p16(b + 8, H + 32); put(b + 16, id.b, 16);
            b[32] = replace ? 1 : 0; p32(b + 48, (u32)n);
            if (n < 4) { __builtin_memset(b + 52 + n, 0, 4); n = 4; }
            if (!call(SET, 52 + n)) return false;
            if (lastStatus) ok = fail(reason(lastStatus), false);
        } else fail(NOT_FOUND, false);
        const Why was = why;
        close(id);
        if (!ok) why = was;
        return ok && alive;
    }
    bool remove(const char* path) {
        FileId id;
        if (!open(path, REMOVING, id)) return false;
        u8* b = begin(SET);
        p16(b, 33); b[2] = 1; b[3] = 13; p32(b + 4, 1); p16(b + 8, H + 32); put(b + 16, id.b, 16); b[32] = 1;
        if (!call(SET, 33)) return false;
        const bool ok = !lastStatus || fail(reason(lastStatus), false);
        const Why was = why;
        close(id);
        if (!ok) why = was;
        return ok && alive;
    }
    bool space(u64& total, u64& avail) {
        FileId id;
        if (!open("", LIST, id)) return false;
        u8* b = begin(QUERY);
        p16(b, 41); b[2] = 2; b[3] = 7; p32(b + 4, 64); put(b + 24, id.b, 16);
        if (!call(QUERY, 41)) return false;
        int n = 0;
        const bool ok = !lastStatus && blob32(2, 4, n) && n >= 32;
        if (ok) {
            const u64 unit = (u64)g32(msg + blobAt + 24) * g32(msg + blobAt + 28);
            total = g64(msg + blobAt) * unit; avail = g64(msg + blobAt + 8) * unit;
        }
        close(id);
        return ok;
    }

    // Список папок сервера (служба srvsvc). Клиент должен быть подключён к \\сервер\IPC$.
    bool shares(const char* server, ShareFn fn, void* ctx, u8* page, u32 pageN) {
        FileId id;
        if (!open("srvsvc", PIPE, id)) return false;
        u8 q[1400]; u8 a[512];
        static const u8 BIND[72] = { 5, 0, 11, 3, 0x10, 0, 0, 0, 72, 0, 0, 0, 1, 0, 0, 0, 0xB8, 0x10, 0xB8, 0x10, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0,
            0xC8, 0x4F, 0x32, 0x4B, 0x70, 0x16, 0xD3, 0x01, 0x12, 0x78, 0x5A, 0x47, 0xBF, 0x6E, 0xE1, 0x88, 3, 0, 0, 0,
            0x04, 0x5D, 0x88, 0x8A, 0xEB, 0x1C, 0xC9, 0x11, 0x9F, 0xE8, 0x08, 0x00, 0x2B, 0x10, 0x48, 0x60, 2, 0, 0, 0 };
        bool more = false;
        int n = pipe(id, BIND, 72, a, sizeof(a), more);
        bool ok = n >= 24 && a[2] == 12;
        if (ok) {
            // NetrShareEnum: имя сервера, уровень 1, пустой список, сколько угодно, без продолжения.
            __builtin_memset(q, 0, 24);
            q[0] = 5; q[3] = 3; q[4] = 0x10; q[12] = 2; q[22] = 15;
            int k = 24;
            const int wn = utf16(server, q + k + 16, 512);
            ok = wn > 0;
            const u32 chars = (u32)(wn / 2 + 1);
            p32(q + k, 0x20000); p32(q + k + 4, chars); p32(q + k + 8, 0); p32(q + k + 12, chars);
            k += 16 + (ok ? wn : 0);
            p16(q + k, 0); k += 2;
            while (k & 3) q[k++] = 0;
            const u32 tail[7] = { 1, 1, 0x20004, 0, 0, 0xFFFFFFFF, 0 };
            for (u32 v : tail) { p32(q + k, v); k += 4; }
            p16(q + 8, (u32)k); p32(q + 16, (u32)(k - 24));
            // Ответ приходит кусками: у каждого свой заголовок в 24 байта.
            u32 have = 0, used = 0;                                      // have - сырые байты куска, used - собранные данные
            n = ok ? pipe(id, q, k, page, (int)pageN, more) : -1;
            ok = n > 0;
            for (u32 raw = ok ? (u32)n : 0; ok;) {
                u8* f = page + used;
                while (ok && (raw < 24 || raw < g16(f + 8))) {
                    if (used + raw + 4300 > pageN) { ok = false; break; }
                    i64 r = read(id, 0, f + raw, 4280);
                    if (r <= 0) ok = false; else raw += (u32)r;
                }
                if (!ok) break;
                have = g16(f + 8);
                if (f[2] != 2 || have < 24) { ok = false; break; }
                const bool last = f[3] & 2;
                __builtin_memmove(f, f + 24, raw - 24);
                used += have - 24; raw -= have;
                if (last) break;
                __builtin_memmove(page + used, page + used, raw);
            }
            if (ok) ok = shareList(page, used, fn, ctx);
        }
        if (!ok && why == FINE) why = FAILED;
        const Why was = why;
        close(id);
        if (!ok) why = was;
        return ok;
    }

private:
    Wire& wire;
    u8* buf;                       // BODY байт под заголовки и дальше сообщение
    u8* msg = nullptr;             // принятое сообщение
    int msgN = 0, blobAt = 0;
    u64 next = 0, session = 0;
    u32 tree = 0, credits = 1;
    u32 maxRead = 65536, maxWrite = 65536, maxTransact = 65536;
    bool large = false, signing = false, canSeal = false, gcm = false, signedReply = false, macSha = false, gmac = false;
    u8 signKey[16] = {}, sealKey[16] = {}, openKey[16] = {}, guid[16] = {}, serverGuid[16] = {};
    u32 serverCaps = 0, serverMode = 0;
    u64 sealCount = 0;
    const u8* pendingKey = nullptr;
    bool anon = false;
    u8 pre[64] = {};

    bool fail(Why w, bool dead = true) { why = w; if (dead) alive = false; return false; }

    static bool plain(const char* s) {                                   // имя из чужого списка: без путей
        if (s[0] == '.' && (!s[1] || (s[1] == '.' && !s[2]))) return false;
        for (; *s; ++s) if (*s == '/' || *s == '\\' || (u8)*s < 32) return false;
        return true;
    }
    static Why reason(u32 st) {
        switch (st) {
        case 0xC000006D: case 0xC000006E: case 0xC0000064: case 0xC000006A: case 0xC0000071: case 0xC0000072: case 0xC0000234: case 0xC0000193: case 0xC0000224: return BAD_LOGIN;
        case 0xC0000022: case 0xC000015B: case 0xC0000061: return NO_ACCESS;
        case 0xC00000CC: return NO_SHARE;
        case 0xC0000034: case 0xC000003A: case 0xC000000F: case 0xC0000033: return NOT_FOUND;
        case 0xC0000035: return EXISTS;
        case 0xC0000043: case 0xC0000054: case 0xC0000056: return BUSY;
        case 0xC000007F: case 0xC0000044: return FULL;
        case 0xC0000101: return NOT_EMPTY;
        case 0xC00000A2: return READ_ONLY;
        default: return FAILED;
        }
    }
    u32 clip(u32 n, u32 most) const {
        u32 room = large ? credits * 65536u : 65536u;
        if (credits >= 16) room = large ? STEP : 65536u;
        if (n > most) n = most;
        if (n > room) n = room;
        return n > STEP ? STEP : n;
    }
    u8* begin(int) { __builtin_memset(buf + BODY, 0, H + 256); return buf + BODY + H; }

    void mix(const u8* d, u64 n) {
        br_sha512_context c;
        br_sha512_init(&c); br_sha512_update(&c, pre, 64); br_sha512_update(&c, d, n); br_sha512_out(&c, pre);
    }
    void sign(u8* m, u64 n, u8 out[16]) {
        __builtin_memset(m + 48, 0, 16);
        if (dialect < 0x300 || macSha) { u8 t[32]; hmac(&br_sha256_vtable, signKey, 16, { { m, n } }, t); put(out, t, 16); }
        else if (gmac) {
            u8 nonce[12];                                                // номер сообщения и кто его послал
            put(nonce, m + 24, 8); p32(nonce + 8, g32(m + 16) & 1);
            crypt(true, true, signKey, nonce, m, n, m, 0, out);
        } else cmac(signKey, m, n, out);
    }
    void keys() {
        const u8* k = pendingKey;
        if (dialect < 0x300) { put(signKey, k, 16); return; }
        if (dialect >= 0x311) {
            derive(k, "SMBSigningKey", 14, pre, 64, signKey);
            derive(k, "SMBC2SCipherKey", 16, pre, 64, sealKey);
            derive(k, "SMBS2CCipherKey", 16, pre, 64, openKey);
        } else {
            derive(k, "SMB2AESCMAC", 12, "SmbSign", 8, signKey);
            derive(k, "SMB2AESCCM", 11, "ServerIn ", 10, sealKey);
            derive(k, "SMB2AESCCM", 11, "ServerOut", 10, openKey);
        }
    }

    // Отправить собранное сообщение и дождаться ответа на него. data - сколько данных идёт в любую
    // сторону: от этого зависит цена запроса.
    bool call(int cmd, int bodyN, u32 data = 0) {
        why = FINE; signedReply = false;
        u8* m = buf + BODY;
        const int n = H + bodyN;
        const u32 charge = large ? (data ? (data - 1) / 65536 + 1 : 1) : 0, cost = charge ? charge : 1;
        put(m, "\xFESMB", 4); p16(m + 4, 64); p16(m + 6, charge); p16(m + 12, (u32)cmd); p16(m + 14, credits < 64 ? 64 : cost);
        const bool seal = encrypted && cmd != NEGOTIATE && cmd != SETUP;
        const bool sgn = signing && !seal;
        p32(m + 16, sgn ? 8 : 0);
        const u64 id = next;
        p64(m + 24, id); p32(m + 32, 0xFEFF); p32(m + 36, cmd == NEGOTIATE || cmd == SETUP || cmd == ECHO ? 0 : tree); p64(m + 40, session);
        next += cost;
        credits = credits > cost ? credits - cost : 0;
        if (sgn) { u8 s[16]; sign(m, (u64)n, s); put(m + 48, s, 16); }
        if (cmd == NEGOTIATE || cmd == SETUP) mix(m, (u64)n);
        if (cmd == SETUP && pendingKey) keys();
        u8* p = m; int pn = n;
        if (seal) {
            p = m - SEAL; pn = n + SEAL;
            __builtin_memset(p, 0, SEAL);
            put(p, "\xFDSMB", 4); p64(p + 20, ++sealCount); p32(p + 36, (u32)n); p16(p + 42, 1); p64(p + 44, session);
            u8 tag[16];
            if (!crypt(gcm, true, sealKey, p + 20, p + 20, 32, m, (u64)n, tag)) return fail(FAILED);
            put(p + 4, tag, 16);
        }
        p -= 4;
        p[0] = 0; p[1] = (u8)(pn >> 16); p[2] = (u8)(pn >> 8); p[3] = (u8)pn;
        if (!wire.send(p, pn + 4)) return fail(NO_LINK);
        for (int spare = 0; spare < 64; ++spare) {
            if (!take(cmd, seal)) return false;
            if (msgN < H) return fail(BAD_ANSWER);
            if (g64(msg + 24) == ~0ull) continue;                        // сервер сообщает о своём, нас не касается
            if (g64(msg + 24) != id || g16(msg + 12) != (u32)cmd || !(g32(msg + 16) & 1)) return fail(BAD_ANSWER);
            const u32 st = g32(msg + 8);
            // Подпись проверяется у каждого ответа, кроме "подождите".
            const bool wait = st == PENDING && (g32(msg + 16) & 2);
            // Гостю и входу без имени ключа не дают, проверять нечем; пускать ли гостя, решает login.
            const bool visitor = cmd == SETUP && !st && msgN >= H + 8 && ((g16(msg + H + 2) & 3) || (anon && !(g32(msg + 16) & 8)));
            if (!wait && !visitor && (signing || (cmd == SETUP && pendingKey && !st)) && !seal) {
                if (g32(msg + 16) & 8) {
                    u8 have[16], must[16];
                    put(have, msg + 48, 16);
                    sign(msg, (u64)msgN, must);
                    if (!same(have, must, 16)) return fail(NO_SIGN);
                    signedReply = true;
                } else if (signing) return fail(NO_SIGN);
            }
            const u32 more = g16(msg + 14);
            credits += more; if (credits > 4096) credits = 4096;
            if (wait) continue;
            if (!credits) credits = 1;
            lastStatus = st;
            if (cmd == NEGOTIATE || (cmd == SETUP && st == MORE)) mix(msg, (u64)msgN);
            if (cmd == SETUP && !st) signing = !visitor;
            // Сеанс закрыт сервером: дальше этим соединением не поговорить.
            if (st == 0xC0000203 || st == 0xC000035C || st == 0xC00000C9 || st == 0xC000020C) return fail(NO_LINK);
            return true;
        }
        return fail(BAD_ANSWER);
    }
    bool take(int, bool sealed_) {
        u8 h[4];
        if (!wire.recv(h, 4)) return fail(NO_LINK);
        const int n = h[1] << 16 | h[2] << 8 | h[3];
        if (h[0] || n < H || n > BUF - 4) return fail(BAD_ANSWER);
        if (!wire.recv(buf, n)) return fail(NO_LINK);
        msg = buf; msgN = n;
        if (sealed_) {
            if (n < SEAL + H || __builtin_memcmp(buf, "\xFDSMB", 4) || g32(buf + 36) != (u32)(n - SEAL) || g64(buf + 44) != session) return fail(NO_SIGN);
            if (!crypt(gcm, false, openKey, buf + 20, buf + 20, 32, buf + SEAL, (u64)(n - SEAL), buf + 4)) return fail(NO_SIGN);
            msg = buf + SEAL; msgN = n - SEAL;
        }
        if (__builtin_memcmp(msg, "\xFESMB", 4) || g16(msg + 4) != 64) return fail(__builtin_memcmp(msg, "\xFFSMB", 4) ? BAD_ANSWER : OLD_SERVER);
        return true;
    }
    bool range(u32 at, u32 n, int& out) {
        if (n && (at < (u32)H || at > (u32)msgN || n > (u32)msgN - at)) return false;
        blobAt = (int)at; out = (int)n;
        return true;
    }
    bool blob(int offAt, int lenAt, int& n) { return msgN >= H + 8 && range(g16(msg + H + offAt), g16(msg + H + lenAt), n); }
    bool blob32(int offAt, int lenAt, int& n) { return msgN >= H + 8 && range(g16(msg + H + offAt), g32(msg + H + lenAt), n); }

    static constexpr u32 DIALECTS[5] = { 0x202, 0x210, 0x300, 0x302, 0x311 };
    static constexpr u32 CAPS = 0x4 | 0x40;                              // большие запросы, шифрование
    bool negotiate() {
        u8* b = begin(NEGOTIATE);
        wire.random(guid, 16);
        p16(b, 36); p16(b + 2, 5); p16(b + 4, 1); p32(b + 8, CAPS); put(b + 12, guid, 16);
        for (int i = 0; i < 5; ++i) p16(b + 36 + i * 2, DIALECTS[i]);
        int at = 48;                                                     // 36 + 10, выровнено до 8 вместе с заголовком
        p32(b + 28, (u32)(H + at)); p16(b + 32, 3);
        p16(b + at, 1); p16(b + at + 2, 38); p16(b + at + 8, 1); p16(b + at + 10, 32); p16(b + at + 12, 1); wire.random(b + at + 14, 32);
        at += 8 + 40;
        p16(b + at, 2); p16(b + at + 2, 6); p16(b + at + 8, 2); p16(b + at + 10, 2); p16(b + at + 12, 1);
        at += 8 + 8;
        p16(b + at, 8); p16(b + at + 2, 8); p16(b + at + 8, 3); p16(b + at + 10, 2); p16(b + at + 12, 0); p16(b + at + 14, 1);   // подпись: GMAC, HMAC-SHA256, CMAC
        at += 8 + 8;
        if (!call(NEGOTIATE, at)) return false;
        if (lastStatus) return fail(lastStatus == 0xC00000BB ? OLD_SERVER : reason(lastStatus));
        if (msgN < H + 64) return fail(BAD_ANSWER);
        const u8* r = msg + H;
        dialect = g16(r + 4);
        bool known = false;
        for (u32 d : DIALECTS) known |= d == dialect;
        if (!known) return fail(BAD_ANSWER);
        serverMode = g16(r + 2); put(serverGuid, r + 8, 16); serverCaps = g32(r + 24);
        large = dialect >= 0x210 && (serverCaps & 4);
        auto limit = [](u32 v) { return v < 65536 ? (v < 4096 ? 4096 : v) : v > STEP ? STEP : v; };
        maxTransact = limit(g32(r + 28)); maxRead = limit(g32(r + 32)); maxWrite = limit(g32(r + 36));
        canSeal = (dialect == 0x300 || dialect == 0x302) && (serverCaps & 0x40);
        if (dialect < 0x311) return true;
        u32 c = g32(r + 60);
        bool hash = false;
        for (u32 i = 0, count = g16(r + 6); i < count; ++i) {
            if (c < (u32)H || c + 8 > (u32)msgN) return fail(BAD_ANSWER);
            const u32 id = g16(msg + c), l = g16(msg + c + 2);
            const u8* d = msg + c + 8;
            if (l > (u32)msgN - c - 8) return fail(BAD_ANSWER);
            if (id == 1) hash = l >= 6 && g16(d + 4) == 1;
            if (id == 2 && l >= 4) { const u32 v = g16(d + 2); canSeal = v == 1 || v == 2; gcm = v == 2; }
            if (id == 8 && l >= 4) { const u32 v = g16(d + 2); if (v > 2) return fail(BAD_ANSWER); macSha = v == 0; gmac = v == 2; }
            c += (8 + l + 7) & ~7u;
        }
        return hash || fail(BAD_ANSWER);
    }
    bool setup(const u8* token, int n) {
        u8* b = begin(SETUP);
        p16(b, 25); b[3] = 1; p16(b + 12, H + 24); p16(b + 14, (u32)n);
        put(b + 24, token, (u64)n);
        if (!call(SETUP, 24 + n)) return false;
        session = g64(msg + 40);
        return true;
    }
    // До 3.1.1 знакомство ничем не защищено: просим сервер под подписью повторить, о чём договорились.
    bool validate() {
        u8 q[34], a[64];
        p32(q, CAPS); put(q + 4, guid, 16); p16(q + 20, 1); p16(q + 22, 5);
        for (int i = 0; i < 5; ++i) p16(q + 24 + i * 2, DIALECTS[i]);
        FileId all; __builtin_memset(all.b, 0xFF, 16);
        bool more = false;
        const int n = ioctl(0x00140204, all, q, 34, a, sizeof(a), more);
        if (!alive) return false;
        if (n < 0) return true;                                          // старый сервер такого не знает, но отказ его подписан
        return (n >= 24 && g32(a) == serverCaps && same(a + 4, serverGuid, 16) && g16(a + 20) == serverMode && g16(a + 22) == dialect) || fail(NO_SIGN);
    }
    int ioctl(u32 code, const FileId& id, const u8* in, int n, u8* out, int cap, bool& more) {
        u8* b = begin(IOCTL);
        const u32 want = clip((u32)cap, maxTransact);
        p16(b, 57); p32(b + 4, code); put(b + 8, id.b, 16); p32(b + 24, H + 56); p32(b + 28, (u32)n); p32(b + 36, 0); p32(b + 44, want); p32(b + 48, 1);
        put(b + 56, in, (u64)n);
        if (!call(IOCTL, 56 + n, want > (u32)n ? want : (u32)n)) return -1;
        more = lastStatus == OVERFLOW_;
        if (lastStatus && !more) { fail(reason(lastStatus), false); return -1; }
        int k = 0;
        if (msgN < H + 48 || !range(g32(msg + H + 32), g32(msg + H + 36), k) || k > cap) { fail(BAD_ANSWER); return -1; }
        put(out, msg + blobAt, (u64)k);
        return k;
    }
    int pipe(const FileId& id, const u8* in, int n, u8* out, int cap, bool& more) { return ioctl(0x0011C017, id, in, n, out, cap > 4280 ? 4280 : cap, more); }

    // Ответ NetrShareEnum уровня 1 в записи NDR.
    static bool shareList(const u8* d, u32 n, ShareFn fn, void* ctx) {
        if (n < 24) return false;
        const u32 count = g32(d + 12);
        if (g32(d) != 1 || g32(d + 4) != 1) return false;
        if (!count || !g32(d + 8)) return true;
        if (!g32(d + 16) || g32(d + 20) != count || count > 4096 || 24 + (u64)count * 12 > n) return false;
        u32 at = 24 + count * 12;
        auto text = [&](char* out, int cap) {
            if (at + 12 > n) return false;
            const u32 len = g32(d + at + 8);
            at += 12;
            if (len > (n - at) / 2) return false;
            int k = (int)len * 2;
            if (k && !g16(d + at + k - 2)) k -= 2;
            if (utf8(d + at, k, out, cap) < 0) out[0] = 0;
            at += (len * 2 + 3) & ~3u;
            if (at > n) at = n;
            return true;
        };
        for (u32 i = 0; i < count; ++i) {
            const u8* e = d + 24 + i * 12;
            char name[256] = "", note[256] = "";
            if (g32(e) && !text(name, sizeof(name))) return false;
            if (g32(e + 8) && !text(note, sizeof(note))) return false;
            if (name[0] && plain(name)) fn(ctx, name, note, g32(e + 4));
        }
        return true;
    }
};
}

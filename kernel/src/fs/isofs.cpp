// ЫвакОС - ISO 9660 (диски и образы .iso), с длинными именами Joliet и Rock Ridge.
#include "vol.hpp"
#include "rodisk.hpp"
#include "../drivers/rtc.hpp"

namespace yvak::vol {
namespace {
constexpr u32 SEC = 2048;

class Iso final : public Volume {
public:
    RoDisk d;
    u64 root = 0, rootLen = 0, blocks = 0;
    bool joliet = false, rock = false;
    u32 skip = 0;               // сдвиг полей Rock Ridge, задан в корне

    bool init() {
        u8 s[SEC];
        bool primary = false;
        for (u32 i = 16; i < 48; ++i) {
            if (!d.read((u64)i * SEC, s, SEC) || memcmp(s + 1, "CD001", 5) || s[0] == 255) break;
            if (s[0] == 1 && !primary) {
                primary = true;
                if (le16(s + 128) != SEC) return false;
                blocks = le32(s + 80);
                root = le32(s + 156 + 2); rootLen = le32(s + 156 + 10);
                int n = 32; while (n && (s[40 + n - 1] == ' ' || !s[40 + n - 1])) --n;
                copyName(label, s + 40, n, sizeof(label));
                rock = hasRock();
            } else if (s[0] == 2 && primary && !rock && s[88] == 0x25 && s[89] == 0x2F && (s[90] == 0x40 || s[90] == 0x43 || s[90] == 0x45)) {
                joliet = true;
                root = le32(s + 156 + 2); rootLen = le32(s + 156 + 10);
                char nm[64];
                int n = utf16ToUtf8(s + 40, 16, true, nm, sizeof(nm));
                while (n && nm[n - 1] == ' ') nm[--n] = 0;
                if (n) memcpy(label, nm, sizeof(label));
            }
        }
        type = FS_ISO;
        clusterBytes = SEC;
        return primary && root;
    }

    bool hasRock() {
        u8 s[SEC];
        if (!d.read(root * SEC, s, SEC) || s[0] < 34) return false;
        u32 o = 33 + s[32] + (s[32] & 1 ? 0 : 1);
        if (o + 7 > s[0] || memcmp(s + o, "SP", 2) || s[o + 4] != 0xBE || s[o + 5] != 0xEF) return false;
        skip = s[o + 6];
        return true;
    }

    struct Rr { char name[256]; int len = 0; bool link = false, moved = false, cont = false; };

    void susp(const u8* p, u32 n, Rr& r, int depth) {
        u32 ceB = 0, ceO = 0, ceL = 0;
        for (u32 o = 0; o + 4 <= n;) {
            u32 l = p[o + 2];
            if (l < 4 || o + l > n) break;
            const u8* e = p + o;
            if (e[0] == 'N' && e[1] == 'M' && l > 5 && !(e[4] & 6)) {
                for (u32 i = 5; i < l && r.len < 255; ++i) r.name[r.len++] = (char)e[i];
            } else if (e[0] == 'S' && e[1] == 'L') r.link = true;
            else if (e[0] == 'R' && e[1] == 'E') r.moved = true;
            else if (e[0] == 'C' && e[1] == 'E' && l >= 28) { ceB = le32(e + 4); ceO = le32(e + 12); ceL = le32(e + 20); }
            else if (e[0] == 'S' && e[1] == 'T') break;
            o += l;
        }
        if (ceL && ceL <= SEC && depth < 8) {
            Buf b(ceL);
            if (b && d.read((u64)ceB * SEC + ceO, b.p, ceL)) susp(b.p, ceL, r, depth + 1);
        }
    }

    static u32 stamp(const u8* t) {
        if (!t[1] || !t[2]) return 0;
        rtc::DateTime dt{};
        dt.year = 1900 + t[0]; dt.month = t[1]; dt.day = t[2]; dt.hour = t[3]; dt.minute = t[4]; dt.second = t[5];
        return (u32)(rtc::toEpoch(dt) - (i64)(i8)t[6] * 900);
    }

    u64 rootLoc() override { return root * SEC; }
    u64 rootSize() override { return rootLen; }

    bool list(u64 loc, u64 dirSize, EntryFn fn, void* ctx) override {
        u8 s[SEC];
        Entry big{};                // файл больше 4 ГиБ лежит в нескольких записях подряд
        bool cont = false;
        for (u64 off = 0; off < dirSize; off += SEC) {
            if (!d.read(loc + off, s, SEC)) return false;
            for (u32 o = 0; o + 34 <= SEC && s[o];) {
                const u8* e = s + o;
                u32 l = e[0], nl = e[32];
                if (l < 34 || o + l > SEC || 33 + nl > l) break;
                o += l;
                u8 fl = e[25];
                if (nl == 1 && e[33] <= 1) continue;            // "." и ".."
                if (cont) {
                    big.size += le32(e + 10);
                    if (!(fl & 0x80)) { cont = false; if (!fn(ctx, big)) return true; }
                    continue;
                }
                Entry x{};
                x.dir = fl & 2; x.hidden = fl & 1;
                x.loc = (u64)(le32(e + 2) + e[1]) * SEC;
                x.size = le32(e + 10);
                x.mtime = stamp(e + 18);
                Rr r;
                if (rock) { u32 so = 33 + nl + (nl & 1 ? 0 : 1) + skip; if (so < l) susp(e + so, l - so, r, 0); }
                if (r.link || r.moved) continue;
                if (r.len) copyName(x.name, reinterpret_cast<const u8*>(r.name), r.len, sizeof(x.name));
                else if (joliet) utf16ToUtf8(e + 33, (int)nl / 2, true, x.name, sizeof(x.name));
                else copyName(x.name, e + 33, (int)nl, sizeof(x.name));
                if (!r.len) {
                    int k = (int)strlen(x.name);                // номер версии ";1" и пустое расширение
                    for (int i = k - 1; i > 0; --i) if (x.name[i] == ';') { x.name[i] = 0; k = i; break; }
                    if (k > 1 && x.name[k - 1] == '.') x.name[k - 1] = 0;
                }
                if (fl & 0x80) { big = x; cont = true; continue; }
                if (!fn(ctx, x)) return true;
            }
        }
        return true;
    }

    i64 read(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor*) override {
        if (off >= fileSize) return 0;
        if (len > fileSize - off) len = fileSize - off;
        return d.read(loc + off, buf, len) ? (i64)len : -1;
    }
    u64 totalBytes() override { return blocks * SEC; }
    u64 freeBytes() override { return 0; }
};
}

Volume* openIso(int dev, u64 first, u64 count) {
    Iso* v = new Iso();
    if (!v) return nullptr;
    v->d.dev = v->dev = dev; v->d.first = v->first = first; v->d.count = v->count = count;
    v->readOnlyMount = true;
    if (v->init()) return v;
    delete v;
    return nullptr;
}
}

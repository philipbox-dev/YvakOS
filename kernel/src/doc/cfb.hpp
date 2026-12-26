// ЫвакОС - контейнер старых файлов Office (Compound File Binary): внутри как маленький
// диск с FAT и потоками. Из него читаются .doc, .xls и .ppt.
#pragma once
#include "rich.hpp"

namespace yvak::doc {
inline u16 rd16(const u8* p) { return (u16)(p[0] | p[1] << 8); }
inline u32 rd32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

class Cfb {
public:
    static bool looks(const u8* d, u64 n) { return n >= 512 && !memcmp(d, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8); }
    bool open(const u8* d, u64 n) {
        if (!looks(d, n)) return false;
        d_ = d; n_ = n;
        shift_ = rd16(d + 30); mshift_ = rd16(d + 32);
        if (shift_ < 7 || shift_ > 16 || mshift_ < 4 || mshift_ >= shift_) return false;
        cutoff_ = rd32(d + 56);
        // Список секторов FAT: 109 штук в заголовке, остальные цепочкой DIFAT.
        for (int i = 0; i < 109; ++i) addFat(rd32(d + 76 + i * 4));
        u32 per = (1u << shift_) / 4;
        u32 s = rd32(d + 68);
        for (u32 guard = 0; s < END && guard < 100000; ++guard) {
            const u8* x = sector(s); if (!x) break;
            for (u32 i = 0; i + 1 < per; ++i) addFat(rd32(x + i * 4));
            s = rd32(x + (per - 1) * 4);
        }
        if (!chain(rd32(d + 48), ~0ull, dir_) || dir_.size() < 128) return false;
        chain(rd32(d + 60), ~0ull, mfat_);
        chain(rd32(dir_.data() + 116), ~0ull, mini_);
        return true;
    }
    // Поток по имени в любой папке контейнера.
    bool stream(const char* name, Vec<u8>& out) const {
        for (u64 at = 0; at + 128 <= dir_.size(); at += 128) {
            const u8* e = dir_.data() + at;
            if (e[66] != 2) continue;
            int l = rd16(e + 64) / 2 - 1, k = 0;
            if (l < 1 || l > 31) continue;
            while (k < l && name[k] && rd16(e + k * 2) == (u8)name[k]) ++k;
            if (k != l || name[k]) continue;
            u64 size = rd32(e + 120); u32 first = rd32(e + 116);
            out.clear();
            if (size >= cutoff_) { chain(first, size, out); out.cut(size); return out.size() > 0; }
            u32 ms = 1u << mshift_;
            for (u32 s = first, guard = 0; s < END && out.size() < size && guard < 0x100000; ++guard) {
                u64 o = (u64)s << mshift_; if (o + ms > mini_.size()) break;
                if (!out.append(mini_.data() + o, ms)) return false;
                if ((u64)s * 4 + 4 > mfat_.size()) break;
                s = rd32(mfat_.data() + (u64)s * 4);
            }
            out.cut(size);
            return out.size() > 0;
        }
        return false;
    }
private:
    static constexpr u32 END = 0xFFFFFFFA;
    const u8* d_ = nullptr; u64 n_ = 0; int shift_ = 9, mshift_ = 6; u32 cutoff_ = 4096;
    Vec<u32> fat_; Vec<u8> dir_, mfat_, mini_;

    const u8* sector(u32 s) const { u64 o = ((u64)s + 1) << shift_; return o + (1ull << shift_) <= n_ ? d_ + o : nullptr; }
    void addFat(u32 s) { if (s < END && sector(s)) fat_.push(s); }
    u32 nextOf(u32 s) const { u32 per = (1u << shift_) / 4; u64 i = s / per; return i < fat_.size() ? rd32(sector(fat_[i]) + (s % per) * 4) : ~0u; }
    bool chain(u32 s, u64 need, Vec<u8>& out) const {
        out.clear();
        for (u64 guard = 0; s < END && out.size() < need && guard <= (n_ >> shift_); ++guard) {
            const u8* x = sector(s);
            if (!x) {       // последний сектор бывает записан не целиком
                u64 o = ((u64)s + 1) << shift_;
                if (o < n_) out.append(d_ + o, n_ - o);
                break;
            }
            if (!out.append(x, 1ull << shift_)) return false;
            s = nextOf(s);
        }
        return out.size() > 0;
    }
};
}

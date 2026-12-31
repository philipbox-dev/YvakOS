// ЫвакОС - адаптер Bluetooth на шине USB: как его узнать и как собрать пакеты из кусков.
// Общее для xHCI и USB 2.0. Команды идут через нулевую точку, события - точкой прерываний,
// данные - объёмными. Чистый код, проверяет tests/test_btusb.cpp.
#pragma once
#include "../types.h"

namespace yvak::btusb {
struct Desc {
    u8 iface = 0, cfgValue = 1;
    u8 evt = 0, in = 0, out = 0, interval = 1;
    u16 evtMps = 16, inMps = 64, outMps = 64;
};

// cls - класс, подкласс и протокол самого устройства.
inline bool parse(const u8* c, int total, u16 vid, const u8 cls[3], Desc& d) {
    // Broadcom и сборщики на нём пишут класс "свой", остальное как у всех.
    auto radio = [&](const u8* k) {
        const bool own = k[0] == 0xFF && (vid == 0x0a5c || vid == 0x0489 || vid == 0x04ca || vid == 0x0b05 || vid == 0x050d || vid == 0x105b || vid == 0x413c);
        return (k[0] == 0xE0 || own) && k[1] == 1 && k[2] == 1;
    };
    d = Desc();
    if (total >= 9) d.cfgValue = c[5];
    bool here = false;
    for (int i = 0; i + 2 <= total;) {
        const int len = c[i], type = c[i + 1];
        if (len < 2 || i + len > total) break;
        if (type == 4 && len >= 9) {
            if (d.evt && d.in && d.out) break;                 // второй интерфейс - голосовой
            here = c[i + 3] == 0 && (radio(c + i + 5) || (radio(cls) && c[i + 5] != 0xFE && c[i + 5] != 3));
            if (here) { const u8 cv = d.cfgValue; d = Desc(); d.cfgValue = cv; d.iface = c[i + 2]; }
        } else if (type == 5 && len >= 7 && here) {
            const u8 a = c[i + 2], kind = c[i + 3] & 3, ep = a & 15;
            const u16 mps = (u16)((c[i + 4] | c[i + 5] << 8) & 0x7FF);
            if (mps) {
                if (kind == 3 && (a & 0x80) && !d.evt) { d.evt = ep; d.evtMps = mps; d.interval = c[i + 6] ? c[i + 6] : 1; }
                if (kind == 2 && (a & 0x80) && !d.in) { d.in = ep; d.inMps = mps; }
                if (kind == 2 && !(a & 0x80) && !d.out) { d.out = ep; d.outMps = mps; }
            }
        }
        i += len;
    }
    return d.evt && d.in && d.out;
}

// Пакет HCI приходит кусками по размеру точки. Конец узнаём по длине в самом пакете, а не по
// короткому куску: ровно кратные длины иначе ждали бы следующего пакета.
class Assembler {
public:
    static constexpr int CAP = 1100;
    void reset() { have_ = 0; }
    // event - заголовок события (код, длина), иначе данных (связь 2 байта, длина 2 байта).
    template <typename F> void feed(const u8* p, int n, bool event, F done) {
        if (event != event_) { have_ = 0; event_ = event; }
        const int head = event ? 2 : 4;
        while (n > 0) {
            const int need = have_ < head ? head : head + length();
            if (need > CAP) { have_ = 0; return; }             // такого не бывает: сбились, ждём нового
            int k = need - have_ < n ? need - have_ : n;
            for (int i = 0; i < k; ++i) b_[have_ + i] = p[i];
            have_ += k; p += k; n -= k;
            if (have_ >= head && have_ == head + length()) { done(static_cast<const u8*>(b_), have_); have_ = 0; }
        }
    }
private:
    int length() const { return event_ ? b_[1] : b_[2] | b_[3] << 8; }
    u8 b_[CAP] = {};
    int have_ = 0;
    bool event_ = true;
};
}

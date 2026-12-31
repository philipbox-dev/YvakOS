// ЫвакОС - Bluetooth: прошивка Atheros AR3012 (см. ath3k.hpp). Порядок взят из ath3kfw FreeBSD (лицензия BSD).
#include "ath3k.hpp"
#include "wire.hpp"

namespace yvak::net::bt::ath3k {
namespace {
constexpr u8 OUT = 0x40, IN = 0xC0, DOWNLOAD = 0x01, GET_STATE = 0x05, NORMAL_MODE = 0x07, GET_VERSION = 0x09, SWITCH_ID = 0x0A;
constexpr u8 MODE_MASK = 0x3F, NORMAL = 0x0E, PATCHED = 0x80;
constexpr int HEAD = 20, BULK = 4096;

constexpr struct { u16 vid, pid; } MODELS[] = {
    { 0x0489, 0xe036 }, { 0x0489, 0xe03c }, { 0x0489, 0xe04d }, { 0x0489, 0xe04e }, { 0x0489, 0xe056 }, { 0x0489, 0xe057 }, { 0x0489, 0xe05f },
    { 0x04c5, 0x1330 }, { 0x04ca, 0x3004 }, { 0x04ca, 0x3005 }, { 0x04ca, 0x3006 }, { 0x04ca, 0x3008 }, { 0x04ca, 0x300b },
    { 0x0930, 0x0219 }, { 0x0930, 0x0220 }, { 0x0b05, 0x17d0 },
    { 0x0cf3, 0x0036 }, { 0x0cf3, 0x3004 }, { 0x0cf3, 0x3005 }, { 0x0cf3, 0x3008 }, { 0x0cf3, 0x311d }, { 0x0cf3, 0x311e }, { 0x0cf3, 0x311f },
    { 0x0cf3, 0x3121 }, { 0x0cf3, 0x817a }, { 0x0cf3, 0xe003 }, { 0x0cf3, 0xe004 }, { 0x0cf3, 0xe005 }, { 0x0cf3, 0xe006 },
    { 0x13d3, 0x3362 }, { 0x13d3, 0x3375 }, { 0x13d3, 0x3393 }, { 0x13d3, 0x3402 },
};

bool download(const Usb& u, const Blob& f) {
    if (f.n <= HEAD) return false;
    u8 b[BULK];
    memcpy(b, f.d, HEAD);
    if (u.control(u.ctx, OUT, DOWNLOAD, b, HEAD) < 0) return false;
    for (int at = HEAD; at < f.n;) {
        const int n = f.n - at < BULK ? f.n - at : BULK;
        if (!u.bulk(u.ctx, f.d + at, n)) return false;
        at += n;
    }
    return true;
}
}

bool mine(u16 vid, u16 pid) { for (const auto& m : MODELS) if (m.vid == vid && m.pid == pid) return true; return false; }

Result prepare(const Usb& u, u16 rev, void (*log)(const char*), Blob (*find)(const char*)) {
    if (rev > 1) return Result::READY;                                    // уже прошит, так он себя и называет
    auto fail = [&](const char* why) { log(why); return Result::FAILED; };
    u8 state = 0, v[16] = {};
    if (u.control(u.ctx, IN, GET_STATE, &state, 1) != 1) return fail("Atheros: адаптер не назвал состояние");
    if (u.control(u.ctx, IN, GET_VERSION, v, 16) != 16) return fail("Atheros: адаптер не назвал версию");
    // Поля версии: ПЗУ, сборка, прошивка в памяти, частота кварца.
    const u32 rom = rd32(v), build = rd32(v + 4);
    if (!(state & PATCHED)) {
        Text name; name.s("AthrBT_0x").hex(rom, 8).s(".dfu");
        const Blob f = find(name.b);
        if (f.n < HEAD + 8) { Text t; t.s("Atheros: в системе нет прошивки ").s(name.b); return fail(t.b); }
        if (rd32(f.d + f.n - 8) != rom || rd32(f.d + f.n - 4) <= build) return fail("Atheros: прошивка не подходит адаптеру");
        log(name.b);
        if (!download(u, f)) return fail("Atheros: прошивка не загрузилась");
    }
    Text name; name.s("ramps_0x").hex(rom, 8).s(v[12] == 0 ? "_26.dfu" : v[12] == 1 ? "_40.dfu" : "_19.dfu");
    const Blob f = find(name.b);
    if (!f.n) { Text t; t.s("Atheros: в системе нет настроек ").s(name.b); return fail(t.b); }
    log(name.b);
    if (!download(u, f)) return fail("Atheros: настройки не загрузились");
    if (u.control(u.ctx, IN, GET_STATE, &state, 1) == 1 && (state & MODE_MASK) != NORMAL) u.control(u.ctx, OUT, NORMAL_MODE, nullptr, 0);
    u.control(u.ctx, OUT, SWITCH_ID, nullptr, 0);                         // ответа может не быть: адаптер уже уходит с шины
    return Result::AGAIN;
}
}

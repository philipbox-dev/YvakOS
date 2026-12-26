// ЫвакОС - что именно говорим GSP и что он отвечает: первые команды, программа
// секвенсора и имя карты. Только байты. Размеры структур посчитаны компилятором по
// привязкам nova для 570.144, ошибка в них означала бы молчание прошивки без объяснений.
#pragma once
#include "nvidia_gsp_queue.hpp"

namespace yvak::nvidia {
constexpr yvak::u32 RPC_GET_STATIC_INFO = 65, RPC_SET_SYSTEM_INFO = 72, RPC_SET_REGISTRY = 73;
constexpr yvak::u32 EVENT_INIT_DONE = 4097, EVENT_RUN_SEQUENCER = 4098;
constexpr yvak::u32 GSP_SYSTEM_INFO_SIZE = 928, GSP_STATIC_INFO_SIZE = 1656;
constexpr yvak::u32 GSP_NAME_OFFSET = 1260, GSP_NAME_SIZE = 64;
constexpr yvak::u32 GSP_REGISTRY_CAP = 256;

struct SystemInfoParams {
    yvak::u64 bar0 = 0, bar1 = 0, bar3 = 0;
    yvak::u32 busDeviceFunc = 0, pciId = 0, pciSubId = 0, pciRevision = 0;
};

inline void buildSystemInfo(yvak::u8* out, const SystemInfoParams& p) {
    using namespace gspq_detail;
    constexpr yvak::u64 MAX_USER_VA = (1ull << 47) - 4096;
    constexpr yvak::u32 PCI_MIRROR_BASE = 0x88000, PCI_MIRROR_SIZE = 0x1000;
    for (yvak::u32 i = 0; i < GSP_SYSTEM_INFO_SIZE; ++i) out[i] = 0;
    put64(out, p.bar0);
    put64(out + 8, p.bar1);
    put64(out + 16, p.bar3);
    put64(out + 32, p.busDeviceFunc);
    put64(out + 72, MAX_USER_VA);
    put32(out + 80, PCI_MIRROR_BASE);
    put32(out + 84, PCI_MIRROR_SIZE);
    put32(out + 88, p.pciId);
    put32(out + 92, p.pciSubId);
    put32(out + 96, p.pciRevision);
}

// Без RMDevidCheckIgnore прошивка откажет карте, которой нет в её списке названий.
// Возвращает размер, 0 если не влезло.
inline yvak::u32 buildRegistry(yvak::u8* out, yvak::u32 cap) {
    using namespace gspq_detail;
    static const char* const KEYS[] = { "RMSecBusResetEnable", "RMForcePcieConfigSave", "RMDevidCheckIgnore" };
    constexpr yvak::u32 COUNT = 3, TABLE = 8, ENTRY = 16, TYPE_DWORD = 1, ENABLED = 1;
    yvak::u32 strings = TABLE + COUNT * ENTRY, at = strings;
    for (yvak::u32 k = 0; k < COUNT; ++k) {
        for (const char* c = KEYS[k]; ; ++c) { ++at; if (!*c) break; }
    }
    if (at > cap) return 0;
    for (yvak::u32 i = 0; i < at; ++i) out[i] = 0;
    // Размер в таблице без её заголовка: так считает nova, и с этим прошивка работает.
    put32(out, at - TABLE);
    put32(out + 4, COUNT);
    at = strings;
    for (yvak::u32 k = 0; k < COUNT; ++k) {
        yvak::u8* e = out + TABLE + k * ENTRY;
        put32(e, at);
        e[4] = TYPE_DWORD;
        put32(e + 8, ENABLED);
        for (const char* c = KEYS[k]; ; ++c) { out[at++] = (yvak::u8)*c; if (!*c) break; }
    }
    return at;
}

enum GspSeqOp : yvak::u32 {
    SEQ_REG_WRITE, SEQ_REG_MODIFY, SEQ_REG_POLL, SEQ_DELAY_US, SEQ_REG_STORE,
    SEQ_CORE_RESET, SEQ_CORE_START, SEQ_CORE_WAIT_HALT, SEQ_CORE_RESUME
};

struct GspSeqCmd {
    yvak::u32 op = 0, addr = 0, mask = 0, val = 0, timeoutUs = 0, size = 0;
};

// Один шаг программы секвенсора. Программа пришла от карты, поэтому длину проверяю сам.
inline bool gspSeqParse(const yvak::u8* d, yvak::u32 len, yvak::u32 at, GspSeqCmd& c) {
    using namespace gspq_detail;
    static const yvak::u8 WORDS[] = { 2, 3, 5, 1, 2, 0, 0, 0, 0 };
    if (at > len || len - at < 4) return false;
    yvak::u32 op = get32(d + at);
    if (op > SEQ_CORE_RESUME) return false;
    yvak::u32 size = 4 + WORDS[op] * 4u;
    if (len - at < size) return false;
    const yvak::u8* p = d + at + 4;
    c = GspSeqCmd{};
    c.op = op;
    c.size = size;
    switch (op) {
    case SEQ_REG_WRITE: c.addr = get32(p); c.val = get32(p + 4); break;
    case SEQ_REG_MODIFY: c.addr = get32(p); c.mask = get32(p + 4); c.val = get32(p + 8); break;
    case SEQ_REG_POLL: c.addr = get32(p); c.mask = get32(p + 4); c.val = get32(p + 8); c.timeoutUs = get32(p + 12); break;
    case SEQ_DELAY_US: c.val = get32(p); break;
    case SEQ_REG_STORE: c.addr = get32(p); break;
    default: break;
    }
    return true;
}

struct GspSeqProgram {
    const yvak::u8* data = nullptr;
    yvak::u32 size = 0;
};

inline bool gspSeqProgram(const GspMessage& m, GspSeqProgram& out) {
    using namespace gspq_detail;
    constexpr yvak::u32 HEADER = 40;
    if (m.payloadSize < HEADER) return false;
    // cmdIndex это длина программы в словах, а не число шагов: на RTX 4060 пришло 0x63a,
    // и цикл по шагам уехал за конец сразу после CORE_RESUME.
    yvak::u64 bytes = (yvak::u64)get32(m.payload + 4) * 4;
    yvak::u32 available = m.payloadSize - HEADER;
    out.data = m.payload + HEADER;
    out.size = bytes < available ? (yvak::u32)bytes : available;
    return true;
}

// Имя берём только печатное: это первая строка от карты, которая идёт прямо на экран.
inline bool gspNameOf(const GspMessage& m, char* out) {
    if (m.payloadSize < GSP_NAME_OFFSET + GSP_NAME_SIZE) return false;
    const yvak::u8* s = m.payload + GSP_NAME_OFFSET;
    yvak::u32 n = 0;
    while (n < GSP_NAME_SIZE - 1 && s[n] >= 0x20 && s[n] < 0x7F) { out[n] = (char)s[n]; ++n; }
    out[n] = 0;
    return n > 0;
}
}

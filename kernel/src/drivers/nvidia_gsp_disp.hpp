// ЫвакОС - разговор с GSP-RM про дисплей: выделение объектов, управляющие команды и разбор
// EDID. Только байты. Форматы и номера сверены с nouveau для r570. Номера GET_SUPPORTED и
// GET_CONNECT_STATE в r570 другие, чем в r535, остальные команды nouveau зовёт по старым.
#pragma once
#include "nvidia_disp_hw.hpp"
#include "nvidia_gsp_queue.hpp"

namespace yvak::nvidia {
constexpr yvak::u32 RPC_RM_FREE = 10, RPC_RM_CONTROL = 76, RPC_RM_ALLOC = 103;
constexpr yvak::u32 RM_ALLOC_PARAMS_MAX = 512;
constexpr yvak::u32 RM_ALLOC_HEADER = 32, RM_CONTROL_HEADER = 24;
constexpr yvak::u32 RM_CLIENT = 0xC1D00001u, RM_DEVICE = 0xDE1D0000u, RM_SUBDEVICE = 0x5D1D0000u, RM_DISP = 0x00730000u;
constexpr yvak::u32 CLASS_ROOT = 0, CLASS_DEVICE = 0x80, CLASS_SUBDEVICE = 0x2080, CLASS_DISPLAY_COMMON = 0x73;
constexpr yvak::u32 ROOT_PARAMS_SIZE = 108, DEVICE_PARAMS_SIZE = 56, SUBDEVICE_PARAMS_SIZE = 4;

constexpr yvak::u32 DISP_GET_NUM_HEADS = 0x730102, DISP_GET_SUPPORTED = 0x730107, DISP_GET_CONNECT_STATE = 0x730108;
constexpr yvak::u32 DISP_GET_ACTIVE = 0x73010C, DISP_GET_EDID = 0x730245, DISP_GET_CONNECTOR = 0x730250;
constexpr yvak::u32 DISP_GET_HEAD_MASK = 0x730287, DISP_OR_GET_INFO = 0x73028B;
constexpr yvak::u32 DISP_NUM_HEADS_SIZE = 12, DISP_HEAD_MASK_SIZE = 8, DISP_SUPPORTED_SIZE = 12, DISP_CONNECT_SIZE = 16;
constexpr yvak::u32 DISP_ACTIVE_SIZE = 16, DISP_CONNECTOR_SIZE = 72, DISP_OR_INFO_SIZE = 56;
constexpr yvak::u32 EDID_MAX = 2048, DISP_EDID_HEADER = 16, DISP_EDID_SIZE = DISP_EDID_HEADER + EDID_MAX;
// Самый большой ответ сейчас у таблицы движков FIFO (3212 байт), раньше был EDID.
constexpr yvak::u32 RM_PARAMS_MAX = 4096;
static_assert(RM_PARAMS_MAX >= DISP_EDID_SIZE, "EDID должен влезать в буфер команды RM");
constexpr yvak::u32 RM_BUFFER_SIZE = RM_CONTROL_HEADER + RM_PARAMS_MAX;

constexpr yvak::u32 OR_PROTOCOL_TMDS_A = 1, OR_PROTOCOL_TMDS_B = 2, OR_PROTOCOL_TMDS_DUAL = 5;
constexpr yvak::u32 OR_PROTOCOL_DP_A = 8, OR_PROTOCOL_DP_B = 9;

// Владелец в младших битах, протокол с бита 8. Линк выбирает разводка платы, его знает опрос.
inline yvak::u32 sorControlFor(yvak::u32 head, yvak::u32 protocol) {
    constexpr yvak::u32 SINGLE_TMDS_A = 1, SINGLE_TMDS_B = 2, PROTOCOL_SHIFT = 8;
    // У DP номер протокола в SOR тот же, что в ответе OR_GET_INFO (8 - линк A, 9 - B).
    yvak::u32 link = protocol == OR_PROTOCOL_DP_A || protocol == OR_PROTOCOL_DP_B ? protocol
                   : protocol == OR_PROTOCOL_TMDS_B ? SINGLE_TMDS_B : SINGLE_TMDS_A;
    return (1u << head) | (link << PROTOCOL_SHIFT);
}

// Возвращают полный размер команды, 0 если не влезла.
inline yvak::u32 buildRmAlloc(yvak::u8* out, yvak::u32 cap, yvak::u32 parent, yvak::u32 object, yvak::u32 cls,
                              const yvak::u8* params, yvak::u32 size) {
    using namespace gspq_detail;
    if (size > cap || cap - size < RM_ALLOC_HEADER) return 0;
    for (yvak::u32 i = 0; i < RM_ALLOC_HEADER; ++i) out[i] = 0;
    put32(out, RM_CLIENT);
    put32(out + 4, parent);
    put32(out + 8, object);
    put32(out + 12, cls);
    put32(out + 20, size);
    for (yvak::u32 i = 0; i < size; ++i) out[RM_ALLOC_HEADER + i] = params[i];
    return RM_ALLOC_HEADER + size;
}

inline yvak::u32 buildRmControl(yvak::u8* out, yvak::u32 cap, yvak::u32 client, yvak::u32 object, yvak::u32 command,
                                const yvak::u8* params, yvak::u32 size) {
    using namespace gspq_detail;
    if (size > cap || cap - size < RM_CONTROL_HEADER) return 0;
    for (yvak::u32 i = 0; i < RM_CONTROL_HEADER; ++i) out[i] = 0;
    put32(out, client);
    put32(out + 4, object);
    put32(out + 8, command);
    put32(out + 16, size);
    for (yvak::u32 i = 0; i < size; ++i) out[RM_CONTROL_HEADER + i] = params[i];
    return RM_CONTROL_HEADER + size;
}

inline void buildRootParams(yvak::u8* out) {
    using namespace gspq_detail;
    for (yvak::u32 i = 0; i < ROOT_PARAMS_SIZE; ++i) out[i] = 0;
    put32(out, RM_CLIENT);
    put32(out + 4, 0xFFFFFFFFu);
}

inline void buildDeviceParams(yvak::u8* out) {
    using namespace gspq_detail;
    for (yvak::u32 i = 0; i < DEVICE_PARAMS_SIZE; ++i) out[i] = 0;
    put32(out + 4, RM_CLIENT);
}

inline bool rmAllocStatus(const GspMessage& m, yvak::u32& status) {
    if (m.payloadSize < RM_ALLOC_HEADER) return false;
    status = gspq_detail::get32(m.payload + 16);
    return true;
}

// Длине из ответа верю только в пределах самого сообщения.
inline bool rmControlReply(const GspMessage& m, yvak::u32& status, const yvak::u8*& params, yvak::u32& size) {
    using namespace gspq_detail;
    if (m.payloadSize < RM_CONTROL_HEADER) return false;
    status = get32(m.payload + 12);
    yvak::u32 available = m.payloadSize - RM_CONTROL_HEADER, claimed = get32(m.payload + 16);
    size = claimed < available ? claimed : available;
    params = m.payload + RM_CONTROL_HEADER;
    return true;
}

struct EdidInfo {
    bool valid = false;
    char name[14] = {};
    yvak::u32 width = 0, height = 0, widthMm = 0, heightMm = 0;
    DisplayTiming timing;
};

// Берём базовый блок: имя монитора из дескриптора 0xFC и родной режим из первого.
inline EdidInfo parseEdid(const yvak::u8* d, yvak::u32 size, yvak::u32 maxHz = MAX_TMDS_HZ) {
    constexpr yvak::u32 BLOCK = 128, FIRST_DESCRIPTOR = 54, DESCRIPTOR = 18, COUNT = 4, NAME_TAG = 0xFC, TEXT = 5, TEXT_SIZE = 13;
    static const yvak::u8 MAGIC[] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    EdidInfo e;
    if (size < BLOCK) return e;
    yvak::u8 sum = 0;
    for (yvak::u32 i = 0; i < BLOCK; ++i) sum = (yvak::u8)(sum + d[i]);
    if (sum) return e;
    for (yvak::u32 i = 0; i < sizeof MAGIC; ++i) if (d[i] != MAGIC[i]) return e;
    e.valid = true;
    e.timing = pickTiming(d, maxHz);
    for (yvak::u32 k = 0; k < COUNT; ++k) {
        const yvak::u8* b = d + FIRST_DESCRIPTOR + k * DESCRIPTOR;
        if (b[0] || b[1]) {
            if (!e.width) {
                e.width = b[2] | ((yvak::u32)(b[4] & 0xF0) << 4);
                e.height = b[5] | ((yvak::u32)(b[7] & 0xF0) << 4);
                e.widthMm = b[12] | ((yvak::u32)(b[14] & 0xF0) << 4);
                e.heightMm = b[13] | ((yvak::u32)(b[14] & 0x0F) << 8);
            }
            continue;
        }
        if (b[3] != NAME_TAG) continue;
        yvak::u32 n = 0;
        while (n < TEXT_SIZE && b[TEXT + n] >= 0x20 && b[TEXT + n] < 0x7F) { e.name[n] = (char)b[TEXT + n]; ++n; }
        while (n && e.name[n - 1] == ' ') e.name[--n] = 0;
    }
    return e;
}
}

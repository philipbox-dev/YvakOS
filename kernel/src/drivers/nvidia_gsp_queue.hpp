// ЫвакОС - разговор с GSP. Две кольцевые очереди в общей памяти: мы пишем команды в
// одну, GSP отвечает в другую. Память читается и картой, поэтому сообщения от неё
// проверяются так же строго, как файл с диска: длина, число страниц, контрольная сумма.
// Железа здесь нет, сторону GSP в тесте изображает сам тест.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u32 GSPQ_PAGE = 4096, GSPQ_PAGES = 0x3F;
constexpr yvak::u32 GSPQ_MSGQ_SIZE = GSPQ_PAGE * (GSPQ_PAGES + 1);
constexpr yvak::u32 GSPQ_CPU_OFFSET = GSPQ_PAGE, GSPQ_GSP_OFFSET = GSPQ_CPU_OFFSET + GSPQ_MSGQ_SIZE;
constexpr yvak::u32 GSPQ_TOTAL_PAGES = 1 + 2 * (GSPQ_PAGES + 1);
constexpr yvak::u32 GSPQ_TOTAL_BYTES = GSPQ_TOTAL_PAGES * GSPQ_PAGE;
// Смещения для GSP считаются от конца таблицы страниц.
constexpr yvak::u32 GSPQ_CMDQ_ARG = GSPQ_PAGE, GSPQ_STATQ_ARG = GSPQ_MSGQ_SIZE + GSPQ_PAGE;
constexpr yvak::u32 GSPQ_HEADER = 80, GSPQ_RPC_HEADER = 32;
constexpr yvak::u32 GSPQ_MAX_MESSAGE = GSPQ_PAGE * GSPQ_PAGES;
constexpr yvak::u32 GSPQ_RX_HEADER_OFFSET = 32;
constexpr yvak::u32 RPC_SIGNATURE = 1129337430, RPC_VERSION = 3u << 24;

struct GspMessage {
    yvak::u32 function = 0, sequence = 0, result = 0, payloadSize = 0;
    const yvak::u8* payload = nullptr;
};

enum GspReceive { GSP_RX_EMPTY, GSP_RX_OK, GSP_RX_BAD };

namespace gspq_detail {
constexpr yvak::u32 TX_WRITE = 16, RX_READ = GSPQ_RX_HEADER_OFFSET;
constexpr yvak::u32 E_CHECKSUM = 32, E_SEQ = 36, E_COUNT = 40;
constexpr yvak::u32 R_VERSION = 48, R_SIGNATURE = 52, R_LENGTH = 56, R_FUNCTION = 60;
constexpr yvak::u32 R_RESULT = 64, R_RESULT_PRIVATE = 68, R_SEQUENCE = 72;

inline yvak::u32 get32(const yvak::u8* p) {
    return (yvak::u32)p[0] | ((yvak::u32)p[1] << 8) | ((yvak::u32)p[2] << 16) | ((yvak::u32)p[3] << 24);
}
inline void put32(yvak::u8* p, yvak::u32 v) { for (int i = 0; i < 4; ++i) p[i] = (yvak::u8)(v >> (i * 8)); }
inline void put64(yvak::u8* p, yvak::u64 v) { for (int i = 0; i < 8; ++i) p[i] = (yvak::u8)(v >> (i * 8)); }
// Указатели меняет другая сторона, компилятор не должен их кешировать.
inline yvak::u32 getShared(const yvak::u8* p) {
    yvak::u32 v = *reinterpret_cast<const volatile yvak::u32*>(p);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return v;
}
// Сначала данные, потом указатель: иначе карта прочитает страницу до того, как она готова.
inline void putShared(yvak::u8* p, yvak::u32 v) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
    *reinterpret_cast<volatile yvak::u32*>(p) = v;
}

inline void writeHeaders(yvak::u8* q) {
    constexpr yvak::u32 FLAGS = 1;
    put32(q, 0);
    put32(q + 4, GSPQ_MSGQ_SIZE);
    put32(q + 8, GSPQ_PAGE);
    put32(q + 12, GSPQ_PAGES);
    put32(q + TX_WRITE, 0);
    put32(q + 20, FLAGS);
    put32(q + 24, GSPQ_RX_HEADER_OFFSET);
    put32(q + 28, GSPQ_PAGE);
    put32(q + RX_READ, 0);
}

inline yvak::u8* slot(yvak::u8* q, yvak::u32 page) { return q + GSPQ_PAGE + page * GSPQ_PAGE; }
}

// Сумма идёт по всему сообщению с нулём на месте самой суммы.
inline yvak::u32 gspChecksum(const yvak::u8* d, yvak::u32 size) {
    yvak::u64 sum = 0;
    for (yvak::u32 i = 0; i < size; ++i) {
        yvak::u32 rot = (i % 8) * 8;
        yvak::u64 b = d[i];
        sum ^= rot ? (b << rot) | (b >> (64 - rot)) : b;
    }
    return (yvak::u32)(sum >> 32) ^ (yvak::u32)sum;
}

// Память должна быть обнулена и лежать подряд, начиная с phys.
inline void gspQueuesInit(yvak::u8* mem, yvak::u64 phys) {
    using namespace gspq_detail;
    constexpr yvak::u32 PTE_SIZE = 8;
    for (yvak::u32 i = 0; i < GSPQ_TOTAL_PAGES; ++i) put64(mem + i * PTE_SIZE, phys + (yvak::u64)i * GSPQ_PAGE);
    writeHeaders(mem + GSPQ_CPU_OFFSET);
}

inline yvak::u32 gspFreePages(const yvak::u8* mem) {
    using namespace gspq_detail;
    yvak::u32 tx = getShared(mem + GSPQ_CPU_OFFSET + TX_WRITE) % GSPQ_PAGES;
    yvak::u32 rx = getShared(mem + GSPQ_GSP_OFFSET + RX_READ) % GSPQ_PAGES;
    return (rx + GSPQ_PAGES - tx - 1) % GSPQ_PAGES;
}

// Кладёт команду в очередь. После true надо дёрнуть регистр очереди GSP.
inline bool gspSend(yvak::u8* mem, yvak::u32 seq, yvak::u32 function, const yvak::u8* payload, yvak::u32 size) {
    using namespace gspq_detail;
    if (size > GSPQ_MAX_MESSAGE - GSPQ_HEADER) return false;
    yvak::u32 total = GSPQ_HEADER + size, pages = (total + GSPQ_PAGE - 1) / GSPQ_PAGE;
    if (pages > gspFreePages(mem)) return false;
    // Сумму считать удобнее по цельному куску, а в кольцо он ложится постранично и может
    // перейти через конец. Команды шлёт один поток, поэтому буфер один на всех.
    static yvak::u8 message[GSPQ_MAX_MESSAGE];
    for (yvak::u32 i = 0; i < pages * GSPQ_PAGE; ++i) message[i] = 0;
    put32(message + E_SEQ, seq);
    put32(message + E_COUNT, pages);
    put32(message + R_VERSION, RPC_VERSION);
    put32(message + R_SIGNATURE, RPC_SIGNATURE);
    put32(message + R_LENGTH, GSPQ_RPC_HEADER + size);
    put32(message + R_FUNCTION, function);
    put32(message + R_RESULT, 0xFFFFFFFFu);
    put32(message + R_RESULT_PRIVATE, 0xFFFFFFFFu);
    put32(message + R_SEQUENCE, 0);
    for (yvak::u32 i = 0; i < size; ++i) message[GSPQ_HEADER + i] = payload[i];
    put32(message + E_CHECKSUM, gspChecksum(message, total));

    yvak::u8* q = mem + GSPQ_CPU_OFFSET;
    yvak::u32 tx = getShared(q + TX_WRITE) % GSPQ_PAGES;
    for (yvak::u32 p = 0; p < pages; ++p) {
        yvak::u8* to = slot(q, (tx + p) % GSPQ_PAGES);
        for (yvak::u32 i = 0; i < GSPQ_PAGE; ++i) to[i] = message[p * GSPQ_PAGE + i];
    }
    putShared(q + TX_WRITE, (tx + pages) % GSPQ_PAGES);
    return true;
}

// Забирает одно сообщение. payload смотрит в buf, buf вмещает GSPQ_MAX_MESSAGE.
inline GspReceive gspReceive(yvak::u8* mem, yvak::u8* buf, GspMessage& out) {
    using namespace gspq_detail;
    yvak::u8* mine = mem + GSPQ_CPU_OFFSET;
    yvak::u8* q = mem + GSPQ_GSP_OFFSET;
    yvak::u32 tx = getShared(q + TX_WRITE) % GSPQ_PAGES;
    yvak::u32 rx = getShared(mine + RX_READ) % GSPQ_PAGES;
    if (tx == rx) return GSP_RX_EMPTY;
    yvak::u32 available = (tx + GSPQ_PAGES - rx) % GSPQ_PAGES;
    for (yvak::u32 i = 0; i < GSPQ_PAGE; ++i) buf[i] = slot(q, rx)[i];
    yvak::u32 length = get32(buf + R_LENGTH);
    // Битый заголовок пропускаю на страницу: иначе очередь застрянет на нём навсегда.
    auto skip = [&] { putShared(mine + RX_READ, (rx + 1) % GSPQ_PAGES); return GSP_RX_BAD; };
    if (length < GSPQ_RPC_HEADER || length > GSPQ_MAX_MESSAGE - GSPQ_HEADER + GSPQ_RPC_HEADER) return skip();
    yvak::u32 total = GSPQ_HEADER + length - GSPQ_RPC_HEADER;
    yvak::u32 pages = (total + GSPQ_PAGE - 1) / GSPQ_PAGE;
    if (pages > available) return skip();
    for (yvak::u32 p = 1; p < pages; ++p) {
        const yvak::u8* from = slot(q, (rx + p) % GSPQ_PAGES);
        for (yvak::u32 i = 0; i < GSPQ_PAGE; ++i) buf[p * GSPQ_PAGE + i] = from[i];
    }
    bool valid = gspChecksum(buf, total) == 0;
    out.function = get32(buf + R_FUNCTION);
    out.sequence = get32(buf + E_SEQ);
    out.result = get32(buf + R_RESULT);
    out.payloadSize = total - GSPQ_HEADER;
    out.payload = buf + GSPQ_HEADER;
    putShared(mine + RX_READ, (rx + pages) % GSPQ_PAGES);
    return valid ? GSP_RX_OK : GSP_RX_BAD;
}

constexpr yvak::u32 LIBOS_ENTRY = 32, LIBOS_LOG_PAGES = 0x10, RMARGS_SIZE = 72;

// Имя области задом наперёд в байтах, как ждёт libos.
inline yvak::u64 libosId8(const char* name) {
    int n = 0;
    while (name[n]) ++n;
    yvak::u64 id = 0;
    for (int i = 0; i < n && i < 8; ++i) id |= (yvak::u64)(yvak::u8)name[n - 1 - i] << (i * 8);
    return id;
}

inline void libosEntry(yvak::u8* page, int index, const char* name, yvak::u64 phys, yvak::u64 size) {
    using namespace gspq_detail;
    constexpr yvak::u8 CONTIGUOUS = 1, SYSMEM = 1;
    yvak::u8* e = page + index * LIBOS_ENTRY;
    put64(e, libosId8(name));
    put64(e + 8, phys);
    put64(e + 16, size);
    e[24] = CONTIGUOUS;
    e[25] = SYSMEM;
}

// Журнал сам хранит свою таблицу страниц со смещения 8.
inline void logBufferInit(yvak::u8* log, yvak::u64 phys) {
    using namespace gspq_detail;
    for (yvak::u32 i = 0; i < LIBOS_LOG_PAGES; ++i) put64(log + 8 + i * 8, phys + (yvak::u64)i * GSPQ_PAGE);
}

inline void buildRmArgs(yvak::u8* out, yvak::u64 queuesPhys) {
    using namespace gspq_detail;
    constexpr int STACK_FLAG = 48;
    for (yvak::u32 i = 0; i < RMARGS_SIZE; ++i) out[i] = 0;
    put64(out, queuesPhys);
    put32(out + 8, GSPQ_TOTAL_PAGES);
    put64(out + 16, GSPQ_CMDQ_ARG);
    put64(out + 24, GSPQ_STATQ_ARG);
    out[STACK_FLAG] = 1;
}
}

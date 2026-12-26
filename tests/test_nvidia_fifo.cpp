// ЫвакОС - разбор таблицы движков FIFO из ответа GSP.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_fifo.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static void put(std::vector<u8>& b, u32 at, u32 v) { for (int i = 0; i < 4; ++i) b[at + i] = (u8)(v >> (8 * i)); }

static std::vector<u8> reply(u32 base, u32 n, bool more) {
    std::vector<u8> b(FIFO_PARAMS_SIZE, 0);
    put(b, 0, base);
    put(b, 4, n);
    b[8] = more;
    return b;
}

static void entry(std::vector<u8>& b, int i, const char* name, u32 runlist, u32 pbdma) {
    u32 at = FIFO_HEADER + (u32)i * FIFO_ENTRY_SIZE;
    for (int k = 0; k < FIFO_ENGINE_DATA; ++k) put(b, at + 4 * k, 0x100 + (u32)k);
    put(b, at + 4 * 3, runlist);
    put(b, at + FIFO_PBDMA_AT, pbdma);
    put(b, at + FIFO_COUNT_AT, 1);
    memcpy(&b[at + FIFO_NAME_AT], name, strlen(name));
}

static void readsEntriesAndNames() {
    auto b = reply(0, 2, true);
    entry(b, 0, "GRAPHICS0", 0, 0);
    entry(b, 1, "COPY2", 3, 5);
    FifoEngine out[4];
    FifoPage p = fifoParsePage(b.data(), (u32)b.size(), 0, out, 4);
    assert(p.count == 2 && p.more && p.next == 2);
    assert(!strcmp(out[1].name, "COPY2") && out[1].data[3] == 3 && out[1].pbdma[0] == 5 && out[1].pbdmas == 1);
    assert(out[0].data[15] == 0x10f);
}

// Имя во всю длину без нуля в конце не должно утащить соседние байты.
static void nameWithoutTerminator() {
    auto b = reply(0, 1, false);
    entry(b, 0, "ABCDEFGHIJKLMNOP", 0, 0);
    FifoEngine out[1];
    FifoPage p = fifoParsePage(b.data(), (u32)b.size(), 0, out, 1);
    assert(p.count == 1 && strlen(out[0].name) == 16);
}

static void distrustsCounts() {
    auto b = reply(0, 1000, true);
    FifoEngine out[64];
    FifoPage p = fifoParsePage(b.data(), (u32)b.size(), 32, out, 64);
    assert(p.count == FIFO_PAGE_ENTRIES && p.next == 64);
    FifoPage cut = fifoParsePage(b.data(), FIFO_HEADER + FIFO_ENTRY_SIZE * 2 + 10, 0, out, 64);
    assert(cut.count == 2);
    FifoPage few = fifoParsePage(b.data(), (u32)b.size(), 0, out, 3);
    assert(few.count == 3);
}

static void emptyPageStopsPaging() {
    auto b = reply(0, 0, true);
    FifoEngine out[1];
    FifoPage p = fifoParsePage(b.data(), (u32)b.size(), 0, out, 1);
    assert(!p.more && p.count == 0);
    assert(fifoParsePage(b.data(), 4, 0, out, 1).count == 0);
}

int main() {
    readsEntriesAndNames();
    nameWithoutTerminator();
    distrustsCounts();
    emptyPageStopsPaging();
    std::puts("nvidia fifo: ok");
}

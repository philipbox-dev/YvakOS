// ЫвакОС - первые команды GSP, программа секвенсора и имя карты.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_gsp_rpc.hpp"

using namespace yvak;
using namespace yvak::nvidia;
using namespace yvak::nvidia::gspq_detail;

static u64 get64(const u8* p) { return get32(p) | ((u64)get32(p + 4) << 32); }

static void systemInfoLikeNova() {
    SystemInfoParams p;
    p.bar0 = 0xFB000000; p.bar1 = 0x7C00000000; p.bar3 = 0x7E00000000;
    p.busDeviceFunc = 0x2B00; p.pciId = 0x288210DE; p.pciSubId = 0x12345678; p.pciRevision = 0xA1;
    u8 s[GSP_SYSTEM_INFO_SIZE];
    memset(s, 0xCC, sizeof s);
    buildSystemInfo(s, p);
    assert(get64(s) == 0xFB000000 && get64(s + 8) == 0x7C00000000 && get64(s + 16) == 0x7E00000000);
    assert(get64(s + 24) == 0 && get64(s + 32) == 0x2B00 && get64(s + 72) == 0x7FFFFFFFF000ull);
    assert(get32(s + 80) == 0x88000 && get32(s + 84) == 0x1000);
    assert(get32(s + 88) == 0x288210DE && get32(s + 92) == 0x12345678 && get32(s + 96) == 0xA1);
    assert(s[GSP_SYSTEM_INFO_SIZE - 1] == 0);
}

static void registryKeepsNames() {
    u8 t[GSP_REGISTRY_CAP];
    u32 size = buildRegistry(t, sizeof t);
    assert(size == 8 + 3 * 16 + 20 + 22 + 19);
    assert(get32(t) == size - 8 && get32(t + 4) == 3);
    for (u32 k = 0; k < 3; ++k) {
        const u8* e = t + 8 + k * 16;
        assert(e[4] == 1 && get32(e + 8) == 1 && get32(e + 12) == 0);
    }
    assert(!strcmp((char*)t + get32(t + 8), "RMSecBusResetEnable"));
    assert(!strcmp((char*)t + get32(t + 24), "RMForcePcieConfigSave"));
    assert(!strcmp((char*)t + get32(t + 40), "RMDevidCheckIgnore"));
    assert(buildRegistry(t, 30) == 0);
}

static void words(std::vector<u8>& d, std::initializer_list<u32> list) {
    for (u32 v : list) { size_t at = d.size(); d.resize(at + 4); put32(&d[at], v); }
}

static void parsesEveryStep() {
    std::vector<u8> d;
    words(d, { SEQ_REG_WRITE, 0x100, 7 });
    words(d, { SEQ_REG_MODIFY, 0x104, 0xF0, 0x30 });
    words(d, { SEQ_REG_POLL, 0x108, 1, 1, 500, 9 });
    words(d, { SEQ_DELAY_US, 20 });
    words(d, { SEQ_REG_STORE, 0x10C, 2 });
    words(d, { SEQ_CORE_RESET, SEQ_CORE_START, SEQ_CORE_WAIT_HALT, SEQ_CORE_RESUME });
    u32 at = 0, n = 0;
    GspSeqCmd c;
    while (gspSeqParse(d.data(), (u32)d.size(), at, c)) {
        if (n == 0) assert(c.op == SEQ_REG_WRITE && c.addr == 0x100 && c.val == 7 && c.size == 12);
        if (n == 1) assert(c.mask == 0xF0 && c.val == 0x30 && c.size == 16);
        if (n == 2) assert(c.addr == 0x108 && c.timeoutUs == 500 && c.size == 24);
        if (n == 3) assert(c.val == 20 && c.size == 8);
        if (n == 4) assert(c.addr == 0x10C && c.size == 12);
        if (n >= 5) assert(c.size == 4 && c.op == (u32)SEQ_CORE_RESET + (n - 5));
        at += c.size;
        ++n;
    }
    assert(n == 9 && at == d.size());
}

static void stopsOnBrokenProgram() {
    std::vector<u8> d;
    words(d, { SEQ_REG_POLL, 1, 2 });
    GspSeqCmd c;
    assert(!gspSeqParse(d.data(), (u32)d.size(), 0, c));
    words(d, { 99 });
    assert(!gspSeqParse(d.data() + 12, 4, 0, c));
    assert(!gspSeqParse(d.data(), 3, 0, c));
    assert(!gspSeqParse(d.data(), 4, 100, c));
}

static void findsProgramInMessage() {
    std::vector<u8> m(48);
    put32(&m[0], 2);
    put32(&m[4], 5);
    GspMessage msg;
    msg.payload = m.data();
    msg.payloadSize = (u32)m.size();
    GspSeqProgram p;
    assert(gspSeqProgram(msg, p) && p.size == 8 && p.data == m.data() + 40);
    put32(&m[4], 1);
    assert(gspSeqProgram(msg, p) && p.size == 4);
    msg.payloadSize = 39;
    assert(!gspSeqProgram(msg, p));
}

static void readsCardName() {
    std::vector<u8> m(GSP_STATIC_INFO_SIZE);
    strcpy((char*)&m[GSP_NAME_OFFSET], "NVIDIA GeForce RTX 4060");
    GspMessage msg;
    msg.payload = m.data();
    msg.payloadSize = (u32)m.size();
    char name[GSP_NAME_SIZE];
    assert(gspNameOf(msg, name) && !strcmp(name, "NVIDIA GeForce RTX 4060"));
    memset(&m[GSP_NAME_OFFSET], 'x', GSP_NAME_SIZE);
    assert(gspNameOf(msg, name) && strlen(name) == GSP_NAME_SIZE - 1);
    m[GSP_NAME_OFFSET] = 0;
    assert(!gspNameOf(msg, name));
    msg.payloadSize = GSP_NAME_OFFSET;
    assert(!gspNameOf(msg, name));
}

int main() {
    systemInfoLikeNova(); registryKeepsNames(); parsesEveryStep(); stopsOnBrokenProgram();
    findsProgramInMessage(); readsCardName();
    puts("тест команд GSP пройден");
}

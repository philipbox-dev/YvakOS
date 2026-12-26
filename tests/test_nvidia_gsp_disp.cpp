// ЫвакОС - команды RM про дисплей и разбор EDID.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_fifo.hpp"
#include "drivers/nvidia_gsp_disp.hpp"

using namespace yvak;
using namespace yvak::nvidia;
using namespace yvak::nvidia::gspq_detail;

static void buildsAllocLikeNouveau() {
    u8 params[ROOT_PARAMS_SIZE];
    buildRootParams(params);
    assert(get32(params) == RM_CLIENT && get32(params + 4) == 0xFFFFFFFFu && params[8] == 0);
    u8 out[256];
    memset(out, 0xCC, sizeof out);
    u32 size = buildRmAlloc(out, sizeof out, RM_CLIENT, RM_CLIENT, CLASS_ROOT, params, sizeof params);
    assert(size == RM_ALLOC_HEADER + ROOT_PARAMS_SIZE);
    assert(get32(out) == RM_CLIENT && get32(out + 4) == RM_CLIENT && get32(out + 8) == RM_CLIENT);
    assert(get32(out + 12) == 0 && get32(out + 16) == 0 && get32(out + 20) == ROOT_PARAMS_SIZE && get32(out + 24) == 0);
    assert(get32(out + 28) == 0 && get32(out + 32) == RM_CLIENT);
    assert(buildRmAlloc(out, 20, 0, 0, 0, params, 0) == 0);
    assert(buildRmAlloc(out, 40, 0, 0, 0, params, 100) == 0);
    u8 device[DEVICE_PARAMS_SIZE];
    buildDeviceParams(device);
    assert(get32(device) == 0 && get32(device + 4) == RM_CLIENT);
    assert(buildRmAlloc(out, sizeof out, RM_DEVICE, RM_DISP, CLASS_DISPLAY_COMMON, nullptr, 0) == RM_ALLOC_HEADER);
}

static void buildsControlLikeNouveau() {
    u8 params[DISP_SUPPORTED_SIZE] = { 1 };
    u8 out[64];
    memset(out, 0xCC, sizeof out);
    u32 size = buildRmControl(out, sizeof out, RM_CLIENT, RM_DISP, DISP_GET_SUPPORTED, params, sizeof params);
    assert(size == RM_CONTROL_HEADER + DISP_SUPPORTED_SIZE);
    assert(get32(out) == RM_CLIENT && get32(out + 4) == RM_DISP && get32(out + 8) == 0x730107);
    assert(get32(out + 12) == 0 && get32(out + 16) == DISP_SUPPORTED_SIZE && get32(out + 20) == 0 && out[24] == 1);
    assert(buildRmControl(out, 10, 0, 0, 0, params, 0) == 0);
    assert(buildRmControl(out, sizeof out, 0x77, 1, 2, nullptr, 0) == RM_CONTROL_HEADER && get32(out) == 0x77);
    // В буфер команды влезают и EDID, и таблица движков FIFO.
    assert(RM_BUFFER_SIZE >= RM_CONTROL_HEADER + DISP_EDID_SIZE && RM_BUFFER_SIZE >= RM_CONTROL_HEADER + FIFO_PARAMS_SIZE);
}

static void readsReplies() {
    std::vector<u8> m(RM_CONTROL_HEADER + 8);
    put32(&m[12], 0x56);
    put32(&m[16], 8);
    m[RM_CONTROL_HEADER] = 7;
    GspMessage msg;
    msg.payload = m.data();
    msg.payloadSize = (u32)m.size();
    u32 status = 0, size = 0;
    const u8* params = nullptr;
    assert(rmControlReply(msg, status, params, size) && status == 0x56 && size == 8 && params[0] == 7);
    put32(&m[16], 0xFFFFFFF0u);
    assert(rmControlReply(msg, status, params, size) && size == 8);
    msg.payloadSize = RM_CONTROL_HEADER - 1;
    assert(!rmControlReply(msg, status, params, size));
    std::vector<u8> a(RM_ALLOC_HEADER);
    put32(&a[16], 0x1F);
    msg.payload = a.data();
    msg.payloadSize = RM_ALLOC_HEADER;
    assert(rmAllocStatus(msg, status) && status == 0x1F);
    msg.payloadSize = 10;
    assert(!rmAllocStatus(msg, status));
}

static std::vector<u8> edid(const char* name) {
    static const u8 MAGIC[] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    std::vector<u8> d(128);
    memcpy(d.data(), MAGIC, sizeof MAGIC);
    u8* mode = &d[54];
    mode[0] = 0x4D; mode[1] = 0xD0;
    mode[2] = 0x00; mode[4] = 0xF0;
    mode[5] = 0x70; mode[7] = 0x80;
    mode[12] = 0x58; mode[13] = 0x51; mode[14] = 0x21;
    u8* tag = &d[54 + 18];
    tag[3] = 0xFC;
    memset(tag + 5, ' ', 13);
    memcpy(tag + 5, name, strlen(name));
    tag[5 + strlen(name)] = 0x0A;
    u8 sum = 0;
    for (u32 i = 0; i < 127; ++i) sum = (u8)(sum + d[i]);
    d[127] = (u8)(0 - sum);
    return d;
}

static void readsMonitorName() {
    auto d = edid("DELL U2720Q");
    EdidInfo e = parseEdid(d.data(), (u32)d.size());
    assert(e.valid && !strcmp(e.name, "DELL U2720Q") && e.width == 3840 && e.height == 2160);
    assert(e.widthMm == 600 && e.heightMm == 337);
}

static void rejectsBadEdid() {
    auto d = edid("X");
    assert(!parseEdid(d.data(), 127).valid);
    d[10] ^= 1;
    assert(!parseEdid(d.data(), (u32)d.size()).valid);
    d = edid("X");
    d[1] = 0; d[127] = (u8)(d[127] + 0xFF);
    assert(!parseEdid(d.data(), (u32)d.size()).valid);
}

static void nameNeverOverflows() {
    auto d = edid("0123456789ABC");
    EdidInfo e = parseEdid(d.data(), (u32)d.size());
    assert(e.valid && strlen(e.name) == 13);
}

static void sorControlFollowsProtocol() {
    assert(sorControlFor(1, OR_PROTOCOL_TMDS_A) == 0x102);
    assert(sorControlFor(1, OR_PROTOCOL_TMDS_B) == 0x202);
    assert(sorControlFor(0, OR_PROTOCOL_TMDS_B) == 0x201);
}

int main() {
    buildsAllocLikeNouveau(); buildsControlLikeNouveau(); readsReplies();
    sorControlFollowsProtocol();
    readsMonitorName(); rejectsBadEdid(); nameNeverOverflows();
    puts("тест команд дисплея GSP пройден");
}

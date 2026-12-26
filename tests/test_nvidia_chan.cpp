// ЫвакОС - байты канала GPFIFO: таблицы страниц, параметры RM, методы. Числа сверены с
// заголовками и кодом nouveau (смещения полей сняты offsetof на хосте).
#include <cassert>
#include <cstdio>
#include <cstring>
#include "drivers/nvidia_chan.hpp"

using namespace yvak;
using namespace yvak::nvidia;

static u32 get32(const u8* p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u64 get64(const u8* p) { return (u64)get32(p) | (u64)get32(p + 4) << 32; }

static void test_pte_pde() {
    // Видеопамять: адрес >> 4, VALID, апертура 0.
    assert(gpuPte(0x40407000, Aperture::Vram) == (0x40407000ull >> 4 | 1));
    // Системная: SYS_COH (2 << 1) и VOL.
    assert(gpuPte(0x1234000, Aperture::Sys) == (0x1234000ull >> 4 | 1 | 4 | 8));
    assert(gpuPde(0x40401000, Aperture::Vram) == (0x40401000ull >> 4 | 2));
    assert(gpuPde(0x1000, Aperture::Sys) == (0x100 | 4 | 8));
}

static void test_va_index() {
    VaIndex x = vaIndex(0x200000);
    assert(x.pd3 == 0 && x.pd2 == 0 && x.pd1 == 0 && x.pd0 == 1 && x.pt == 0);
    x = vaIndex((1ull << 47) | (5ull << 38) | (7ull << 29) | (9ull << 21) | (11ull << 12));
    assert(x.pd3 == 1 && x.pd2 == 5 && x.pd1 == 7 && x.pd0 == 9 && x.pt == 11);
}

static void test_tables() {
    static ChanTables t;
    const u64 base = 0x40400000;
    ChanPage pages[2] = { { 0x100000, Aperture::Sys }, { 0x40407000, Aperture::Vram } };
    assert(!buildTables(t, base, 0x201000, pages, 2));   // окно не выровнено
    assert(buildTables(t, base, 0x200000, pages, 2));
    assert(get64(t.pd3) == gpuPde(base + 0x1000, Aperture::Vram));
    assert(get64(t.pd2) == gpuPde(base + 0x2000, Aperture::Vram));
    assert(get64(t.pd1) == gpuPde(base + 0x3000, Aperture::Vram));
    // PD0[1]: большая таблица пустая, малая на месте.
    assert(get64(t.pd0 + 16) == 0);
    assert(get64(t.pd0 + 24) == gpuPde(base + 0x4000, Aperture::Vram));
    assert(get64(t.pd0) == 0 && get64(t.pd0 + 8) == 0);
    assert(get64(t.pt) == gpuPte(0x100000, Aperture::Sys));
    assert(get64(t.pt + 8) == gpuPte(0x40407000, Aperture::Vram));
    assert(get64(t.pt + 16) == 0);
}

static void test_inst() {
    static u8 inst[INST_SIZE];
    memset(inst, 0xAA, sizeof inst);
    instJoin(inst, 0x40400000);
    u64 base = 0x40400000ull | 1 << 10 | 1 << 11;
    assert(get64(inst + 0x200) == base);
    assert(get64(inst + 0x208) == (1ull << 49) - 1);
    assert(get32(inst + 0x21c) == 0);
    assert(get32(inst + 0x2a0) == (u32)base && get32(inst + 0x2a4) == 0);
    assert(get32(inst + 0x2b0) == 1 && get32(inst + 0x2b4) == 1 && get32(inst + 0x2b8) == 0);
    assert(get32(inst + 0x298) == 1 && get32(inst + 0x29c) == 0);
    assert(inst[0] == 0xAA && inst[0x1FF] == 0xAA);   // RAMFC не трогаю
}

static void test_params() {
    u8 v[VASPACE_PARAMS_SIZE];
    buildVaspaceParams(v);
    assert(get32(v) == 0 && get32(v + 4) == 8);

    u8 p[SET_PD_PARAMS_SIZE];
    buildSetPageDirectory(p, 0x40400000, 0xCAFE);
    assert(get64(p) == 0x40400000 && get32(p + 8) == 4 && get32(p + 12) == 0 && get32(p + 16) == 0xCAFE);
    assert(get32(p + 20) == 0 && get32(p + 24) == 0 && get32(p + 28) == 0);

    // chid 9: страница USERD 1, индекс 1.
    assert(channelFlags(9) == (1u << 5 | 1u << 8 | 1u << 12 | 1u << 21));

    static u8 c[CHANNEL_PARAMS_SIZE];
    ChanSetup s;
    s.gpfifoVa = 0x200000; s.gpfifoEntries = 512; s.chid = 1; s.hVaspace = 0xCAFE;
    s.inst = 0x40405000; s.userd = 0x40406000; s.mthdbuf = 0x7000000; s.mthdbufSize = 0x2000;
    buildChannelParams(c, s);
    assert(get64(c + 8) == 0x200000 && get32(c + 16) == 512);
    assert(get32(c + 20) == channelFlags(1));
    assert(get32(c + 24) == 0 && get32(c + 28) == 0xCAFE);
    assert(get32(c + 128) == ENGINE_COPY2);
    assert(get64(c + 144) == 0x40405000 && get64(c + 152) == INST_SIZE && get32(c + 160) == 2 && get32(c + 164) == 1);
    assert(get64(c + 168) == 0x40406000 && get64(c + 176) == USERD_SIZE && get32(c + 184) == 2);
    assert(get64(c + 192) == 0x40405000 && get64(c + 200) == RAMFC_SIZE);
    assert(get64(c + 216) == 0x7000000 && get64(c + 224) == 0x2000 && get32(c + 232) == 1 && get32(c + 236) == 0);
    assert(get32(c + 244) == 0x15);
    assert(get32(c + 360) == 0);
}

static void test_push() {
    // Как у nouveau: PUSH_MTHD(NVC36F, SEM_ADDR_LO, 3 слова) на подканале 0.
    assert(methodHeader(SEM_ADDR_LO, 3) == 0x20030017);
    assert(methodHeader(SEM_EXECUTE, 1) == 0x2001001b);
    u32 w[SEM_RELEASE_WORDS];
    assert(pushSemRelease(w, 0x1'0020'2000ull, 0x600D) == 6);
    assert(w[1] == 0x00202000 && w[2] == 1 && w[3] == 0x600D && w[5] == 1);

    u8 e[8];
    gpEntry(e, 0x201000, 24);
    assert(get32(e) == 0x201000 && get32(e + 4) == 6u << 10);
    assert(doorbellToken(1, 1) == 0x10001);
}

static void test_ce() {
    u32 w[CE_FILL_WORDS];
    assert(ceSetObject(w) == 2);
    assert(w[0] == (1u << 29 | 1u << 16 | 4u << 13) && w[1] == 0xc7b5);

    // Копия из системной памяти в видеопамять, физические адреса.
    CeSurface src{ 0x1'2345'6000ull, true, 4096 }, dst{ 0x40500000, false, 15360 };
    assert(ceCopy(w, src, dst, 1024, 64) == CE_COPY_WORDS);
    assert(w[0] == methodHeader(0x260, 2, 4) && w[1] == 1 && w[2] == 0);
    assert(w[3] == methodHeader(0x400, 8, 4));
    assert(w[4] == 1 && w[5] == 0x23456000 && w[6] == 0 && w[7] == 0x40500000);
    assert(w[8] == 4096 && w[9] == 15360 && w[10] == 1024 && w[11] == 64);
    assert(w[12] == methodHeader(0x300, 1, 4));
    // NON_PIPELINED, FLUSH, PITCH/PITCH, MULTI_LINE, оба адреса физические.
    assert(w[13] == (0x2 | 0x4 | 0x80 | 0x100 | 0x200 | 0x1000 | 0x2000));

    assert(ceFill(w, dst, 256, 64, 0x11223344) == CE_FILL_WORDS);
    assert(w[0] == methodHeader(0x264, 1, 4) && w[1] == 0);
    assert(w[2] == methodHeader(0x700, 3, 4) && w[3] == 0x11223344 && w[5] == 0x30004);
    assert(w[6] == methodHeader(0x408, 6, 4) && w[8] == 0x40500000 && w[10] == 15360 && w[11] == 256 && w[12] == 64);
    assert(w[9] == 15360);   // шаг источника не ноль
    assert(w[14] == (0x2 | 0x4 | 0x80 | 0x100 | 0x200 | 0x400 | 0x2000));
    // Одна строка без MULTI_LINE; адрес окна без флага физического адреса.
    ceFill(w, CeSurface{ 0x203400, false, 0, true }, 64, 1, 7);
    assert(w[14] == (0x2 | 0x4 | 0x80 | 0x100 | 0x400));
    ceCopy(w, CeSurface{ 0x202800, true, 256, true }, CeSurface{ 0x40500000, false, 256 }, 256, 1);
    assert(w[13] == (0x2 | 0x4 | 0x80 | 0x100 | 0x2000));

    u32 sem[SEM_RELEASE_WORDS];
    pushSemRelease(sem, 0x202000, 5, true);
    assert(sem[5] == (1u | 1u << 20));

    u8 p[CE_PARAMS_SIZE];
    buildCopyParams(p, ENGINE_COPY2);
    assert(get32(p) == 1 && get32(p + 4) == 0xb);
}

int main() {
    test_ce();
    test_pte_pde();
    test_va_index();
    test_tables();
    test_inst();
    test_params();
    test_push();
    std::puts("test_nvidia_chan: ok");
    return 0;
}

// ЫвакОС - опрос железа: что за процессор, на какой частоте, чем занят.

#pragma once
#include "../types.h"

namespace yvak::hw {
using yvak::u32;
using yvak::u64;

struct Cpu {
    char vendor[13];
    char brand[49];
    char hvVendor[13];
    u32  family, model, stepping;
    int  threads;
    int  cores;
    u32  l1d, l1i, l2, l3;
    u64  tscHz;
    bool sse, sse2, sse42, avx, avx2, avx512, aes, sha, rdrand, htt;
    bool hypervisor;
    bool invariantTsc;
    bool haveAperf;
    bool havePmu;
    bool haveTemp;
};

struct Live {
    u64 effHz;
    int tempC;
    u64 dCycles, dInstr, dBranch, dMiss;
    u32 ipcX100;
    u32 missPer1000;
    u32 loadPct;
};

void init();
void sample();
// Загрузка процессора в процентах, одна на всех: виджет, диспетчер и /proc обязаны
// показывать одно число. Замер не чаще раза в полсекунды, между замерами отдаётся прошлый.
int  loadNow();
const Cpu&  cpu();
const Live& live();

struct Gpu {
    bool found;
    yvak::u16 vendor, device;
    u64 vramBytes;
    const char* vendorName;
};
const Gpu& gpu();
}

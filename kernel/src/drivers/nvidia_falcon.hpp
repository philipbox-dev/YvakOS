// ЫвакОС - маленькие процессоры Falcon на карте. GSP и SEC2 устроены одинаково и
// отличаются только базовым адресом. Порядок записей сверен с nova.
#pragma once
#include "../sched/sched.hpp"
#include "../types.h"

namespace yvak::nvidia {
constexpr yvak::u32 FALCON_GSP_BASE = 0x110000, FALCON_SEC2_BASE = 0x840000;
constexpr yvak::u32 FALCON_REG_MAILBOX0 = 0x40, FALCON_REG_MAILBOX1 = 0x44, FALCON_REG_OS = 0x80;
constexpr yvak::u32 FALCON_REG_CPUCTL = 0x100;
constexpr yvak::u32 FALCON2_OFFSET = 0x1000, FALCON2_REG_RISCV_CPUCTL = 0x388;

struct Falcon {
    yvak::u64 bar0 = 0;
    yvak::u32 base = 0;
};

// Откуда и что грузить. Смещения считаются от phys.
struct FalconLoad {
    yvak::u64 phys = 0;
    yvak::u32 imemSrc = 0, imemDst = 0, imemSize = 0;
    yvak::u32 dmemSrc = 0, dmemDst = 0, dmemSize = 0;
    bool dmemSecure = false;
    yvak::u32 pkcOffset = 0, engineMask = 0, ucodeId = 0, bootVec = 0;
};

yvak::u32 regRead(yvak::u64 bar0, yvak::u32 off);
void regWrite(yvak::u64 bar0, yvak::u32 off, yvak::u32 v);

template <typename Done>
bool waitMs(int ms, Done done) {
    for (int i = 0; i <= ms; ++i) {
        if (done()) return true;
        sched::nap(1);
    }
    return done();
}

bool falconReset(const Falcon& f);
void falconDmaReset(const Falcon& f);
bool falconLoad(const Falcon& f, const FalconLoad& load);
void falconMailboxes(const Falcon& f, yvak::u32 mailbox0, yvak::u32 mailbox1);
void falconStart(const Falcon& f);
bool falconWaitHalt(const Falcon& f, int ms);
}

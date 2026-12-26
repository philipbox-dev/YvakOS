// ЫвакОС - вызовы к работающему GSP-RM для тех, кто настраивает дисплей.
#pragma once
#include "nvidia.hpp"

namespace yvak::nvidia {
struct GspHandles {
    yvak::u32 client = 0, device = 0, subdevice = 0;
};

// Объекты, которые GSP завёл себе сам: внутренние команды дисплея идут только через них.
GspHandles gspInternalHandles();

// Последнее падение канала, о котором сказал GSP (событие RC_TRIGGERED).
struct GspRcEvent {
    bool seen = false;
    yvak::u32 count = 0, engine = 0, chid = 0, level = 0, type = 0, faultType = 0;
    yvak::u64 faultAddr = 0;
};
GspRcEvent gspLastRc();
const char* gspRmAlloc(const Info& card, yvak::u32 parent, yvak::u32 object, yvak::u32 cls,
                       const yvak::u8* params, yvak::u32 size, FwsecLog log);
const char* gspRmControl(const Info& card, yvak::u32 client, yvak::u32 object, yvak::u32 command,
                         yvak::u8* params, yvak::u32 size, yvak::u32& status, FwsecLog log);
const char* gspRmFree(const Info& card, yvak::u32 object, FwsecLog log);
void gspRestoreBar1(const Info& card, FwsecLog log);
void gspDrainMessages(FwsecLog log);
// Фоновый поток разбирает очередь GSP: события идут постоянно, и переполниться ей нельзя.
void gspKeepDraining();
void gspLogValue(FwsecLog log, const char* text, yvak::u64 value);
// Память дисплея в видеопамяти. nouveau отдаёт её GSP до объекта дисплея, иначе каналы
// потом негде описывать.
const char* dispPrepareMemory(const Info& card, FwsecLog log);
}

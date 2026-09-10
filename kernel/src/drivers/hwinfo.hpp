// ЫвакОС - опрос железа: что за процессор, на какой частоте, чем занят.
//
// Всё, что тут есть, берётся ТОЛЬКО из того, что процессор и шина PCI отдают
// сами: CPUID, счётчики TSC/APERF/MPERF, аппаратные счётчики производительности
// и температурный регистр. Ничего не выдумывается: если железо (или QEMU) чего-то
// не даёт, поле честно помечается как недоступное.
#pragma once
#include "../types.h"

namespace yvak::hw {

using yvak::u32;
using yvak::u64;

// Постоянные свойства - читаются один раз при загрузке.
struct Cpu {
    char vendor[13];          // "AuthenticAMD" / "GenuineIntel"
    char brand[49];           // строка модели из CPUID 0x80000002..4
    char hvVendor[13];        // вендор гипервизора ("TCGTCGTCGTCG", "KVMKVMKVM"), пусто - железо
    u32  family, model, stepping;
    int  threads;             // логических процессоров в пакете (CPUID)
    int  cores;               // физических ядер
    u32  l1d, l1i, l2, l3;    // размеры кэшей в КиБ (0 - не сообщается)
    u64  tscHz;               // частота TSC, измеренная по PIT
    bool sse, sse2, sse42, avx, avx2, avx512, aes, sha, rdrand, htt;
    bool hypervisor;          // выполняемся под гипервизором
    bool invariantTsc;        // TSC не плывёт при смене P-состояний
    bool haveAperf;           // есть APERF/MPERF - можно мерить эффективную частоту
    bool havePmu;             // есть счётчики производительности ядра
    bool haveTemp;            // есть регистр температуры (AMD 17h/19h)
};

// Живые показатели - пересчитываются вызовом sample().
struct Live {
    u64 effHz;        // эффективная частота (0 - недоступна)
    int tempC;        // температура в градусах (-273 - недоступна)
    u64 dCycles, dInstr, dBranch, dMiss;   // приросты счётчиков за интервал
    u32 ipcX100;      // инструкций за такт * 100
    u32 missPer1000;  // промахов предсказания на 1000 переходов
    u32 loadPct;      // загрузка ядра: доля неспящих тактов
};

void init();                 // прочитать CPUID, измерить TSC, завести счётчики
void sample();               // снять срез (звать не чаще ~раза в 100 мс)
const Cpu&  cpu();
const Live& live();

// Видеокарта: то немногое, что видно без драйвера.
struct Gpu {
    bool found;
    yvak::u16 vendor, device;
    u64 vramBytes;            // размер самого большого BAR - апертура видеопамяти
    const char* vendorName;
};
const Gpu& gpu();

} // namespace yvak::hw

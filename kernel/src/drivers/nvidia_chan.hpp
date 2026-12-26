// ЫвакОС - канал GPFIFO на копировщике RTX 4060 (Г1). Здесь только байты: таблицы
// страниц gp100, параметры для GSP-RM, запись GPFIFO и методы семафора. Сам канал
// заводит nvidia_chan.cpp.
//
// Схема как у nouveau с GSP: адресное пространство (VASPACE) помечено "внешним", таблицы
// страниц строю я сам в видеопамяти и отдаю GSP корень через SET_PAGE_DIRECTORY. Потом
// канал класса c56f на COPY2, BIND, SCHEDULE и звонок в дверь. Смещения полей не
// считались руками: заголовки nouveau r570 собраны на хосте, offsetof сверен с тестом.
#pragma once
#include "../types.h"

namespace yvak::nvidia {
inline void chanPut32(yvak::u8* p, yvak::u32 v) { for (int i = 0; i < 4; ++i) p[i] = (yvak::u8)(v >> (i * 8)); }
inline void chanPut64(yvak::u8* p, yvak::u64 v) { for (int i = 0; i < 8; ++i) p[i] = (yvak::u8)(v >> (i * 8)); }

// Классы и команды RM.
constexpr yvak::u32 CLASS_VASPACE = 0x90f1, CLASS_CHANNEL = 0xc56f, CLASS_COPY = 0xc7b5;
constexpr yvak::u32 CTRL_SET_PAGE_DIRECTORY = 0x801813, CTRL_UNSET_PAGE_DIRECTORY = 0x801814;
constexpr yvak::u32 CTRL_CE_METHOD_BUFFER_SIZE = 0x20802a08;
constexpr yvak::u32 CTRL_CHANNEL_BIND = 0xa06f0104, CTRL_CHANNEL_SCHEDULE = 0xa06f0103;
constexpr yvak::u32 ENGINE_COPY0 = 0x9, ENGINE_COPY2 = 0xb;

// Индексы в engineData таблицы движков (ENGINE_INFO_TYPE_*).
constexpr int ENGINE_DATA_RM_TYPE = 2, ENGINE_DATA_RUNLIST = 3;

// Размеры параметров, проверены компиляцией заголовков nouveau.
constexpr yvak::u32 VASPACE_PARAMS_SIZE = 48, SET_PD_PARAMS_SIZE = 32, CHANNEL_PARAMS_SIZE = 368;
constexpr yvak::u32 BIND_PARAMS_SIZE = 4, SCHEDULE_PARAMS_SIZE = 2;

// Таблицы gp100 для страниц по 4 КБ: PD3 (2 бита), PD2, PD1 (по 9), PD0 (8 бит, запись
// 16 байт: большая таблица и малая), PT (9 бит). Всего 49 бит адреса.
constexpr yvak::u32 PT_PAGE = 0x1000;
constexpr int PD3_ENTRIES = 4;
constexpr yvak::u64 VA_LIMIT = 1ull << 49;

// Куда смотрит запись: видеопамять или системная.
enum class Aperture { Vram, Sys };

inline yvak::u64 gpuPte(yvak::u64 phys, Aperture a) {
    yvak::u64 v = (phys >> 4) | 1;                 // VALID
    if (a == Aperture::Sys) v |= 2ull << 1 | 1ull << 3;   // SYS_COH и VOL: процессор видит запись сразу
    return v;
}

inline yvak::u64 gpuPde(yvak::u64 phys, Aperture a) {
    yvak::u64 v = phys >> 4;
    v |= a == Aperture::Vram ? 1ull << 1 : (2ull << 1 | 1ull << 3);
    return v;
}

struct VaIndex { yvak::u32 pd3, pd2, pd1, pd0, pt; };

inline VaIndex vaIndex(yvak::u64 va) {
    return { (yvak::u32)(va >> 47) & 3, (yvak::u32)(va >> 38) & 511, (yvak::u32)(va >> 29) & 511,
             (yvak::u32)(va >> 21) & 255, (yvak::u32)(va >> 12) & 511 };
}

// Пять страниц таблиц подряд в видеопамяти: PD3, PD2, PD1, PD0, PT. Окно адресов одно,
// 2 МБ, под одной таблицей PT. pages[i] - что положить в i-ю страницу окна.
struct ChanTables {
    yvak::u8 pd3[PT_PAGE], pd2[PT_PAGE], pd1[PT_PAGE], pd0[PT_PAGE], pt[PT_PAGE];
};

struct ChanPage { yvak::u64 phys; Aperture aper; };

// base - адрес PD3 в видеопамяти, остальные идут за ним по 4 КБ. va выровнен на 2 МБ.
inline bool buildTables(ChanTables& t, yvak::u64 base, yvak::u64 va, const ChanPage* pages, int count) {
    if (va & 0x1FFFFF || count < 0 || count > 512) return false;
    for (yvak::u32 i = 0; i < PT_PAGE; ++i) t.pd3[i] = t.pd2[i] = t.pd1[i] = t.pd0[i] = t.pt[i] = 0;
    VaIndex x = vaIndex(va);
    chanPut64(t.pd3 + x.pd3 * 8, gpuPde(base + 1 * PT_PAGE, Aperture::Vram));
    chanPut64(t.pd2 + x.pd2 * 8, gpuPde(base + 2 * PT_PAGE, Aperture::Vram));
    chanPut64(t.pd1 + x.pd1 * 8, gpuPde(base + 3 * PT_PAGE, Aperture::Vram));
    // Большой таблицы нет, первые 8 байт пустые; малая во вторых.
    chanPut64(t.pd0 + x.pd0 * 16 + 8, gpuPde(base + 4 * PT_PAGE, Aperture::Vram));
    for (int i = 0; i < count; ++i) chanPut64(t.pt + i * 8, gpuPte(pages[i].phys, pages[i].aper));
    return true;
}

// Блок экземпляра канала: корень таблиц и предел адресов (gp100 + gv100 у nouveau).
// RM сверху допишет RAMFC в первые 0x200 байт, сюда не лезу.
inline void instJoin(yvak::u8* inst, yvak::u64 pd3) {
    yvak::u64 base = 1ull << 10 | 1ull << 11 | pd3;   // VER2, большие страницы 64 КБ, видеопамять
    chanPut64(inst + 0x200, base);
    chanPut64(inst + 0x208, VA_LIMIT - 1);
    chanPut32(inst + 0x21c, 0);
    for (int i = 0; i < 64; ++i) {
        yvak::u32 lo = i ? 1 : (yvak::u32)base, hi = i ? 1 : (yvak::u32)(base >> 32);
        chanPut32(inst + 0x2a0 + i * 0x10, lo);
        chanPut32(inst + 0x2a4 + i * 0x10, hi);
        chanPut32(inst + 0x2a8 + i * 0x10, 0);
    }
    chanPut32(inst + 0x298, 1);
    chanPut32(inst + 0x29c, 0);
}

inline void buildVaspaceParams(yvak::u8* out) {
    for (yvak::u32 i = 0; i < VASPACE_PARAMS_SIZE; ++i) out[i] = 0;
    chanPut32(out + 4, 1u << 3);          // IS_EXTERNALLY_OWNED, index 0 = новое пространство
}

inline void buildSetPageDirectory(yvak::u8* out, yvak::u64 pd3, yvak::u32 hVaspace) {
    for (yvak::u32 i = 0; i < SET_PD_PARAMS_SIZE; ++i) out[i] = 0;
    chanPut64(out, pd3);
    chanPut32(out + 8, PD3_ENTRIES);
    chanPut32(out + 12, 0);               // APERTURE_VIDMEM
    chanPut32(out + 16, hVaspace);
}

struct ChanSetup {
    yvak::u64 gpfifoVa = 0;
    yvak::u32 gpfifoEntries = 0;
    yvak::u32 chid = 0;
    yvak::u32 hVaspace = 0;
    yvak::u32 engineType = ENGINE_COPY2;
    yvak::u64 inst = 0, userd = 0;        // видеопамять
    yvak::u64 mthdbuf = 0;                // системная
    yvak::u32 mthdbufSize = 0;
};

constexpr yvak::u32 CHID_PER_USERD = 8;

inline yvak::u32 channelFlags(yvak::u32 chid) {
    yvak::u32 f = 0;
    f |= 1u << 5;                                  // PRIVILEGED_CHANNEL
    f |= (chid % CHID_PER_USERD) << 8;             // USERD_INDEX_VALUE
    f |= (chid / CHID_PER_USERD & 0x1FF) << 12;    // USERD_INDEX_PAGE_VALUE
    f |= 1u << 21;                                 // USERD_INDEX_PAGE_FIXED
    return f;
}

inline void putMemDesc(yvak::u8* p, yvak::u64 base, yvak::u64 size, yvak::u32 space, yvak::u32 cache) {
    chanPut64(p, base);
    chanPut64(p + 8, size);
    chanPut32(p + 16, space);
    chanPut32(p + 20, cache);
}

constexpr yvak::u32 MEM_SYS = 1, MEM_VRAM = 2;
constexpr yvak::u32 INST_SIZE = 0x1000, USERD_SIZE = 0x200, RAMFC_SIZE = 0x200;

inline void buildChannelParams(yvak::u8* out, const ChanSetup& s) {
    for (yvak::u32 i = 0; i < CHANNEL_PARAMS_SIZE; ++i) out[i] = 0;
    chanPut64(out + 8, s.gpfifoVa);
    chanPut32(out + 16, s.gpfifoEntries);
    chanPut32(out + 20, channelFlags(s.chid));
    chanPut32(out + 28, s.hVaspace);
    chanPut32(out + 128, s.engineType);
    putMemDesc(out + 144, s.inst, INST_SIZE, MEM_VRAM, 1);
    putMemDesc(out + 168, s.userd, USERD_SIZE, MEM_VRAM, 1);
    putMemDesc(out + 192, s.inst, RAMFC_SIZE, MEM_VRAM, 1);
    putMemDesc(out + 216, s.mthdbuf, s.mthdbufSize, MEM_SYS, 0);
    chanPut32(out + 244, 1 | 1u << 2 | 1u << 4);       // ADMIN, без уведомлений об ошибках и ECC
}

// Запись GPFIFO: адрес куска команд и его длина в словах.
inline void gpEntry(yvak::u8* out, yvak::u64 va, yvak::u32 bytes) {
    chanPut32(out, (yvak::u32)va);
    chanPut32(out + 4, (yvak::u32)(va >> 32) | (bytes / 4) << 10);
}

// Заголовок метода с автоувеличением адреса (SEC_OP INC_METHOD).
inline yvak::u32 methodHeader(yvak::u32 method, yvak::u32 count, yvak::u32 subc = 0) {
    return 1u << 29 | (count & 0x1FFF) << 16 | (subc & 7) << 13 | (method >> 2 & 0xFFF);
}

constexpr yvak::u32 SEM_ADDR_LO = 0x5c, SEM_EXECUTE = 0x6c;
constexpr int SEM_RELEASE_WORDS = 6;

// Хост пишет payload по адресу va: так видно, что канал дошёл до этого места. С wfi
// хост сперва ждёт, пока движок (копировщик) доделает всё, что ему дали раньше.
inline int pushSemRelease(yvak::u32* out, yvak::u64 va, yvak::u32 payload, bool wfi = false) {
    out[0] = methodHeader(SEM_ADDR_LO, 3);
    out[1] = (yvak::u32)va;
    out[2] = (yvak::u32)(va >> 32) & 0xFF;
    out[3] = payload;
    out[4] = methodHeader(SEM_EXECUTE, 1);
    out[5] = 1 | (wfi ? 1u << 20 : 0);              // RELEASE, 32 бита, без метки времени
    return SEM_RELEASE_WORDS;
}

// Копировщик c7b5 (методы как у a0b5 в nouveau). Живёт на подканале 4, адреса беру
// физические: видеопамять по смещению, системную по физическому адресу. Таблицы страниц
// под кадры тогда не нужны вовсе.
constexpr yvak::u32 CE_SUBC = 4;
constexpr yvak::u32 CE_SET_SRC_PHYS = 0x260, CE_LAUNCH = 0x300, CE_OFFSET_IN = 0x400, CE_OFFSET_OUT = 0x408;
constexpr yvak::u32 CE_REMAP_CONST_A = 0x700;
constexpr yvak::u32 CE_PHYS_VRAM = 0, CE_PHYS_SYS = 1;
constexpr yvak::u32 CE_LAUNCH_BASE = 2 | 1u << 2 | 1u << 7 | 1u << 8;   // без конвейера, сброс, построчная раскладка
constexpr yvak::u32 CE_LAUNCH_MULTI = 1u << 9;
constexpr yvak::u32 CE_LAUNCH_REMAP = 1u << 10, CE_LAUNCH_SRC_PHYS = 1u << 12, CE_LAUNCH_DST_PHYS = 1u << 13;
constexpr int CE_OBJECT_WORDS = 2, CE_COPY_WORDS = 14, CE_FILL_WORDS = 15;
constexpr yvak::u32 CE_PARAMS_SIZE = 8;

inline void buildCopyParams(yvak::u8* out, yvak::u32 engine) {
    chanPut32(out, 1);
    chanPut32(out + 4, engine);
}

inline int ceSetObject(yvak::u32* out) {
    out[0] = methodHeader(0, 1, CE_SUBC);
    out[1] = CLASS_COPY;
    return CE_OBJECT_WORDS;
}

// virt: addr - адрес в окне карты (через мои таблицы страниц), иначе физический.
struct CeSurface { yvak::u64 addr; bool sys; yvak::u32 pitch; bool virt = false; };

// Одна строка идёт без MULTI_LINE, как заливка у nouveau.
inline yvak::u32 ceLaunch(const CeSurface* src, const CeSurface& dst, yvak::u32 rows, bool remap) {
    yvak::u32 v = CE_LAUNCH_BASE | (rows > 1 ? CE_LAUNCH_MULTI : 0) | (remap ? CE_LAUNCH_REMAP : 0);
    if (src && !src->virt) v |= CE_LAUNCH_SRC_PHYS;
    if (!dst.virt) v |= CE_LAUNCH_DST_PHYS;
    return v;
}

// Прямоугольник rowBytes на rows строк из src в dst.
inline int ceCopy(yvak::u32* out, const CeSurface& src, const CeSurface& dst, yvak::u32 rowBytes, yvak::u32 rows) {
    out[0] = methodHeader(CE_SET_SRC_PHYS, 2, CE_SUBC);
    out[1] = src.sys ? CE_PHYS_SYS : CE_PHYS_VRAM;
    out[2] = dst.sys ? CE_PHYS_SYS : CE_PHYS_VRAM;
    out[3] = methodHeader(CE_OFFSET_IN, 8, CE_SUBC);
    out[4] = (yvak::u32)(src.addr >> 32) & 0xFF;
    out[5] = (yvak::u32)src.addr;
    out[6] = (yvak::u32)(dst.addr >> 32) & 0xFF;
    out[7] = (yvak::u32)dst.addr;
    out[8] = src.pitch;
    out[9] = dst.pitch;
    out[10] = rowBytes;
    out[11] = rows;
    out[12] = methodHeader(CE_LAUNCH, 1, CE_SUBC);
    out[13] = ceLaunch(&src, dst, rows, false);
    return CE_COPY_WORDS;
}

// Заливка width точек по 4 байта на rows строк одним цветом.
inline int ceFill(yvak::u32* out, const CeSurface& dst, yvak::u32 width, yvak::u32 rows, yvak::u32 color) {
    out[0] = methodHeader(CE_SET_SRC_PHYS + 4, 1, CE_SUBC);
    out[1] = dst.sys ? CE_PHYS_SYS : CE_PHYS_VRAM;
    out[2] = methodHeader(CE_REMAP_CONST_A, 3, CE_SUBC);
    out[3] = color;
    out[4] = 0;
    out[5] = 4 | 3u << 16;                          // DST_X = CONST_A, компонент 4 байта, один компонент
    out[6] = methodHeader(CE_OFFSET_OUT, 6, CE_SUBC);
    out[7] = (yvak::u32)(dst.addr >> 32) & 0xFF;
    out[8] = (yvak::u32)dst.addr;
    out[9] = dst.pitch;                             // PITCH_IN: источника нет, но в многострочном режиме
                                                    // нулевой шаг копировщик считает ошибкой (Xid 0x29 на 4060)
    out[10] = dst.pitch;
    out[11] = width;                                // с подменой длина в точках, а не в байтах
    out[12] = rows;
    out[13] = methodHeader(CE_LAUNCH, 1, CE_SUBC);
    out[14] = ceLaunch(nullptr, dst, rows, true);
    return CE_FILL_WORDS;
}

// Звонок: номер runlist'а и канала в регистр usermode.
constexpr yvak::u32 DOORBELL_REG = 0xbb0090;
inline yvak::u32 doorbellToken(yvak::u32 runlist, yvak::u32 chid) { return runlist << 16 | chid; }

// USERD: где хост читает GP_GET и куда я пишу GP_PUT.
constexpr yvak::u32 USERD_GP_GET = 0x88, USERD_GP_PUT = 0x8c;
}

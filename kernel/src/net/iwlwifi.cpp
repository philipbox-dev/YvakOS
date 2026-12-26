// ЫвакОС - Intel Wireless 7260 / 3160: стадия 1 (питание, прошивка, ALIVE).

#include "iwlwifi.hpp"
#include "../drivers/pci.hpp"
#include "../drivers/hwinfo.hpp"
#include "../mem/vmm.hpp"
#include "../mem/pmm.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_iwl7260_start[];
extern "C" const yvak::u8 yvak_iwl7260_end[];
extern "C" const yvak::u8 yvak_iwl3160_start[];
extern "C" const yvak::u8 yvak_iwl3160_end[];

namespace yvak::net::iwl {
namespace {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;

constexpr u32 CSR_HW_IF_CONFIG_REG = 0x000, CSR_INT_COALESCING = 0x004, CSR_INT = 0x008, CSR_INT_MASK = 0x00C,
              CSR_FH_INT_STATUS = 0x010, CSR_RESET = 0x020, CSR_GP_CNTRL = 0x024, CSR_HW_REV = 0x028,
              CSR_GIO_REG = 0x03C, CSR_UCODE_DRV_GP1_CLR = 0x05C, CSR_MBOX_SET_REG = 0x088,
              CSR_MAC_SHADOW_REG_CTRL = 0x0A8, CSR_GIO_CHICKEN_BITS = 0x100, CSR_DBG_HPET_MEM_REG = 0x240,
              CSR_DBG_LINK_PWR_MGMT_REG = 0x250;
constexpr u32 HW_IF_NIC_READY = 0x00400000, HW_IF_PREPARE = 0x08000000, HW_IF_HAP_WAKE_L1A = 0x00080000;
constexpr u32 GP_MAC_CLOCK_READY = 0x1, GP_INIT_DONE = 0x4, GP_MAC_ACCESS_REQ = 0x8, GP_GOING_TO_SLEEP = 0x10,
              GP_HW_RF_KILL_SW = 0x08000000;
constexpr u32 RESET_SW = 0x80, RESET_LINK_PWR_MGMT_DISABLED = 0x80000000;
constexpr u32 INT_FH_RX = 1u << 31, INT_HW_ERR = 1u << 29, INT_FH_TX = 1u << 27, INT_SW_ERR = 1u << 25,
              INT_RF_KILL = 1u << 7, INT_SW_RX = 1u << 3, INT_ALIVE = 1u << 0;
constexpr u32 CHICKEN_L1A_NO_L0S_RX = 0x00800000, CHICKEN_DIS_L0S_EXIT_TIMER = 0x20000000;
constexpr u32 UCODE_SW_BIT_RFKILL = 0x2, UCODE_DRV_GP1_BIT_CMD_BLOCKED = 0x4;

constexpr u32 HBUS_TARG_PRPH_WADDR = 0x444, HBUS_TARG_PRPH_RADDR = 0x448, HBUS_TARG_PRPH_WDAT = 0x44C,
              HBUS_TARG_PRPH_RDAT = 0x450;

constexpr u32 APMG_CLK_EN_REG = 0x3004, APMG_PS_CTRL_REG = 0x300C, APMG_PCIDEV_STT_REG = 0x3010,
              APMG_RTC_INT_STT_REG = 0x301C, OSC_CLK = 0xA04068, LMPM_CHICK = 0xA01FF8;
constexpr u32 APMG_CLK_VAL_DMA_CLK_RQT = 0x200, APMG_PCIDEV_STT_VAL_L1_ACT_DIS = 0x800,
              APMG_RTC_INT_STT_RFKILL = 0x10000000, APMG_PS_CTRL_MSK_PWR_SRC = 0x03000000, OSC_CLK_FORCE_CONTROL = 0x8;

constexpr u32 FH_SRVC_CHNL = 9;
constexpr u32 FH_TFDIB_CTRL0(u32 c) { return 0x1900 + 8 * c; }
constexpr u32 FH_TFDIB_CTRL1(u32 c) { return 0x1904 + 8 * c; }
constexpr u32 FH_TCSR_CONFIG(u32 c) { return 0x1D00 + 0x20 * c; }
constexpr u32 FH_TCSR_BUF_STS(u32 c) { return 0x1D08 + 0x20 * c; }
constexpr u32 FH_SRVC_SRAM_ADDR(u32 c) { return 0x19C8 + (c - 9) * 4; }
constexpr u32 FH_TSSR_TX_STATUS = 0x1EB0;
constexpr u32 FH_RSCSR_STTS_WPTR = 0x1BC0, FH_RSCSR_RBDCB_BASE = 0x1BC4, FH_RSCSR_RBDCB_WPTR = 0x1BC8, FH_RSCSR_RDPTR = 0x1BCC;
constexpr u32 FH_RCSR_CONFIG = 0x1C00, FH_RCSR_RBDCB_WPTR = 0x1C08, FH_RCSR_FLUSH_RB_REQ = 0x1C10, FH_RSSR_RX_STATUS = 0x1C44;
constexpr u32 TX_CFG_DMA_ENABLE = 0x80000000, TX_CFG_HOST_ENDTFD = 0x00100000;
constexpr u32 RX_CFG_ENABLE = 0x80000000, RX_CFG_IGNORE_RXF_EMPTY = 0x4, RX_CFG_IRQ_HOST = 0x1000;
constexpr u32 FH_MEM_TB_MAX_LENGTH = 0x20000;

constexpr u32 TLV_MAGIC = 0x0A4C5749;
constexpr u32 TLV_SEC_RT = 19, TLV_SEC_INIT = 20, TLV_SEC_WOWLAN = 21, TLV_DEF_CALIB = 22, TLV_PHY_SKU = 23,
              TLV_API = 29, TLV_CAPA = 30, TLV_N_SCAN_CH = 31, TLV_FW_VERSION = 36;
constexpr u32 SEP_CPU1_CPU2 = 0xFFFFCCCC, SEP_PAGING = 0xAAAABBBB;

struct Section { u32 offset; const u8* data; u32 len; };
struct Image { Section sec[16]; int n = 0; };

struct Fw {
    const u8* data = nullptr; u64 size = 0;
    char human[65] = {};
    u32 ver = 0, build = 0;
    Image init, rt;
    u32 phySku = 0;
    bool ok = false;
};

struct Card {
    bool found = false;
    pci::Device dev;
    char name[48] = {};
    volatile u8* mmio = nullptr;
    u32 hwRev = 0;
    Fw fw;

    u64 rbdPhys = 0; u32* rbd = nullptr;
    u64 sttsPhys = 0; volatile u16* stts = nullptr;
    static constexpr int RX_BUFS = 32;
    u64 rbPhys[RX_BUFS] = {}; u8* rb[RX_BUFS] = {};
    u32 rxRead = 0;

    u64 chunkPhys = 0; u8* chunk = nullptr;
    char state[96] = "не запускалась";
    bool alive = false;
    u32 aliveStatus = 0;
    u8 aliveData[96]; int aliveLen = 0;
    u32 lastInt = 0;
};
Card g;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void setState(const char* s) { scopy(g.state, s, sizeof(g.state)); klog::f("wifi: %s\n", s); }

u32 rd(u32 r) { return *reinterpret_cast<volatile u32*>(g.mmio + r); }
void wr(u32 r, u32 v) { *reinterpret_cast<volatile u32*>(g.mmio + r) = v; }
void wr8(u32 r, u8 v) { *reinterpret_cast<volatile u8*>(g.mmio + r) = v; }
void setBit(u32 r, u32 m) { wr(r, rd(r) | m); }
void clrBit(u32 r, u32 m) { wr(r, rd(r) & ~m); }

inline u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
void udelay(u32 us) {
    u64 hz = hw::cpu().tscHz ? hw::cpu().tscHz : 2000000000ull;
    u64 end = rdtsc() + hz / 1000000 * us;
    while (rdtsc() < end) asm volatile("pause");
}

bool poll(u32 reg, u32 val, u32 mask, u32 us) {
    for (u32 t = 0; t < us; t += 10) {
        if ((rd(reg) & mask) == (val & mask)) return true;
        udelay(10);
    }
    return (rd(reg) & mask) == (val & mask);
}

bool grabNic() {
    setBit(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);

    if (poll(CSR_GP_CNTRL, GP_MAC_CLOCK_READY, GP_MAC_CLOCK_READY | GP_GOING_TO_SLEEP, 15000)) return true;
    klog::f("wifi: нет доступа к карте (GP_CNTRL=%08x)\n", rd(CSR_GP_CNTRL));
    return false;
}
void releaseNic() { clrBit(CSR_GP_CNTRL, GP_MAC_ACCESS_REQ); }

u32 prphRead(u32 a) { wr(HBUS_TARG_PRPH_RADDR, (a & 0x000FFFFF) | (3u << 24)); return rd(HBUS_TARG_PRPH_RDAT); }
void prphWrite(u32 a, u32 v) { wr(HBUS_TARG_PRPH_WADDR, (a & 0x000FFFFF) | (3u << 24)); wr(HBUS_TARG_PRPH_WDAT, v); }
void prphSet(u32 a, u32 m) { prphWrite(a, prphRead(a) | m); }
void prphClr(u32 a, u32 m) { prphWrite(a, prphRead(a) & ~m); }

u32 le32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

bool parseFw(Fw& f) {
    const u8* d = f.data;
    if (f.size < 88 || le32(d) != 0 || le32(d + 4) != TLV_MAGIC) { klog::f("wifi: прошивка не в формате TLV\n"); return false; }
    memcpy(f.human, d + 8, 64);
    f.human[64] = 0;
    f.ver = le32(d + 72); f.build = le32(d + 76);
    u64 p = 88;
    while (p + 8 <= f.size) {
        u32 type = le32(d + p), len = le32(d + p + 4);
        const u8* v = d + p + 8;
        if (p + 8 + len > f.size) { klog::f("wifi: TLV %u выходит за файл\n", type); return false; }
        Image* img = type == TLV_SEC_INIT ? &f.init : type == TLV_SEC_RT ? &f.rt : nullptr;
        if (img && len >= 4 && img->n < 16) {
            Section& s = img->sec[img->n++];
            s.offset = le32(v); s.data = v + 4; s.len = len - 4;
        } else if (type == TLV_PHY_SKU && len >= 4) f.phySku = le32(v);
        p += 8 + ((len + 3) & ~3u);
    }
    f.ok = f.init.n > 0 && f.rt.n > 0;
    klog::f("wifi: прошивка \"%s\", INIT секций %d, RT секций %d, PHY_SKU %08x\n", f.human, f.init.n, f.rt.n, f.phySku);
    return f.ok;
}

bool setHwReady() {
    setBit(CSR_HW_IF_CONFIG_REG, HW_IF_NIC_READY);
    bool ok = poll(CSR_HW_IF_CONFIG_REG, HW_IF_NIC_READY, HW_IF_NIC_READY, 50);
    if (ok) setBit(CSR_MBOX_SET_REG, 1u << 5);
    return ok;
}

bool prepareCard() {
    if (setHwReady()) return true;
    setBit(CSR_DBG_LINK_PWR_MGMT_REG, RESET_LINK_PWR_MGMT_DISABLED);
    udelay(2000);
    for (int it = 0; it < 10; ++it) {
        setBit(CSR_HW_IF_CONFIG_REG, HW_IF_PREPARE);
        for (int t = 0; t < 150000; t += 200) {
            if (setHwReady()) return true;
            udelay(200);
        }
        udelay(1000 + it * 200);
    }
    return false;
}

bool apmInit() {
    setBit(CSR_GIO_CHICKEN_BITS, CHICKEN_DIS_L0S_EXIT_TIMER);
    setBit(CSR_GIO_CHICKEN_BITS, CHICKEN_L1A_NO_L0S_RX);
    setBit(CSR_DBG_HPET_MEM_REG, 0xFFFF0000);
    setBit(CSR_HW_IF_CONFIG_REG, HW_IF_HAP_WAKE_L1A);
    setBit(CSR_GIO_REG, 0x2);
    setBit(CSR_GP_CNTRL, GP_INIT_DONE);
    if (!poll(CSR_GP_CNTRL, GP_MAC_CLOCK_READY, GP_MAC_CLOCK_READY, 25000)) {
        klog::f("wifi: часы MAC не встали (GP_CNTRL=%08x)\n", rd(CSR_GP_CNTRL));
        return false;
    }
    if (!grabNic()) return false;

    prphRead(OSC_CLK); prphRead(OSC_CLK);
    prphSet(OSC_CLK, OSC_CLK_FORCE_CONTROL);
    prphRead(OSC_CLK); prphRead(OSC_CLK);
    prphWrite(APMG_CLK_EN_REG, APMG_CLK_VAL_DMA_CLK_RQT);
    udelay(20);
    prphSet(APMG_PCIDEV_STT_REG, APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    prphWrite(APMG_RTC_INT_STT_REG, APMG_RTC_INT_STT_RFKILL);

    prphWrite(APMG_PS_CTRL_REG, prphRead(APMG_PS_CTRL_REG) & ~APMG_PS_CTRL_MSK_PWR_SRC);
    releaseNic();
    return true;
}

bool allocDma() {
    if (g.rbd) return true;
    g.rbdPhys = pmm::allocContiguous(1);
    g.sttsPhys = pmm::allocContiguous(1);
    g.chunkPhys = pmm::allocContiguous(FH_MEM_TB_MAX_LENGTH / 4096);
    if (!g.rbdPhys || !g.sttsPhys || !g.chunkPhys) return false;
    g.rbd = static_cast<u32*>(pmm::phys2virt(g.rbdPhys));
    g.stts = static_cast<volatile u16*>(pmm::phys2virt(g.sttsPhys));
    g.chunk = static_cast<u8*>(pmm::phys2virt(g.chunkPhys));
    for (int i = 0; i < Card::RX_BUFS; ++i) {
        g.rbPhys[i] = pmm::allocContiguous(1);
        if (!g.rbPhys[i]) return false;
        g.rb[i] = static_cast<u8*>(pmm::phys2virt(g.rbPhys[i]));
    }

    if ((g.chunkPhys >> 36) || (g.rbdPhys >> 36)) { klog::f("wifi: DMA-память выше 64 ГиБ\n"); return false; }
    return true;
}

void rxInit() {
    memset(g.rbd, 0, 4096);
    memset((void*)g.stts, 0, 16);
    for (int i = 0; i < Card::RX_BUFS; ++i) { memset(g.rb[i], 0, 4096); g.rbd[i] = (u32)(g.rbPhys[i] >> 8); }
    g.rxRead = 0;
    if (!grabNic()) return;
    wr(FH_RCSR_CONFIG, 0);
    wr(FH_RCSR_RBDCB_WPTR, 0);
    wr(FH_RCSR_FLUSH_RB_REQ, 0);
    wr(FH_RSCSR_RDPTR, 0);
    wr(FH_RSCSR_RBDCB_WPTR, 0);
    wr(FH_RSCSR_RBDCB_BASE, (u32)(g.rbdPhys >> 8));
    wr(FH_RSCSR_STTS_WPTR, (u32)(g.sttsPhys >> 4));

    wr(FH_RCSR_CONFIG, RX_CFG_ENABLE | RX_CFG_IGNORE_RXF_EMPTY | RX_CFG_IRQ_HOST | (0x11u << 4) | (8u << 20));
    releaseNic();
    wr8(CSR_INT_COALESCING, 0x40);
    setBit(CSR_INT_COALESCING, 1u << 31);

    wr(FH_RSCSR_RBDCB_WPTR, (u32)Card::RX_BUFS & ~7u);
}

bool loadChunk(u32 dst, const u8* src, u32 len) {
    memcpy(g.chunk, src, len);
    asm volatile("mfence" ::: "memory");
    wr(CSR_INT, INT_FH_TX);
    wr(CSR_FH_INT_STATUS, 0x3);
    if (!grabNic()) return false;
    wr(FH_TCSR_CONFIG(FH_SRVC_CHNL), 0);
    wr(FH_SRVC_SRAM_ADDR(FH_SRVC_CHNL), dst);
    wr(FH_TFDIB_CTRL0(FH_SRVC_CHNL), (u32)(g.chunkPhys & 0xFFFFFFFF));
    wr(FH_TFDIB_CTRL1(FH_SRVC_CHNL), ((u32)((g.chunkPhys >> 32) & 0xF) << 28) | len);
    wr(FH_TCSR_BUF_STS(FH_SRVC_CHNL), (1u << 20) | (1u << 12) | 0x3);
    wr(FH_TCSR_CONFIG(FH_SRVC_CHNL), TX_CFG_DMA_ENABLE | TX_CFG_HOST_ENDTFD);
    releaseNic();

    for (int t = 0; t < 500000; t += 20) {
        u32 i = rd(CSR_INT);
        if (i & INT_FH_TX) { wr(CSR_INT, INT_FH_TX); wr(CSR_FH_INT_STATUS, 0x3); return true; }
        if (i & (INT_HW_ERR | INT_SW_ERR)) { klog::f("wifi: ошибка DMA прошивки, CSR_INT=%08x\n", i); return false; }
        udelay(20);
    }
    klog::f("wifi: кусок прошивки не ушёл: CSR_INT=%08x FH_INT=%08x TSSR=%08x\n", rd(CSR_INT), rd(CSR_FH_INT_STATUS), rd(FH_TSSR_TX_STATUS));
    return false;
}

bool loadImage(const Image& img) {
    for (int i = 0; i < img.n; ++i) {
        const Section& s = img.sec[i];
        if (s.offset == SEP_CPU1_CPU2 || s.offset == SEP_PAGING) break;
        for (u32 off = 0; off < s.len; off += FH_MEM_TB_MAX_LENGTH) {
            u32 n = s.len - off < FH_MEM_TB_MAX_LENGTH ? s.len - off : FH_MEM_TB_MAX_LENGTH;
            u32 dst = s.offset + off;
            bool ext = dst >= 0x40000 && dst <= 0x57FFF;
            if (ext && grabNic()) { prphSet(LMPM_CHICK, 1); releaseNic(); }
            bool ok = loadChunk(dst, s.data + off, n);
            if (ext && grabNic()) { prphClr(LMPM_CHICK, 1); releaseNic(); }
            if (!ok) { klog::f("wifi: секция %d (адрес %x, %u байт) не загрузилась\n", i, s.offset, s.len); return false; }
        }
        klog::f("wifi: секция %d -> %x, %u байт\n", i, s.offset, s.len);
    }
    return true;
}

void rxPoll() {
    u32 hwIdx = g.stts[0] & 0x0FFF;
    while (g.rxRead != (hwIdx & 255)) {
        u32 i = g.rxRead % Card::RX_BUFS;
        u8* b = g.rb[i];
        u32 off = 0;
        while (off + 8 < 4096) {
            u32 lnf = le32(b + off);
            if (!lnf || lnf == 0x55550000u) break;
            u32 len = lnf & 0x3FFF;
            u8 cmd = b[off + 4], grp = b[off + 5];
            u16 seq = (u16)(b[off + 6] | (b[off + 7] << 8));
            klog::f("wifi: принят пакет: команда %02x группа %02x seq %04x, %u байт\n", cmd, grp, seq, len);
            if (cmd == 0x01) {
                g.alive = true;
                g.aliveStatus = (u32)(b[off + 8] | (b[off + 9] << 8));
                g.aliveLen = (int)(len > 4 + sizeof(g.aliveData) ? sizeof(g.aliveData) : (len > 4 ? len - 4 : 0));
                memcpy(g.aliveData, b + off + 8, (usize)g.aliveLen);
                klog::hexdump("wifi: ALIVE", b + off + 8, g.aliveLen);
            }
            if (!len) break;
            off += (len + 4 + 63) & ~63u;
        }
        memset(b, 0, 64);
        g.rxRead = (g.rxRead + 1) & 255;

        g.rbd[(g.rxRead + Card::RX_BUFS - 1) & 255] = (u32)(g.rbPhys[(g.rxRead + Card::RX_BUFS - 1) % Card::RX_BUFS] >> 8);
        wr(FH_RSCSR_RBDCB_WPTR, ((g.rxRead + Card::RX_BUFS) & 255) & ~7u);
    }
}
}

bool probe() {
    static const u16 IDS[] = { 0x08B1, 0x08B2, 0x08B3, 0x08B4, 0x095A, 0x095B };
    pci::Device devs[8];
    int n = pci::findAll(0x02, 0x80, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i) {
        if (devs[i].vendor != 0x8086) continue;
        for (u16 id : IDS) if (devs[i].device == id) {
            g.found = true;
            g.dev = devs[i];
            bool is3160 = id == 0x08B3 || id == 0x08B4;
            bool is7265 = id == 0x095A || id == 0x095B;
            scopy(g.name, is3160 ? "Intel Wireless 3160" : is7265 ? "Intel Wireless 7265" : "Intel Wireless 7260", sizeof(g.name));
            klog::f("wifi: найдена %s (8086:%04x) на %d:%d.%d\n", g.name, id, devs[i].bus, devs[i].slot, devs[i].func);
            if (is7265) setState("7265 пока не поддержан (нужна прошивка iwlwifi-7265D)");
            else setState("найдена; команда 'wifi start' включит её");
            return true;
        }
        klog::f("wifi: сетевое устройство Intel 8086:%04x - не из семейства 7260\n", devs[i].device);
    }
    return false;
}

bool present() { return g.found; }
const char* name() { return g.found ? g.name : "нет"; }
const char* status() { return g.state; }

bool start() {
    if (!g.found) { setState("карты нет"); return false; }
    if (!g.mmio) {
        u64 bar = pci::bar(g.dev, 0);
        if (!bar) { setState("нет BAR0"); return false; }
        pci::enableBusMaster(g.dev);

        u32 cmd = pci::read32(g.dev.bus, g.dev.slot, g.dev.func, 0x04);
        pci::write32(g.dev.bus, g.dev.slot, g.dev.func, 0x04, cmd | (1u << 10));
        u32 r40 = pci::read32(g.dev.bus, g.dev.slot, g.dev.func, 0x40);
        pci::write32(g.dev.bus, g.dev.slot, g.dev.func, 0x40, r40 & ~0xFF00u);
        g.mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, 0x2000));
        if (!g.mmio) { setState("не отобразилась память карты"); return false; }
        klog::f("wifi: BAR0 %p\n", (void*)bar);
    }
    if (!g.fw.data) {
        bool is3160 = g.dev.device == 0x08B3 || g.dev.device == 0x08B4;
        g.fw.data = is3160 ? yvak_iwl3160_start : yvak_iwl7260_start;
        g.fw.size = (u64)((is3160 ? yvak_iwl3160_end : yvak_iwl7260_end) - g.fw.data);
        if (!parseFw(g.fw)) { setState("прошивка не разобралась"); return false; }
    }
    if (!allocDma()) { setState("нет памяти под DMA"); return false; }
    g.alive = false;
    wr(CSR_INT_MASK, 0);
    wr(CSR_INT, 0xFFFFFFFF);
    g.hwRev = rd(CSR_HW_REV);
    klog::f("wifi: HW_REV %08x, GP_CNTRL %08x, HW_IF_CONFIG %08x\n", g.hwRev, rd(CSR_GP_CNTRL), rd(CSR_HW_IF_CONFIG_REG));
    if (g.hwRev == 0xFFFFFFFF) { setState("карта не отвечает (регистры читаются как FFFFFFFF)"); return false; }
    if (!prepareCard()) { setState("карта не готова (её держит ME/AMT?)"); return false; }
    setBit(CSR_RESET, RESET_SW);
    udelay(6000);
    if (!prepareCard()) { setState("после сброса карта не готова"); return false; }
    if (!apmInit()) { setState("не включилось питание (APM)"); return false; }
    if (!(rd(CSR_GP_CNTRL) & GP_HW_RF_KILL_SW)) klog::f("wifi: аппаратный выключатель радио - ВЫКЛ (Fn+F2 / ползунок)\n");
    wr(CSR_UCODE_DRV_GP1_CLR, UCODE_SW_BIT_RFKILL);
    wr(CSR_UCODE_DRV_GP1_CLR, UCODE_DRV_GP1_BIT_CMD_BLOCKED);
    wr(CSR_INT, 0xFFFFFFFF);
    rxInit();
    setBit(CSR_MAC_SHADOW_REG_CTRL, 0x800FFFFF);
    setState("загружаю INIT-прошивку…");
    if (!loadImage(g.fw.init)) { setState("INIT-прошивка не загрузилась (см. dmesg)"); return false; }
    wr(CSR_RESET, 0);
    setState("жду ALIVE…");
    u64 t0 = pit::ticks(), hz = pit::hz() ? pit::hz() : 1000;
    while ((pit::ticks() - t0) * 1000 / hz < 2000) {
        u32 i = rd(CSR_INT);
        if (i) { g.lastInt = i; wr(CSR_INT, i); }
        if (i & (INT_SW_ERR | INT_HW_ERR)) { klog::f("wifi: ошибка прошивки, CSR_INT=%08x\n", i); break; }
        rxPoll();
        if (g.alive) break;
        udelay(500);
    }
    if (!g.alive) {
        klog::f("wifi: ALIVE не пришёл. CSR_INT(последний)=%08x GP_CNTRL=%08x RX_STATUS=%08x stts=%04x\n",
                g.lastInt, rd(CSR_GP_CNTRL), rd(FH_RSSR_RX_STATUS), g.stts[0]);
        setState("прошивка запущена, но ALIVE не пришёл (см. dmesg)");
        return false;
    }
    if (g.aliveStatus == 0xCAFE) setState("INIT-прошивка жива (ALIVE 0xCAFE). Дальше - стадия 2: команды и калибровка");
    else { char b[96]; scopy(b, "ALIVE пришёл, но статус не 0xCAFE", sizeof(b)); setState(b); }
    return g.aliveStatus == 0xCAFE;
}

void stop() {
    if (!g.mmio) return;
    wr(CSR_INT_MASK, 0);
    if (grabNic()) { wr(FH_RCSR_CONFIG, 0); releaseNic(); }
    setBit(CSR_RESET, RESET_SW);
    udelay(6000);
    g.alive = false;
    setState("остановлена");
}

void fwInfo(void (*out)(const char*)) {
    for (int k = 0; k < 2; ++k) {
        static Fw f;
        f = Fw{};
        f.data = k ? yvak_iwl3160_start : yvak_iwl7260_start;
        f.size = (u64)((k ? yvak_iwl3160_end : yvak_iwl7260_end) - f.data);
        bool ok = parseFw(f);
        char b[200];
        scopy(b, k ? "3160: " : "7260: ", sizeof(b));
        int l = (int)strlen(b); scopy(b + l, ok ? f.human : "НЕ РАЗОБРАЛАСЬ", (int)sizeof(b) - l);
        l = (int)strlen(b); scopy(b + l, "\n", (int)sizeof(b) - l);
        out(b);
        u32 total = 0;
        for (int i = 0; i < f.init.n; ++i) total += f.init.sec[i].len;
        char n[64]; int q = 0; u32 v = total; char t[16]; int tl = 0; do { t[tl++] = (char)('0' + v % 10); v /= 10; } while (v);
        scopy(n, "  INIT: ", 64); q = (int)strlen(n); while (tl) n[q++] = t[--tl]; n[q] = 0; scat(n, " байт\n", 64);
        out(n);
    }
}

void info(void (*out)(const char*)) {
    char b[160];
    auto line = [&](const char* a, const char* v) { scopy(b, a, sizeof(b)); int k = (int)strlen(b); scopy(b + k, v, (int)sizeof(b) - k); k = (int)strlen(b); if (k < (int)sizeof(b) - 1) { b[k] = '\n'; b[k + 1] = 0; } out(b); };
    line("Карта:     ", g.found ? g.name : "не найдена (нужна Intel 7260/3160)");
    line("Состояние: ", g.state);
    if (g.fw.ok) line("Прошивка:  ", g.fw.human);
}
}

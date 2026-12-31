// ЫвакОС - драйвер USB Wi-Fi Realtek RTL8192EU (2.4 ГГц, 802.11g, две антенны): TP-Link TL-WN821N
// v5/v6, TL-WN823N v2, D-Link DWA-131 E1 и родня.
//
// Последовательности запуска и калибровок по OpenBSD rtwn(4) и urtwn(4) (Damien Bergamini,
// Stefan Sperling, Nathanial Sloss, Kevin Lo, лицензия ISC). Определения регистров и таблицы
// лежат в kernel/third_party/rtl8192eu без изменений.
//
// Шифрование чипа выключено, CCMP считает Station. Отдаём кадры в одну точку USB, поэтому все
// очереди чипа направлены в старшую.
#include "rtl8192eu.hpp"
#include "internal.hpp"
#include "station.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
namespace {
using int8_t = yvak::i8; using uint8_t = yvak::u8; using uint16_t = yvak::u16; using uint32_t = yvak::u32;
#define __packed __attribute__((packed))
#define IEEE80211_ADDR_LEN 6
#define nitems(a) (sizeof(a) / sizeof((a)[0]))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#include "../../third_party/rtl8192eu/r92creg.h"
#pragma clang diagnostic pop
#undef __packed
}
extern "C" const yvak::u8 yvak_rtl8192eu_fw[], yvak_rtl8192eu_fw_end[];

namespace yvak::net::rtl8192eu {
namespace {
constexpr const char* NAME = "Realtek RTL8192EU";
constexpr int CHAINS = 2, PAGES = 248, HIGH_PAGES = 16, RX_DMA = 0x3fc0;
constexpr int RX_DESC = 24, TX_DESC = 40, FRAME_MAX = 2048, USB_PACKET = 512;
constexpr u8 R92C_REQ_REGS = 5;                                // запрос USB: чтение и запись регистров
constexpr int R92C_TXDESC_SUMSIZE = 32, R92C_TXDESC_SUMOFFSET = 14;
constexpr int GAIN_SCAN = 0x20, GAIN_LINK = 0x32;
constexpr int TOLERANCE = 5, RUNS = 3, BAD = 0xff;
constexpr u64 WARM_MS = 10000, RATE_MS = 500;

// Скорости чипа: 0..3 это 1, 2, 5.5, 11 Мбит/с, 4..11 это 6..54.
constexpr u8 LADDER[] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11 };
constexpr int STEPS = sizeof(LADDER), FIRST_STEP = 4;

usbwifi::Transport io{};
bool found = false, ok = false;
const char* state = "Не подключён";
Station station;
Netif& nif = station.netif();
r92e_rom rom;
u32 channelRf[CHAINS];
bool strongCck = false, associated = false;
int tuned = 1;

struct Packet { int length = 0, dbm = 0; u8 data[FRAME_MAX]; };
constexpr int QUEUE = 32;
Packet queue[QUEUE];
int head = 0, count = 0;
Lock queueLock;

// Подбор скорости по отчётам чипа о доставке.
struct Rates { int step = FIRST_STEP, good = 0, calm = 0, need = 2; volatile u32 sent = 0, retried = 0, lost = 0; u64 at = 0; } rates;
struct Warmth { bool asked = false; int at = 0; u64 when = 0; } warmth;

u16 le16(const u8* p) { return (u16)(p[0] | p[1] << 8); }
u32 le32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
void put32(u8* p, u32 v) { for (int i = 0; i < 4; ++i) p[i] = (u8)(v >> (8 * i)); }
void delay(u32 ms) { const u64 t = nowMs(); while (nowMs() - t < ms) asm volatile("pause"); }

// ---------------- Регистры ----------------
bool region(u16 reg, void* data, int n, bool in) {
    if (ok && !io.control(io.context, in ? 0xc0 : 0x40, R92C_REQ_REGS, reg, 0, data, (u16)n)) ok = false;
    return ok;
}
u8  read1(u16 r) { u8 b = 0xff; return region(r, &b, 1, true) ? b : 0xff; }
u16 read2(u16 r) { u8 b[2]; return region(r, b, 2, true) ? le16(b) : 0xffff; }
u32 read4(u16 r) { u8 b[4]; return region(r, b, 4, true) ? le32(b) : 0xffffffff; }
void write1(u16 r, u8 v) { region(r, &v, 1, false); }
void write2(u16 r, u16 v) { u8 b[2] = { (u8)v, (u8)(v >> 8) }; region(r, b, 2, false); }
void write4(u16 r, u32 v) { u8 b[4]; put32(b, v); region(r, b, 4, false); }
void mask1(u16 r, u8 clear, u8 set) { write1(r, (u8)((read1(r) & ~clear) | set)); }
void mask2(u16 r, u16 clear, u16 set) { write2(r, (u16)((read2(r) & ~clear) | set)); }
void mask4(u16 r, u32 clear, u32 set) { write4(r, (read4(r) & ~clear) | set); }
bool wait4(u16 r, u32 mask, bool set, u32 ms) {
    const u64 t = nowMs();
    do { if (((read4(r) & mask) != 0) == set) return ok; } while (ok && nowMs() - t < ms);
    return false;
}

void rfWrite(int chain, u16 reg, u32 v) {
    mask4(R92C_FPGA0_POWER_SAVE, 0x20000, 0);
    write4(R92C_LSSI_PARAM(chain), SM(R88E_LSSI_PARAM_ADDR, reg) | SM(R92C_LSSI_PARAM_DATA, v));
    mask4(R92C_FPGA0_POWER_SAVE, 0, 0x20000);
}
u32 rfRead(int chain, u8 reg) {
    const u32 first = read4(R92C_HSSI_PARAM2(0)), own = chain ? read4(R92C_HSSI_PARAM2(chain)) : first;
    write4(R92C_HSSI_PARAM2(0), first & ~R92C_HSSI_PARAM2_READ_EDGE); delay(1);
    write4(R92C_HSSI_PARAM2(chain), RW(own, R92C_HSSI_PARAM2_READ_ADDR, reg) | R92C_HSSI_PARAM2_READ_EDGE); delay(1);
    write4(R92C_HSSI_PARAM2(0), first | R92C_HSSI_PARAM2_READ_EDGE); delay(1);
    const u32 v = read4(R92C_HSSI_PARAM1(chain)) & R92C_HSSI_PARAM1_PI ? read4(R92C_HSPI_READBACK(chain)) : read4(R92C_LSSI_READBACK(chain));
    return MS(v, R92C_LSSI_READBACK_DATA);
}

// ---------------- Память карты ----------------
u8 efuse(u16 at) {
    write4(R92C_EFUSE_CTRL, RW(read4(R92C_EFUSE_CTRL), R92C_EFUSE_CTRL_ADDR, at) & ~R92C_EFUSE_CTRL_VALID);
    for (int i = 0; i < 100 && ok; ++i) { const u32 v = read4(R92C_EFUSE_CTRL); if (v & R92C_EFUSE_CTRL_VALID) return (u8)MS(v, R92C_EFUSE_CTRL_DATA); }
    return 0xff;
}
bool readRom() {
    constexpr u16 END = 512;
    u8* out = reinterpret_cast<u8*>(&rom);
    memset(out, 0xff, sizeof rom);
    write1(R92C_EFUSE_ACCESS, R92C_EFUSE_ACCESS_ON);
    mask2(R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_ELDR);
    mask2(R92C_SYS_CLKR, 0, R92C_SYS_CLKR_LOADER_EN | R92C_SYS_CLKR_ANA8M);
    for (u16 at = 0; at < END && ok; ) {
        u8 v = efuse(at++);
        if (v == 0xff) break;
        int block = v >> 4;
        if ((v & 0x1f) == 0x0f) {                                 // длинный заголовок
            const int low = v >> 5;
            v = efuse(at++);
            if ((v & 0x0f) == 0x0f) continue;
            block = (v & 0xf0) >> 1 | low;
        }
        for (int i = 0; i < 4; ++i) {
            if (v & (1 << i)) continue;
            for (int k = 0; k < 2; ++k) { const u32 to = (u32)(block * 8 + i * 2 + k); const u8 b = efuse(at++); if (to < sizeof rom) out[to] = b; }
        }
    }
    write1(R92C_EFUSE_ACCESS, R92C_EFUSE_ACCESS_OFF);
    memcpy(nif.mac, rom.macaddr, 6);
    u8 any = 0; for (u8 b : nif.mac) any |= b;
    return ok && any && !(nif.mac[0] & 1);
}

// ---------------- Запуск ----------------
bool powerOn() {
    if (read4(R92C_SYS_CFG) & R92E_SYS_CFG_SPSLDO_SEL) write1(R92E_LDO_SWR_CTRL, 0xc3);
    else { mask4(R92C_SYS_SWR_CTRL2, 0x00f00000, 0x00500000); write1(R92E_LDO_SWR_CTRL, 0x83); }
    mask1(R92C_AFE_PLL_CTRL, 0x04, 0); mask4(R92C_AFE_XTAL_CTRL_EXT, 0x00000380, 0);     // кварц 40 МГц
    mask1(R92C_AFE_PLL_CTRL, 0x40, 0); mask4(R92C_AFE_XTAL_CTRL_EXT, 0x00200000, 0);
    mask2(R92C_APS_FSMCO, R92C_APS_FSMCO_APDM_HPDN, 0);
    if (!wait4(R92C_APS_FSMCO, R92C_APS_FSMCO_SUS_HOST, true, 200)) return false;
    mask2(R92C_APS_FSMCO, R92C_APS_FSMCO_AFSM_HSUS | R92C_APS_FSMCO_AFSM_PCIE, 0);
    mask4(R92C_APS_FSMCO, 0, R92C_APS_FSMCO_RDY_MACON);
    mask2(R92C_APS_FSMCO, 0, R92C_APS_FSMCO_APFM_ONMAC);
    if (!wait4(R92C_APS_FSMCO, R92C_APS_FSMCO_APFM_ONMAC, false, 200)) return false;
    write2(R92C_CR, 0);
    mask2(R92C_CR, 0, R92C_CR_HCI_TXDMA_EN | R92C_CR_HCI_RXDMA_EN | R92C_CR_TXDMA_EN | R92C_CR_RXDMA_EN |
          R92C_CR_PROTOCOL_EN | R92C_CR_SCHEDULE_EN | R92C_CR_ENSEC | R92C_CR_CALTMR_EN);
    return ok;
}
bool dma() {
    mask4(R92E_AUTO_LLT, 0, R92E_AUTO_LLT_EN);
    if (!wait4(R92E_AUTO_LLT, R92E_AUTO_LLT_EN, false, 100)) return false;
    write1(R92C_RQPN_NPQ, 0);
    write4(R92C_RQPN, SM(R92C_RQPN_PUBQ, PAGES - HIGH_PAGES) | SM(R92C_RQPN_HPQ, HIGH_PAGES) | R92C_RQPN_LD);
    for (const u16 regs[] = { R92C_TXPKTBUF_BCNQ_BDNY, R92C_TXPKTBUF_MGQ_BDNY, R92C_TXPKTBUF_WMAC_LBK_BF_HD, R92C_TRXFF_BNDY, R92C_TDECTRL + 1 }; u16 r : regs) write1(r, PAGES + 1);
    mask2(R92C_TRXDMA_CTRL, R92C_TRXDMA_CTRL_QMAP_M, R92C_TRXDMA_CTRL_QMAP_HQ);
    write2(R92C_TRXFF_BNDY + 2, RX_DMA - 1);
    return ok;
}
void resetCpu() {
    mask1(R92C_RSV_CTRL, R92C_RSV_CTRL_WLOCK_00, 0); mask2(R92C_RSV_CTRL, R88E_RSV_CTRL_MIO_EN, 0);
    mask2(R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_CPUEN, 0);
    mask1(R92C_RSV_CTRL, R92C_RSV_CTRL_WLOCK_00, 0); mask2(R92C_RSV_CTRL, 0, R88E_RSV_CTRL_MIO_EN);
    mask2(R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_CPUEN);
}
bool firmware() {
    const u8* p = yvak_rtl8192eu_fw;
    int left = (int)(yvak_rtl8192eu_fw_end - p);
    if (left <= (int)sizeof(r92c_fw_hdr) || le16(p) >> 4 != 0x92e) return false;
    p += sizeof(r92c_fw_hdr); left -= (int)sizeof(r92c_fw_hdr);
    if (read1(R92C_MCUFWDL) & R92C_MCUFWDL_RAM_DL_SEL) { write1(R92C_MCUFWDL, 0); resetCpu(); }
    mask1(R92C_MCUFWDL, 0, R92C_MCUFWDL_EN);
    mask4(R92C_MCUFWDL, R92C_MCUFWDL_ROM_DLEN, 0);
    mask1(R92C_MCUFWDL, 0, R92C_MCUFWDL_CHKSUM_RPT);
    for (int page = 0; left > 0 && ok; ++page) {
        const u32 v = read4(R92C_MCUFWDL);
        write4(R92C_MCUFWDL, RW(v, R92C_MCUFWDL_PAGE, page));
        int n = left < R92C_FW_PAGE_SIZE ? left : R92C_FW_PAGE_SIZE;
        for (int at = 0; at < n && ok; ) {
            constexpr int BLOCK = 254;
            const int rest = n - at, k = rest > BLOCK ? BLOCK : rest > 4 ? 4 : 1;
            region((u16)(R92C_FW_START_ADDR + at), const_cast<u8*>(p + at), k, false);
            at += k;
        }
        p += n; left -= n;
    }
    if (!wait4(R92C_MCUFWDL, R92C_MCUFWDL_CHKSUM_RPT, true, 200)) return false;
    mask1(R92C_MCUFWDL, R92C_MCUFWDL_EN, 0);
    mask4(R92C_MCUFWDL, R92C_MCUFWDL_WINTINI_RDY, R92C_MCUFWDL_RDY);
    resetCpu();
    return wait4(R92C_MCUFWDL, R92C_MCUFWDL_WINTINI_RDY, true, 1000);
}
void macSetup() {
    write1(R92C_RX_DRVINFO_SZ, 4);
    write4(R88E_HISR, 0xffffffff); write4(R88E_HISRE, 0xffffffff); write4(R88E_HIMR, 0); write4(R88E_HIMRE, 0);
    for (int i = 0; i < 6; ++i) write1((u16)(R92C_MACID + i), nif.mac[i]);
    mask1(R92C_MSR, R92C_MSR_NETTYPE_MASK, R92C_MSR_NETTYPE_NOLINK);
    write4(R92C_MAR, 0xffffffff); write4(R92C_MAR + 4, 0xffffffff);
    write2(R92C_RXFLTMAP0, 0xffff); write2(R92C_RXFLTMAP1, 0); write2(R92C_RXFLTMAP2, 0xffff);
    const u32 answers = read4(R92C_RRSR);
    write4(R92C_RRSR, RW(answers, R92C_RRSR_RATE_BITMAP, R92C_RRSR_RATE_CCK_ONLY_1M));
    write2(R92C_RL, SM(R92C_RL_SRL, 0x30) | SM(R92C_RL_LRL, 0x30));
    for (const u16 regs[] = { R92C_SPEC_SIFS, R92C_MAC_SPEC_SIFS, R92C_SIFS_CCK, R92C_SIFS_OFDM, R92C_RESP_SIFS_CCK, R92C_RESP_SIFS_OFDM }; u16 r : regs) write2(r, 0x100a);
    // Очереди BE, BK, VI, VO: AIFSN, ECWmin, ECWmax, TXOP стандарта 802.11g, слот 20 мкс.
    static const struct { u16 reg; u8 aifsn, low, high, txop; } edca[] = {
        { R92C_EDCA_BE_PARAM, 3, 4, 10, 0 }, { R92C_EDCA_BK_PARAM, 7, 4, 10, 0 }, { R92C_EDCA_VI_PARAM, 2, 3, 4, 94 }, { R92C_EDCA_VO_PARAM, 2, 2, 3, 47 } };
    for (const auto& e : edca)
        write4(e.reg, SM(R92C_EDCA_PARAM_TXOP, e.txop) | SM(R92C_EDCA_PARAM_ECWMIN, e.low) | SM(R92C_EDCA_PARAM_ECWMAX, e.high) | SM(R92C_EDCA_PARAM_AIFS, e.aifsn * 20 + 10));
    write1(R92C_SLOT, 20);
    write1(R92C_ACMHWCTRL, R92C_ACMHW_HWEN);
    write4(R92C_EDCA_RANDOM_GEN, (u32)nowMs() * 2654435761u);
    mask1(R92C_FWHW_TXQ_CTRL, 0, R92C_FWHW_TXQ_CTRL_AMPDU_RTY_NEW);
    write1(R92C_ACKTO, 0x40);
    // Приём пачками: несколько кадров в одной посылке USB.
    mask1(R92E_RXDMA_PRO, 0x30, 0x1e);
    constexpr int BLOCKS = 3;
    const u32 tde = read4(R92C_TDECTRL);
    write4(R92C_TDECTRL, RW(tde, R92C_TDECTRL_BLK_DESC_NUM, BLOCKS));
    write1(R92E_DWBCN1_CTRL, BLOCKS << 1);
    mask1(R92C_TRXDMA_CTRL, 0, R92C_TRXDMA_CTRL_RXDMA_AGG_EN);
    write1(R92C_RXDMA_AGG_PG_TH, 6); write1(R92C_RXDMA_AGG_PG_TH + 1, 32);
    mask4(R92C_TXDMA_OFFSET_CHK, 0, R92C_TXDMA_OFFSET_CHK_DROP_DATA_EN);
    write2(R92C_BCN_CTRL, R92C_BCN_CTRL_DIS_TSF_UDT0 << 8 | R92C_BCN_CTRL_DIS_TSF_UDT0);
    write2(R92C_TBTT_PROHIBIT, 0x6404);
    write1(R92C_DRVERLYINT, R92C_DRVERLYINT_INIT_TIME); write1(R92C_BCNDMATIM, R92C_BCNDMATIM_INIT_TIME);
    write2(R92C_BCNTCFG, 0x660f);
}
void baseband() {
    mask2(R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_BBRSTB | R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_DIO_RF);
    write1(R92C_RF_CTRL, R92C_RF_CTRL_EN | R92C_RF_CTRL_RSTB | R92C_RF_CTRL_SDMRSTB);
    write1(R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_USBA | R92C_SYS_FUNC_EN_USBD | R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_BBRSTB);
    const r92c_bb_prog& p = rtl8192eu_bb_prog;
    for (int i = 0; i < (int)p.count && ok; ++i) write4(p.regs[i], p.vals[i]);
    for (int i = 0; i < (int)p.agccount && ok; ++i) write4(R92C_OFDM0_AGCRSSITABLE, p.agcvals[i]);
    write4(R92C_OFDM0_AGCCORE1(0), 0x00040022); write4(R92C_OFDM0_AGCCORE1(0), 0x00040020);
    const u32 xtal = rom.xtal_k & 0x3f, afe = read4(R92C_AFE_CTRL3);
    write4(R92C_AFE_CTRL3, RW(afe, R92C_AFE_CTRL3_ADDR, xtal | xtal << 6));
    write4(R92C_AFE_XTAL_CTRL, 0x000f81fb);
    strongCck = (read4(R92C_HSSI_PARAM2(0)) & R92C_HSSI_PARAM2_CCK_HIPWR) != 0;
}
void radioChips() {
    for (int i = 0; i < CHAINS && ok; ++i) {
        const int off = i % 2 * 16;
        const u32 type = read4(R92C_FPGA0_RFIFACESW(i / 2)) >> off & 0x10;
        mask4(R92C_FPGA0_RFIFACEOE(i), 0, 0x100000); mask4(R92C_FPGA0_RFIFACEOE(i), 0, 0x10);
        mask4(R92C_HSSI_PARAM2(i), R92C_HSSI_PARAM2_ADDR_LENGTH, 0); mask4(R92C_HSSI_PARAM2(i), R92C_HSSI_PARAM2_DATA_LENGTH, 0);
        const r92c_rf_prog& p = rtl8192e_rf_prog[i];
        for (int k = 0; k < (int)p.count && ok; ++k) {
            const u16 r = p.regs[k];
            if (r == 0xfe || r == 0xffe) delay(50);
            else if (r == 0xfd) delay(5);
            else if (r >= 0xf9 && r <= 0xfc) delay(1);
            else rfWrite(i, r, p.vals[k]);
        }
        mask4(R92C_FPGA0_RFIFACESW(i / 2), 0x10u << off, type << off);
        channelRf[i] = rfRead(i, R92C_RF_CHNLBW);
    }
}

// ---------------- Калибровка приёма и передачи ----------------
constexpr u16 ADDA[] = { 0x85c, 0xe6c, 0xe70, 0xe74, 0xe78, 0xe7c, 0xe80, 0xe84, 0xe88, 0xe8c, 0xed0, 0xed4, 0xed8, 0xedc, 0xee0, 0xeec };
constexpr u16 KEPT[] = { R92C_OFDM0_TRXPATHENA, R92C_FPGA0_RFIFACESW(0), R92C_FPGA0_RFIFACESW(1), R92C_FPGA0_RFIFACEOE(0),
                         R92C_FPGA0_RFIFACEOE(1), R92C_OFDM0_TRMUXPAR, R92C_CONFIG_ANT_A, R92C_CONFIG_ANT_B, R92C_CCK0_AFESETTING };
constexpr int NADDA = sizeof(ADDA) / sizeof(ADDA[0]), NKEPT = sizeof(KEPT) / sizeof(KEPT[0]);
struct Saved { u32 adda[NADDA], kept[NKEPT], gpio; u8 pause, beacon, beacon1; };
struct Balance { u16 tx[2], rx[2]; };

int measure(int chain, Balance& b) {
    if (!chain) {
        write4(R92C_TX_IQK_TONE_A, 0x18008c1c); write4(R92C_RX_IQK_TONE_B, 0x38008c1c);
        write4(R92C_TX_IQK_PI_A, 0x82140303); write4(R92C_RX_IQK_PI_A, 0x68160000);
        write4(R92C_TX_IQK_TONE_B, 0x38008c1c); write4(R92C_RX_IQK_TONE_B, 0x38008c1c);
        write4(R92C_TX_IQK_PI_B, 0x82140102); write4(R92C_RX_IQK_PI_B, 0x28160202);
        write4(R92C_IQK_AGC_RSP, 0x00462911);
        write4(R92C_IQK_AGC_PTS, 0xf9000000); write4(R92C_IQK_AGC_PTS, 0xf8000000);
    } else { write4(R92C_IQK_AGC_CONT, 2); write4(R92C_IQK_AGC_CONT, 0); }
    delay(2);
    const u16 at = (u16)(chain * 0x20);
    const u32 status = read4(0xeac);
    auto ten = [&](u16 r) { return (u16)(read4((u16)(r + at)) >> 16 & 0x3ff); };
    if (status & 1u << (28 + chain * 3)) return 0;
    b.tx[0] = ten(R92C_TX_POWER_BEFORE_IQK_A); b.tx[1] = ten(R92C_TX_POWER_AFTER_IQK_A);
    if (b.tx[0] == 0x142 || b.tx[1] == 0x042) return 0;
    if (status & 1u << (27 + chain * 3)) return 1;
    b.rx[0] = ten(R92C_RX_POWER_BEFORE_IQK_A_2); b.rx[1] = ten(R92C_RX_POWER_AFTER_IQK_A_2);
    return b.rx[0] == 0x132 || b.rx[1] == 0x036 ? 1 : 3;
}
void calibrateOnce(bool first, Balance b[CHAINS], Saved& s) {
    const u8 gainA = (u8)read4(R92C_OFDM0_AGCCORE1(0)), gainB = (u8)read4(R92C_OFDM0_AGCCORE1(1));
    if (first) {
        for (int i = 0; i < NADDA; ++i) s.adda[i] = read4(ADDA[i]);
        s.pause = read1(R92C_TXPAUSE); s.beacon = read1(R92C_BCN_CTRL); s.beacon1 = read1(R92C_BCN_CTRL1); s.gpio = read4(R92C_GPIO_MUXCFG);
    }
    for (u16 r : ADDA) write4(r, 0x0fc01616);
    if (first) for (int i = 0; i < NKEPT; ++i) s.kept[i] = read4(KEPT[i]);
    mask4(R92C_CCK0_AFESETTING, 0, 0x0f000000);
    write4(R92C_OFDM0_TRXPATHENA, 0x03a05600); write4(R92C_OFDM0_TRMUXPAR, 0x000800e4);
    write4(R92C_FPGA0_RFIFACESW(1), 0x22208200); mask4(R92C_FPGA0_RFIFACESW(0), 0, 1u << 10 | 1u << 26);
    mask4(R92C_FPGA0_RFIFACEOE(0), 0, 1u << 10); mask4(R92C_FPGA0_RFIFACEOE(1), 0, 1u << 10);
    write1(R92C_BCN_CTRL, s.beacon & (u8)~R92C_BCN_CTRL_EN_BCN); write1(R92C_BCN_CTRL1, s.beacon1 & (u8)~R92C_BCN_CTRL_EN_BCN);
    write1(R92C_GPIO_MUXCFG, (u8)(s.gpio & ~(u32)R92C_GPIO_MUXCFG_ENBT));
    write4(R92C_CONFIG_ANT_A, 0x00080000); write4(R92C_CONFIG_ANT_B, 0x00080000);
    write4(R92C_FPGA0_IQK, 0x80800000); write4(R92C_TX_IQK, 0x01007c00); write4(R92C_RX_IQK, 0x01004800);
    for (int c = 0; c < CHAINS; ++c) {
        if (c) {
            write4(R92C_FPGA0_IQK, 0); write4(R92C_LSSI_PARAM(0), 0x00010000); write4(R92C_FPGA0_IQK, 0x80800000);
            for (u16 r : ADDA) write4(r, 0x0fc01616);
        }
        for (int i = 0; i < 2; ++i) {
            const int got = measure(c, b[c]);
            if (!got) b[c].tx[0] = b[c].tx[1] = BAD;
            if (got != 3) b[c].rx[0] = b[c].rx[1] = BAD;
        }
    }
    write4(R92C_FPGA0_IQK, 0);
    if (first) return;
    for (int i = 0; i < NADDA; ++i) write4(ADDA[i], s.adda[i]);
    write1(R92C_TXPAUSE, s.pause); write1(R92C_BCN_CTRL, s.beacon); write1(R92C_BCN_CTRL1, s.beacon1); write4(R92C_GPIO_MUXCFG, s.gpio);
    for (int i = 0; i < NKEPT; ++i) write4(KEPT[i], s.kept[i]);
    for (int c = 0; c < CHAINS; ++c) {
        const u32 rest = read4(R92C_OFDM0_AGCCORE1(c)) & ~0xffu;
        write4(R92C_OFDM0_AGCCORE1(c), rest | 0x50); write4(R92C_OFDM0_AGCCORE1(c), rest | (c ? gainB : gainA));
    }
    write4(R92C_TX_IQK_TONE_A, 0x01008c00); write4(R92C_RX_IQK_TONE_A, 0x01008c00);
}
bool near(const Balance& a, const Balance& b) {
    auto close = [](u16 x, u16 y) { const int d = (int)x - y; return x != BAD && y != BAD && d <= TOLERANCE && d >= -TOLERANCE; };
    return close(a.tx[0], b.tx[0]) && close(a.tx[1], b.tx[1]) && close(a.rx[0], b.rx[0]) && close(a.rx[1], b.rx[1]);
}
void applyBalance(int c, const Balance& b) {
    auto wide = [](u16 v) { return v & 0x200 ? (i32)v - 0x400 : (i32)v; };       // десять бит со знаком
    const i32 scale = (i32)(read4(R92C_OFDM0_TXIQIMBALANCE(c)) >> 22 & 0x3ff);
    const i32 x = wide(b.tx[0]) * scale, y = wide(b.tx[1]) * scale;
    mask4(R92C_OFDM0_TXIQIMBALANCE(c), 0x3ff, (u32)(x >> 8) & 0x3ff);
    mask4(R92C_OFDM0_ECCATHRESHOLD, 0x80000000, (u32)(x >> 7 & 1) << 31);
    mask4(R92C_OFDM0_TXAFE(c), 0xf0000000, ((u32)(y >> 8) & 0x3c0) << 22);
    mask4(R92C_OFDM0_TXIQIMBALANCE(c), 0x003f0000, ((u32)(y >> 8) & 0x3f) << 16);
    mask4(R92C_OFDM0_ECCATHRESHOLD, 0x20000000, (u32)(y >> 7 & 1) << 29);
    mask4(R92C_OFDM0_RXIQIMBALANCE(c), 0xffff, (u32)(b.rx[0] & 0x3ff) | (u32)(b.rx[1] & 0x3f) << 10);
    if (!c) mask4(R92C_OFDM0_RXIQEXTANTA, 0xf0000000, (u32)(b.rx[1] & 0x3c0) << 22);
    else mask4(R92C_OFDM0_AGCRSSITABLE, 0xf000, (u32)(b.rx[1] & 0x3c0) << 6);
}
bool balance() {
    Balance run[RUNS][CHAINS] = {};
    Saved saved{};
    for (int n = 0; n < RUNS && ok; ++n) {
        calibrateOnce(!n, run[n], saved);
        if (!n || !near(run[n - 1][0], run[n][0]) || !near(run[n - 1][1], run[n][1])) continue;
        for (int c = 0; c < CHAINS; ++c) applyBalance(c, run[n][c]);
        return true;
    }
    return false;
}
void oscillator() {
    const u8 mode = read1(R92C_OFDM1_LSTF + 3);
    const bool steady = (mode & 0x70) != 0;
    u32 kept[CHAINS] = {};
    if (steady) {
        write1(R92C_OFDM1_LSTF + 3, mode & ~0x70);
        for (int i = 0; i < CHAINS; ++i) { kept[i] = rfRead(i, R92C_RF_AC); rfWrite(i, R92C_RF_AC, RW(kept[i], R92C_RF_AC_MODE, R92C_RF_AC_MODE_STANDBY)); }
    } else write1(R92C_TXPAUSE, R92C_TXPAUSE_ALL);
    rfWrite(0, R92C_RF_CHNLBW, rfRead(0, R92C_RF_CHNLBW) | R92C_RF_CHNLBW_LCSTART);
    delay(100);
    if (steady) { write1(R92C_OFDM1_LSTF + 3, mode); for (int i = 0; i < CHAINS; ++i) rfWrite(i, R92C_RF_AC, kept[i]); }
    else write1(R92C_TXPAUSE, 0);
}

// ---------------- Канал и мощность ----------------
u32 four(int v) { const u32 p = (u32)(v < 0 ? 0 : v > R92C_MAX_TX_PWR ? R92C_MAX_TX_PWR : v); return p * 0x01010101u; }
int nibble(int v) { return v & 8 ? v - 16 : v; }
void transmitPower(int ch) {
    const int group = ch <= 2 ? 0 : ch <= 5 ? 1 : ch <= 8 ? 2 : ch <= 11 ? 3 : 4;
    for (int c = 0; c < CHAINS; ++c) {
        const r92e_tx_pwr& p = c ? rom.txpwr_b : rom.txpwr_a;
        // Пустая память карты: 0xff дал бы полную мощность, берём среднюю.
        const int cck = p.cck_tx_pwr[group] == 0xff ? 0x22 : p.cck_tx_pwr[group], ht = p.ht40_tx_pwr[group] == 0xff ? 0x22 : p.ht40_tx_pwr[group];
        const int own = p.ht20_ofdm_tx_pwr_diff == 0xff ? 0 : p.ht20_ofdm_tx_pwr_diff;
        const u32 slow = four(cck), fast = four(ht + nibble(own & 15)), wide = four(ht + nibble(own >> 4));
        if (!c) { mask4(R92C_TXAGC_A_CCK1_MCS32, 0xff00, slow & 0xff00); mask4(R92C_TXAGC_B_CCK11_A_CCK2_11, 0xffffff00, slow & 0xffffff00); }
        else { mask4(R92C_TXAGC_B_CCK1_55_MCS32, 0xffffff00, slow & 0xffffff00); mask4(R92C_TXAGC_B_CCK11_A_CCK2_11, 0xff, slow & 0xff); }
        write4(R92C_TXAGC_RATE18_06(c), fast); write4(R92C_TXAGC_RATE54_24(c), fast);
        for (const int regs[] = { R92C_TXAGC_MCS03_MCS00(c), R92C_TXAGC_MCS07_MCS04(c), R92C_TXAGC_MCS11_MCS08(c), R92C_TXAGC_MCS15_MCS12(c) }; int r : regs) write4((u16)r, wide);
    }
}
void channel(int ch) {
    transmitPower(ch);
    mask2(R92C_WMAC_TRXPTCL_CTL, R92C_WMAC_TRXPTCL_CTL_BW_MASK, 0);
    write1(R92E_DATA_SC, 0);
    mask4(R92C_FPGA0_RFMOD, R92C_RFMOD_40MHZ, 0); mask4(R92C_FPGA1_RFMOD, R92C_RFMOD_40MHZ, 0);
    mask4(R92C_OFDM0_TX_PSDO_NOISE_WEIGHT, 0xc0000000, 0);
    for (int i = 0; i < CHAINS; ++i) rfWrite(i, R92C_RF_CHNLBW, (channelRf[i] & ~0xfffu) | (u32)ch | R88E_RF_CHNLBW_BW20);
    tuned = ch;
}
constexpr u32 LISTEN = R92C_RCR_APM | R92C_RCR_AM | R92C_RCR_AB | R92C_RCR_APP_ICV | R92C_RCR_AMF | R92C_RCR_HTC_LOC_CTRL | R92C_RCR_APP_MIC | R92C_RCR_APP_PHYSTS;
constexpr u32 OURS = R92C_RCR_CBSSID_DATA | R92C_RCR_CBSSID_BCN;

void lamp(bool on) {
    mask1(0x64, 1, 0);
    mask1(R92C_LEDCFG1, (u8)~R92E_LEDSON, on ? 0 : R92C_LEDCFG0_DIS << 1);
}
bool hardware() {
    state = "Чип не включился";
    if (!readRom()) { state = "Память карты не читается"; return false; }
    if (!powerOn() || !dma()) return false;
    macSetup();
    write4(R92C_RCR, LISTEN);
    if (!firmware()) { state = "Прошивка не запустилась"; return false; }
    for (const auto& m : rtl8192eu_mac) write1(m.reg, m.val);
    baseband();
    radioChips();
    mask2(R92C_CR, 0, R92C_CR_MACTXEN | R92C_CR_MACRXEN);
    mask4(R92C_FPGA0_RFMOD, 0, R92C_RFMOD_CCK_EN); mask4(R92C_FPGA0_RFMOD, 0, R92C_RFMOD_OFDM_EN);
    write4(R92C_CAMCMD, R92C_CAMCMD_POLLING | R92C_CAMCMD_CLR);
    write2(R92C_SECCFG, 0);
    write1(R92C_HWSEQ_CTRL, 0xff);
    mask1(R92C_QUEUE_CTRL, 0x08, 0);
    const bool balanced = balance();
    oscillator();
    mask1(R92C_GPIO_MUXCFG, R92C_GPIO_MUXCFG_ENBT, 0);
    channel(1);
    write1(R92C_ACLK_MON, 0);
    klog::f("rtl8192eu: чип %08x, кварц %d, калибровка %s, радио %05x %05x\n", read4(R92C_SYS_CFG), rom.xtal_k & 0x3f, balanced ? "есть" : "не сошлась", channelRf[0], channelRf[1]);
    if (!ok) state = "Ошибка USB";
    return ok;
}

// ---------------- Работа ----------------
Sent transmit(u8* f, int length, bool data) {
    if (length < 24 || length > FRAME_MAX || !ok) return Sent::FAILED;
    static u8 usb[TX_DESC + FRAME_MAX];
    memset(usb, 0, TX_DESC);
    const bool group = (f[4] & 1) != 0, fast = data && !group;
    r92e_tx_desc_usb d{};
    d.txdw0 = SM(R92C_TXDW0_PKTLEN, (u32)length) | SM(R92C_TXDW0_OFFSET, TX_DESC) | R92C_TXDW0_OWN | R92C_TXDW0_FSG | R92C_TXDW0_LSG | (group ? R92C_TXDW0_BMCAST : 0);
    d.txdw1 = SM(R92C_TXDW1_QSEL, fast ? R92C_TXDW1_QSEL_BE : R92C_TXDW1_QSEL_MGNT) | SM(R92C_TXDW1_RAID, fast ? R92E_RAID_11BG : R92E_RAID_11B);
    d.txdw3 = R92E_TXDW3_DRVRATE;
    d.txdw4 = SM(R92E_TXDW4_DATARATEFB, 0x1f) | SM(R92E_TXDW4_DATARATE, fast ? LADDER[rates.step] : 0);
    if (fast) { d.txdw2 = R92C_TXDW2_CCX_RPT | R88E_TXDW2_AGGBK; d.txdw4 |= SM(R92E_TXDW4_RTSRATE, 8); d.txdw5 = 0x0001ff00; }
    d.txdw7 = R92C_TXDW3_HWSEQEN;                                 // номера кадров ставит чип
    memcpy(usb, &d, sizeof d);
    u8 a = 0, b = 0;
    for (int i = 0; i < R92C_TXDESC_SUMSIZE; i += 2) { a ^= usb[i]; b ^= usb[i + 1]; }
    usb[R92C_TXDESC_SUMOFFSET * 2] = a; usb[R92C_TXDESC_SUMOFFSET * 2 + 1] = b;
    memcpy(usb + TX_DESC, f, (usize)length);
    const int total = TX_DESC + length;
    if (!io.send(io.context, usb, total)) { read1(R92C_CR); return Sent::FAILED; }     // не ответит и на это - адаптера нет
    // Ровно целое число пакетов: пустой пакет говорит чипу, что посылка кончилась.
    if (total % USB_PACKET == 0) io.send(io.context, usb, 0);
    return Sent::OK;
}
void gain(int v) { for (int c = 0; c < CHAINS; ++c) { const u32 r = read4(R92C_OFDM0_AGCCORE1(c)); write4(R92C_OFDM0_AGCCORE1(c), RW(r, R92C_OFDM0_AGCCORE1_GAIN, (u32)v)); } }
bool tune(int ch, bool scanning) {
    write4(R92C_RCR, LISTEN | (scanning || !associated ? 0 : OURS));
    gain(scanning ? GAIN_SCAN : GAIN_LINK);
    channel(ch);
    return ok;
}
void associate(const u8 bssid[6], int aid) {
    associated = aid != 0;
    write4(R92C_BSSID, le32(bssid)); write2(R92C_BSSID + 4, le16(bssid + 4));
    mask1(R92C_MSR, R92C_MSR_NETTYPE_MASK, associated ? R92C_MSR_NETTYPE_INFRA : R92C_MSR_NETTYPE_NOLINK);
    write4(R92C_RCR, LISTEN | (associated ? OURS : 0));
    if (associated) {
        write1(R92C_INIRTS_RATE_SEL, 3);
        const u32 r = read4(R92C_RRSR);
        write4(R92C_RRSR, RW(r, R92C_RRSR_RATE_BITMAP, 0x15f));       // отвечать на 1..11, 6, 12, 24
        mask1(R92C_BCN_CTRL, R92C_BCN_CTRL_DIS_TSF_UDT0, 0);
        rates = Rates{};
        warmth = Warmth{};
    }
    lamp(associated);
}
void power(bool on) {
    write1(R92C_TXPAUSE, on ? 0 : R92C_TXPAUSE_ALL);
    write4(R92C_RCR, on ? LISTEN | (associated ? OURS : 0) : 0);
    if (!on) lamp(false);
}
// Меньше десятой повторов - пробуем быстрее, больше трети или потери - медленнее. Неудачная
// проба удлиняет ожидание следующей.
void adaptRate() {
    const u64 now = nowMs();
    if (now - rates.at < RATE_MS || rates.sent < 10) return;
    const u32 sent = rates.sent, bad = rates.retried + rates.lost * 2;
    rates.sent = 0; rates.retried = 0; rates.lost = 0; rates.at = now;
    if (bad * 3 > sent) {
        if (rates.step) --rates.step;
        rates.need = rates.calm ? 2 : rates.need < 32 ? rates.need * 2 : 32;
        rates.good = rates.calm = 0;
    } else if (bad * 10 < sent) {
        if (rates.good) rates.calm = 1;
        if (++rates.good >= rates.need && rates.step < STEPS - 1) { ++rates.step; rates.good = rates.calm = 0; }
    } else rates.good = 0;
}
// Нагрелся или остыл - радио уходит, калибруем заново.
void watchWarmth() {
    const u64 now = nowMs();
    if (now - warmth.when < WARM_MS) return;
    warmth.when = now;
    if (!warmth.asked) { rfWrite(0, R92E_RF_T_METER, 0x37cf8); warmth.asked = true; return; }
    warmth.asked = false;
    const int t = (int)(rfRead(0, R92E_RF_T_METER) & 0x1f);
    if (!t) return;
    if (!warmth.at) { warmth.at = t; return; }
    if (t - warmth.at <= 1 && warmth.at - t <= 1) return;
    warmth.at = t;
    balance(); oscillator(); channel(tuned);
}
int strength(const u8* phy, int rate) {
    if (rate > 3) return (phy[4] >> 1 & 0x7f) - 110;
    static const i8 base[] = { 20, 14, 10, -4, -16, -22, -38, -40 };
    const int step = phy[5] >> 5, low = phy[5] & 31;
    if (low > 27) return -94;
    return base[step] - low * 2 + (strongCck && step == 2 ? 6 : 0);
}
const u8 CHANNELS[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
bool send(Netif*, const u8* f, int n) { return found && station.send(f, n); }
int  poll(Netif*, u8* f, int cap) { return station.poll(f, cap); }
bool setRadio(bool on) { return station.setRadio(on) && found; }
bool scan() { return found && station.scan(); }
bool connect(const wifi::Ap& a, const u8 pmk[32]) { return found && station.connect(a, pmk); }
void disconnect() { station.disconnect(); }
void leave() { found = false; removeIf(&nif); wifi::unregisterDriver(NAME); }
}

bool match(u16 vendor, u16 product) {
    static const u16 ids[][2] = {
        { 0x2357, 0x0107 }, { 0x2357, 0x0108 }, { 0x2357, 0x0109 },       // TP-Link TL-WN821N v5/v6, TL-WN822N v4, TL-WN823N v2
        { 0x2001, 0x3319 }, { 0x0bda, 0x818b }, { 0x0bda, 0x818c },       // D-Link DWA-131 E1, Realtek без марки
    };
    for (const auto& i : ids) if (i[0] == vendor && i[1] == product) return true;
    return false;
}
bool attach(const usbwifi::Transport& transport) {
    if (found) return false;
    io = transport; ok = true; nif = Netif{}; associated = false; rates = Rates{}; warmth = Warmth{};
    { Guard g(queueLock); head = count = 0; }
    const u64 began = nowMs();
    if (!hardware()) { klog::f("rtl8192eu: %s, %d мс\n", state, (int)(nowMs() - began)); return false; }
    nif.kind = 2; nif.send = send; nif.poll = poll;
    memcpy(nif.desc, NAME, strlen(NAME) + 1);
    if (addIf(&nif) < 0) { state = "Нет места для сетевой карты"; return false; }
    found = true; state = nullptr;
    Radio r;
    r.transmit = transmit; r.tune = tune; r.associate = associate; r.power = power;
    r.channels = CHANNELS; r.channelCount = sizeof CHANNELS;
    station.begin(r);
    wifi::registerDriver({ NAME, setRadio, scan, connect, disconnect });
    klog::f("rtl8192eu: готов за %d мс\n", (int)(nowMs() - began));
    return true;
}
void detach() {
    if (!found) return;
    station.forget();
    leave();
    Guard g(queueLock);
    head = count = 0;
    state = "Отключён";
}
// В посылке несколько кадров подряд, каждый с описанием на 24 байта, выровнены по 8.
void receive(const u8* p, int left) {
    while (left >= RX_DESC) {
        const u32 d0 = le32(p), d2 = le32(p + 8), d3 = le32(p + 12);
        const int length = (int)MS(d0, R92C_RXDW0_PKTLEN), info = (int)MS(d0, R92C_RXDW0_INFOSZ) * 8, shift = (int)MS(d0, R92C_RXDW0_SHIFT);
        const int total = RX_DESC + info + shift + length;
        if (!length || total > left) return;
        const u8* f = p + RX_DESC + info + shift;
        if (d2 & R92E_RXDW2_RPT_C2H) {
            // Сообщение прошивки: вид, номер, отчёт о доставке.
            if (length >= 2 + 3 && f[0] == R92C_C2HEVT_TX_REPORT) {
                rates.sent = rates.sent + 1;
                if (f[2] & (R92E_RPTB0_RETRY_OVER | R92E_RPTB0_LIFE_EXPIRE)) rates.lost = rates.lost + 1;
                else if (MS(f[4], R92E_RPTB2_RETRY_CNT)) rates.retried = rates.retried + 1;
            }
        } else if (!(d0 & R92C_RXDW0_CRCERR) && length >= 24 && length <= FRAME_MAX) {
            Guard g(queueLock);
            if (count < QUEUE) {
                Packet& k = queue[(head + count++) % QUEUE];
                k.length = length;
                k.dbm = info >= 8 && (d0 & R92C_RXDW0_PHYST) ? strength(p + RX_DESC, (int)MS(d3, R92E_RXDW3_RATE)) : 0;
                memcpy(k.data, f, (usize)length);
            } else ++nif.rxDrops;
        }
        const int step = (total + 7) & ~7;
        if (step >= left) return;
        p += step; left -= step;
    }
}
void service() {
    if (!found) return;
    for (int i = 0; i < QUEUE; ++i) {
        static Packet p;
        { Guard g(queueLock); if (!count) break; const Packet& q = queue[head]; p.length = q.length; p.dbm = q.dbm; memcpy(p.data, q.data, (usize)q.length); head = (head + 1) % QUEUE; --count; }
        station.heard(p.data, p.length, p.dbm);
    }
    station.service();
    if (station.linked()) { adaptRate(); watchWarmth(); }
    if (!ok) { station.down("Ошибка USB"); state = "Ошибка USB"; leave(); }
}
const char* status() { return state ? state : station.status(); }
}

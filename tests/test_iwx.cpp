// Драйвер Intel Wi-Fi 6 AX201 на хосте: поддельный чип и поддельная точка доступа с WPA2.
// Чип сам берёт прошивку из памяти и сверяет её с файлом, следит за порядком команд (канал,
// сеть, привязка, точка, очередь и обратно) и отдаёт кадры только туда, куда ему дали буферы.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <bearssl.h>
#include "net/ccmp.hpp"
#include "net/iwx_chip.hpp"
#include "net/iwx_reg.hpp"
using namespace yvak;
using namespace yvak::net;
using namespace yvak::net::iwx::reg;
extern "C" const u8 yvak_iwx_so_hr_fw[], yvak_iwx_so_hr_fw_end[];

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)
typedef std::vector<u8> Bytes;

// ---------------- Ядро понарошку ----------------
static u64 g_us = 1000000;
static std::string g_log, g_error;
static int g_state = 0;
static std::map<std::string, wifi::Ap> g_aps;
static bool g_scanDone = false;
namespace yvak::net {
u64 nowMs() { g_us += 5; return g_us / 1000; }
namespace tls { void randomBytes(void* o, int n) { for (int i = 0; i < n; ++i) static_cast<u8*>(o)[i] = (u8)rand(); } }
namespace wifi {
bool radioOn() { return true; }
void reportScanStart() { g_aps.clear(); g_scanDone = false; }
void reportScanDone() { g_scanDone = true; }
void reportAp(const Ap& a) { g_aps[a.ssid] = a; }
void reportSignal(int) {}
void reportState(int s, const char* e) { g_state = s; g_error = e ? e : ""; }
}
}
namespace yvak::sched { void yield() {} int noteLocked(void*, u8) { return 0; } void noteUnlocked(void*, u8, int) {} }
namespace yvak::klog { void f(const char* f, ...) { char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); g_log += b; } }

#include "wifi_ap.hpp"

// ---------------- Память выше 4 ГБ: чип обязан получить старшие биты адреса ----------------
constexpr u64 PHYS = 0x340000000ull;
constexpr size_t ARENA = 8 << 20;
static u8* arena = static_cast<u8*>(aligned_alloc(4096, ARENA));
static size_t arenaUsed = 0;
static u8* at(u64 phys, size_t n) {
    const bool ok = phys >= PHYS && phys + n <= PHYS + arenaUsed;
    CHECK(ok);
    static u8 trash[65536];
    return ok ? arena + (phys - PHYS) : trash;
}

// ---------------- Чип ----------------
struct Chip {
    std::map<u32, u32> r, inner, sram;
    bool on = false, fed = false, rfOn = true, managed = false, gone = false, deadFirmware = false, noInit = false, noNvm = false, shyBuffers = false;
    bool muteTx = false, endlessScan = false, strangeTail = false, sku = false, pnvmAsked = false, sawBeacon = false;
    u32 type = 0x370, radio = 0x10a;
    int refuse = -1, lost = 0, frames = 0, boots = 0, dropped = 0, scans = 0, aborts = 0, protects = 0;
    u16 cmdAt = 0, dataAt = 0; int rxPut = 0, rxTaken = 0, widx = 0;
    std::vector<int> commands;
    iwx_context_info_gen3 ctx{}; iwx_prph_scratch scratch{};
    bool init = false, nvm = false, phy = false, mac = false, bound = false, sta = false, queue = false, protectedNow = false, rlc = false, tlc = false, drain = false;
    int qid = 7, channel = 0, band = 0, aid = 0, scanChannel = 0;
    u64 scanEnd = 0, tfd = 0, counts = 0;
    std::function<void(const Bytes&, int)> onAir;

    u32 read(u32 a) {
        if (gone) return 0xffffffff;
        switch (a) {
        case IWX_CSR_HW_REV: return type;
        case IWX_CSR_HW_RF_ID: return radio << 12;
        case IWX_CSR_GP_CNTRL: {
            u32 v = r[a] & ~(u32)(IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY | IWX_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW);
            if (v & IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE) v |= IWX_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY;
            return v | (rfOn ? (u32)IWX_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW : 0);
        }
        case IWX_CSR_HW_IF_CONFIG_REG: return managed ? r[a] & ~(u32)IWX_CSR_HW_IF_CONFIG_REG_BIT_NIC_READY : r[a];
        case IWX_CSR_RESET: return r[a] & IWX_CSR_RESET_REG_FLAG_STOP_MASTER ? r[a] | IWX_CSR_RESET_REG_FLAG_MASTER_DISABLED : r[a];
        case IWX_HBUS_TARG_PRPH_RDAT: {
            CHECK(locked()); const u32 p = r[IWX_HBUS_TARG_PRPH_RADDR]; CHECK(p >> 24 == 3);
            return (p & 0xffffff) == IWX_RFH_GEN_STATUS_GEN3 + 0x300000 ? (u32)IWX_RXF_DMA_IDLE : inner[p & 0xffffff];
        }
        case IWX_HBUS_TARG_MEM_RDAT: { CHECK(locked()); const u32 p = r[IWX_HBUS_TARG_MEM_RADDR]; r[IWX_HBUS_TARG_MEM_RADDR] += 4; return sram[p]; }
        }
        return r[a];
    }
    bool locked() { return (r[IWX_CSR_GP_CNTRL] & IWX_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ) && (r[IWX_CSR_GP_CNTRL] & IWX_CSR_GP_CNTRL_REG_FLAG_INIT_DONE); }
    void write(u32 a, u32 v) {
        if (gone) return;
        if (a == IWX_CSR_INT || a == IWX_CSR_FH_INT_STATUS) { r[a] &= ~v; return; }
        r[a] = v;
        if (a == IWX_CSR_HW_IF_CONFIG_REG && v & IWX_CSR_HW_IF_CONFIG_REG_PREPARE) managed = false;
        if (a == IWX_CSR_RESET && v & (IWX_CSR_RESET_REG_FLAG_SW_RESET | IWX_CSR_RESET_REG_FLAG_STOP_MASTER)) { on = false; r[IWX_CSR_INT] = 0; if (v & IWX_CSR_RESET_REG_FLAG_SW_RESET) { r[a] = 0; r[IWX_CSR_GP_CNTRL] = 0; } }
        if (a == IWX_HBUS_TARG_PRPH_WDAT) {
            CHECK(locked()); const u32 p = r[IWX_HBUS_TARG_PRPH_WADDR]; CHECK(p >> 24 == 3);
            inner[p & 0xffffff] = v;
            if ((p & 0xffffff) == IWX_UREG_CPU_INIT_RUN + 0x300000) boot();
            if ((p & 0xffffff) == IWX_UREG_DOORBELL_TO_ISR6 + 0x300000) { CHECK(v == IWX_UREG_DOORBELL_TO_ISR6_PNVM && sku); pnvmAsked = true; u32 z = 0; notify(0xc, 0xfe, &z, 4); }
        }
        if (a == IWX_RFH_Q0_FRBDCB_WIDX_TRG && on) {
            CHECK(v % 8 == 0 && v < 512); widx = (int)v;
            if (!fed) { fed = true; CHECK(v == 8); if (!deadFirmware) sayAlive(); }
        }
        if (a == IWX_HBUS_TARG_WRPTR && on) {
            const int q = (int)(v >> 16); const u16 to = (u16)v;
            if (!q) while (cmdAt != to) command(cmdAt++);
            else { CHECK(queue && q == qid); while (dataAt != to) frame(dataAt++); }
        }
    }
    void raise(u32 bits) { r[IWX_CSR_INT] |= bits; }
    void die() { on = false; sram[0x450000] = 1; sram[0x450004] = 0x34; raise(IWX_CSR_INT_BIT_SW_ERR); }
    // Файл прошивки разбираем заново, без кода драйвера.
    bool imagesMatch() {
        const u8* f = yvak_iwx_so_hr_fw; int part = 0, n[3] = {}; bool ok = true, iml = false;
        for (size_t i = 88; f + i + 8 <= yvak_iwx_so_hr_fw_end;) {
            u32 t, len; memcpy(&t, f + i, 4); memcpy(&len, f + i + 4, 4); const u8* p = f + i + 8; i += 8 + ((len + 3) & ~3u);
            if (t == 52) { iml = r[IWX_CSR_IML_SIZE_ADDR] == len && !memcmp(at(wide(IWX_CSR_IML_DATA_ADDR), len), p, len); }
            if (t != 19) continue;
            u32 to; memcpy(&to, p, 4);
            if (to == 0xFFFFCCCC || to == 0xAAAABBBB) { ++part; continue; }
            u64 where; const int k = n[part]++;
            const u8* list = reinterpret_cast<const u8*>(&scratch) + (part == 0 ? offsetof(iwx_prph_scratch, dram.lmac_img) : part == 1 ? offsetof(iwx_prph_scratch, dram.umac_img) : offsetof(iwx_prph_scratch, dram.virtual_img));
            memcpy(&where, list + k * 8, 8);
            ok = ok && !memcmp(at(where, len - 4), p + 4, len - 4);
        }
        return ok && iml && n[0] == 15 && n[1] == 15 && n[2] == 20;
    }
    u64 wide(u32 a) { return r[a] | (u64)r[a + 4] << 32; }
    void boot() {
        ++boots; on = true; fed = false; cmdAt = dataAt = 0; rxPut = rxTaken = widx = 0; scanEnd = 0;
        init = nvm = phy = mac = bound = sta = queue = protectedNow = rlc = tlc = drain = false; aid = 0;
        CHECK(r[IWX_CSR_CTXT_INFO_BOOT_CTRL] & IWX_CSR_AUTO_FUNC_BOOT_ENA);
        CHECK(inner[IWX_UREG_CHICK + 0x300000] == IWX_UREG_CHICK_MSI_ENABLE);
        memcpy(&ctx, at(wide(IWX_CSR_CTXT_INFO_ADDR), sizeof ctx), sizeof ctx);
        memcpy(&scratch, at(ctx.prph_scratch_base_addr, sizeof scratch), sizeof scratch);
        CHECK(ctx.prph_scratch_size == sizeof scratch && scratch.ctrl_cfg.version.size == sizeof scratch / 4 && scratch.ctrl_cfg.version.mac_id == (u16)type);
        CHECK(ctx.mtr_size == 5 && ctx.mcr_size == 9 && ctx.cr_tail_idx_arr_base_addr > ctx.tr_tail_idx_arr_base_addr);
        at(ctx.prph_info_base_addr, 4096);
        CHECK(imagesMatch());
        // Прошивка портит свои страницы: при следующем запуске они должны быть свежими.
        memset(at(scratch.dram.virtual_img[0], 64), 0xee, 64);
        CHECK(*reinterpret_cast<u16*>(at(ctx.cr_head_idx_arr_base_addr, 2)) == 0);
        if (!shyBuffers) raise(IWX_CSR_INT_BIT_ALIVE);
    }
    void sayAlive() {
        iwx_alive_resp_v6 a{}; a.status = IWX_ALIVE_STATUS_OK; a.lmac_data[0].dbg_ptrs.error_event_table_ptr = 0x450000; a.umac_data.dbg_ptrs.error_info_addr = 0x460000;
        if (sku) a.sku_id.data[0] = 1;
        notify(0, 1, &a, sizeof a);
    }
    void notify(int group, int code, const void* body, size_t n, int q = 0x80, int idx = 0) {
        if (!on || !fed) return;
        if (((widx - rxTaken) & 511) == 0) { ++dropped; return; }
        iwx_rx_transfer_desc d; memcpy(&d, at(scratch.ctrl_cfg.rbd_cfg.free_rbd_addr + (u64)rxTaken * 16, 16), 16);
        rxTaken = (rxTaken + 1) & 511;
        Bytes b(8 + n); const u32 len = (u32)n + 4; memcpy(&b[0], &len, 4); b[4] = (u8)code; b[5] = (u8)group; b[6] = (u8)idx; b[7] = (u8)q; if (n) memcpy(&b[8], body, n);
        CHECK(b.size() <= 4096); memcpy(at(d.addr, b.size()), b.data(), b.size());
        iwx_rx_completion_desc u{}; u.rbid = d.rbid; memcpy(at(ctx.mcr_base_addr + (u64)rxPut * 32, 32), &u, 32);
        rxPut = (rxPut + 1) & 511; const u16 s = (u16)rxPut; memcpy(at(ctx.cr_head_idx_arr_base_addr, 2), &s, 2);
        raise(IWX_CSR_INT_BIT_FH_RX);
    }
    void tick() {
        if (scanEnd && g_us >= scanEnd && !endlessScan) endScan();
    }
    void endScan() { scanEnd = 0; scanChannel = 0; iwx_umac_scan_complete c{}; notify(0, 0x0f, &c, sizeof c); }
    Bytes gather(u64 ring, u16 hw, std::vector<int>* sizes = nullptr) {
        iwx_tfh_tfd d; memcpy(&d, at(ring + (u64)(hw & 255) * 256, 256), 256);
        const int parts = d.num_tbs & 0x1f; CHECK(parts >= 1 && parts <= 3);
        Bytes out;
        for (int i = 0; i < parts && i < 3; ++i) { const size_t n = d.tbs[i].tb_len; CHECK(n > 0); const u64 p = d.tbs[i].addr; const u8* s = at(p, n); out.insert(out.end(), s, s + n); if (sizes) sizes->push_back((int)n); }
        return out;
    }
    template <class T> T body(const Bytes& c) { T t{}; CHECK(c.size() == 8 + sizeof t); if (c.size() == 8 + sizeof t) memcpy(&t, &c[8], sizeof t); return t; }
    void command(u16 hw) {
        Bytes c = gather(ctx.mtr_base_addr, hw);
        CHECK(c.size() >= 8 && c[2] == (u8)hw && c[3] == 0 && (size_t)(c[4] | c[5] << 8) == c.size() - 8);
        const int group = c[1], code = c[0], what = group << 8 | code;
        CHECK(group != 0);
        commands.push_back(what);
        if (what == refuse) { const u32 z = 0; notify(group | 0x40, code, &z, 4, 0, hw & 255); return; }
        CHECK(c[7] == (what == 0x508 ? 2 : 0));
        auto answer = [&](u32 v) { notify(group, code, &v, 4, 0, hw & 255); };
        if (!init && what != 0x203) { CHECK(!"команда до настройки"); die(); return; }
        if (!nvm && what != 0x203 && what != 0xc00) { CHECK(!"команда до готовности радио"); die(); return; }
        switch (what) {
        case 0x203: CHECK(body<iwx_init_extended_cfg_cmd>(c).init_flags == IWX_INIT_NVM); init = true; break;
        case 0xc00: nvm = true; answer(0); if (!noInit) notify(0, 4, nullptr, 0); return;
        case 0xc02: {
            if (noNvm) { answer(0); return; }
            iwx_nvm_get_info_rsp n{}; n.mac_sku.mac_sku_flags = 3; n.phy_sku.tx_chains = n.phy_sku.rx_chains = 3; n.regulatory.lar_enabled = 1; n.regulatory.n_channels = 110;
            for (int i = 0; i < 110; ++i) n.regulatory.channel_profile[i] = i < 14 || (i >= 14 && i < 22) || i >= 51 ? 1 : 0;
            notify(group, code, &n, sizeof n, 0, hw & 255); return;
        }
        case 0x198: CHECK(body<iwx_tx_ant_cfg_cmd>(c).valid == 3); break;
        case 0x19b: CHECK(body<iwx_bt_coex_cmd>(c).mode == IWX_BT_COEX_WIFI); break;
        case 0x201: CHECK(body<iwx_soc_configuration_cmd>(c).latency == 12000); break;
        case 0x1ee: body<iwx_ltr_config_cmd>(c); break;
        case 0x404: body<iwx_temp_report_ths_cmd>(c); break;
        case 0x177: body<iwx_device_power_cmd>(c); break;
        case 0x1c8: {
            CHECK(body<iwx_mcc_update_cmd>(c).mcc == ('Z' << 8 | 'Z'));
            Bytes b(20 + 110 * 4); b[4] = 'U'; b[5] = 'R'; b[16] = 110; for (int i = 0; i < 110; ++i) b[20 + (size_t)i * 4] = i == 12 ? 0 : 1;
            notify(group, code, b.data(), b.size(), 0, hw & 255); return;
        }
        case 0x10c: { const auto s = body<iwx_scan_config>(c); CHECK(s.tx_chains == 3 && s.rx_chains == 3); break; }
        case 0x1d2: body<iwx_beacon_filter_cmd>(c); break;
        case 0x10d: {
            const auto s = body<iwx_scan_req_umac_v14>(c); const auto& p = s.scan_params.channel_params;
            CHECK(!phy && !mac && !scanEnd && p.count == 1 && s.scan_params.general_params.flags & IWX_UMAC_SCAN_GEN_FLAGS_V2_FORCE_PASSIVE);
            CHECK(p.channel_config[0].v2.band == (p.channel_config[0].v2.channel_num <= 14 ? 1 : 0) && p.channel_config[0].v2.iter_count == 1);
            CHECK(p.channel_config[0].v2.channel_num != 13);              // запрещён правилами страны
            scanChannel = p.channel_config[0].v2.channel_num; scanEnd = g_us + 110000; ++scans; break;
        }
        case 0x10e: ++aborts; answer(0); endScan(); return;
        case 0x108: {
            const auto p = body<iwx_phy_context_cmd_uhb>(c);
            if (p.action == IWX_FW_CTXT_ACTION_ADD) { CHECK(!phy && !scanEnd); phy = true; channel = (int)p.ci.channel; band = p.ci.band; CHECK(band == (channel <= 14 ? 1 : 0)); }
            else { CHECK(p.action == IWX_FW_CTXT_ACTION_REMOVE && phy && !bound); phy = rlc = false; }
            break;
        }
        case 0x508: CHECK(phy && body<iwx_rlc_config_cmd>(c).rlc.rx_chain_info == (3u << 1 | 1u << 10 | 1u << 12)); rlc = true; break;
        case 0x128: {
            const auto m = body<iwx_mac_ctx_cmd>(c);
            if (m.action == IWX_FW_CTXT_ACTION_REMOVE) { CHECK(mac && !bound); mac = false; aid = 0; break; }
            CHECK(!memcmp(m.node_addr, "\x00\x21\x5c\x01\x02\x03", 6) && !memcmp(m.bssid_addr, ap.bssid, 6) && m.mac_type == IWX_FW_MAC_TYPE_BSS_STA && m.sta.bi == 100);
            CHECK(m.filter_flags & IWX_MAC_FILTER_IN_BEACON && (m.cck_rates != 0) == (channel <= 14));
            for (int f = 1; f <= 4; ++f) CHECK(m.ac[f].fifos_mask == 1 << f && m.ac[f].cw_min < m.ac[f].cw_max);
            if (m.action == IWX_FW_CTXT_ACTION_ADD) { CHECK(!mac && rlc && !m.sta.is_assoc); mac = true; }
            else { CHECK(mac && bound && sta && m.sta.is_assoc && m.sta.dtim_interval == 100); aid = (int)m.sta.assoc_id; protectedNow = false; }
            break;
        }
        case 0x12b: {
            const auto b = body<iwx_binding_cmd>(c); CHECK(mac && phy);
            if (b.action == IWX_FW_CTXT_ACTION_ADD) { CHECK(!bound && b.macs[0] == 0 && b.macs[1] == 0xffffffff); bound = true; } else { CHECK(bound && !sta); bound = false; }
            answer(0); return;
        }
        case 0x118: {
            const auto s = body<iwx_add_sta_cmd>(c); CHECK(mac && bound && s.sta_id == 0);
            if (!s.add_modify) { CHECK(!sta && !memcmp(s.addr, ap.bssid, 6)); sta = true; } else CHECK(sta);
            if (s.station_flags_msk & IWX_STA_FLG_DRAIN_FLOW) drain = s.station_flags & IWX_STA_FLG_DRAIN_FLOW;
            answer(1); return;
        }
        case 0x119: CHECK(sta && !queue && body<iwx_rm_sta_cmd>(c).sta_id == 0); sta = false; break;
        case 0x11e: CHECK(drain && body<iwx_tx_path_flush_cmd>(c).tid_mask == 0xffff); break;
        case 0x517: {
            const auto q = body<iwx_scd_queue_cfg_cmd>(c);
            if (q.operation == IWX_SCD_QUEUE_ADD) {
                CHECK(sta && !queue && q.u.add.sta_mask == 1 && q.u.add.tid == 15 && q.u.add.cb_size == 5);
                queue = true; tfd = q.u.add.tfdq_dram_addr; counts = q.u.add.bc_dram_addr; dataAt = 0xffe0;          // счётчик перевалит через край
                iwx_tx_queue_cfg_rsp a{}; a.queue_number = (u16)qid; a.write_pointer = dataAt; notify(group, code, &a, sizeof a, 0, hw & 255); return;
            }
            CHECK(queue && !drain && q.u.remove.sta_mask == 1 && q.u.remove.tid == 15); queue = tlc = false; break;
        }
        case 0x19c: CHECK(body<iwx_statistics_cmd>(c).flags == 1); break;
        case 0x305: {
            const auto p = body<iwx_session_prot_cmd>(c); CHECK(mac && queue);
            if (p.action == IWX_FW_CTXT_ACTION_ADD) { ++protects; CHECK(p.duration_tu == 900); protectedNow = true; } else protectedNow = false;
            break;
        }
        case 0x1d1: { const auto s = body<iwx_sf_cfg_cmd>(c); CHECK(aid && s.state == IWX_SF_FULL_ON && s.long_delay_timeouts[0][0] == 1000000); break; }
        case 0x1d0: { const auto m = body<iwx_mcast_filter_cmd>(c); CHECK(m.pass_all && !memcmp(m.bssid, ap.bssid, 6)); break; }
        case 0x1a9: CHECK(body<iwx_mac_power_cmd>(c).keep_alive_seconds >= 25); break;
        case 0x50f: { const auto t = body<iwx_tlc_config_cmd_v4>(c); CHECK(sta && aid && t.non_ht_rates == (channel <= 14 ? 0xfff : 0xff0) && t.chains == 1); tlc = true; iwx_tlc_update_notif u{}; u.flags = IWX_TLC_NOTIF_FLAG_RATE; u.rate = IWX_RATE_MCS_LEGACY_OFDM_MSK | 7; answer(0); notify(5, 0xf7, &u, sizeof u); return; }
        default: printf("неизвестная команда %x\n", what); CHECK(!"команда"); die(); return;
        }
        answer(0);
    }
    void frame(u16 hw) {
        std::vector<int> sizes;
        Bytes c = gather(tfd, hw, &sizes);
        CHECK(c.size() >= 56 && c[0] == IWX_TX_CMD && c[1] == 0 && c[2] == (u8)hw && c[3] == qid && sizes[0] == 20);
        iwx_tx_cmd_gen3 t; memcpy(&t, &c[4], sizeof t);
        const size_t from = 4 + sizeof t; const u8* h = &c[from];
        const int header = (h[0] & 0x8c) == 0x88 ? 26 : 24;
        CHECK(((t.offload_assist >> 8) & 0x1f) * 2 == (u32)header && !!(t.offload_assist & 1 << 13) == !!(header & 2));
        Bytes f(h, h + header); f.insert(f.end(), c.begin() + (long)from + header + (header & 2), c.end());
        u16 count; memcpy(&count, at(counts + (u64)(hw & 255) * 2, 2), 2);
        CHECK(f.size() == t.len && t.flags & IWX_TX_FLAGS_ENCRYPT_DIS && (count & 0x3fff) == t.len && !drain);
        const bool fixed = t.flags & IWX_TX_FLAGS_CMD_RATE;
        if (fixed) CHECK(t.rate_n_flags & IWX_RATE_MCS_ANT_A_MSK && !!(t.rate_n_flags & 1 << 8) == (channel > 14)); else CHECK(tlc);
        CHECK(aid || protectedNow);                                                // до входа канал должен быть закреплён
        ++frames;
        if (muteTx) return;
        const bool miss = lost > 0 && lost--;
        Bytes a(sizeof(iwx_tx_resp) + 4); iwx_tx_resp s{}; s.frame_count = 1; s.status.status = miss ? 0x83 : 1; memcpy(&a[0], &s, sizeof s);
        const u32 next = (u16)(hw + 1); memcpy(&a[sizeof s], &next, 4);
        notify(0, IWX_TX_CMD, a.data(), a.size(), qid, hw & 255);
        if (!miss && onAir && channel == ap.channel) onAir(f, fixed ? 0 : 7);
    }
    void hear(const Bytes& f, bool broken = false) {
        const int now = scanEnd ? scanChannel : bound ? channel : 0;
        if (!on || now != ap.channel) return;
        if (scanEnd && f[0] != 0x80) return;
        if (!(f[4] & 1) && memcmp(&f[4], "\x00\x21\x5c\x01\x02\x03", 6)) return;
        iwx_rx_mpdu_desc d{}; Bytes g = f;
        const bool sealed = f[1] & 0x40, qos = (f[0] & 0x8c) == 0x88;
        d.status = (broken ? 0 : IWX_RX_MPDU_RES_STATUS_CRC_OK) | IWX_RX_MPDU_RES_STATUS_OVERRUN_OK;
        if (strangeTail) {                                                         // хвост оставлен: контрольная сумма, а у закрытых кадров ещё подпись
            d.mac_flags1 = (u8)((sealed ? 6 : 2) << 4); g.insert(g.end(), 4, 0x99);
            if (sealed) d.status |= IWX_RX_MPDU_RES_STATUS_SEC_CCM_ENC;
        }
        if (qos) { const int pos = 26 + (sealed && strangeTail ? 8 : 0); g.insert(g.begin() + pos, 2, 0); d.mac_flags2 = IWX_RX_MPDU_MFLG2_PAD; }
        d.mpdu_len = (u16)g.size(); d.v3.channel = (u8)now; d.v3.energy_a = 48; d.v3.energy_b = 60; d.v3.gp2_on_air_rise = (u32)g_us;
        Bytes b(sizeof d); memcpy(&b[0], &d, sizeof d); b.insert(b.end(), g.begin(), g.end());
        notify(0, IWX_REPLY_RX_MPDU_CMD, b.data(), b.size());
    }
};
static Chip* chip = new Chip;
static Station station;

static u32 rd(u32 a) { CHECK(a < 0x2000 && a % 4 == 0); return chip->read(a); }
static void wr(u32 a, u32 v) { CHECK(a < 0x2000 && a % 4 == 0); chip->write(a, v); }
static void* dma(int n, u64& p) { p = PHYS + arenaUsed; u8* v = arena + arenaUsed; arenaUsed += ((size_t)n + 4095) & ~4095ull; CHECK(arenaUsed <= ARENA); memset(v, 0, (size_t)n); return v; }
static u64 lastBeacon = 0;
static void beacons() { if (g_us - lastBeacon >= 102400) { lastBeacon = g_us; ap.beacon(); } }
static void delay(int us) { g_us += (u64)us; beacons(); chip->tick(); }
static void heard(u8* f, int n, int dbm) { station.heard(f, n, dbm); }
static int crashes = 0;
static void turn(int ms) {
    for (int i = 0; i < ms; ++i) {
        g_us += 1000; beacons(); chip->tick();
        iwx::receive(heard, 64);
        station.service();
        if (!iwx::service()) { ++crashes; iwx::stopChip(); station.down("упала"); }
    }
}
static bool until(std::function<bool()> done, int ms) { while (ms-- > 0 && !done()) turn(1); return done(); }
static bool scan() { if (station.linked()) { station.disconnect(); turn(3); } g_scanDone = false; return station.scan() && until([] { return g_scanDone; }, 20000); }
static bool join(const char* pass) {
    wifi::Ap a = g_aps[ap.ssid]; u8 pmk[32]; wpa::pmk(pass, (const u8*)a.ssid, (int)strlen(a.ssid), pmk);
    g_state = 0;
    return station.connect(a, pmk) && until([] { return g_state == wifi::ST_CONNECTED || g_state == wifi::ST_FAILED; }, 20000) && g_state == wifi::ST_CONNECTED;
}
static Bytes frame(int seq, int size) { Bytes e(14 + (size_t)size); memcpy(&e[0], "\x02\x11\x22\x33\x44\x55", 6); e[12] = 8; for (int i = 0; i < size; ++i) e[14 + (size_t)i] = (u8)(seq + i * 3); return e; }

static void burn(Chip& c) { c.r[0x380 + 8] = 0x00215c01; c.r[0x380 + 12] = 0x0203; }

int main() {
    iwx::Bus bus; bus.read = rd; bus.write = wr; bus.dma = dma; bus.delay = delay; bus.ltr = true;
    const u8* fw = yvak_iwx_so_hr_fw; const int fwSize = (int)(yvak_iwx_so_hr_fw_end - yvak_iwx_so_hr_fw);
    ap.air = [](const Bytes& f) { chip->hear(f); };
    auto fresh = [] { iwx::stopChip(); delete chip; chip = new Chip; burn(*chip); chip->onAir = [](const Bytes& f, int p) { ap.hear(f, p); }; };
    u8* mac = station.netif().mac;
    auto attach = [&] { return iwx::attach(bus, fw, fwSize, mac); };
    auto because = [](const char* s) { return !strcmp(iwx::error(), s); };

    // Неисправности: отказ с причиной и без зависания.
    fresh(); chip->gone = true; CHECK(!attach() && because("карта не отвечает"));
    fresh(); chip->type = 0x340; CHECK(!attach() && because("этот чип драйвер не знает"));
    fresh(); CHECK(!iwx::attach(bus, fw, fwSize / 2, mac) && because("файл прошивки испорчен"));
    fresh(); chip->deadFirmware = true; CHECK(!attach() && because("прошивка не запустилась") && chip->boots == 2);
    fresh(); chip->noInit = true; CHECK(!attach() && because("прошивка не настроила радио"));
    fresh(); chip->noNvm = true; CHECK(!attach() && because("память карты не читается"));
    fresh(); chip->managed = true; CHECK(attach());
    fresh(); chip->shyBuffers = true; CHECK(attach());
    fresh(); chip->sku = true; CHECK(attach() && chip->pnvmAsked);
    fresh(); CHECK(attach()); chip->refuse = 0x1c8; CHECK(!iwx::startChip() && because("карта не приняла настройки"));
    fresh(); chip->rfOn = false; CHECK(attach()); CHECK(!iwx::radioAllowed() && !iwx::startChip()); chip->rfOn = true; CHECK(iwx::startChip());

    for (int variant = 0; variant < 2; ++variant) {
        fresh(); chip->strangeTail = variant;
        CHECK(attach()); CHECK(!memcmp(mac, "\x00\x21\x5c\x01\x02\x03", 6) && iwx::has5GHz());
        CHECK(iwx::startChip()); CHECK(chip->boots == 2);
        station.begin(iwx::radio());
        CHECK(iwx::radio().channelCount == 13 + 8);
        CHECK(scan()); CHECK(chip->scans == 20);
        CHECK(g_aps.count("Ывак") && g_aps["Ывак"].wpa2 && g_aps["Ывак"].channel == 6 && g_aps["Ывак"].rssi == -48);
        CHECK(!join("не тот пароль")); CHECK(g_error == "Точка не приняла пароль");
        chip->lost = 1;
        CHECK(join("пароль123")); CHECK(ap.keyed && chip->aid == 5 && chip->tlc && iwx::stats().mbps10 == 540);

        ap.got.clear();
        std::vector<Bytes> sent;
        for (int i = 0; i < 600; ++i) { Bytes e = frame(i, 40 + i * 2); CHECK(station.send(e.data(), (int)e.size())); sent.push_back(e); if (i % 40 == 39) turn(20); }
        turn(50); CHECK(ap.got.size() == 600);
        for (size_t i = 0; i < ap.got.size(); ++i) { Bytes e = sent[i]; e.erase(e.begin(), e.begin() + 14); CHECK(ap.got[i] == e); }
        u8 buf[2000]; const u8 all[6] = { 255, 255, 255, 255, 255, 255 };
        auto take = [&] { turn(2); return station.poll(buf, sizeof buf); };
        Bytes body(1000); for (size_t i = 0; i < body.size(); ++i) body[i] = (u8)(i * 11);
        ap.data(ap.sta, body, 0x800, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
        ap.data(ap.sta, body, 0x800, true, true); CHECK(take() == 1014 && !memcmp(buf + 14, body.data(), 1000));
        ap.data(all, body, 0x806, true); CHECK(take() == 1014 && buf[13] == 6);
        ap.data(ap.sta, body, 0x800, false); CHECK(take() == 0);
        for (int k = 0; k < 40; ++k) { for (int i = 0; i < 20; ++i) ap.data(ap.sta, body, 0x800, true); turn(1); int n = 0; while (station.poll(buf, sizeof buf) == 1014) ++n; CHECK(n == 20); }
        ap.rekey(); turn(3); CHECK(ap.m4 >= 2); ap.data(all, body, 0x800, true); CHECK(take() == 1014);
        turn(40000); CHECK(station.linked());                                       // тихая сеть живёт на маяках
        CHECK(chip->dropped == 0);

        ap.deauth(); turn(2); CHECK(g_state == wifi::ST_FAILED); CHECK(join("пароль123"));
        // Прошивка упала: карта поднимается заново, код ошибки в журнале.
        { const int boots = chip->boots, was = crashes; g_log.clear(); chip->die(); turn(5); CHECK(crashes == was + 1 && !iwx::running() && g_state == wifi::ST_FAILED && g_log.find("ошибка 34") != std::string::npos);
          CHECK(scan() && join("пароль123")); CHECK(chip->boots == boots + 1 && iwx::stats().restarts == 1); }
        { const int was = crashes; chip->muteTx = true; Bytes e = frame(1, 100); station.send(e.data(), (int)e.size()); turn(7000); CHECK(crashes > was); chip->muteTx = false; CHECK(scan() && join("пароль123")); }
        CHECK(station.setRadio(false)); turn(5); CHECK(!iwx::running() && !chip->on);
        CHECK(station.setRadio(true)); turn(5); CHECK(scan() && join("пароль123"));

        ap.channel = 44; CHECK(scan()); CHECK(g_aps["Ывак"].channel == 44); CHECK(join("пароль123") && chip->channel == 44);
        ap.channel = 6; CHECK(scan() && join("пароль123"));

        // Поиск завис: прошивку просят прекратить, следующий поиск обычный.
        chip->endlessScan = true; CHECK(scan() && chip->aborts > 0); chip->endlessScan = false; CHECK(scan() && join("пароль123"));

        // Мусор в кольце приёма: любые типы, длины и содержимое.
        srand(9);
        static const int KINDS[] = { 0xc1, 0x1c, 0x01, 0x0f, 0x5f7, 0x3fb, 0x02, 0x4fe };
        for (int k = 0; k < 60000; ++k) {
            Bytes b((size_t)(rand() % 700)); for (u8& x : b) x = (u8)rand();
            const int kind = KINDS[rand() % 8];
            if (kind == 0xc1 && b.size() > 100 && k % 2) { b[0] = (u8)rand(); b[1] = (u8)(rand() % 3); b[12] |= 3; b[42 - 0] = 6; }
            chip->notify(kind >> 8, kind & 255, b.data(), b.size(), rand() % 256, rand() % 256);
            if (k % 20 == 0) turn(1);
        }
        turn(5); while (station.poll(buf, sizeof buf)) {}
        CHECK(scan() && join("пароль123"));
        chip->gone = true; turn(10); CHECK(!iwx::running());
    }
    fresh(); CHECK(attach() && iwx::startChip()); CHECK(scan() && join("пароль123"));
    iwx::stopChip();
    printf("кадров передано %d, команд после запуска %zu, памяти чипу %zu КБ\n", chip->frames, chip->commands.size(), arenaUsed / 1024);
    printf(bad ? "iwx: провалов %d\n" : "iwx: всё сошлось\n", bad);
    if (bad) printf("%s", g_log.substr(0, 6000).c_str());
    delete chip; free(arena);
    return bad != 0;
}

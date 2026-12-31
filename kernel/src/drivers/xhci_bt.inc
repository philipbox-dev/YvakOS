// ЫвакОС - адаптер Bluetooth на xHCI (часть xhci.cpp). Протокол живёт в net/bt, тут только перевозка.
namespace yvak::xhci {
namespace {
namespace bts = net::bt::service;
constexpr int BT_EVTS = 4, BT_INS = 8, BT_SLOT = 512, BT_BURST = 8;

struct UsbBt {
    bool present = false;
    Dev dev;
    int rootPort = 0;
    u32 route = 0;
    btusb::Desc desc;
    int evtDci = 0, inDci = 0, outDci = 0;
    Ring evtRing, inRing, outRing;
    u8* buf = nullptr; u64 phys = 0;                           // приём событий, приём данных, отправка
    u64 evtTrb[BT_EVTS] = {}, inTrb[BT_INS] = {}, outTrb = 0;
    u32 lost = 0;
    btusb::Assembler evt, in;
} g_bt;

constexpr int BT_IN_AT = BT_EVTS * BT_SLOT, BT_OUT_AT = BT_IN_AT + BT_INS * BT_SLOT, BT_BYTES = BT_OUT_AT + 4096;

void btPost(int k, bool event) {
    UsbBt& b = g_bt;
    Ring& r = event ? b.evtRing : b.inRing;
    const u64 at = b.phys + (u64)((event ? 0 : BT_IN_AT) + k * BT_SLOT);
    const int mps = event ? b.desc.evtMps : b.desc.inMps;
    (event ? b.evtTrb : b.inTrb)[k] = ringPush(r, at, (u32)(mps < BT_SLOT ? mps : BT_SLOT), (1u << 10) | (1u << 5) | (1u << 2));
    ringDoorbell(b.dev.slot, event ? b.evtDci : b.inDci);
}

void btClearHalt(Ring& ring, int dci, u8 ep) {
    Trb ev;
    const u32 at = ((u32)dci << 16) | ((u32)g_bt.dev.slot << 24);
    u64 cp = ringPush(g_cmd, 0, 0, (14u << 10) | at);
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    cp = ringPush(g_cmd, (ring.phys + (u64)ring.enq * sizeof(Trb)) | ring.cycle, 0, (16u << 10) | at);
    ringDoorbell(0, 0);
    waitEvent(&ev, 200, 33, cp);
    control(g_bt.dev, 0x02, 0x01, 0, ep, 0, false);
}

bool btEvent(int c, const Trb& ev, int cc) {
    UsbBt& b = g_bt;
    if (!b.present || c != b.dev.hc || (int)(ev.control >> 24) != b.dev.slot) return false;
    const int dci = (int)(ev.control >> 16 & 0x1F);
    if (dci == b.outDci && ev.param == b.outTrb) {
        b.outTrb = 0;
        if (cc != 1) { ++b.lost; if (cc == 6) btClearHalt(b.outRing, b.outDci, b.desc.out); }
        return true;
    }
    const bool event = dci == b.evtDci;
    if (!event && dci != b.inDci) return false;
    u64* trb = event ? b.evtTrb : b.inTrb;
    const int count = event ? BT_EVTS : BT_INS, mps = event ? b.desc.evtMps : b.desc.inMps, slot = mps < BT_SLOT ? mps : BT_SLOT;
    int k = 0;
    while (k < count && trb[k] != ev.param) ++k;
    if (k == count) return false;
    trb[k] = 0;
    if (cc == 1 || cc == 13) {
        const int got = slot - (int)(ev.status & 0xFFFFFF);
        const u8* p = b.buf + (event ? 0 : BT_IN_AT) + k * BT_SLOT;
        // Загрузчик Intel отвечает на куски прошивки событиями через объёмную точку.
        const bool asEvent = event || bts::loading();
        if (got > 0 && got <= slot)
            (event ? b.evt : b.in).feed(p, got, asEvent, [&](const u8* q, int n) { bts::received(asEvent ? bts::Packet::EVENT : bts::Packet::ACL, q, n); });
        btPost(k, event);
        return true;
    }
    ++b.lost;
    if (b.lost <= 5) klog::f("usb: Bluetooth, %s: cc=%d\n", event ? "события" : "данные", cc);
    if (cc == 6) {
        (event ? b.evt : b.in).reset();
        btClearHalt(event ? b.evtRing : b.inRing, dci, (u8)(0x80 | (event ? b.desc.evt : b.desc.in)));
        for (int i = 0; i < count; ++i) btPost(i, event);
    } else if (b.lost < 100) btPost(k, event);
    return true;
}

bool btBulkNow(const u8* p, int n) {
    UsbBt& b = g_bt;
    memcpy(b.buf + BT_OUT_AT, p, (usize)n);
    return bulkXferRaw(b.dev.hc, b.dev.slot, b.outRing, b.outDci, b.phys + BT_OUT_AT, (u32)n) == 1;
}

void serviceBt() {
    UsbBt& b = g_bt;
    if (!b.present || !bts::waiting()) return;
    loadHc(b.dev.hc);
    static u8 pkt[1200];
    for (int i = 0; i < BT_BURST && b.present && !b.outTrb; ++i) {
        bts::Packet kind;
        const int n = bts::take(kind, pkt, sizeof(pkt));
        if (!n) break;
        if (kind == bts::Packet::COMMAND) {
            memcpy(b.dev.ctrlbuf, pkt, (usize)n);
            if (!control(b.dev, 0x20, 0, 0, 0, (u16)n, false)) ++b.lost;
            continue;
        }
        memcpy(b.buf + BT_OUT_AT, pkt, (usize)n);
        b.outTrb = ringPush(b.outRing, b.phys + BT_OUT_AT, (u32)n, (1u << 10) | (1u << 5));
        ringDoorbell(b.dev.slot, b.outDci);
    }
    saveHc(b.dev.hc);
}

void setupBt(Dev& d, int rootPort, u32 route, int parentSlot, int parentPort, u32 speed, const btusb::Desc& desc, u16 rev) {
    UsbBt& b = g_bt;
    if (b.present) { klog::f("usb: второй адаптер Bluetooth не нужен\n"); releaseDev(d); return; }
    b.dev = d; b.dev.hc = g_curHc;
    b.rootPort = rootPort; b.route = route; b.desc = desc; b.lost = 0;
    b.evt.reset(); b.in.reset();
    b.evtDci = desc.evt * 2 + 1; b.inDci = desc.in * 2 + 1; b.outDci = desc.out * 2;
    control(b.dev, 0x00, 0x09, desc.cfgValue, 0, 0, false);
    ringInit(b.evtRing); ringInit(b.inRing); ringInit(b.outRing);

    Dev& dev = b.dev;
    memset(dev.inctx, 0, 4096);
    u32* icc = reinterpret_cast<u32*>(dev.inctx);
    icc[1] = 1u | (1u << b.evtDci) | (1u << b.inDci) | (1u << b.outDci);
    int top = b.evtDci > b.inDci ? b.evtDci : b.inDci;
    if (b.outDci > top) top = b.outDci;
    u32* sctx = reinterpret_cast<u32*>(dev.inctx + g_ctxSize);
    sctx[0] = ((u32)top << 27) | (speed << 20) | (route & 0xFFFFF);
    sctx[1] = (u32)rootPort << 16;
    if (parentSlot && speed < 3) sctx[2] = ((u32)parentSlot & 0xFF) | (((u32)parentPort & 0xFF) << 8);
    int ival = desc.interval - 1;                              // у высокой скорости степень двойки, у полной миллисекунды
    if (speed < 3) { ival = 3; while (ival < 10 && (1 << (ival - 2)) <= desc.interval) ++ival; }
    auto point = [&](int dci, int type, int mps, Ring& r, int interval) {
        u32* e = reinterpret_cast<u32*>(dev.inctx + g_ctxSize * (dci + 1));
        e[0] = (u32)interval << 16;
        e[1] = ((u32)type << 3) | (3u << 1) | ((u32)mps << 16);
        e[4] = (u32)mps | (type == 7 ? (u32)mps << 16 : 0);
        *reinterpret_cast<u64*>(reinterpret_cast<u8*>(e) + 8) = r.phys | 1;
    };
    point(b.evtDci, 7, desc.evtMps, b.evtRing, ival);
    point(b.inDci, 6, desc.inMps, b.inRing, 0);
    point(b.outDci, 2, desc.outMps, b.outRing, 0);
    Trb ev;
    const u64 cp = ringPush(g_cmd, virt2phys(dev.inctx), 0, (12u << 10) | ((u32)dev.slot << 24));
    ringDoorbell(0, 0);
    if (waitEvent(&ev, 500, 33, cp) != 1) { sumFail("Bluetooth: Configure EP"); releaseDev(dev); return; }
    if (!b.buf) {
        b.phys = pmm::allocContiguousBelow((BT_BYTES + 4095) / 4096, 0x100000000ull);
        if (!b.phys) { klog::f("usb: Bluetooth, нет памяти\n"); releaseDev(dev); return; }
        b.buf = static_cast<u8*>(pmm::phys2virt(b.phys));
    }

    const u16 vid = dev.vid, pid = dev.pid;
    if (net::bt::ath3k::mine(vid, pid)) {
        net::bt::ath3k::Usb u;
        u.control = [](void*, u8 type, u8 req, void* p, int n) {
            Dev& x = g_bt.dev;
            if (!(type & 0x80) && n) memcpy(x.ctrlbuf, p, (usize)n);
            if (!control(x, type, req, 0, 0, (u16)n, (type & 0x80) != 0)) return -1;
            if ((type & 0x80) && n) memcpy(p, x.ctrlbuf, (usize)n);
            return n;
        };
        u.bulk = [](void*, const u8* p, int n) { return btBulkNow(p, n); };
        const auto r = net::bt::ath3k::prepare(u, rev, [](const char* t) { klog::f("bluetooth: %s\n", t); });
        if (r != net::bt::ath3k::Result::READY) {
            sumSet(r == net::bt::ath3k::Result::AGAIN ? "Bluetooth: прошит, переподключается" : "Bluetooth: прошивка не принята");
            releaseDev(dev);
            return;
        }
    }
    if (!bts::plug({ vid, pid, rev, "xHCI" })) { releaseDev(dev); return; }
    b.present = true; b.outTrb = 0;
    for (int k = 0; k < BT_EVTS; ++k) btPost(k, true);
    for (int k = 0; k < BT_INS; ++k) btPost(k, false);
    sumSet("адаптер Bluetooth");
}

void btGone() {
    if (!g_bt.present) return;
    g_bt.present = false;
    bts::unplug();
    releaseDev(g_bt.dev);
}
bool btPresent() { return g_bt.present; }
void btBehind(int hc, int rootPort, u32 route, u32 mask) {
    if (g_bt.present && g_bt.dev.hc == hc && g_bt.rootPort == rootPort && g_bt.route && (g_bt.route & mask) == route) btGone();
}
void btDrop(int port) { if (g_bt.present && g_bt.dev.hc == g_curHc && g_bt.rootPort == port) btGone(); }
}
}

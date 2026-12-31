// ЫвакОС - адаптер Bluetooth на EHCI и UHCI (часть usb2.cpp). Протокол живёт в net/bt, тут только
// перевозка: команды нулевой точкой, данные объёмной, события и приём данных без ожидания.
namespace bts = net::bt::service;
constexpr int BT_EVT = MAX_HID, BT_IN = MAX_HID + 1;           // места приёма после клавиатур и мышей
constexpr int BT_BURST = 8;

struct Radio {
    int dev = -1;
    btusb::Desc desc;
    Pipe out;
    btusb::Assembler evt, in;
    u32 lost = 0;
} g_radio;

bool btListen(Dev& d, int slot) {
    const btusb::Desc& x = g_radio.desc;
    const bool event = slot == BT_EVT;
    const u16 mps = event ? x.evtMps : x.inMps;
    Pipe p = pipeOf(d, event ? x.evt : x.in, true, mps);
    p.bulk = !event;
    Hc& h = g_hc[d.hc];
    MutexGuard g(h.lock);
    return h.ops->intrOpen(h.ctx, slot, p, mps);
}

void btLost(const char* what, int r) {
    if (++g_radio.lost <= 5) klog::f("usb2: Bluetooth, %s: ошибка %d\n", what, r);
}

void startBt(Dev& d, const btusb::Desc& desc, u16 rev) {
    if (g_radio.dev >= 0) { note(d, "второй адаптер Bluetooth не нужен"); return; }
    g_radio = Radio();
    g_radio.desc = desc;
    g_radio.out = pipeOf(d, desc.out, false, desc.outMps);
    note(d, "адаптер Bluetooth");
    if (net::bt::ath3k::mine(d.vid, d.pid)) {
        net::bt::ath3k::Usb u;
        u.ctx = &d;
        u.control = [](void* c, u8 type, u8 req, void* p, int n) { return ctrl(*static_cast<Dev*>(c), type, req, 0, 0, (u16)n, p); };
        u.bulk = [](void* c, const u8* p, int n) {
            Dev& x = *static_cast<Dev*>(c);
            Hc& h = g_hc[x.hc];
            MutexGuard g(h.lock);
            return h.ops->bulk(h.ctx, g_radio.out, const_cast<u8*>(p), (u32)n) == n;
        };
        const auto r = net::bt::ath3k::prepare(u, rev, [](const char* t) { klog::f("bluetooth: %s\n", t); });
        if (r != net::bt::ath3k::Result::READY) return;        // прошит и сейчас переподключится, или не вышло
    }
    if (!bts::plug({ d.vid, d.pid, rev, g_hc[d.hc].ops->kind })) return;
    g_radio.dev = (int)(&d - g_dev);
    if (!btListen(d, BT_EVT) || !btListen(d, BT_IN)) klog::f("usb2: Bluetooth, точки приёма не открылись\n");
}

void stopBt(Dev& d) {
    Hc& h = g_hc[d.hc];
    if (g_radio.dev == (int)(&d - g_dev)) {
        g_radio.dev = -1;
        bts::unplug();
        MutexGuard g(h.lock);
        h.ops->intrClose(h.ctx, BT_EVT);
        h.ops->intrClose(h.ctx, BT_IN);
        h.ops->pipeClose(h.ctx, g_radio.out);
    }
}

void btReceive(Dev& d, int slot) {
    static u8 b[INTR_BYTES];
    Hc& h = g_hc[d.hc];
    const bool event = slot == BT_EVT;
    for (int i = 0; i < BT_BURST; ++i) {
        const int n = h.ops->intrPoll(h.ctx, slot, b);
        if (n == 0) return;
        if (n > 0) {
            // Загрузчик Intel отвечает на куски прошивки событиями через объёмную точку.
            const bool asEvent = event || bts::loading();
            (event ? g_radio.evt : g_radio.in).feed(b, n, asEvent, [&](const u8* q, int k) { bts::received(asEvent ? bts::Packet::EVENT : bts::Packet::ACL, q, k); });
            continue;
        }
        btLost(event ? "события" : "данные", n);
        (event ? g_radio.evt : g_radio.in).reset();
        if (n == X_STALL) {
            { MutexGuard g(h.lock); h.ops->intrClose(h.ctx, slot); }
            ctrl(d, 0x02, 1, 0, (u16)(0x80 | (event ? g_radio.desc.evt : g_radio.desc.in)), 0, nullptr);
            btListen(d, slot);
        }
        return;
    }
}

bool btRunning() { return g_radio.dev >= 0; }
void serviceBt() {
    if (g_radio.dev < 0) return;
    Dev& d = g_dev[g_radio.dev];
    Hc& h = g_hc[d.hc];
    btReceive(d, BT_EVT);
    btReceive(d, BT_IN);
    static u8 pkt[1200];
    for (int i = 0; i < BT_BURST && bts::waiting(); ++i) {
        bts::Packet kind;
        const int n = bts::take(kind, pkt, sizeof(pkt));
        if (!n) return;
        int r;
        if (kind == bts::Packet::COMMAND) r = ctrl(d, 0x20, 0, 0, 0, (u16)n, pkt);
        else {
            MutexGuard g(h.lock);
            r = h.ops->bulk(h.ctx, g_radio.out, pkt, (u32)n);
            if (r == X_STALL) clearHalt(d, g_radio.out);
        }
        if (r < 0) btLost("отправка", r);
    }
}

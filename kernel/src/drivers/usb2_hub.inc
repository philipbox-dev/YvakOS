// ЫвакОС - хабы на EHCI и UHCI (часть usb2.cpp). На чипсетах Intel с 5-й серии внутренний хаб
// стоит на каждом контроллере, и всё остальное, от клавиатуры до Bluetooth, сидит уже за ним.
constexpr u16 PORT_RESET = 4, PORT_POWER = 8, C_CONNECTION = 16, C_RESET = 20;
constexpr u32 HS_CONNECTED = 1, HS_LOW = 1u << 9, HS_HIGH = 1u << 10, HS_C_CONNECTION = 1u << 16, HS_C_RESET = 1u << 20;
constexpr int MAX_DEPTH = 5;

bool hubPort(Dev& d, bool set, u16 what, int port) { return ctrl(d, 0x23, set ? 3 : 1, what, (u16)port, 0, nullptr) >= 0; }
bool hubStatus(Dev& d, int port, u32& st) {
    u8 b[4];
    if (ctrl(d, 0xA3, 0, 0, (u16)port, 4, b) != 4) return false;
    st = le32(b);
    return true;
}

void startHub(Dev& d) {
    u8 b[16] = {};
    if (ctrl(d, 0xA0, 6, 0x2900, 0, 9, b) < 7 || !b[2]) { note(d, "хаб не назвал свои порты"); return; }
    const int n = b[2] > PORTS ? PORTS : b[2];
    for (int p = 1; p <= n; ++p) hubPort(d, true, PORT_POWER, p);
    rest(b[5] * 2u + 20);
    d.hub = n;
    char t[48] = "хаб, портов ";
    snum(t, sizeof(t), (u64)n);
    note(d, t);
}

void detachBehind(int parent, int port) {
    for (auto& c : g_dev) if (c.used && c.parent == parent && (port < 0 || c.port == port)) detach(c);
}

void scanHubPort(int hub, int port) {
    Dev& d = g_dev[hub];
    u32 st;
    if (!hubStatus(d, port, st)) return;
    const bool first = !(d.seen & 1u << port);
    d.seen |= 1u << port;
    if (!(st & HS_C_CONNECTION) && !(first && (st & HS_CONNECTED))) return;
    if (st & HS_C_CONNECTION) hubPort(d, false, C_CONNECTION, port);
    detachBehind(hub, port - 1);
    if (!(st & HS_CONNECTED)) return;
    rest(100);                          // дребезг контактов
    hubPort(d, true, PORT_RESET, port);
    bool done = false;
    for (int t = 0; t < 30 && !done; ++t) { rest(10); done = hubStatus(d, port, st) && (st & HS_C_RESET); }
    if (!done) { klog::f("usb2: хаб %s, порт %d: сброс не прошёл\n", d.path, port); return; }
    hubPort(d, false, C_RESET, port);
    rest(10);
    if (!hubStatus(d, port, st) || !(st & HS_CONNECTED)) return;
    attach(d.hc, port - 1, st & HS_LOW ? SPEED_LOW : st & HS_HIGH ? SPEED_HIGH : SPEED_FULL, hub);
}

// Все порты всех хабов. Новые хабы попадают в g_dev и обходятся тем же проходом или следующим.
void scanHubs() {
    for (int i = 0; i < MAX_DEV; ++i)
        for (int p = 1; g_dev[i].used && p <= g_dev[i].hub; ++p) scanHubPort(i, p);
}

// По одному порту за раз: на UHCI запрос занимает миллисекунды, и обход всех сразу
// останавливал бы мышь раз в секунду.
void scanNextPort() {
    static int dev = 0, port = 0;
    for (int guard = 0; guard <= MAX_DEV; ++guard) {
        if (g_dev[dev].used && port < g_dev[dev].hub) { scanHubPort(dev, ++port); return; }
        dev = (dev + 1) % MAX_DEV;
        port = 0;
    }
}

// Переводчик хаба, не дождавшись конца передачи, держит её у себя: без очистки точка стоит.
void clearTt(const Dev& d, const Pipe& p, bool control) {
    if (!p.ttAddr) return;
    for (auto& h : g_dev) {
        if (!h.used || h.hc != d.hc || h.ep0.addr != p.ttAddr) continue;
        const u16 what = (u16)(p.ep | p.addr << 4 | (control ? 0 : 2 << 11) | (p.in ? 1 << 15 : 0));
        const Setup s{ 0x23, 8, what, (u16)(h.multiTt ? p.ttPort : 1), 0 };
        g_hc[d.hc].ops->control(g_hc[d.hc].ctx, h.ep0, s, nullptr);
        return;
    }
}

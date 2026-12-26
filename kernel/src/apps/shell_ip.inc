// ЫвакОС - сетевые команды в том виде, в каком их ждут после Linux:
// ip, ifconfig, route, arp, ss, netstat, traceroute, nc, dig, whois.

u32 bitsMask(int bits) { return bits <= 0 ? 0 : 0xFFFFFFFFu << (32 - bits); }

// Слово из команды ip можно сокращать: a, addr, address - одно и то же.
bool abbr(const char* a, const char* full) {
    if (!*a) return false;
    while (*a && *a == *full) { ++a; ++full; }
    return !*a;
}

// Интерфейсы в порядке Linux: 1 - lo, дальше настоящие. nullptr - кончились.
const net::Netif* netAt(int idx) { return idx == 1 ? net::loopback() : net::ifAt(idx - 2); }
net::Netif* netByName(const char* name) {
    for (int i = 0; i < net::ifCount(); ++i) if (streq(net::ifAt(i)->name, name)) return net::ifAt(i);
    return nullptr;
}
bool isLo(const net::Netif* n) { return n == net::loopback(); }

bool parseCidr(const char* s, u32& ip, int& bits, int def) {
    char a[20]; int k = 0;
    while (*s && *s != '/' && k < 19) a[k++] = *s++;
    a[k] = 0;
    bits = def;
    if (*s == '/' && (!parseNum(s + 1, bits) || bits < 0 || bits > 32)) return false;
    return net::parseIp(a, ip);
}

struct IpOpts { bool brief = false, stats = false, v6 = false; };

void prCidr(u32 ip, u32 mask) { char a[20]; net::ipStr(ip, a); pf("%s/%d", a, maskBits(mask)); }

const char* linkState(const net::Netif* n) { return isLo(n) ? "UNKNOWN" : n->down ? "DOWN" : n->link ? "UP" : "DOWN"; }
void prFlags(const net::Netif* n) {
    pr("<");
    if (isLo(n)) pr("LOOPBACK,UP,LOWER_UP");
    else {
        if (!n->down && !n->link) pr("NO-CARRIER,");
        pr("BROADCAST");
        if (!n->down) pr(",UP");
        if (n->link && !n->down) pr(",LOWER_UP");
    }
    pr(">");
}

void ipShow(const char* dev, bool addr, const IpOpts& o) {
    bool any = false;
    for (int i = 1;; ++i) {
        const net::Netif* n = netAt(i);
        if (!n) break;
        if (dev && !streq(dev, n->name)) continue;
        any = true;
        char mac[18]; net::macStr(n->mac, mac);
        const char* st = linkState(n);
        u8 col = streq(st, "DOWN") ? term::C_WARN : term::C_OK;
        if (o.brief) {
            prPadc(term::C_INFO, n->name, 16); prPadc(col, st, 15);
            if (addr) { if (n->configured) prCidr(n->ip, n->mask); }
            else { pr(mac); pr(" "); prFlags(n); }
            pr("\n");
            continue;
        }
        pf("%d: ", i); prc(term::C_INFO, n->name); pr(": "); prFlags(n);
        pf(" mtu %d qdisc %s state ", n->mtu, isLo(n) ? "noqueue" : "fifo"); prc(col, st); pr("\n");
        pf("    link/%s ", isLo(n) ? "loopback" : "ether"); prc(term::C_WARN, mac);
        pr(isLo(n) ? " brd 00:00:00:00:00:00\n" : " brd ff:ff:ff:ff:ff:ff\n");
        if (addr && n->configured && !o.v6) {
            pr("    inet "); char a[20]; net::ipStr(n->ip, a); prc(term::C_ACCENT, a); pf("/%d", maskBits(n->mask));
            if (!isLo(n)) { pr(" brd "); prIp(n->ip | ~n->mask); }
            pf(" scope %s%s %s\n", isLo(n) ? "host" : "global", !isLo(n) && n->dhcpState >= 0 ? " dynamic" : "", n->name);
            if (!isLo(n) && n->dhcpState >= 0 && n->dhcpLease) pf("       valid_lft %usec preferred_lft %usec\n", n->dhcpLease, n->dhcpLease);
            else pr("       valid_lft forever preferred_lft forever\n");
        }
        if (o.stats) {
            pf("    RX: %12s %10s %8s\n        %12lu %10lu %8lu\n", "bytes", "packets", "dropped", n->rxBytes, n->rxPackets, n->rxDrops);
            pf("    TX: %12s %10s %8s\n        %12lu %10lu %8lu\n", "bytes", "packets", "errors", n->txBytes, n->txPackets, n->txErrors);
        }
    }
    if (!any && dev) fail(1, "интерфейса %s нет", dev);
}

bool rootOnly() {
    if (!curUid()) return true;
    fail(2, "менять сеть можно только с sudo");
    return false;
}

void ipAddrChange(bool add) {
    const char* cidr = nullptr; const char* dev = nullptr;
    for (int i = 0; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "dev") && i + 1 < g_argc) dev = g_argv[++i];
        else if ((streq(a, "brd") || streq(a, "broadcast") || streq(a, "label") || streq(a, "scope")) && i + 1 < g_argc) ++i;
        else if (a[0] >= '0' && a[0] <= '9') cidr = a;
    }
    u32 ip; int bits;
    if (!cidr || !dev || !parseCidr(cidr, ip, bits, 32)) { fail(1, "нужно так: ip addr %s 192.168.1.5/24 dev eth0", add ? "add" : "del"); return; }
    net::Netif* n = netByName(dev);
    if (!n) { fail(1, "интерфейса %s нет", dev); return; }
    if (!rootOnly()) return;
    if (add) { net::setStatic(n, ip, bitsMask(bits), n->gw && ((n->gw ^ ip) & bitsMask(bits)) == 0 ? n->gw : 0, n->dns); return; }
    if (!n->configured || n->ip != ip) { fail(2, "такого адреса на %s нет", dev); return; }
    net::clearAddress(n);
}

void ipRouteShow(const char* only) {
    const net::Netif* def = net::primary();
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < net::ifCount(); ++i) {
            const net::Netif* n = net::ifAt(i);
            if (!n->configured || (only && !streq(only, n->name))) continue;
            const char* proto = n->dhcpState < 0 ? "static" : "dhcp";
            int metric = n == def ? 100 : 101 + i;
            if (!pass) {
                if (!n->gw) continue;
                pr("default via "); prIp(n->gw); pr(" dev "); prc(term::C_INFO, n->name); pf(" proto %s src ", proto); prIp(n->ip); pf(" metric %d\n", metric);
            } else {
                prCidr(n->ip & n->mask, n->mask); pr(" dev "); prc(term::C_INFO, n->name); pr(" proto kernel scope link src "); prIp(n->ip); pf(" metric %d\n", metric);
            }
        }
}

void ipRouteGet(const char* to) {
    u32 ip, hop = 0;
    if (!to || !net::resolve(to, ip)) { fail(1, "нужно так: ip route get 1.1.1.1"); return; }
    const net::Netif* n = net::route(ip, hop);
    if (!n) { fail(2, "сеть недоступна"); return; }
    if (isLo(n)) pr("local ");
    prIp(ip);
    if (hop != ip) { pr(" via "); prIp(hop); }
    pr(" dev "); prc(term::C_INFO, n->name); pr(" src "); prIp(n->ip); pf(" uid %d\n    cache\n", (int)curUid());
}

void ipRouteChange(bool add) {
    u32 gw = 0; const char* dev = nullptr; bool def = false;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "default") || streq(a, "0.0.0.0/0")) def = true;
        else if ((streq(a, "via") || streq(a, "gw")) && i + 1 < g_argc) { if (!net::parseIp(g_argv[++i], gw)) { fail(1, "непонятный адрес: %s", g_argv[i]); return; } }
        else if (streq(a, "dev") && i + 1 < g_argc) dev = g_argv[++i];
    }
    if (!def || (add && !gw)) { fail(1, "умею только маршрут по умолчанию: ip route %s default via 192.168.1.1", add ? "add" : "del"); return; }
    net::Netif* n = dev ? netByName(dev) : nullptr;
    for (int i = 0; !n && i < net::ifCount(); ++i) {
        net::Netif* c = net::ifAt(i);
        if (c->configured && (add ? ((c->ip ^ gw) & c->mask) == 0 : c->gw != 0)) n = c;
    }
    if (!n || !n->configured) { fail(2, "шлюз не в нашей сети"); return; }
    if (!rootOnly()) return;
    net::setGateway(n, add ? gw : 0);
}

const char* neighState(const net::Neighbour& e) { return !e.known ? "INCOMPLETE" : e.ageMs < 60000 ? "REACHABLE" : "STALE"; }

void ipNeighShow() {
    net::Neighbour e[32]; int n = net::neighbours(e, 32);
    for (int i = 0; i < n; ++i) {
        char m[18]; net::macStr(e[i].mac, m);
        prIp(e[i].ip); pr(" dev "); prc(term::C_INFO, e[i].nif->name);
        if (e[i].known) { pr(" lladdr "); prc(term::C_WARN, m); }
        pr(" "); prc(e[i].known ? term::C_OK : term::C_DIM, neighState(e[i])); pr("\n");
    }
}

const char IP_HELP[] =
    "ip [-br] [-s] [-4] ОБЪЕКТ [КОМАНДА]   (слова можно сокращать: ip a, ip r, ip n)\n"
    "  ip addr [show] [dev eth0]            адреса интерфейсов\n"
    "  ip addr add 192.168.1.5/24 dev eth0  задать адрес вручную;  del - убрать\n"
    "  ip link [show]                       интерфейсы без адресов\n"
    "  ip link set eth0 up|down             включить или выключить, mtu N - размер пакета\n"
    "  ip route [show]                      маршруты;  ip route get 1.1.1.1 - куда пойдёт пакет\n"
    "  ip route add default via 192.168.1.1  шлюз;  del default - убрать\n"
    "  ip neigh                             соседи (ARP);  ip neigh flush - забыть\n"
    "  ip dhcp [eth0]                       запросить адрес заново\n"
    "  ip set eth0 адрес/24 шлюз [dns]      всё сразу одной командой\n";

void ipLinkSet(const char* const* v, int n) {
    const char* dev = nullptr; int state = -1, mtu = 0;
    for (int i = 0; i < n; ++i) {
        if (streq(v[i], "dev") && i + 1 < n) dev = v[++i];
        else if (streq(v[i], "up")) state = 1;
        else if (streq(v[i], "down")) state = 0;
        else if (streq(v[i], "mtu") && i + 1 < n) { if (!parseNum(v[++i], mtu) || mtu < 576 || mtu > 1500) { fail(1, "mtu от 576 до 1500"); return; } }
        else dev = v[i];
    }
    net::Netif* nif = dev ? netByName(dev) : nullptr;
    if (!nif) { fail(1, "интерфейса %s нет", dev ? dev : "без имени"); return; }
    if (!rootOnly()) return;
    if (mtu) nif->mtu = mtu;
    if (state >= 0) net::setDown(nif, !state);
}

void xIpLinux() {
    if (g_argc >= 2 && (streq(g_argv[1], "dhcp") || streq(g_argv[1], "set"))) { xIp(); return; }
    IpOpts o; const char* v[16]; int n = 0;
    for (int i = 1; i < g_argc && n < 16; ++i) {
        const char* a = g_argv[i];
        if (n || a[0] != '-') { v[n++] = a; continue; }
        while (*a == '-') ++a;
        if (streq(a, "br") || streq(a, "brief")) o.brief = true;
        else if (streq(a, "s") || streq(a, "stats") || streq(a, "statistics")) o.stats = true;
        else if (streq(a, "6")) o.v6 = true;
        else if (streq(a, "4") || streq(a, "c") || streq(a, "color") || streq(a, "d") || streq(a, "o")) {}
        else if (streq(a, "V")) { pr("ip из ЫвакОС, ключи как у iproute2\n"); return; }
        else { if (!streq(a, "help") && !streq(a, "h")) g_status = 1; pr(IP_HELP); return; }
    }
    if (!n || streq(v[0], "help")) { pr(IP_HELP); return; }
    const char* cmd = n > 1 ? v[1] : "show";
    bool show = abbr(cmd, "show") || streq(cmd, "list") || streq(cmd, "ls") || streq(cmd, "lst");
    const char* dev = n > 3 && streq(v[2], "dev") ? v[3] : n > 2 ? v[2] : nullptr;
    if (show && dev && streq(dev, "dev")) dev = nullptr;
    if (abbr(v[0], "address")) {
        if (show) ipShow(dev, true, o);
        else if (abbr(cmd, "add") || streq(cmd, "replace")) ipAddrChange(true);
        else if (abbr(cmd, "delete")) ipAddrChange(false);
        else if (streq(cmd, "flush")) { net::Netif* nif = dev ? netByName(dev) : nullptr; if (!nif) fail(1, "какой интерфейс?"); else if (rootOnly()) net::clearAddress(nif); }
        else if (streq(cmd, "dev") && n > 2) ipShow(v[2], true, o);
        else fail(1, "команда %s непонятна, справка: ip help", cmd);
    } else if (abbr(v[0], "link")) {
        if (show) ipShow(dev, false, o);
        else if (streq(cmd, "set")) ipLinkSet(v + 2, n - 2);
        else fail(1, "команда %s непонятна, справка: ip help", cmd);
    } else if (abbr(v[0], "route")) {
        if (o.v6) return;
        if (show) ipRouteShow(dev);
        else if (streq(cmd, "get")) ipRouteGet(n > 2 ? v[2] : nullptr);
        else if (abbr(cmd, "add") || streq(cmd, "replace") || streq(cmd, "change")) ipRouteChange(true);
        else if (abbr(cmd, "delete")) ipRouteChange(false);
        else fail(1, "команда %s непонятна, справка: ip help", cmd);
    } else if (abbr(v[0], "neighbour") || abbr(v[0], "neighbor")) {
        if (show) ipNeighShow();
        else if (streq(cmd, "flush")) { if (rootOnly()) net::forgetNeighbours(); }
        else fail(1, "команда %s непонятна, справка: ip help", cmd);
    } else fail(1, "объекта %s нет, справка: ip help", v[0]);
}

void ifconfigShow(const net::Netif* n) {
    bool lo = isLo(n);
    prc(term::C_INFO, n->name); pf(": flags=%d<", lo ? 73 : n->down ? 4098 : n->link ? 4163 : 4099);
    pr(lo ? "UP,LOOPBACK,RUNNING" : n->down ? "BROADCAST,MULTICAST" : n->link ? "UP,BROADCAST,RUNNING,MULTICAST" : "UP,BROADCAST,MULTICAST");
    pf(">  mtu %d\n", n->mtu);
    if (n->configured) {
        pr("        inet "); prIp(n->ip); pr("  netmask "); prIp(n->mask);
        if (!lo) { pr("  broadcast "); prIp(n->ip | ~n->mask); }
        pr("\n");
    }
    if (!lo) { char m[18]; net::macStr(n->mac, m); pf("        ether %s  (%s)\n", m, n->desc); }
    char a[16], b[16]; humanStr(n->rxBytes, a); humanStr(n->txBytes, b);
    pf("        RX packets %lu  bytes %lu (%s)  dropped %lu\n", n->rxPackets, n->rxBytes, a, n->rxDrops);
    pf("        TX packets %lu  bytes %lu (%s)  errors %lu\n\n", n->txPackets, n->txBytes, b, n->txErrors);
}

void xIfconfig() {
    const char* dev = g_argc > 1 && g_argv[1][0] != '-' ? g_argv[1] : nullptr;
    if (dev && g_argc > 2) {
        net::Netif* n = netByName(dev);
        if (!n) { fail(1, "интерфейса %s нет", dev); return; }
        if (!rootOnly()) return;
        if (streq(g_argv[2], "up") || streq(g_argv[2], "down")) { net::setDown(n, streq(g_argv[2], "down")); return; }
        u32 ip, mask; int bits;
        if (!parseCidr(g_argv[2], ip, bits, 24)) { fail(1, "непонятный адрес: %s", g_argv[2]); return; }
        mask = bitsMask(bits);
        for (int i = 3; i + 1 < g_argc; ++i) if (streq(g_argv[i], "netmask") && !net::parseIp(g_argv[i + 1], mask)) { fail(1, "непонятная маска"); return; }
        net::setStatic(n, ip, mask, n->gw && ((n->gw ^ ip) & mask) == 0 ? n->gw : 0, n->dns);
        return;
    }
    bool any = false;
    for (int i = 1; netAt(i); ++i) if (!dev || streq(dev, netAt(i)->name)) { ifconfigShow(netAt(i)); any = true; }
    if (!any) fail(1, "интерфейса %s нет", dev);
}

void xRoute() {
    if (g_argc > 1 && (streq(g_argv[1], "add") || streq(g_argv[1], "del"))) { ipRouteChange(streq(g_argv[1], "add")); return; }
    pf("%-16s%-16s%-16s%-6s%-7s%s\n", "Destination", "Gateway", "Genmask", "Flags", "Metric", "Iface");
    const net::Netif* def = net::primary();
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < net::ifCount(); ++i) {
            const net::Netif* n = net::ifAt(i);
            if (!n->configured || (!pass && !n->gw)) continue;
            char d[20], g[20], m[20];
            net::ipStr(pass ? n->ip & n->mask : 0, d); net::ipStr(pass ? 0 : n->gw, g); net::ipStr(pass ? n->mask : 0, m);
            pf("%-16s%-16s%-16s%-6s%-7d%s\n", d, g, m, pass ? "U" : "UG", n == def ? 100 : 101 + i, n->name);
        }
}

void xArp() {
    net::Neighbour e[32]; int n = net::neighbours(e, 32);
    pf("%-24s%-9s%-20s%-7s%s\n", "Address", "HWtype", "HWaddress", "Flags", "Iface");
    for (int i = 0; i < n; ++i) {
        char a[20], m[18]; net::ipStr(e[i].ip, a); net::macStr(e[i].mac, m);
        pf("%-24s%-9s%-20s%-7s%s\n", a, "ether", e[i].known ? m : "(incomplete)", e[i].known ? "C" : "", e[i].nif->name);
    }
}

const char* portName(u16 p) {
    switch (p) { case 21: return "ftp"; case 22: return "ssh"; case 25: return "smtp"; case 53: return "domain"; case 80: return "http"; case 110: return "pop3";
                 case 143: return "imap"; case 443: return "https"; case 993: return "imaps"; case 3306: return "mysql"; case 5432: return "postgresql"; default: return nullptr; }
}

void xSs() {
    bool netstat = streq(g_argv[0], "netstat");
    bool all = false, listenOnly = false, numeric = false, route = false, ifs = false, udpOnly = false, tcp = false;
    Operands ops;
    if (!getopts(g_argv[0], "", nullptr, 0, ops, [&](char c, const char* l, const char*) {
        if (l) { if (streq(l, "all")) c = 'a'; else if (streq(l, "listening")) c = 'l'; else if (streq(l, "numeric")) c = 'n'; else if (streq(l, "tcp")) c = 't'; else if (streq(l, "udp")) c = 'u'; }
        switch (c) {
            case 'a': all = true; return true;      case 'l': listenOnly = true; return true;
            case 'n': numeric = true; return true;  case 't': tcp = true; return true;
            case 'u': udpOnly = true; return true;  case 'r': route = true; return true;
            case 'i': ifs = true; return true;
            case 'p': case 'e': case 'o': case 'm': case '4': case 'H': case 'x': case 'w': return true;
        }
        return false;
    })) { g_status = 1; return; }
    if (netstat && route) { int c = g_argc; g_argc = 1; xRoute(); g_argc = c; return; }
    if (netstat && ifs) { IpOpts o; o.stats = true; ipShow(nullptr, false, o); return; }
    constexpr int MAX = 96;
    net::Socket* s = static_cast<net::Socket*>(heap::kmalloc(sizeof(net::Socket) * MAX));
    if (!s) { fail(1, "нет памяти"); return; }
    int n = udpOnly && !tcp ? 0 : net::sockets(s, MAX);
    if (netstat) pf("Proto Recv-Q Send-Q %-24s%-24s%s\n", "Local Address", "Foreign Address", "State");
    else pf("%-12s%-8s%-8s%-26s%s\n", "State", "Recv-Q", "Send-Q", "Local Address:Port", "Peer Address:Port");
    auto addr = [&](u32 ip, u16 port, bool any, char* out, int cap) {
        char a[20]; net::ipStr(ip, a);
        const char* nm = numeric ? nullptr : portName(port);
        if (any) sf(out, cap, "%s:*", "0.0.0.0");
        else if (nm) sf(out, cap, "%s:%s", a, nm);
        else sf(out, cap, "%s:%u", a, (u32)port);
    };
    for (int i = 0; i < n; ++i) {
        if (listenOnly ? !s[i].listening : (!all && s[i].listening)) continue;
        char l[40], r[40];
        addr(s[i].lip, s[i].lport, false, l, 40); addr(s[i].rip, s[i].rport, s[i].listening, r, 40);
        if (netstat) pf("tcp   %6u %6u %-24s%-24s%s\n", s[i].recvQ, s[i].sendQ, l, r, streq(s[i].state, "ESTAB") ? "ESTABLISHED" : s[i].state);
        else pf("%-12s%-8u%-8u%-26s%s\n", s[i].state, s[i].recvQ, s[i].sendQ, l, r);
    }
    heap::kfree(s);
}

void xTraceroute() {
    int maxHops = 30, tries = 3, wait = 2000; const char* host = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-m") && i + 1 < g_argc) parseNum(g_argv[++i], maxHops);
        else if (streq(g_argv[i], "-q") && i + 1 < g_argc) parseNum(g_argv[++i], tries);
        else if (streq(g_argv[i], "-w") && i + 1 < g_argc) { int s = 2; parseNum(g_argv[++i], s); wait = s * 1000; }
        else if (g_argv[i][0] != '-') host = g_argv[i];
    }
    if (!host) { pr("traceroute [-m хопов] [-q попыток] [-w секунд] <адрес>\n"); g_status = 2; return; }
    if (maxHops < 1 || maxHops > 255) maxHops = 30;
    if (tries < 1 || tries > 10) tries = 3;
    if (wait < 1000 || wait > 60000) wait = 2000;
    u32 ip;
    if (!net::resolve(host, ip)) { fail(2, "%s: %s", host, net::lastError()); return; }
    char a[20]; net::ipStr(ip, a);
    pf("traceroute to %s (%s), %d hops max, 64 byte packets\n", host, a, maxHops);
    for (int h = 1; h <= maxHops && !g_cancel; ++h) {
        pf("%2d ", h);
        u32 last = 0; bool done = false;
        for (int t = 0; t < tries && !g_cancel; ++t) {
            u32 from = 0; bool d = false;
            int ms = net::probe(ip, h, wait, &from, &d);
            if (ms < 0) { pr(" *"); continue; }
            if (from != last) { pr(" "); prIp(from); last = from; }
            pf("  %d ms", ms);
            if (d) done = true;
        }
        pr("\n");
        if (done) return;
    }
}

// Подключиться к host:port. Меньше 0 - не вышло, об ошибке уже сказано.
int dial(const char* host, int port, int timeoutMs) {
    u32 ip;
    if (!net::resolve(host, ip)) { fail(1, "%s: %s", host, net::lastError()); return -1; }
    int s = net::tcpConnect(ip, (u16)port, timeoutMs);
    if (s < 0) fail(1, "%s:%d: %s", host, port, net::lastError());
    return s;
}

void ncPipe(int s, int idleMs) {
    if (g_stdin && g_stdinLen) {
        for (u64 at = 0; at < g_stdinLen && !g_cancel;) {
            int k = g_stdinLen - at > 16384 ? 16384 : (int)(g_stdinLen - at);
            int w = net::tcpSend(s, g_stdin + at, k);
            if (w <= 0) { fail(1, "%s", net::lastError()); return; }
            at += (u64)w;
        }
    }
    char buf[2048];
    u64 last = pit::ticks(), hz = pit::hz() ? pit::hz() : 1000;
    while (!g_cancel) {
        int k = net::tcpRecv(s, buf, sizeof(buf), 200);
        if (k > 0) { prN(buf, (u64)k); last = pit::ticks(); continue; }
        if (k != -2) return;
        if (idleMs && (pit::ticks() - last) * 1000 / hz > (u64)idleMs) return;
    }
}

void xNc() {
    bool scan = false, listen = false, verbose = false; int wait = 0; Operands ops;
    if (!getopts("nc", "wp", nullptr, 0, ops, [&](char c, const char*, const char* v) {
        switch (c) {
            case 'z': scan = true; return true;  case 'l': listen = true; return true;
            case 'v': verbose = true; return true; case 'n': case 'N': case '4': return true;
            case 'w': return parseNum(v, wait) && wait >= 0;
            case 'p': ops.add(v); return true;
        }
        return false;
    })) { g_status = 1; return; }
    if (listen) {
        int port = 0;
        if (!ops.n || !parseNum(ops.v[ops.n - 1], port) || port < 1 || port > 65535) { fail(1, "нужно так: nc -l 8000"); return; }
        int l = net::tcpListen(0, (u16)port, 1);
        if (l < 0) { fail(1, "порт %d занят", port); return; }
        if (verbose) pf("слушаю порт %d\n", port);
        int s = -1; u32 ip = 0; u16 rp = 0;
        while (!g_cancel && (s = net::tcpAccept(l, &ip, &rp)) < 0) sched::nap(20);
        if (s >= 0) {
            if (verbose) { pr("соединение от "); prIp(ip); pr("\n"); }
            ncPipe(s, wait * 1000);
            net::tcpClose(s);
        }
        net::tcpUnlisten(l);
        return;
    }
    int from = 0, to = 0; const char* dash = nullptr;
    if (ops.n >= 2) for (const char* p = ops.v[1]; *p; ++p) if (*p == '-') dash = p;
    char first[8] = {};
    if (ops.n >= 2) { int k = 0; for (const char* p = ops.v[1]; *p && p != dash && k < 7; ++p) first[k++] = *p; }
    if (ops.n < 2 || !parseNum(first, from) || (dash && !parseNum(dash + 1, to)) || from < 1 || from > 65535) {
        pr("nc <адрес> <порт>          соединиться (вход берётся из конвейера)\n"
           "nc -z [-v] <адрес> 20-100  какие порты открыты\n"
           "nc -l <порт>               ждать соединения\n"); g_status = 1; return;
    }
    if (!dash) to = from;
    if (to > 65535) to = 65535;
    if (!scan) {
        int s = dial(ops.v[0], from, wait ? wait * 1000 : 10000);
        if (s < 0) return;
        ncPipe(s, wait * 1000);
        net::tcpClose(s);
        return;
    }
    u32 ip; bool any = false;
    if (!net::resolve(ops.v[0], ip)) { fail(1, "%s: %s", ops.v[0], net::lastError()); return; }
    for (int p = from; p <= to && !g_cancel; ++p) {
        int s = net::tcpConnect(ip, (u16)p, wait ? wait * 1000 : 1000);
        if (s >= 0) {
            net::tcpClose(s); any = true;
            const char* nm = portName((u16)p);
            pf("%s %d (%s) открыт\n", ops.v[0], p, nm ? nm : "?");
        } else if (verbose) pf("%s %d закрыт\n", ops.v[0], p);
    }
    if (!any) g_status = 1;
}

struct DnsType { const char* name; u16 id; };
constexpr DnsType DNS_TYPES[] = { { "A", 1 }, { "NS", 2 }, { "CNAME", 5 }, { "SOA", 6 }, { "PTR", 12 }, { "MX", 15 }, { "TXT", 16 }, { "AAAA", 28 }, { "SRV", 33 }, { "CAA", 257 } };
const char* dnsTypeName(u16 id) { for (auto& t : DNS_TYPES) if (t.id == id) return t.name; return "?"; }
u16 dnsTypeId(const char* s) {
    char up[8]; int k = 0;
    for (; s[k] && k < 7; ++k) up[k] = s[k] >= 'a' && s[k] <= 'z' ? (char)(s[k] - 32) : s[k];
    up[k] = 0;
    for (auto& t : DNS_TYPES) if (streq(t.name, up)) return t.id;
    return 0;
}

// Имя из ответа DNS с учётом ссылок назад. Возвращает место после имени или -1.
int dnsName(const u8* d, int n, int at, char* out, int cap) {
    int k = 0, next = -1;
    for (int hops = 0; hops < 128; ++hops) {
        if (at >= n) return -1;
        int l = d[at];
        if ((l & 0xC0) == 0xC0) {
            if (at + 1 >= n) return -1;
            if (next < 0) next = at + 2;
            at = (l & 0x3F) << 8 | d[at + 1];
            continue;
        }
        ++at;
        if (!l) { if (!k && cap > 1) out[k++] = '.'; out[k] = 0; return next < 0 ? at : next; }
        if (l > 63 || at + l > n) return -1;
        for (int i = 0; i < l && k < cap - 2; ++i) out[k++] = d[at + i] >= 32 && d[at + i] < 127 ? (char)d[at + i] : '?';
        if (k < cap - 1) out[k++] = '.';
        at += l;
    }
    return -1;
}

int dnsQuery(u8* q, const char* name, u16 type) {
    static u16 id = 0x4400;
    memset(q, 0, 12);
    ++id; q[0] = (u8)(id >> 8); q[1] = (u8)id; q[2] = 1; q[5] = 1;
    int k = 12;
    while (*name) {
        int l = 0; while (name[l] && name[l] != '.') ++l;
        if (l > 63 || k + l > 270) return -1;
        if (l) { q[k++] = (u8)l; memcpy(q + k, name, (u64)l); k += l; }
        name += l; if (*name == '.') ++name;
    }
    q[k++] = 0; q[k++] = (u8)(type >> 8); q[k++] = (u8)type; q[k++] = 0; q[k++] = 1;
    return k;
}

// Данные записи словами, как в dig.
void dnsData(const u8* d, int n, u16 type, int at, int len, char* out, int cap) {
    char nm[256]; const u8* p = d + at;
    out[0] = 0;
    auto be = [&](int o) { return (u32)(p[o] << 8 | p[o + 1]); };
    if (type == 1 && len == 4) { sf(out, cap, "%d.%d.%d.%d", p[0], p[1], p[2], p[3]); return; }
    if (type == 28 && len == 16) {
        // Самая длинная цепочка нулей сворачивается в "::".
        int bs = -1, bl = 1, k = 0;
        for (int i = 0; i < 8;) { int j = i; while (j < 8 && !be(j * 2)) ++j; if (j - i > bl) { bs = i; bl = j - i; } i = j > i ? j : i + 1; }
        for (int i = 0; i < 8; ++i) {
            if (i == bs) { k += sf(out + k, cap - k, "::"); i += bl - 1; continue; }
            k += sf(out + k, cap - k, i && i != bs + bl ? ":%x" : "%x", be(i * 2));
        }
        return;
    }
    if (type == 2 || type == 5 || type == 12) { if (dnsName(d, n, at, nm, 256) > 0) sf(out, cap, "%s", nm); return; }
    if (type == 15 && len > 2) { if (dnsName(d, n, at + 2, nm, 256) > 0) sf(out, cap, "%u %s", be(0), nm); return; }
    if (type == 33 && len > 6) { if (dnsName(d, n, at + 6, nm, 256) > 0) sf(out, cap, "%u %u %u %s", be(0), be(2), be(4), nm); return; }
    if (type == 6) {
        char m2[256]; int a = dnsName(d, n, at, nm, 256), b = a > 0 ? dnsName(d, n, a, m2, 256) : -1;
        if (b > 0 && b + 4 <= n) sf(out, cap, "%s %s %u", nm, m2, (u32)d[b] << 24 | (u32)d[b + 1] << 16 | (u32)d[b + 2] << 8 | d[b + 3]);
        return;
    }
    if (type == 16) {
        int k = 0;
        for (int i = 0; i < len;) {
            int l = p[i++]; if (l > len - i) l = len - i;
            if (k < cap - 3) { if (k) out[k++] = ' '; out[k++] = '"'; }
            for (int j = 0; j < l && k < cap - 2; ++j) out[k++] = p[i + j] >= 32 ? (char)p[i + j] : '?';
            if (k < cap - 1) out[k++] = '"';
            i += l;
        }
        out[k] = 0;
        return;
    }
    sf(out, cap, "(%d байт)", len);
}

void xDig() {
    bool look = streq(g_argv[0], "nslookup"), shortOut = false;
    u32 server = 0; u16 type = 1; const char* name = nullptr; char rev[80];
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (a[0] == '@') { if (!net::resolve(a + 1, server)) { fail(1, "не нашёл сервер %s", a + 1); return; } }
        else if (streq(a, "+short")) shortOut = true;
        else if (a[0] == '+') {}
        else if (streq(a, "-t") && i + 1 < g_argc) { type = dnsTypeId(g_argv[++i]); if (!type) { fail(1, "типа %s не знаю", g_argv[i]); return; } }
        else if (streq(a, "-x") && i + 1 < g_argc) name = g_argv[++i];
        else if (a[0] == '-') {}
        else if (name && look) { if (!net::resolve(a, server)) { fail(1, "не нашёл сервер %s", a); return; } }
        else if (dnsTypeId(a) && (name || i + 1 < g_argc)) type = dnsTypeId(a);
        else name = a;
    }
    if (!name) { pr("dig [@сервер] <имя> [A|AAAA|MX|NS|TXT|CNAME|SOA|SRV|PTR] [+short], dig -x <адрес>\n"); g_status = 1; return; }
    u32 ip;
    if (net::parseIp(name, ip)) { sf(rev, 80, "%u.%u.%u.%u.in-addr.arpa", ip & 255, ip >> 8 & 255, ip >> 16 & 255, ip >> 24); name = rev; type = 12; }
    if (!server) { const net::Netif* p = net::primary(); server = p && p->dns ? p->dns : 0x01010101; }
    u8 q[300]; int ql = dnsQuery(q, name, type);
    if (ql < 0) { fail(1, "слишком длинное имя"); return; }
    u8* d = static_cast<u8*>(heap::kmalloc(1500));
    if (!d) return;
    u64 t0 = pit::ticks(), hz = pit::hz() ? pit::hz() : 1000;
    int n = -1;
    for (int t = 0; t < 3 && n < 0 && !g_cancel; ++t) n = net::udpAsk(server, 53, q, ql, d, 1500, 2000);
    u64 ms = (pit::ticks() - t0) * 1000 / hz;
    if (n < 12 || d[0] != q[0] || d[1] != q[1]) { heap::kfree(d); fail(9, "сервер имён не ответил"); return; }
    static const char* const RC[] = { "NOERROR", "FORMERR", "SERVFAIL", "NXDOMAIN", "NOTIMP", "REFUSED" };
    int rc = d[3] & 15, cnt[4]; for (int i = 0; i < 4; ++i) cnt[i] = d[4 + i * 2] << 8 | d[5 + i * 2];
    if (rc) g_status = look ? 1 : 0;
    char nm[256], val[600];
    if (look) { pr("Server:         "); prIp(server); pr("\nAddress:        "); prIp(server); pr("#53\n\n"); if (rc) pf("** server can't find %s: %s\n", name, RC[rc < 6 ? rc : 2]); }
    else if (!shortOut) {
        pf("; <<>> dig ЫвакОС <<>> %s %s\n;; ->>HEADER<<- opcode: QUERY, status: %s, id: %d\n", name, dnsTypeName(type), rc < 6 ? RC[rc] : "?", d[0] << 8 | d[1]);
        pf(";; QUERY: %d, ANSWER: %d, AUTHORITY: %d, ADDITIONAL: %d\n\n", cnt[0], cnt[1], cnt[2], cnt[3]);
    }
    int at = 12;
    for (int i = 0; i < cnt[0] && at > 0; ++i) {
        at = dnsName(d, n, at, nm, 256);
        if (at < 0 || at + 4 > n) { at = -1; break; }
        if (!look && !shortOut) pf(";; QUESTION SECTION:\n;%-30s IN  %s\n", nm, dnsTypeName((u16)(d[at] << 8 | d[at + 1])));
        at += 4;
    }
    for (int sec = 1; sec < 3 && at > 0; ++sec) {
        if (!look && !shortOut && cnt[sec]) pf("\n;; %s SECTION:\n", sec == 1 ? "ANSWER" : "AUTHORITY");
        for (int i = 0; i < cnt[sec] && at > 0; ++i) {
            at = dnsName(d, n, at, nm, 256);
            if (at < 0 || at + 10 > n) { at = -1; break; }
            u16 ty = (u16)(d[at] << 8 | d[at + 1]);
            u32 ttl = (u32)d[at + 4] << 24 | (u32)d[at + 5] << 16 | (u32)d[at + 6] << 8 | d[at + 7];
            int len = d[at + 8] << 8 | d[at + 9];
            at += 10;
            if (len > n - at) { at = -1; break; }
            dnsData(d, n, ty, at, len, val, sizeof(val));
            at += len;
            if (look) { if (sec == 1) pf("Name:   %s\n%s %s\n", nm, ty == 1 || ty == 28 ? "Address:" : dnsTypeName(ty), val); }
            else if (shortOut) { if (sec == 1) pf("%s\n", val); }
            else pf("%-31s %-7u IN  %-6s %s\n", nm, ttl, dnsTypeName(ty), val);
        }
    }
    heap::kfree(d);
    if (!look && !shortOut) { pf("\n;; Query time: %lu msec\n;; SERVER: ", ms); prIp(server); pf("#53\n;; MSG SIZE rcvd: %d\n", n); }
}

void xWhois() {
    const char* name = argN(0); const char* server = "whois.iana.org";
    for (int i = 1; i + 1 < g_argc; ++i) if (streq(g_argv[i], "-h")) { server = g_argv[i + 1]; name = i + 2 < g_argc ? g_argv[i + 2] : i > 1 ? g_argv[1] : nullptr; }
    if (!name) { pr("whois [-h сервер] <домен или адрес>\n"); g_status = 1; return; }
    char srv[128]; strcpyN(srv, server, sizeof(srv));
    // whois.iana.org отвечает, у кого спрашивать дальше ("refer:"), и мы спрашиваем там.
    for (int hop = 0; hop < 2; ++hop) {
        int s = dial(srv, 43, 10000);
        if (s < 0) return;
        char q[300]; int ql = sf(q, sizeof(q), "%s\r\n", name);
        Str text; char buf[2048]; int k;
        net::tcpSend(s, q, ql);
        while (!g_cancel && text.n < 512 * 1024 && (k = net::tcpRecv(s, buf, sizeof(buf), 10000)) > 0) text.add(buf, k);
        net::tcpClose(s);
        char ref[128]; ref[0] = 0;
        if (!hop && streq(srv, "whois.iana.org"))
            forLines(text.c(), (u64)text.n, [&](const char* l, int n) {
                if (n < 7 || strncmp(l, "refer:", 6) || ref[0]) return;
                int i = 6; while (i < n && l[i] == ' ') ++i;
                int o = 0; while (i < n && l[i] > ' ' && o < 127) ref[o++] = l[i++];
                ref[o] = 0;
            });
        if (!text.n) { fail(1, "%s ничего не ответил", srv); return; }
        if (!ref[0]) {
            for (int i = 0; i < text.n; ++i) if (text.d[i] != '\r') prN(text.d + i, 1);
            return;
        }
        strcpyN(srv, ref, sizeof(srv));
    }
}

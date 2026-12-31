// ЫвакОС - сетевые команды терминала: ip, ping, host, wget/curl, dmesg.

u64 msNow() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

void prIp(u32 ip) { char b[16]; net::ipStr(ip, b); pr(b); }

int maskBits(u32 m) { int n = 0; while (m & 0x80000000u) { ++n; m <<= 1; } return n; }

void xIp() {
    if (g_argc >= 2 && streq(g_argv[1], "dhcp")) {
        for (int i = 0; i < net::ifCount(); ++i) {
            net::Netif* n = net::ifAt(i);
            if (g_argc >= 3 && !streq(g_argv[2], n->name)) continue;
            net::renew(n);
            pr(n->name); pr(": запрошен адрес по DHCP\n");
        }
        return;
    }
    if (g_argc >= 2 && streq(g_argv[1], "set")) {
        if (g_argc < 5) { pr("ip set <имя> A.B.C.D/NN ШЛЮЗ [DNS]\n"); g_status = 1; return; }
        net::Netif* n = nullptr;
        for (int i = 0; i < net::ifCount(); ++i) if (streq(net::ifAt(i)->name, g_argv[2])) n = net::ifAt(i);
        if (!n) { prc(term::C_ERROR, "нет такого интерфейса\n"); g_status = 1; return; }
        char a[32]; int k = 0; const char* s = g_argv[3];
        while (*s && *s != '/' && k < 31) a[k++] = *s++;
        a[k] = 0;
        int bits = 24;
        if (*s == '/') { bits = 0; ++s; while (*s >= '0' && *s <= '9') bits = bits * 10 + (*s++ - '0'); }
        u32 ip, gw, dns = 0;
        if (!net::parseIp(a, ip) || !net::parseIp(g_argv[4], gw) || bits < 1 || bits > 32 ||
            (g_argc >= 6 && !net::parseIp(g_argv[5], dns))) { prc(term::C_ERROR, "непонятный адрес\n"); g_status = 1; return; }
        u32 mask = bits == 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> bits);
        net::setStatic(n, ip, mask, gw, dns ? dns : gw);
        pr(n->name); pr(": адрес задан вручную\n");
        return;
    }
    if (net::ifCount() == 0) {
        prc(term::C_WARN, "Сетевых интерфейсов нет.\n");
        pr("Подключите кабель Ethernet (Intel e1000/I217/I219) или телефон по USB в режиме модема.\n");
        return;
    }
    for (int i = 0; i < net::ifCount(); ++i) {
        net::Netif* n = net::ifAt(i);
        prc(term::C_BOLD, n->name); pr(": "); pr(n->desc);
        if (n->link) prc(term::C_OK, "  [связь есть]"); else prc(term::C_WARN, "  [связи нет]");
        pr("\n");
        char m[18]; net::macStr(n->mac, m);
        pr("    MAC "); pr(m); pr(", MTU "); prU64((u64)n->mtu); pr("\n");
        if (n->configured) {
            pr("    адрес "); prIp(n->ip); pr("/"); prU64((u64)maskBits(n->mask));
            pr(", шлюз "); prIp(n->gw); pr(", DNS "); prIp(n->dns);
            if (n->dns2) { pr(" "); prIp(n->dns2); }
            pr(n->dhcpState < 0 ? "  (вручную)" : "  (DHCP)");
            pr("\n");
        } else if (n->link) pr("    адреса пока нет - жду DHCP\n");
        pr("    принято "); prU64(n->rxPackets); pr(" пак. ("); prU64(n->rxBytes / 1024); pr(" КБ), отправлено ");
        prU64(n->txPackets); pr(" пак. ("); prU64(n->txBytes / 1024); pr(" КБ)");
        if (n->rxDrops || n->txErrors) { pr(", потерь "); prU64(n->rxDrops + n->txErrors); }
        pr("\n");
    }
}

void xPing() {
    const char* host = nullptr;
    int count = 4;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-c") && i + 1 < g_argc) { count = 0; for (const char* p = g_argv[++i]; *p >= '0' && *p <= '9'; ++p) count = count * 10 + (*p - '0'); }
        else if (streq(g_argv[i], "-t")) count = 1000000;
        else host = g_argv[i];
    }
    if (!host) { pr("ping [-c N] [-t] <адрес или имя>\n"); g_status = 1; return; }
    if (count < 1) count = 1;
    u32 ip;
    if (!net::resolve(host, ip)) { prc(term::C_ERROR, "ping: "); prc(term::C_ERROR, host); prc(term::C_ERROR, " - "); prc(term::C_ERROR, net::lastError()); pr("\n"); g_status = 2; return; }
    pr("PING "); pr(host); pr(" ("); prIp(ip); pr("): 56 байт данных\n");
    int sent = 0, got = 0; u64 sum = 0, mn = ~0ull, mx = 0;
    for (int seq = 1; seq <= count && !g_cancel; ++seq) {
        int ttl = 0;
        int ms = net::ping(ip, 2000, seq, &ttl);
        ++sent;
        if (ms >= 0) {
            ++got; sum += (u64)ms; if ((u64)ms < mn) mn = (u64)ms; if ((u64)ms > mx) mx = (u64)ms;
            pr("64 байт от "); prIp(ip); pr(": icmp_seq="); prU64((u64)seq); pr(" ttl="); prU64((u64)ttl);
            pr(" время="); prU64((u64)ms); pr(" мс\n");
        } else { prc(term::C_WARN, "нет ответа: icmp_seq="); prU64((u64)seq); pr("\n"); }

        if (seq < count) { u64 hz = pit::hz() ? pit::hz() : 1000, s = pit::ticks(); while (!g_cancel && (pit::ticks() - s) * 1000 / hz < (u64)(ms >= 0 ? 1000 - (ms < 1000 ? ms : 999) : 0)) sched::yield(); }
    }
    pr("--- "); pr(host); pr(": отправлено "); prU64((u64)sent); pr(", получено "); prU64((u64)got);
    pr(", потеряно "); prU64(sent ? (u64)(sent - got) * 100 / (u64)sent : 0); pr("%");
    if (got) { pr(", время мин/сред/макс = "); prU64(mn); pr("/"); prU64(sum / (u64)got); pr("/"); prU64(mx); pr(" мс"); }
    pr("\n");
    if (!got) g_status = 1;
}

void xHost() {
    const char* h = argN(0);
    if (!h) { pr("host <имя> [tcp]\n"); g_status = 1; return; }
    u32 ip;
    bool tcp = argN(1) && streq(argN(1), "tcp");
    if (net::tcpRedirectPort()) pr("VPN включён: спрашиваю 1.1.1.1 по TCP через VPN\n");
    if (!net::resolve(h, ip, 5000, tcp)) { prc(term::C_ERROR, h); prc(term::C_ERROR, ": "); prc(term::C_ERROR, net::lastError()); pr("\n"); g_status = 1; return; }
    pr(h); pr(" - адрес "); prIp(ip); pr("\n");
}

struct WgetCtx { u64 lastShown = 0; u64 t0 = 0; };
bool wgetProgress(void* c, u64 got, u64 total) {
    WgetCtx* w = static_cast<WgetCtx*>(c);
    u64 now = msNow();
    if (now - w->lastShown >= 1000) {
        w->lastShown = now;
        prc(term::C_DIM, "  получено "); prU64(got / 1024); pr(" КБ");
        if (total) { pr(" из "); prU64(total / 1024); pr(" КБ ("); prU64(got * 100 / total); pr("%)"); }
        pr("\n");
    }
    return !g_cancel;
}

void fetchCmd(bool curl) {
    const char* url = nullptr; const char* outName = nullptr;
    bool quiet = false, headers = false;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if ((streq(a, "-O") || streq(a, "-o")) && i + 1 < g_argc) outName = g_argv[++i];
        else if (streq(a, "-q") || streq(a, "-s")) quiet = true;
        else if (streq(a, "-i") || streq(a, "-I")) headers = true;
        else url = a;
    }
    if (!url) { pr(curl ? "curl [-o файл] [-i] <адрес>\n" : "wget [-O файл] [-q] <адрес>\n"); g_status = 1; return; }
    net::http::Response r;
    net::http::Options o;
    WgetCtx ctx; ctx.t0 = msNow();
    if (!quiet && !curl) { o.progress = wgetProgress; o.ctx = &ctx; }
    else { o.progress = [](void*, u64, u64) { return !g_cancel; }; }
    if (!quiet && !curl) { pr("Скачиваю "); pr(url); pr("\n"); }
    bool ok = net::http::get(url, r, o);
    if (!ok) {
        prc(term::C_ERROR, curl ? "curl: " : "wget: "); prc(term::C_ERROR, r.error[0] ? r.error : "не получилось"); pr("\n");
        net::http::free(r); g_status = 1; return;
    }
    if (headers) { pr("HTTP "); prU64((u64)r.status); pr(", "); pr(r.contentType); pr(", "); prU64(r.len); pr(" байт\n"); }
    if (curl && !outName) {
        if (r.len) prN(reinterpret_cast<const char*>(r.body), r.len);
        if (r.len && r.body[r.len - 1] != '\n') pr("\n");
        net::http::free(r);
        if (r.status >= 400) g_status = 22;
        return;
    }

    char name[128];
    if (outName) { int k = 0; for (; outName[k] && k < 127; ++k) name[k] = outName[k]; name[k] = 0; }
    else {
        const char* p = r.finalUrl;
        const char* s = p; for (; *p && *p != '?' && *p != '#'; ++p) if (*p == '/') s = p + 1;
        int k = 0; for (const char* q = s; *q && *q != '?' && *q != '#' && k < 120; ++q) name[k++] = *q;
        name[k] = 0;
        if (!k || (s - r.finalUrl) <= 8) { const char* d = "index.html"; for (k = 0; d[k]; ++k) name[k] = d[k]; name[k] = 0; }
    }
    fs::Node* f = fs::resolve(name, g_cwd);
    if (!f) { fs::Node* parent; const char* nm; if (splitPath(name, parent, nm)) f = fs::createFile(parent, nm); }
    if (!f || f->isDir) { prc(term::C_ERROR, "wget: не получилось создать файл "); pr(name); pr("\n"); net::http::free(r); g_status = 1; return; }
    fs::write(f, reinterpret_cast<const char*>(r.body), r.len, false);
    if (!quiet) {
        u64 ms = msNow() - ctx.t0; if (!ms) ms = 1;
        pr("Сохранено: "); pr(name); pr(" - "); prU64(r.len / 1024); pr(" КБ за "); prU64(ms / 1000); pr("."); prU64(ms / 100 % 10);
        pr(" с ("); prU64(r.len * 1000 / ms / 1024); pr(" КБ/с), HTTP "); prU64((u64)r.status); pr("\n");
    }
    if (r.status >= 400) { prc(term::C_WARN, "Сервер ответил ошибкой "); prU64((u64)r.status); pr("\n"); g_status = 8; }
    net::http::free(r);
}
void xWget() { fetchCmd(false); }
void xCurl() { fetchCmd(true); }

void wifiOut(const char* s) { pr(s); }

void xWifi() {
    if (g_argc >= 2 && streq(g_argv[1], "start")) {
        if (net::wificard::present()) {
            pr("включаю карту Wi-Fi (подробности - dmesg)...\n");
            bool ok = net::wificard::start();
            prc(ok ? term::C_OK : term::C_ERROR, net::wificard::status()); pr("\n");
            g_status = ok ? 0 : 1;
            return;
        }
        if (!net::iwl::present()) { prc(term::C_ERROR, "карты Wi-Fi не нашлось\n"); g_status = 1; return; }
        pr("включаю карту и гружу прошивку (подробности - dmesg)...\n");
        bool ok = net::iwl::start();
        prc(ok ? term::C_OK : term::C_ERROR, net::iwl::status()); pr("\n");
        g_status = ok ? 0 : 1;
        return;
    }

    if (g_argc >= 2 && streq(g_argv[1], "demo")) {
        bool on = !(g_argc >= 3 && streq(g_argv[2], "off"));
        net::wifi::demo(on);
        pr(on ? "демо-режим Wi-Fi включён: сети в трее, пароль 12345678\n" : "демо-режим Wi-Fi выключен\n");
        return;
    }
    if (g_argc >= 2 && streq(g_argv[1], "fw")) { net::iwl::fwInfo(wifiOut); return; }
    if (g_argc >= 2 && streq(g_argv[1], "stop")) {
        if (net::wificard::present()) { net::wificard::stop(); pr(net::wificard::status()); pr("\n"); return; }
        net::iwl::stop(); pr(net::iwl::status()); pr("\n"); return;
    }
    if (net::wificard::present()) net::wificard::info(wifiOut);
    else net::iwl::info(wifiOut);
}

// VPN (vpn/vpn.hpp): подписки, включение, серверы.
void vpnStatus() {
    prc(term::C_ACCENT, "VPN: "); pr(vpn::stateText()); pr("\n");
    char now[128]; bool manual = false;
    vpn::current(now, sizeof now, manual);
    pr("  выбор: "); pr(manual ? "вручную" : "автоматически (самый быстрый)"); pr("\n");
    int n = vpn::subCount();
    if (!n) pr("  подписок нет: vpn добавить <ссылка>\n");
    for (int i = 0; i < n; ++i) {
        vpn::SubInfo s;
        if (!vpn::subAt(i, s)) continue;
        pr("  "); prU64((u64)i + 1); pr(". "); pr(s.name); pr(" - серверов "); prU64((u64)s.servers);
        if (s.skipped) { pr(", не поддерживаю "); prU64((u64)s.skipped); }
        pr(", "); pr(s.status);
        if (s.traffic[0]) { pr(", "); pr(s.traffic); }
        pr("\n");
    }
}

void vpnServers() {
    char now[128]; bool manual = false;
    vpn::current(now, sizeof now, manual);
    int n = vpn::serverCount();
    if (!n) { pr("серверов нет\n"); return; }
    for (int i = 0; i < n; ++i) {
        char name[128]; const char* kind = ""; int d = -1;
        if (!vpn::serverAt(i, name, sizeof name, &kind, d)) continue;
        pr(!strcmp(name, now) ? "* " : "  ");
        prU64((u64)i + 1); pr(". "); pr(name); pr("  "); prc(term::C_DIM, kind);
        if (d > 0) { pr("  "); prU64((u64)d); pr(" мс"); }
        else if (d == 0) prc(term::C_WARN, "  не отвечает");
        pr("\n");
    }
}

void xVpn() {
    const char* a = argN(0);
    if (!a || streq(a, "статус") || streq(a, "status")) { vpnStatus(); return; }
    if (streq(a, "вкл") || streq(a, "on")) { vpn::setEnabled(true); pr("VPN включается, смотри: vpn\n"); return; }
    if (streq(a, "выкл") || streq(a, "off")) { vpn::setEnabled(false); pr("VPN выключен\n"); return; }
    if (streq(a, "добавить") || streq(a, "add")) {
        const char* url = argN(1);
        if (!url) { pr("vpn добавить <ссылка подписки> [имя]\n"); return; }
        pr(vpn::addSub(url, argN(2)) ? "Подписка добавлена, скачиваю\n" : "Не добавилась: нужна ссылка http(s):// (и не больше 16 подписок)\n");
        return;
    }
    if (streq(a, "удалить") || streq(a, "del")) {
        int i = 0;
        if (!argN(1) || !parseNum(argN(1), i)) i = 0;
        pr(vpn::removeSub(i - 1) ? "Подписка удалена\n" : "Нет такой подписки (номер из vpn)\n");
        return;
    }
    if (streq(a, "обновить") || streq(a, "update")) { vpn::refresh(); pr("Скачиваю подписки заново\n"); return; }
    if (streq(a, "серверы") || streq(a, "servers")) { vpnServers(); return; }
    if (streq(a, "проверить") || streq(a, "test")) { vpn::testDelays(); pr("Проверяю задержки, через пару секунд: vpn серверы\n"); return; }
    if (streq(a, "выбрать") || streq(a, "select")) {
        const char* n = argN(1);
        if (!n || streq(n, "авто") || streq(n, "auto")) { vpn::select(nullptr); pr("Сервер выбирается автоматически\n"); return; }
        char name[128]; const char* kind; int d;
        int i = 0;
        if (!parseNum(n, i)) i = 0;
        if (!vpn::serverAt(i - 1, name, sizeof name, &kind, d)) { pr("Нет такого сервера (номер из vpn серверы)\n"); return; }
        vpn::select(name);
        pr("Выбран: "); pr(name); pr("\n");
        return;
    }
    pr("vpn [вкл | выкл | добавить <ссылка> [имя] | удалить <№> | обновить | серверы | выбрать <№|авто> | проверить]\n");
}

// Постоянный журнал: список загрузок, открыть загрузку в Редакторе, поиск по этой загрузке.
constexpr int JOURNAL_FILES = journal::KEEP_BOOTS * 4 + 64;
journal::Entry g_journalFiles[JOURNAL_FILES];

void journalPath(const char* name, char* out, int cap) {
    int k = 0;
    for (const char* c = journal::DIR; *c && k < cap - 2; ++c) out[k++] = *c;
    out[k++] = '/';
    for (const char* c = name; *c && k < cap - 1; ++c) out[k++] = *c;
    out[k] = 0;
}

// Ищет слово во всех кусках загрузки boot, печатает совпавшие строки.
void journalFind(int boot, const char* word) {
    journal::flush();
    int files = journal::list(g_journalFiles, JOURNAL_FILES), found = 0;
    for (int f = 0; f < files; ++f) {
        if (g_journalFiles[f].number != boot) continue;
        char path[160];
        journalPath(g_journalFiles[f].name, path, sizeof path);
        fs::Node* node = fs::resolve(path, nullptr);
        u64 n = 0;
        char* t = node ? fs::readTemp(node, n) : nullptr;
        if (!t) { pr("journal: не читается "); pr(path); pr("\n"); continue; }
        for (u64 i = 0; i < n;) {
            u64 e = i;
            while (e < n && t[e] != '\n') ++e;
            if (findCi(t + i, (int)(e - i), word, true) >= 0) {
                char l[320];
                int k = 0;
                for (u64 j = i; j < e && k < 316; ++j) l[k++] = t[j];
                l[k++] = '\n';
                l[k] = 0;
                pr(l);
                ++found;
            }
            i = e + 1;
        }
        heap::kfree(t);
    }
    if (!found) { pr("journal: \""); pr(word); pr("\" не встречается\n"); }
}

void xJournal() {
    const char* a = argN(0);
    if (!journal::active()) {
        pr("Постоянного журнала нет: /home не на разделе данных. Журнал этой загрузки: dmesg\n");
        return;
    }
    int self = journal::currentBoot();
    if (a && (streq(a, "найти") || streq(a, "grep"))) {
        const char* w = argN(1);
        if (!w) { pr("journal найти <слово>\n"); return; }
        journalFind(self, w);
        return;
    }
    if (a && (streq(a, "тг") || streq(a, "tg"))) { journalFind(self, "tg #"); return; }
    if (a && (streq(a, "дисплей") || streq(a, "gpu"))) { journalFind(self, "дисплей:"); return; }
    if (a && (streq(a, "сейчас") || streq(a, "sync"))) { journal::flush(); pr("Журнал дописан на диск\n"); return; }
    journal::flush();
    int files = journal::list(g_journalFiles, JOURNAL_FILES);
    // Номера загрузок по порядку, без повторов.
    int boots[JOURNAL_FILES], nb = 0;
    for (int i = 0; i < files; ++i)
        if (!nb || boots[nb - 1] != g_journalFiles[i].number) boots[nb++] = g_journalFiles[i].number;
    if (a) {
        // Номер загрузки или -1, -2: на столько загрузок назад (-0 - эта).
        bool back = a[0] == '-';
        int v = 0;
        for (const char* c = a + (back ? 1 : 0); *c >= '0' && *c <= '9'; ++c) v = v * 10 + (*c - '0');
        int want = back ? (nb - 1 - v >= 0 ? boots[nb - 1 - v] : -1) : v;
        // Открывается последний кусок: конец загрузки (сбой, зависание) обычно важнее начала.
        int last = -1, parts = 0;
        for (int i = 0; i < files; ++i) if (g_journalFiles[i].number == want) { last = i; ++parts; }
        if (last < 0) { pr("journal: такой загрузки нет\n"); return; }
        static char path[160];
        journalPath(g_journalFiles[last].name, path, sizeof path);
        if (parts > 1) { pr("Кусков у загрузки: "); prU64((u64)parts); pr(", открываю последний\n"); }
        if (deskapi::launch("notepad", path)) { pr("Открыл в Редакторе: "); pr(path); pr("\n"); }
        else { pr("Файл: "); pr(path); pr(" (Редактор не открылся)\n"); }
        return;
    }
    prc(term::C_ACCENT, "Журнал по загрузкам\n");
    for (int b = 0; b < nb; ++b) {
        u64 bytes = 0;
        int parts = 0;
        const char* first = nullptr;
        for (int i = 0; i < files; ++i)
            if (g_journalFiles[i].number == boots[b]) { bytes += g_journalFiles[i].size; ++parts; if (!first) first = g_journalFiles[i].name; }
        pr(boots[b] == self ? "* " : "  ");
        pr(first); pr("  "); prU64(bytes / 1024); pr(" КБ");
        if (parts > 1) { pr(", кусков "); prU64((u64)parts); }
        pr("\n");
    }
    pr("\nПапка: "); pr(journal::DIR); pr(" на разделе данных, читается и с Linux.\n");
    pr("journal -1          прошлая загрузка в Редакторе (-0 - эта)\n");
    pr("journal <номер>     загрузка по номеру\n");
    pr("journal найти <сл>  поиск по этой загрузке\n");
    pr("journal тг          соединения Телеграма\n");
    pr("journal дисплей     выходы видеокарты и мониторы\n");
    pr("journal сейчас      дописать на диск немедленно\n");
}

// Сводка по адресам Телеграма и последние шаги соединений из журнала ядра.
void xTgNet() {
    static char sum[4096];
    tg::netlog::summary(sum, sizeof sum, tg::io::nowMs());
    prc(term::C_ACCENT, "Адреса Телеграма\n");
    pr(sum);
    prc(term::C_ACCENT, "\nПоследние шаги соединений\n");
    // Из журнала ядра только строки "tg #", с конца, не больше 40.
    // Снимок под замком журнала: другой поток может сдвинуть кольцо прямо во время разбора.
    static char snap[96 * 1024 + 1];
    u64 lost = 0;
    u32 got = klog::copySince(0, snap, sizeof snap - 1, lost);
    snap[got] = 0;
    const char* t = snap;
    const char* starts[40];
    int n = 0;
    for (const char* p = t; *p;) {
        const char* line = p;
        while (*p && *p != '\n') ++p;
        if (*p) ++p;
        const char* body = line;
        while (body < p && *body != ']') ++body;
        if (body + 2 < p && !strncmp(body + 2, "tg #", 4)) {
            if (n == 40) { for (int i = 1; i < 40; ++i) starts[i - 1] = starts[i]; --n; }
            starts[n++] = line;
        }
    }
    if (!n) pr("  пока пусто\n");
    for (int i = 0; i < n; ++i) {
        char l[300];
        int k = 0;
        for (const char* c = starts[i]; *c && *c != '\n' && k < 298; ++c) l[k++] = *c;
        l[k++] = '\n';
        l[k] = 0;
        pr(l);
    }
    pr("\nВсе соединения этой загрузки: journal тг, прошлой: journal -1\n");
}

void xDmesg() {
    const char* t = klog::text();
    if (hasFlag("-c")) { pr(t); return; }

    int lines = 0; const char* p = t + strlen(t);
    while (p > t && lines < 120) { --p; if (*p == '\n') ++lines; }
    if (p > t) ++p;
    pr(p);
}

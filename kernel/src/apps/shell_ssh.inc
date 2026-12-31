// ЫвакОС - команды SSH: ssh, scp, ssh-keygen, ssh-copy-id, sshd. И выполнение строк,
// пришедших по сети (desk/sshd.cpp): shell::remoteTick.

bool hasWindows() { return profile::info().shell != profile::SHELL_TEXT && !g_remote; }

bool sshPort(const char* v, int& p) { return parseNum(v, p) && p > 0 && p < 65536; }

// Без окна: вывод сюда, спросить некого, поэтому только по ключу и только знакомый сервер.
void sshInline(desk::sshc::Task& t) {
    t.talk = false; t.pty = false;
    int id = desk::sshc::start(t);
    if (id < 0) { fail(255, "слишком много соединений SSH"); return; }
    for (u64 at = 0; at < g_stdinLen && desk::sshc::running(id) && !g_cancel;) {
        int n = (int)(g_stdinLen - at < 65536 ? g_stdinLen - at : 65536);
        if (desk::sshc::input(id, g_stdin + at, n)) at += (u64)n; else sched::nap(5);
    }
    desk::sshc::endInput(id);
    char buf[4096], note[360];
    for (;;) {
        bool live = desk::sshc::running(id);
        int n = desk::sshc::output(id, buf, sizeof(buf));
        if (n > 0) { prN(buf, (u64)n); continue; }
        if (!live) break;
        if (g_cancel) { desk::sshc::stop(id); g_status = 130; return; }
        sched::nap(5);
    }
    g_status = desk::sshc::finish(id, note, sizeof(note));
    if (note[0]) { int st = g_status ? g_status : 255; fail(st, "%s", note); }
}

void xSsh() {
    static desk::sshc::Task t;
    t = desk::sshc::Task{};
    bool tty = false;
    int i = 1;
    char user[64] = "";
    for (; i < g_argc && g_argv[i][0] == '-'; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "-t")) tty = true;
        else if (streq(a, "-p") && i + 1 < g_argc && sshPort(g_argv[i + 1], t.port)) ++i;
        else if (streq(a, "-k") && i + 1 < g_argc) strcpyN(t.expect, g_argv[++i], sizeof(t.expect));
        else if (streq(a, "-l") && i + 1 < g_argc) strcpyN(user, g_argv[++i], sizeof(user));
        else { fail(1, "не знаю ключ %s", a); return; }
    }
    if (i >= g_argc || !desk::sshc::target(g_argv[i], t)) {
        pr("ssh [-p порт] [кто@]сервер            терминал другого компьютера в окне\n"
           "ssh [-p порт] [кто@]сервер команда    выполнить и показать вывод здесь (нужен ключ)\n"
           "ssh -t [кто@]сервер команда           то же в окне, можно ввести пароль\n"
           "ssh -k SHA256:... сервер команда      поверить незнакомому серверу с таким отпечатком\n"
           "Ключ: ssh-keygen, потом ssh-copy-id кто@сервер. Файлы: scp\n");
        g_status = 1;
        return;
    }
    if (user[0]) strcpyN(t.user, user, sizeof(t.user));
    int k = 0;
    for (++i; i < g_argc; ++i) {
        if (k) t.command[k++] = ' ';
        for (const char* c = g_argv[i]; *c; ++c) { if (k >= (int)sizeof(t.command) - 2) { fail(1, "слишком длинная команда"); return; } t.command[k++] = *c; }
    }
    t.command[k] = 0;
    t.kind = k ? desk::sshc::Kind::COMMAND : desk::sshc::Kind::SHELL;
    if (k && !tty) { sshInline(t); return; }
    if (!hasWindows()) { fail(1, "терминал другого компьютера открывается в окне, здесь окон нет: ssh сервер команда"); return; }
    desk::sshc::openWindow(t);
}

void xScp() {
    static desk::sshc::Task t;
    t = desk::sshc::Task{};
    t.kind = desk::sshc::Kind::COPY;
    const char* ops[desk::sshc::FILES + 1];
    int n = 0;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "-r")) t.recursive = true;
        else if (streq(a, "-P") && i + 1 < g_argc && sshPort(g_argv[i + 1], t.port)) ++i;
        else if (streq(a, "-k") && i + 1 < g_argc) strcpyN(t.expect, g_argv[++i], sizeof(t.expect));
        else if (a[0] == '-') { fail(1, "не знаю ключ %s", a); return; }
        else if (n > desk::sshc::FILES) { fail(1, "за один раз не больше %d файлов, папку копируйте с -r", desk::sshc::FILES); return; }
        else ops[n++] = a;
    }
    // сервер:путь - двоеточие раньше первой черты.
    auto colon = [](const char* s) -> const char* { for (; *s && *s != '/'; ++s) if (*s == ':') return s; return nullptr; };
    if (n < 2) {
        pr("scp [-r] [-P порт] файл... [кто@]сервер:папка    отправить\n"
           "scp [-r] [-P порт] [кто@]сервер:файл... папка    забрать\n"
           "Путь на сервере без черты в начале считается от домашней папки.\n");
        g_status = 1;
        return;
    }
    t.up = colon(ops[n - 1]) != nullptr;
    char host[330] = "", h[330], cwd[desk::sshc::PATH];
    fs::pathOf(g_cwd, cwd, sizeof(cwd));
    for (int i = 0; i < n; ++i) {
        bool far = i == n - 1 ? t.up : !t.up;
        const char* c = colon(ops[i]);
        char* to = i == n - 1 ? t.to : t.files[t.nfiles++];
        if (far != (c != nullptr)) { fail(1, "копировать можно только между этим компьютером и одним сервером"); return; }
        if (far) {
            if (c - ops[i] >= (i64)sizeof(h) || strlen(c + 1) >= desk::sshc::PATH) { fail(1, "слишком длинный путь"); return; }
            memcpy(h, ops[i], (u64)(c - ops[i])); h[c - ops[i]] = 0;
            if (host[0] && !streq(host, h)) { fail(1, "копировать можно только между этим компьютером и одним сервером"); return; }
            strcpyN(host, h, sizeof(host));
            strcpyN(to, c[1] ? c + 1 : ".", desk::sshc::PATH);
            continue;
        }
        static char full[net::ssh::sftp::PATH];
        if (!net::ssh::sftp::fullPath(cwd, ops[i], full) || strlen(full) >= desk::sshc::PATH) { fail(1, "слишком длинный путь"); return; }
        strcpyN(to, full, desk::sshc::PATH);
    }
    if (!desk::sshc::target(host, t)) { fail(1, "непонятный адрес сервера: %s", host); return; }
    if (hasWindows()) desk::sshc::openWindow(t); else sshInline(t);
}

void xSshKeygen() {
    using namespace net::ssh;
    int port = 22;
    const char* forget = nullptr;
    for (int i = 1; i < g_argc; ++i) {
        if (streq(g_argv[i], "-R") && i + 1 < g_argc) forget = g_argv[++i];
        else if (streq(g_argv[i], "-p") && i + 1 < g_argc && sshPort(g_argv[i + 1], port)) ++i;
        else if (!streq(g_argv[i], "-l")) { pr("ssh-keygen                      создать свой ключ или показать его\nssh-keygen -R сервер [-p порт]  забыть ключ сервера\n"); g_status = 1; return; }
    }
    if (forget) {
        int n = desk::sshc::forgetHost(forget, port);
        if (n) pf("%s: забыт. При следующем входе ssh покажет новый ключ и спросит, верить ли ему.\n", forget); else fail(1, "%s: такого сервера в known_hosts нет", forget);
        return;
    }
    Key k;
    bool made = desk::sshc::makeKey(k);
    KeyRead r = made ? KeyRead::OK : desk::sshc::myKey(k);
    if (r != KeyRead::OK) {
        fail(1, r == KeyRead::LOCKED ? "~/.ssh/id_ed25519 под паролем, такие ключи пока не читаются" : r == KeyRead::OTHER ? "~/.ssh/id_ed25519 не вида Ed25519" : "~/.ssh/id_ed25519 не читается и не создаётся");
        return;
    }
    char line[PUBLIC_LINE], fp[FINGERPRINT];
    publicLine(k, line);
    Buf b;
    b.str("ssh-ed25519"); b.str(k.pub, 32);
    fingerprint({ b.p(), b.size() }, fp);
    wipe(&k, sizeof(k));
    pr(made ? "Ключ создан: ~/.ssh/id_ed25519. Этот файл секретный, никому его не давайте.\n" : "Ключ уже есть: ~/.ssh/id_ed25519\n");
    pf("Отпечаток %s\nОткрытая половина, её отдают серверам:\n%s\nОтправить на сервер: ssh-copy-id кто@сервер\n", fp, line);
}

void xSshCopyId() {
    static desk::sshc::Task t;
    t = desk::sshc::Task{};
    t.kind = desk::sshc::Kind::COPY_ID;
    int i = 1;
    if (g_argc > 3 && streq(g_argv[1], "-p") && sshPort(g_argv[2], t.port)) i = 3;
    if (i != g_argc - 1 || !desk::sshc::target(g_argv[i], t)) { pr("ssh-copy-id [-p порт] [кто@]сервер - чтобы сервер пускал по вашему ключу, без пароля\n"); g_status = 1; return; }
    if (!hasWindows()) { fail(1, "нужно окно, чтобы ввести пароль сервера"); return; }
    net::ssh::Key k;
    if (desk::sshc::makeKey(k)) pr("Своего ключа не было, создан ~/.ssh/id_ed25519.\n");
    net::ssh::wipe(&k, sizeof(k));
    desk::sshc::openWindow(t);
}

void xSshd() {
    using namespace desk;
    const char* a = argN(0);
    const char* b = argN(1);
    auto yes = [](const char* s) { return s && (streq(s, "on") || streq(s, "вкл") || streq(s, "start")); };
    auto no = [](const char* s) { return s && (streq(s, "off") || streq(s, "выкл") || streq(s, "stop")); };
    if (a && streq(a, "kick")) { sshd::kick(); pr("соединения закрываются\n"); return; }
    if (a && streq(a, "add")) {
        Str l;
        for (int i = 2; i < g_argc; ++i) { if (i > 2) l.addc(' '); l.adds(g_argv[i]); }
        sshd::Added r = b ? sshd::addKey(l.c(), (u64)l.n) : sshd::Added::BAD;
        if (r == sshd::Added::OK) pr("ключ добавлен, по нему можно входить\n");
        else if (r == sshd::Added::ALREADY) pr("этот ключ уже есть\n");
        else fail(1, r == sshd::Added::BAD ? "нужна строка целиком: sshd add ssh-ed25519 AAAA... имя" : "ключ не записался");
        return;
    }
    if (a && (streq(a, "password") || streq(a, "пароль")) && (yes(b) || no(b))) {
        if (yes(b) && !passwordSet()) { fail(1, "у вас нет пароля: сначала passwd"); return; }
        desk::setCfg("ssh.pass", yes(b) ? "1" : "0");
        pr(yes(b) ? "Вход по паролю разрешён. Надёжнее по ключу, пароль лучше выключить, когда ключ добавлен.\n" : "Теперь только по ключу.\n");
        return;
    }
    if (yes(a) || no(a)) {
        desk::setCfg("ssh.on", yes(a) ? "1" : "0");
        if (no(a)) { pr("SSH-сервер выключен, соединения закрываются\n"); return; }
        pr("SSH-сервер включён.\n");
    } else if (a) {
        pr("sshd                        состояние\nsshd on | off               включить, выключить\nsshd add ssh-ed25519 AAAA...  пускать по этому ключу\n"
           "sshd password on | off      пускать по паролю\nsshd kick                   закрыть все соединения\n");
        g_status = 1;
        return;
    }
    bool on = desk::cfgInt("ssh.on", 0), pass = desk::cfgInt("ssh.pass", 0) && passwordSet();
    int port = desk::cfgInt("ssh.port", 22), keys = sshd::keyCount();
    char fp[net::ssh::FINGERPRINT];
    if (!yes(a)) pr(on ? "SSH-сервер включён.\n" : "SSH-сервер выключен. Включить: sshd on\n");
    if (on) for (int i = 0; i < net::ifCount(); ++i) {
        net::Netif* n = net::ifAt(i);
        if (!n->configured) continue;
        pr("  ssh "); if (port != 22) pf("-p %d ", port);
        pr(g_login); pr("@"); prIp(n->ip); pr("\n");
    }
    if (sshd::hostFingerprint(fp)) pf("Ключ этого компьютера: %s\n", fp);
    pf("Пускает по ключу (добавлено ключей: %d)%s, только из домашней сети.\n", keys, pass ? " и по паролю" : "");
    if (on && !keys && !pass) pr("Пока никого не пустит: добавьте ключ (sshd add ...) или разрешите пароль (sshd password on).\n");
    if (sshd::sessions()) pf("Сейчас вошли: %d. Закрыть: sshd kick\n", sshd::sessions());
}

// ---- строки по сети ----
Mutex g_remoteLock;
Remote* volatile g_remoteNext = nullptr;

void remoteText(Remote* r, const char* s, bool err) { r->out(r->ctx, s, strlen(s), err); }

void remoteRun(Remote* r) {
    fs::Node* cwd = g_cwd;
    bool root = g_root, rootShell = g_rootShell;
    int status = g_status, last = g_lastStatus;
    fs::Node* d = fs::resolve(r->cwd, nullptr);
    if (!d || !d->isDir) d = fs::resolve(g_home, nullptr);
    g_cwd = d ? d : fs::root();
    g_root = g_rootShell = false;
    Sink o, e;
    o.tee = e.tee = r;
    e.err = true;
    Sink *wasOut = g_out, *wasErr = g_err;
    g_out = &o; g_err = &e;
    g_errLine = false;
    r->status = runLine(r->line);
    if (g_exitReq) { g_exitReq = false; r->status = g_status; }
    g_out = wasOut; g_err = wasErr;
    g_errLine = false;
    if (g_cancel) r->cancel = true;
    fs::pathOf(g_cwd && !fs::gone(g_cwd) ? g_cwd : fs::root(), r->cwd, sizeof(r->cwd));
    g_cwd = cwd && !fs::gone(cwd) ? cwd : fs::root();
    g_root = root; g_rootShell = rootShell; g_status = status; g_lastStatus = last;
    g_remote = nullptr;
    asm volatile("" ::: "memory");
    r->state = R_DONE;
}

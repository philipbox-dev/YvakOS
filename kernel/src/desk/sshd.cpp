// ЫвакОС - SSH-сервер (см. sshd.hpp).
#include "sshd.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "ssh_client.hpp"
#include "../apps/shell.hpp"
#include "../cpu/pit.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/passhash.hpp"
#include "../lib/string.h"
#include "../lx/lx.hpp"
#include "../mem/heap.hpp"
#include "../net/net.hpp"
#include "../net/ssh/lineedit.hpp"
#include "../profile.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk::sshd {
using namespace net::ssh;
namespace {
constexpr int SLOTS = 6, UNPROVEN = 4, UNPROVEN_SAME = 2;     // UNPROVEN - ещё не вошли: всего и с одного адреса
constexpr u64 SHOW_WAIT = 1024 * 1024, SHOW_MAX = 32 * 1024 * 1024;
constexpr u64 STACK = 256 * 1024, GRACE_MS = 60000, ALIVE_MS = 60000, LOST_MS = 200000;
constexpr int SEND_MS = 20000, FREE_TRIES = 5;
constexpr u64 NOTE_MS = 600000, WAIT_MS = 30000, WAIT_MAX_MS = 900000;
constexpr const char* HOST_KEY = "/etc/ssh_host_ed25519_key";

u64 now() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

Mutex g_lock;                                 // всё ниже до g_listen
char g_user[64] = {}, g_home[128] = {}, g_sum[passhash::CAP] = {};
bool g_passwords = false, g_haveKey = false;
Key  g_host;
volatile int g_listen = -1;
int g_port = 22;
volatile bool g_kick = false;
bool g_loggedIn = false;
volatile int g_live = 0, g_waiting = 0;
int  g_wrong = 0;
u64  g_passFrom = 0;                          // до этого времени пароли не проверяем
struct Note { char text[200]; volatile bool ready; u32 ip; u64 at; } g_note;

// Только домашняя сеть: проброс порта на роутере не откроет систему всему интернету.
bool homeAddress(u32 ip) {
    u8 a = (u8)(ip >> 24), b = (u8)(ip >> 16);
    return a == 10 || a == 127 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32) || (a == 169 && b == 254);
}

bool loadHostKey() {
    MutexGuard g(fs::treeLock());
    fs::Node* f = fs::resolve(HOST_KEY, nullptr);
    if (f && !f->isDir) {
        u64 n = 0;
        char* t = fs::readTemp(f, n);
        bool ok = t && readPrivate(t, n, g_host) == KeyRead::OK;
        if (t) { wipe(t, n); heap::kfree(t); }
        if (ok) return true;
    }
    edKeypair(g_host.pub, g_host.secret);
    scopy(g_host.note, "yvakos", sizeof(g_host.note));
    Buf b;
    writePrivate(g_host, b);
    f = b.bad ? nullptr : fs::writePath(HOST_KEY, reinterpret_cast<const char*>(b.p()), b.size());
    if (!f) return false;
    f->mode = 0600; f->uid = f->gid = 0;
    return true;
}

bool passwordOk(const char* pass) {
    char sum[passhash::CAP];
    {
        MutexGuard g(g_lock);
        if (now() < g_passFrom) return false;
        scopy(sum, g_sum, sizeof(sum));
    }
    u8* w = static_cast<u8*>(heap::kmalloc(passhash::workSize()));
    if (!w) return false;
    bool ok = passhash::valid(sum) && passhash::check(pass, sum, w);
    heap::kfree(w);
    MutexGuard g(g_lock);
    if (ok) { g_wrong = 0; return true; }
    if (++g_wrong >= FREE_TRIES) {
        int over = g_wrong - FREE_TRIES;
        u64 wait = over > 5 ? WAIT_MAX_MS : WAIT_MS << over;
        g_passFrom = now() + (wait < WAIT_MAX_MS ? wait : WAIT_MAX_MS);
        klog::f("sshd: %d неверных паролей подряд, по паролю не пускаю %llu с\n", g_wrong, wait / 1000);
    }
    return false;
}

class Host : public Server {
public:
    enum Mode { NONE, PROMPT, EXEC, RUN, LINUX, KEYS, SFTP };
    Mode mode = NONE;
    u32 ip = 0;
    bool shellMode = false, eof = false, inputClosed = false;
    Buf typed, show;                          // набранное заранее; что уходит в канал
    Mutex showLock;                           // show пишет и поток команды
    LineEdit* ed = nullptr;
    shell::Remote run;
    int pid = -1;
    sftp::Files* files = nullptr;
    sftp::Service* sftp = nullptr;
    char command[1024] = {};

    ~Host() override {
        if (run.state != shell::R_IDLE) { run.cancel = true; while (run.state != shell::R_DONE) { shell::remoteQueue(&run); sched::nap(20); } }
        if (pid >= 0) { if (lx::running(pid)) lx::kill(pid); lx::reap(pid); }
        delete sftp;
        freeFiles(files);
        delete ed;
    }

    bool mine(const char* user) { MutexGuard g(g_lock); return !strcmp(user, g_user); }
    bool allowKey(const char* user, Span key) override {
        if (!mine(user)) return false;
        u64 n = 0;
        char* t = sshc::sshRead("authorized_keys", n);
        bool ok = t && authorized(t, n, key);
        if (t) heap::kfree(t);
        return ok;
    }
    bool allowPassword(const char* user, const char* pass) override {
        bool ok = passwordOk(pass);           // чужое имя проверяем столько же времени
        return mine(user) && ok;
    }
    void onLogin(const char* how) override {
        char a[20];
        net::ipStr(ip, a);
        klog::f("sshd: вошёл %s с %s, %s\n", user(), a, how);
        MutexGuard g(g_lock);
        // Скрипт с scp входит десятки раз подряд: об одном адресе говорим не чаще NOTE_MS.
        if (g_note.ready || (g_note.ip == ip && now() - g_note.at < NOTE_MS)) return;
        g_note.ip = ip; g_note.at = now();
        scopy(g_note.text, "С адреса ", sizeof(g_note.text)); scat(g_note.text, a, sizeof(g_note.text));
        scat(g_note.text, ", ", sizeof(g_note.text)); scat(g_note.text, how, sizeof(g_note.text));
        scat(g_note.text, ". Закрыть: sshd kick", sizeof(g_note.text));
        g_note.ready = true;
    }

    void put(const char* s, u64 n) {          // текст с \n в терминал
        MutexGuard g(showLock);
        if (!pty) { show.put(s, n); return; }
        for (u64 i = 0, at = 0; i <= n; ++i) if (i == n || s[i] == '\n') { show.put(s + at, i - at); if (i < n) show.put("\r\n", 2); at = i + 1; }
    }
    void put(const char* s) { put(s, strlen(s)); }
    // Из потока команды. Сеть медленнее вывода: свой поток подождёт, поток интерфейса не может.
    static void fromShell(void* c, const char* s, u64 n, bool) {
        Host& h = *static_cast<Host*>(c);
        while (h.run.ownThread && !h.run.cancel && h.showSize() > SHOW_WAIT) sched::nap(5);
        if (h.showSize() < SHOW_MAX) h.put(s, n);
    }
    u64 showSize() { MutexGuard g(showLock); return show.size(); }

    void prompt() {
        char p[200];
        scopy(p, user(), 40);
        scat(p, "@yvakos:", sizeof(p)); scat(p, run.cwd, sizeof(p)); scat(p, "> ", sizeof(p));
        mode = PROMPT;
        ed->cols = cols;
        ed->prompt(p);
    }
    bool onShell() override {
        ed = new LineEdit;
        if (!ed) return false;
        shellMode = true;
        put("ЫвакОС, ЫвакШелл. help - команды, bash - оболочка слоя Linux, exit - выход.\n");
        prompt();
        return true;
    }
    bool onExec(const char* c) override {
        scopy(command, c, sizeof(command));
        // ssh-copy-id приписывает ключ командой cat: принимаем его сами и только ключи.
        const char* w = command;
        bool cat = false, keys = false;
        for (; *w; ++w) { if (!strncmp(w, "cat >>", 6)) cat = true; if (!strncmp(w, ".ssh/authorized_keys", 20)) keys = true; }
        mode = cat && keys ? KEYS : EXEC;
        return true;
    }
    bool onSftp() override {
        files = makeFiles();
        sftp = files ? new sftp::Service(*files) : nullptr;
        mode = sftp ? SFTP : NONE;
        return sftp;
    }
    u64  held() const override { return typed.size(); }
    void onEof() override { eof = true; }
    void onResize() override { if (pid >= 0) lx::ptyResize(pid, cols, rows); if (ed) ed->cols = cols; }
    void onSignal(Span) override { if (mode == RUN) run.cancel = true; else if (pid >= 0) lx::kill(pid); }
    void onData(const u8* d, u64 n, bool) override {
        if (mode == SFTP) { if (!sftp->feed(d, n)) disconnect(2, "испорченный запрос sftp"); return; }
        // Ctrl+C программе, которая ввод не читает: очередь перед ней уже не важна.
        if (mode == LINUX && pty && typed.size()) for (u64 i = 0; i < n; ++i) if (d[i] == 3) { typed.clear(); lx::ptyInput(pid, "\x03", 1); return; }
        if (mode == RUN) for (u64 i = 0; i < n; ++i) if (d[i] == 3) { run.cancel = true; typed.clear(); return; }
        typed.put(d, n);                      // больше окна канала не накопится, см. held
    }

    bool startLinux(int argc, const char* const* argv) {
        char root[256], err[160] = "";
        if (!linuxRootPath(root, sizeof(root))) { put("Нет слоя Linux: поставьте его командой linux install\n"); return false; }
        const lx::Mount mounts[] = { { "/media/home", g_home }, { "/", "/linux/apps" } };
        pid = lx::spawnMounted(root, "/bin/bash", "/media/home", argc, argv, mounts, 2, err, sizeof(err), nullptr, pty ? cols : lx::LOSSLESS, pty ? rows : 0);
        if (pid < 0) { put("bash не запустился: "); put(err); put("\n"); return false; }
        mode = LINUX;
        return true;
    }
    void start(const char* line) {
        while (*line == ' ') ++line;
        if (!strcmp(line, "bash")) {
            const char* login[] = { "bash", "-l", nullptr };
            if (!startLinux(2, login)) finished(127);
            return;
        }
        if (!strncmp(line, "bash -c ", 8)) {  // дальше разберёт сам bash
            const char* a[] = { "bash", "-c", line, nullptr };
            if (!startLinux(3, a)) finished(127);
            return;
        }
        scopy(run.line, line, sizeof(run.line));
        run.out = fromShell; run.ctx = this; run.cancel = false;
        run.state = shell::R_QUEUED;
        mode = RUN;
    }
    void finished(int code) {
        if (shellMode) { prompt(); return; }
        mode = NONE;
        code_ = code;
        ending_ = true;
    }
    void takeKeys() {
        int added = 0, seen = 0, bad = 0;
        const char* t = reinterpret_cast<const char*>(typed.p());
        for (u64 at = 0, n = typed.size(); at < n;) {
            u64 e = at;
            while (e < n && t[e] != '\n') ++e;
            if (e > at) { Added a = addKey(t + at, e - at); if (a == Added::OK) ++added; else if (a == Added::ALREADY) ++seen; else ++bad; }
            at = e + 1;
        }
        typed.clear();
        if (added) klog::f("sshd: добавлено ключей: %d\n", added);
        finished(added || (seen && !bad) ? 0 : 1);
    }

    // Один проход: true - было что делать.
    bool work() {
        bool did = false;
        if (mode == SFTP) {
            sftp->feed(nullptr, 0);
            u64 k = write(sftp->out.p(), sftp->out.size());
            sftp->out.drop(k);
            if (eof && !sftp->out.size() && !sftp->waiting()) { mode = NONE; exit(0); }
            return k;
        }
        while (mode == PROMPT && typed.size()) {
            u8 c = *typed.p();
            typed.drop(1);
            did = true;
            LineEdit::Event e = ed->key(c);
            if (e == LineEdit::TAB) complete();
            else if (e == LineEdit::CANCEL) prompt();
            else if (e == LineEdit::END) { shellMode = false; finished(0); }
            else if (e == LineEdit::LINE) {
                char l[1000];
                ed->text(l, sizeof(l));
                const char* s = l;
                while (*s == ' ') ++s;
                flushEdit();
                if (!*s) prompt();
                else if (!strcmp(s, "exit") || !strcmp(s, "logout")) { shellMode = false; finished(0); }
                else if (!strcmp(s, "clear")) { put("\x1b[H\x1b[2J"); prompt(); }
                else start(s);
            }
        }
        if (mode == PROMPT && eof && !typed.size()) { shellMode = false; finished(0); }
        if (mode == EXEC) { start(command); did = true; }
        if (mode == KEYS && (eof || typed.size() > 60000)) { takeKeys(); did = true; }
        if (mode == RUN) {
            shell::remoteQueue(&run);
            if (run.state == shell::R_DONE) {
                run.state = shell::R_IDLE;
                if (run.cancel) put("^C\n");
                finished(run.status);
                did = true;
            }
        }
        if (mode == LINUX) {
            int room = lx::inputRoom(pid), give = typed.size() < 1000 ? (int)typed.size() : 1000;
            if (give > room) give = room;
            if (give > 0) {
                const char* t = reinterpret_cast<const char*>(typed.p());
                if (pty) lx::ptyInput(pid, t, give); else lx::writeInput(pid, t, give);
                typed.drop((u64)give);
                did = true;
            }
            if (eof && !pty && !typed.size() && !inputClosed) { inputClosed = true; lx::closeInput(pid); }
            char b[16384];
            bool alive = lx::running(pid);    // до чтения: иначе последние байты можно потерять
            u64 have;
            { MutexGuard g(showLock); have = show.size(); }
            int n = have < 256 * 1024 ? lx::readOutput(pid, b, sizeof(b)) : 0;
            if (n > 0) { MutexGuard g(showLock); show.put(b, (u64)n); did = true; }
            else if (have < 256 * 1024 && !alive) {
                int code = lx::exitCode(pid);
                lx::reap(pid);
                pid = -1;
                finished(code);
                did = true;
            }
        }
        flushEdit();
        {
            MutexGuard g(showLock);
            u64 k = write(show.p(), show.size());
            show.drop(k);
            did |= k != 0;
            if (ending_ && !show.size()) { ending_ = false; exit(code_); did = true; }
        }
        return did;
    }
private:
    bool ending_ = false;
    int code_ = 0;
    void flushEdit() { if (ed && ed->out.size()) { MutexGuard g(showLock); show.put(ed->out.p(), ed->out.size()); ed->out.clear(); } }

    // Tab: имя файла или папки под курсором.
    void complete() {
        char l[1000], dir[sftp::PATH], full[sftp::PATH], best[300] = "";
        ed->text(l, sizeof(l), true);
        const char* w = l;
        for (const char* p = l; *p; ++p) if (*p == ' ') w = p + 1;
        const char* leaf = w;
        for (const char* p = w; *p; ++p) if (*p == '/') leaf = p + 1;
        scopy(dir, w, sizeof(dir));
        dir[leaf - w] = 0;
        if (!sftp::fullPath(run.cwd, dir, full)) return;
        int found = 0;
        bool isDir = false;
        u64 k = strlen(leaf);
        {
            MutexGuard g(fs::treeLock());
            fs::Node* d = fs::resolve(full, nullptr);
            if (!d || !d->isDir || !fs::permits(d, fs::UID_USER, fs::M_R | fs::M_X) || !fs::list(d)) return;
            for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
                if (strncmp(c->name, leaf, k) || (!k && c->name[0] == '.')) continue;
                if (!found++) { scopy(best, c->name, sizeof(best)); isDir = c->isDir; continue; }
                int j = 0;
                while (best[j] && best[j] == c->name[j]) ++j;
                while (j && ((u8)best[j] & 0xC0) == 0x80) --j;      // не резать букву пополам
                best[j] = 0;
            }
        }
        if (!found || strlen(best) < k) return;
        if (found == 1) scat(best, isDir ? "/" : " ", sizeof(best));
        ed->insertText(best + k);
    }
};

void serve(int sock, u32 ip, volatile u32& from_) {
    Host* h = new Host;
    char* buf = static_cast<char*>(heap::kmalloc(32768));
    if (h && buf) {
        h->ip = ip;
        {
            MutexGuard g(g_lock);
            h->setup.hostSecret = g_host.secret;
            h->setup.passwords = g_passwords;
            scopy(h->run.cwd, g_home, sizeof(h->run.cwd));
        }
        static_cast<Transport*>(h)->start();
        u64 from = now(), heard = from;
        bool asked = false, counted = false, ok = true;
        while (ok && !g_kick) {
            bool did = h->authed() && h->work();
            h->topUp();
            while (ok && h->out.size()) {
                u64 n = h->out.size() < 32768 ? h->out.size() : 32768;
                int k = net::tcpSend(sock, h->out.p(), (int)n, SEND_MS);
                if (k <= 0) ok = false; else h->out.drop((u64)k);
            }
            if (!ok || h->dead()) break;
            int n = net::tcpRecv(sock, buf, 32768, did ? 0 : 8);
            if (n > 0) { heard = now(); asked = false; h->feed(buf, (u64)n); }
            else if (n != -2) break;
            if (h->authed() && !counted) { counted = true; from_ = 0; __atomic_fetch_sub(&g_waiting, 1, __ATOMIC_RELAXED); __atomic_fetch_add(&g_live, 1, __ATOMIC_RELAXED); }
            if (!h->authed() && now() - from > GRACE_MS) break;
            if (h->authed() && now() - heard > ALIVE_MS && !asked) { asked = true; h->keepAlive(); }
            if (now() - heard > LOST_MS) break;
        }
        if (h->out.size() && ok) net::tcpSend(sock, h->out.p(), (int)h->out.size(), 2000);
        if (h->dead()) klog::f("sshd: %s\n", h->error());
        __atomic_fetch_sub(counted ? &g_live : &g_waiting, 1, __ATOMIC_RELAXED);
    } else __atomic_fetch_sub(&g_waiting, 1, __ATOMIC_RELAXED);
    heap::kfree(buf);
    delete h;
}

volatile u32 g_from[SLOTS] = {};              // адреса тех, кто ещё не вошёл
[[noreturn]] void worker() {
    static volatile int next = 0;
    int me = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
    for (;;) {
        int s = -1;
        u32 ip = 0;
        bool ok = false;
        {
            MutexGuard g(g_lock);
            if (g_listen >= 0) s = net::tcpAccept(g_listen, &ip, nullptr);
            if (s >= 0) {
                int same = 0;
                for (volatile u32& a : g_from) same += a == ip;
                ok = homeAddress(ip) && g_waiting < UNPROVEN && same < UNPROVEN_SAME;
                if (ok) { __atomic_fetch_add(&g_waiting, 1, __ATOMIC_RELAXED); g_from[me] = ip; }
            }
        }
        if (s < 0) { sched::nap(g_listen >= 0 ? 30 : 300); continue; }
        if (ok) serve(s, ip, g_from[me]);
        g_from[me] = 0;
        net::tcpClose(s);
    }
}
bool startThreads() {
    static int started = 0;
    for (; started < SLOTS; ++started) {
        int id = sched::create(worker, STACK);
        if (id < 0) return started > 0;
        sched::setName(id, "sshd");
    }
    return true;
}
}

void tick(bool in) {
    static u64 slow = 0;
    static char owner[128] = "";
    if (g_note.ready) { notify("Вход по SSH", g_note.text, "app-terminal", N_INFO); g_note.ready = false; }
    shell::remoteTick();
    if (now() - slow < 500) return;
    slow = now();
    if (strcmp(owner, shell::userHome())) { scopy(owner, shell::userHome(), sizeof(owner)); g_loggedIn = false; }   // вошёл другой: прежних закрыть
    if (in) g_loggedIn = true;                  // экран блокировки вошедшим не мешает
    int port = cfgInt("ssh.port", 22);
    if (port < 1 || port > 65535) port = 22;
    bool want = g_loggedIn && cfgInt("ssh.on", 0) && !strncmp(owner, "/home/", 6);
    if (g_kick && !g_live && !g_waiting) g_kick = false;
    if (want) {
        MutexGuard g(g_lock);
        scopy(g_user, shell::userLogin(), sizeof(g_user));
        scopy(g_home, owner, sizeof(g_home));
        passwordSum(g_sum, sizeof(g_sum));
        g_passwords = cfgInt("ssh.pass", 0) && passhash::valid(g_sum);
    }
    if (g_listen >= 0 && (!want || port != g_port)) {
        MutexGuard g(g_lock);
        net::tcpUnlisten(g_listen);
        g_listen = -1;
        g_kick = true;
        klog::f("sshd: порт закрыт\n");
    }
    if (want && g_listen < 0 && !g_kick) {
        if (!g_haveKey) g_haveKey = loadHostKey();
        if (!g_haveKey || !startThreads()) return;
        MutexGuard g(g_lock);
        g_port = port;
        g_listen = net::tcpListen(0, (u16)port, 4);
        if (g_listen >= 0) klog::f("sshd: порт %d открыт\n", port);
    }
}
void userLeft() { g_loggedIn = false; }
bool listening() { return g_listen >= 0; }
int port() { return g_port; }
int sessions() { return g_live; }
void kick() { if (g_live || g_waiting) g_kick = true; }
bool hostFingerprint(char out[FINGERPRINT]) {
    if (!g_haveKey) g_haveKey = loadHostKey();
    if (!g_haveKey) return false;
    Buf b;
    b.str("ssh-ed25519"); b.str(g_host.pub, 32);
    fingerprint({ b.p(), b.size() }, out);
    return true;
}
int keyCount() {
    u64 n = 0;
    char* t = sshc::sshRead("authorized_keys", n);
    int k = t ? authorizedCount(t, n) : 0;
    if (t) heap::kfree(t);
    return k;
}
Added addKey(const char* line, u64 n) {
    // Разбираем той же функцией, что и вход: что она не узнает, того и не пишем.
    while (n && (u8)line[n - 1] <= ' ') --n;
    if (n > 8000 || authorizedCount(line, n) != 1) return Added::BAD;
    for (u64 i = 0; i < n; ++i) if ((u8)line[i] < 32 && line[i] != '\t') return Added::BAD;
    u64 a = 0, b = 0;
    while (line[a] != ' ' && line[a] != '\t') ++a;
    while (a < n && (line[a] == ' ' || line[a] == '\t')) ++a;
    for (b = a; b < n && line[b] != ' ' && line[b] != '\t';) ++b;
    Buf blob;
    char kind[40];
    if (!unbase64(line + a, b - a, blob) || !keyKind({ blob.p(), blob.size() }, kind, sizeof(kind))) return Added::BAD;
    u64 k = 0;
    char* t = sshc::sshRead("authorized_keys", k);
    bool have = t && authorized(t, k, { blob.p(), blob.size() });
    if (t) heap::kfree(t);
    if (have) return Added::ALREADY;
    Buf out;
    out.put(line, n); out.text("\n");
    return !out.bad && sshc::sshAppend("authorized_keys", reinterpret_cast<const char*>(out.p()), out.size()) ? Added::OK : Added::FAILED;
}
}

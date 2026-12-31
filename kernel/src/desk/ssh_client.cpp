// ЫвакОС - SSH-клиент (см. ssh_client.hpp).
#include "ssh_client.hpp"
#include "ssh_copy.hpp"
#include "app_ssh.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../cpu/pit.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../net/net.hpp"
#include "../sched/sched.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk::sshc {
using namespace net::ssh;
namespace {
constexpr u64 STACK = 256 * 1024, OUT_MAX = 512 * 1024;
constexpr int CONNECT_MS = 15000, HELLO_MS = 30000, SEND_MS = 20000;
constexpr u64 ALIVE_MS = 30000, LOST_MS = 100000;

u64 now() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

struct Job {
    volatile bool used = false, inputEnd = false, pending = false, busy = false, stop = false, forget = false;
    Task task;
    Mutex lock;                               // in, out, note
    Buf in, out;
    volatile int cols = 80, rows = 24;
    int code = 255;
    char note[360] = {};
    int tid = -1;
};
Job g_jobs[JOBS];

void say(Job& j, const char* s, u64 n) { MutexGuard g(j.lock); j.out.put(s, n); }
void say(Job& j, const char* s) {             // в окне перевод строки двумя символами
    s = ui::locale::tr(s);
    for (const char* p = s; *p;) {
        const char* e = p;
        while (*e && *e != '\n') ++e;
        say(j, p, (u64)(e - p));
        if (*e) { say(j, "\r\n", 2); ++e; }
        p = e;
    }
}

// Строка от человека. Правка только Backspace, Ctrl+C и Ctrl+D отменяют.
bool readLine(Job& j, bool echo, char* out, int cap) {
    int n = 0;
    for (;;) {
        if (j.stop) return false;
        u8 c;
        {
            MutexGuard g(j.lock);
            if (j.in.size()) { c = *j.in.p(); j.in.drop(1); } else c = 0;
        }
        if (!c) { sched::nap(10); continue; }
        if (c == 3 || c == 4) { say(j, "\n"); return false; }
        if (c == '\r' || c == '\n') { out[n] = 0; say(j, "\n"); return true; }
        if (c == 8 || c == 127) {
            if (!n) continue;
            while (n > 0 && ((u8)out[n - 1] & 0xC0) == 0x80) --n;
            if (n) --n;
            if (echo) say(j, "\b \b", 3);
            continue;
        }
        if (c < 32 || n >= cap - 1) continue;
        out[n++] = (char)c;
        if (echo) { char s = (char)c; say(j, &s, 1); }
    }
}

class Talk : public Client {
public:
    Job& j;
    char known[40] = {};                      // вид ключа, который уже записан для этого сервера
    char algs[120] = {};
    bool raw = false;                         // вывод программы как есть
    bool passUsed = false;
    Buf data;                                 // SFTP: пришло от сервера
    explicit Talk(Job& job) : j(job) {}
    u64 held() const override { MutexGuard g(j.lock); return j.out.size(); }   // окно не успевает: сервер подождёт

    void learn() {
        u64 n = 0;
        char* t = sshRead("known_hosts", n);
        if (t) knownHost(t, n, j.task.host, j.task.port, {}, known, sizeof(known));
        if (t) heap::kfree(t);
    }
    // Ключ того вида, что уже знаем, просим первым: иначе сервер покажет другой, и мы
    // спросим про него как про незнакомый.
    const char* hostAlgs() override {
        if (!strcmp(known, "ssh-rsa")) return "rsa-sha2-512,rsa-sha2-256,ssh-ed25519,ecdsa-sha2-nistp256";
        if (!strcmp(known, "ecdsa-sha2-nistp256")) return "ecdsa-sha2-nistp256,ssh-ed25519,rsa-sha2-512,rsa-sha2-256";
        return SIG_ALGS;
    }
    bool trustHost(Span key) override {
        char fp[FINGERPRINT], kind[40];
        fingerprint(key, fp);
        if (!keyKind(key, kind, sizeof(kind))) return false;
        u64 n = 0;
        char* t = sshRead("known_hosts", n);
        Known k = t ? knownHost(t, n, j.task.host, j.task.port, key, known, sizeof(known)) : Known::NEW;
        if (t) heap::kfree(t);
        if (k == Known::SAME) return true;
        if (k == Known::REVOKED) { fail("ключ этого сервера помечен в known_hosts как отозванный"); return false; }
        if (k == Known::CHANGED) {
            say(j, "\nВНИМАНИЕ: ключ сервера не тот, что был раньше.\n"
                   "Либо на сервере переустановили систему, либо кто-то посередине выдаёт себя за него.\n"
                   "Сейчас сервер показал "); say(j, kind); say(j, "\n  "); say(j, fp);
            say(j, "\nСпросите владельца сервера. Если всё верно, забудьте старый ключ:\n  ssh-keygen -R ");
            say(j, j.task.host);
            if (j.task.port != 22) { char p[16] = " -p "; scatNum(p, (u64)j.task.port, sizeof(p)); say(j, p); }
            say(j, "\n");
            fail("ключ сервера изменился, соединение закрыто");
            return false;
        }
        if (!strcmp(j.task.expect, fp)) return remember(key);
        if (j.task.expect[0] || !j.task.talk) {
            {
                MutexGuard g(j.lock);
                scopy(j.note, j.task.expect[0] ? "ключ сервера другой: " : "сервер незнакомый, его ключ ", sizeof(j.note));
                scat(j.note, fp, sizeof(j.note));
                if (!j.task.expect[0]) scat(j.note, ". Сверьте с тем, что показывает сам сервер, и повторите с ключом -k и этим отпечатком", sizeof(j.note));
            }
            fail("ключ сервера не принят");
            return false;
        }
        say(j, "Сервер "); say(j, j.task.host); say(j, " раньше не встречался.\nЕго ключ "); say(j, kind); say(j, ":\n  "); say(j, fp);
        say(j, "\nСверьте с тем, что показывает сам сервер. Верить ему? (да/нет) ");
        char a[32];
        if (!readLine(j, true, a, sizeof(a)) || (strcmp(a, "да") && strcmp(a, "yes") && strcmp(a, "Да") && strcmp(a, "y") && strcmp(a, "д"))) {
            fail("ключ сервера не принят");
            return false;
        }
        return remember(key);
    }
    bool remember(Span key) {
        Buf line;
        knownLine(j.task.host, j.task.port, key, line);
        if (!sshAppend("known_hosts", reinterpret_cast<const char*>(line.p()), line.size())) say(j, "Ключ не записался: в следующий раз спрошу снова.\n");
        return true;
    }
    bool ask(const char* q, bool echo, char* out, int cap) override {
        if (!j.task.talk) { fail("сервер просит пароль: наберите ssh -t или заведите ключ командой ssh-copy-id"); return false; }
        passUsed = true;
        if (!strcmp(q, "Пароль: ")) { say(j, "Пароль "); say(j, setup.user); say(j, "@"); say(j, j.task.host); say(j, ": "); }
        else say(j, q);
        return readLine(j, echo, out, cap);
    }
    void notice(const char* t) override { if (j.task.talk) say(j, t); }
    void onData(const u8* d, u64 n, bool err) override {
        if (setup.goal == SFTP) { if (!err) data.put(d, n); return; }
        if (raw || !j.task.talk) say(j, reinterpret_cast<const char*>(d), n);
        else for (u64 i = 0, at = 0; i <= n; ++i) if (i == n || d[i] == '\n') { say(j, reinterpret_cast<const char*>(d + at), i - at); if (i < n) say(j, "\r\n", 2); at = i + 1; }
    }
};

struct Link {
    Job& j;
    Talk& t;
    int sock = -1;
    u64 heard = 0, asked = 0;
    char buf[32768];
    Link(Job& a, Talk& b) : j(a), t(b) {}

    bool flush() {
        while (t.out.size()) {
            u64 n = t.out.size() < 32768 ? t.out.size() : 32768;
            int k = net::tcpSend(sock, t.out.p(), (int)n, SEND_MS);
            if (k <= 0) { lost(net::lastError()); return false; }
            t.out.drop((u64)k);
        }
        return true;
    }
    void lost(const char* why) { MutexGuard g(j.lock); if (!j.note[0]) scopy(j.note, why, sizeof(j.note)); }
    // Одна порция с сети, ждать не дольше ms. false - разговор окончен.
    bool step(int ms) {
        if (j.stop) return false;
        if (!flush()) return false;
        u64 full;
        { MutexGuard g(j.lock); full = j.out.size(); }
        if (full > OUT_MAX) { sched::nap(5); return true; }   // окно не успевает рисовать: пусть сервер подождёт
        int n = net::tcpRecv(sock, buf, sizeof(buf), ms);
        if (n > 0) {
            heard = now();
            asked = 0;
            bool ok = t.feed(buf, (u64)n);
            bool sent = flush();
            return ok && sent;
        }
        if (n != -2) { if (!t.channelDone()) lost(n == 0 ? "сервер закрыл соединение" : "связь оборвалась"); return false; }
        u64 quiet = now() - heard;
        if (t.authed() && quiet > ALIVE_MS && !asked) { asked = 1; t.keepAlive(); return flush(); }
        if (quiet > (t.authed() ? LOST_MS : (u64)HELLO_MS)) { lost(t.authed() ? "сервер не отвечает, связь потеряна" : "сервер не отвечает"); return false; }
        return true;
    }
};

void pump(Link& l) {                          // оболочка или команда
    Job& j = l.j;
    Buf mine;
    int cols = j.cols, rows = j.rows;
    bool ended = false;
    while (!l.t.channelDone()) {
        if (l.t.started()) {
            l.t.topUp();
            bool last = j.inputEnd;
            { MutexGuard g(j.lock); if (j.in.size() && mine.size() < 65536) { mine.put(j.in.p(), j.in.size()); j.in.clear(); } last = last && !j.in.size(); }
            if (mine.size()) mine.drop(l.t.write(mine.p(), mine.size()));
            if (last && !mine.size() && !ended) { ended = true; l.t.sendEof(); }
            if (cols != j.cols || rows != j.rows) { cols = j.cols; rows = j.rows; l.t.resize(cols, rows); }
        }
        if (!l.step(mine.size() ? 1 : 8)) break;
    }
}

struct CopyPipe : sftp::Pipe {
    Link& l;
    u64 shown = 0;
    explicit CopyPipe(Link& x) : l(x) {}
    bool send(const Buf& b) override {
        for (u64 at = 0; at < b.size();) {
            u64 k = l.t.write(b.p() + at, b.size() - at);
            at += k;
            if (!(k ? l.flush() : l.step(50))) return false;
        }
        return true;
    }
    bool wait(Buf& in) override {
        while (!l.t.data.size()) if (l.t.channelDone() || !l.step(50)) return false;
        in.put(l.t.data.p(), l.t.data.size());
        l.t.data.clear();
        return !in.bad;
    }
    void progress(u64 done, u64 total) override {
        Job& j = l.j;
        if (!j.task.talk || (now() - shown < 200 && done < total)) return;
        shown = now();
        char s[120] = "\r  ";
        scatNum(s, total ? done * 100 / total : 100, sizeof(s));
        scat(s, "%  ", sizeof(s));
        scatNum(s, done / 1024, sizeof(s)); scat(s, " из ", sizeof(s)); scatNum(s, total / 1024, sizeof(s));
        scat(s, " КБ\x1b[K", sizeof(s));
        say(j, s, strlen(s));
    }
};

bool waitStart(Link& l) {
    while (!l.t.started()) if (!l.step(20)) return false;
    return true;
}

int copyId(Link& l) {
    if (!waitStart(l)) return 255;
    if (!l.t.passUsed) { l.t.sendEof(); say(l.j, "Сервер уже пускает по вашему ключу, добавлять нечего.\n"); l.t.closeChannel(); l.flush(); return 0; }
    char line[PUBLIC_LINE];
    publicLine(l.t.setup.keys[0], line);
    scat(line, "\n", sizeof(line));
    l.t.write(line, strlen(line));
    l.t.sendEof();
    pump(l);
    if (l.t.exitCode == 0) say(l.j, "Ключ добавлен. Теперь ssh на этот сервер пускает без пароля.\n");
    return l.t.exitCode < 0 ? 255 : l.t.exitCode;
}

void run(Job& j) {
    const Task& t = j.task;
    u32 ip = 0;
    if (!net::parseIp(t.host, ip) && !net::resolve(t.host, ip)) { scopy(j.note, t.host, sizeof(j.note)); scat(j.note, ": нет такого адреса", sizeof(j.note)); return; }
    int s = net::tcpConnect(ip, (u16)t.port, CONNECT_MS);
    if (s < 0) { scopy(j.note, t.host, sizeof(j.note)); scat(j.note, ": не соединяется, ", sizeof(j.note)); scat(j.note, net::lastError(), sizeof(j.note)); return; }
    Talk* c = new Talk(j);
    Link* l = c ? new Link(j, *c) : nullptr;
    Key* key = new Key;
    if (l && key) {
        l->sock = s;
        l->heard = now();
        KeyRead kr = myKey(*key);
        if (kr == KeyRead::OK) { c->setup.keys = key; c->setup.nkeys = 1; }
        else if (haveKeyFile() && t.talk) say(j, kr == KeyRead::LOCKED ? "Ключ ~/.ssh/id_ed25519 под паролем, такие пока не читаются. Вход по паролю.\n" : "Ключ ~/.ssh/id_ed25519 не читается. Вход по паролю.\n");
        scopy(c->setup.user, t.user, sizeof(c->setup.user));
        c->setup.cols = j.cols; c->setup.rows = j.rows;
        c->setup.pty = t.kind == Kind::SHELL || (t.kind == Kind::COMMAND && t.pty);
        c->raw = c->setup.pty;
        c->setup.goal = t.kind == Kind::SHELL ? Client::SHELL : t.kind == Kind::COPY ? Client::SFTP : Client::EXEC;
        scopy(c->setup.command, t.kind == Kind::COPY_ID ? "umask 077; mkdir -p ~/.ssh && cat >> ~/.ssh/authorized_keys" : t.command, sizeof(c->setup.command));
        c->learn();
        c->start();
        if (t.kind == Kind::COPY) {
            if (waitStart(*l)) { CopyPipe p(*l); j.code = copyFiles(t, p, [](void* x, const char* m) { say(*static_cast<Job*>(x), m); }, &j, j.note, sizeof(j.note)) ? 0 : 1; c->closeChannel(); l->flush(); }
        } else if (t.kind == Kind::COPY_ID) j.code = copyId(*l);
        else { pump(*l); if (c->started()) j.code = c->exitCode >= 0 ? c->exitCode : 255; }
        if (c->dead() && c->error()[0] && !j.note[0]) { l->flush(); scopy(j.note, c->error(), sizeof(j.note)); }
        else if (c->exitSignal[0] && !j.note[0]) { scopy(j.note, "программу на сервере остановил сигнал ", sizeof(j.note)); scat(j.note, c->exitSignal, sizeof(j.note)); }
    } else scopy(j.note, "не хватило памяти", sizeof(j.note));
    if (key) { wipe(key, sizeof(Key)); delete key; }
    delete l;
    delete c;
    net::tcpClose(s);
}

[[noreturn]] void worker() {
    static volatile int next = 0;
    Job& j = g_jobs[__atomic_fetch_add(&next, 1, __ATOMIC_RELAXED)];
    for (;;) {
        if (!j.pending) { sched::nap(j.used ? 5 : 100); continue; }
        j.pending = false;
        run(j);
        j.busy = false;
        while (!j.forget) sched::nap(20);
        MutexGuard g(j.lock);
        j.in.free(); j.out.free();
        j.forget = false;
        j.used = false;
    }
}

fs::Node* sshDir(bool make) {                 // под treeLock
    fs::Node* h = homeDir();
    fs::Node* d = h ? fs::find(h, ".ssh") : nullptr;
    if (!d && make && h) {
        d = fs::mkdir(h, ".ssh");
        if (d) { d->mode = 0700; d->uid = d->gid = fs::UID_USER; }
    }
    return d && d->isDir ? d : nullptr;
}
}

char* sshRead(const char* name, u64& n) {
    MutexGuard g(fs::treeLock());
    fs::Node* d = sshDir(false);
    fs::Node* f = d ? fs::find(d, name) : nullptr;
    n = 0;
    return f && !f->isDir ? fs::readTemp(f, n) : nullptr;
}
bool sshAppend(const char* name, const char* data, u64 n) {
    MutexGuard g(fs::treeLock());
    fs::Node* d = sshDir(true);
    if (!d) return false;
    fs::Node* f = fs::find(d, name);
    if (!f) f = fs::createFile(d, name);
    if (!f || f->isDir) return false;
    f->mode = 0600; f->uid = f->gid = fs::UID_USER;
    u64 have = 0;
    char* t = fs::readTemp(f, have);
    bool gap = t && have && t[have - 1] != '\n';
    if (t) heap::kfree(t);
    return (!gap || fs::write(f, "\n", 1, true)) && fs::write(f, data, n, true);
}
bool haveKeyFile() { u64 n; char* t = sshRead("id_ed25519", n); if (t) { wipe(t, n); heap::kfree(t); } return t; }
KeyRead myKey(Key& k) {
    u64 n = 0;
    char* t = sshRead("id_ed25519", n);
    if (!t) return KeyRead::BROKEN;
    KeyRead r = readPrivate(t, n, k);
    wipe(t, n);
    heap::kfree(t);
    return r;
}
bool makeKey(Key& k) {
    if (haveKeyFile()) return false;
    edKeypair(k.pub, k.secret);
    scopy(k.note, shell::userLogin(), sizeof(k.note) - 8);
    scat(k.note, "@yvakos", sizeof(k.note));
    Buf b;
    writePrivate(k, b);
    char pub[PUBLIC_LINE];
    publicLine(k, pub);
    scat(pub, "\n", sizeof(pub));
    return !b.bad && sshAppend("id_ed25519", reinterpret_cast<const char*>(b.p()), b.size()) && sshAppend("id_ed25519.pub", pub, strlen(pub));
}
int forgetHost(const char* host, int port) {
    u64 n = 0;
    char* t = sshRead("known_hosts", n);
    if (!t) return 0;
    Buf keep;
    int gone = 0;
    char kind[40];
    for (u64 at = 0; at < n;) {
        u64 e = at;
        while (e < n && t[e] != '\n') ++e;
        if (e < n) ++e;
        if (knownHost(t + at, e - at, host, port, {}, kind, sizeof(kind)) != Known::NEW || kind[0]) ++gone; else keep.put(t + at, e - at);
        at = e;
    }
    heap::kfree(t);
    if (!gone || keep.bad) return 0;
    MutexGuard g(fs::treeLock());
    fs::Node* d = sshDir(false);
    fs::Node* f = d ? fs::find(d, "known_hosts") : nullptr;
    return f && fs::write(f, keep.size() ? reinterpret_cast<const char*>(keep.p()) : "", keep.size(), false) ? gone : 0;
}

bool target(const char* s, Task& t) {
    const char* at = nullptr;
    for (const char* p = s; *p; ++p) { if (*p == '@') at = p; if ((u8)*p <= ' ') return false; }
    const char* h = at ? at + 1 : s;
    if (at) { if (at == s || (u64)(at - s) >= sizeof(t.user)) return false; copy(t.user, s, (u64)(at - s)); t.user[at - s] = 0; }
    else scopy(t.user, shell::userLogin(), sizeof(t.user));
    if (!*h || *h == '-' || strlen(h) >= sizeof(t.host)) return false;
    scopy(t.host, h, sizeof(t.host));
    return true;
}

int start(const Task& t) {
    for (int i = 0; i < JOBS; ++i) if (g_jobs[i].tid < 0) {
        g_jobs[i].tid = sched::create(worker, STACK);
        if (g_jobs[i].tid >= 0) sched::setName(g_jobs[i].tid, "ssh: соединение");
    }
    for (int i = 0; i < JOBS; ++i) {
        Job& j = g_jobs[i];
        if (j.used || j.tid < 0) continue;
        j.used = true;
        j.task = t;
        j.stop = false; j.forget = false; j.inputEnd = false;
        j.cols = t.cols; j.rows = t.rows;
        j.code = 255; j.note[0] = 0;
        j.busy = true;
        asm volatile("" ::: "memory");
        j.pending = true;
        return i;
    }
    return -1;
}
int output(int id, char* buf, int cap) {
    Job& j = g_jobs[id];
    MutexTry g(j.lock);
    if (!g.ok) return 0;
    u64 n = j.out.size() < (u64)cap ? j.out.size() : (u64)cap;
    copy(buf, j.out.p(), n);
    j.out.drop(n);
    return (int)n;
}
bool input(int id, const char* s, int n) {
    MutexGuard g(g_jobs[id].lock);
    if (g_jobs[id].in.size() > 1024 * 1024) return false;
    g_jobs[id].in.put(s, (u64)n);
    return true;
}
void endInput(int id) { g_jobs[id].inputEnd = true; }

namespace {
Mutex g_openLock;
Task g_open;
volatile bool g_wantOpen = false;
}
void openWindow(const Task& t) { MutexGuard g(g_openLock); g_open = t; g_wantOpen = true; }
void tick() {
    if (!g_wantOpen) return;
    MutexGuard g(g_openLock);
    g_wantOpen = false;
    launchSsh(g_open);
}
void resize(int id, int cols, int rows) { g_jobs[id].cols = cols; g_jobs[id].rows = rows; }
bool running(int id) { return g_jobs[id].busy; }
int finish(int id, char* note, int cap) {
    Job& j = g_jobs[id];
    int code = j.code;
    scopy(note, j.note, cap);
    j.forget = true;
    return code;
}
void stop(int id) { g_jobs[id].stop = true; g_jobs[id].forget = true; }
}

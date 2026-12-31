// ЫвакОС - SSH: сторона сервера (см. session.hpp).
#include "session.hpp"

namespace yvak::net::ssh {
namespace {
constexpr int COLS_MAX = 512, ROWS_MAX = 256;
int size(u32 v, int max, int def) { return !v ? def : v > (u32)max ? max : (int)v; }
}

void Server::refuse(bool password) {
    if (++tries_ >= MAX_TRIES || (password && ++passTries_ >= MAX_PASSWORDS)) { disconnect(14, "слишком много неудачных попыток входа"); return; }
    Buf b;
    b.byte(M_AUTH_FAILURE); b.str(setup.passwords ? "publickey,password" : "publickey"); b.flag(false);
    send(b);
}
void Server::accept(const char* how) {
    authed_ = true;
    u8 ok = M_AUTH_SUCCESS;
    Buf b;
    b.put(&ok, 1);
    send(b);
    onLogin(how);
}

void Server::auth(Reader r, Span whole) {
    char user[64];
    bool named = r.str().text(user, sizeof(user)) && user[0];
    Span service = r.str(), method = r.str();
    if (!r.ok || !service.is("ssh-connection")) { disconnect(2, "испорченный пакет"); return; }
    if (!named) { refuse(false); return; }
    scopy(user_, user, sizeof(user_));
    if (method.is("none")) {
        if (setup.banner[0] && !tries_) { Buf b; b.byte(M_AUTH_BANNER); b.str(setup.banner); b.str(""); send(b); }
        refuse(false);
        return;
    }
    if (method.is("password")) {
        bool change = r.flag();
        char pass[256];
        bool ok = r.str().text(pass, sizeof(pass)) && r.ok && !change && setup.passwords && allowPassword(user, pass);
        wipe(pass, sizeof(pass));
        if (ok) accept("паролем"); else refuse(true);
        return;
    }
    if (method.is("publickey")) {
        bool withSig = r.flag();
        Span alg = r.str(), key = r.str();
        u64 upTo = (u64)(r.p - whole.p);
        if (!r.ok) { disconnect(2, "испорченный пакет"); return; }
        if (!inList({ reinterpret_cast<const u8*>(SIG_ALGS), len(SIG_ALGS) }, alg) || !allowKey(user, key)) { refuse(false); return; }
        if (!withSig) {
            Buf b;
            b.byte(M_AUTH_60); b.str(alg.p, alg.n); b.str(key.p, key.n);
            send(b);
            return;
        }
        Span sig = r.str();
        Buf what;
        what.str(session_, HASH);
        what.put(whole.p, upTo);
        if (r.ok && !r.n && !what.bad && verify(key, alg, sig, what.p(), what.size())) accept("ключом");
        else refuse(true);
        return;
    }
    refuse(false);
}

void Server::onPacket(u8 type, Reader r, Span whole) {
    if (type == M_EXT_INFO) return;
    if (!service_) {
        if (type != M_SERVICE_REQUEST || !r.str().is("ssh-userauth")) { disconnect(7, "такой службы нет"); return; }
        service_ = true;
        Buf b;
        b.byte(M_SERVICE_ACCEPT); b.str("ssh-userauth");
        send(b);
        return;
    }
    if (type == M_AUTH_REQUEST) { if (!authed_) auth(r, whole); return; }
    if (!authed_) { disconnect(2, "сначала вход"); return; }
    if (type == M_CH_OPEN) {
        Span kind = r.str();
        u32 id = r.num(), win = r.num(), max = r.num();
        if (!r.ok) { disconnect(2, "испорченный пакет"); return; }
        bool session = kind.is("session");
        if (!session || channelOpen() || running_) {
            Buf b;
            b.byte(M_CH_OPEN_FAIL); b.num(id); b.num(session ? 4 : 1);
            b.str(session ? "one session per connection" : "forwarding is not supported"); b.str("");
            send(b);
            return;
        }
        openWith(id, win, max);
        pty = false;
        Buf b;
        b.byte(M_CH_OPEN_OK); b.num(id); b.num(0); b.num(WINDOW); b.num(CHUNK);
        send(b);
        return;
    }
    if (!channelPacket(type, r)) disconnect(2, "неожиданный пакет");
}

void Server::onRequest(Span name, bool reply, Reader r) {
    bool ok = false;
    if (name.is("pty-req") && !running_) {
        r.str();
        cols = size(r.num(), COLS_MAX, 80); rows = size(r.num(), ROWS_MAX, 24);
        ok = pty = r.ok;
    } else if (name.is("window-change")) {
        cols = size(r.num(), COLS_MAX, 80); rows = size(r.num(), ROWS_MAX, 24);
        ok = r.ok;
        if (ok && running_) onResize();
    } else if (name.is("signal")) {
        onSignal(r.str());
        ok = true;
    } else if (!running_) {
        // Ответ уходит раньше первого вывода программы, поэтому флаг ставим до запуска.
        char cmd[1024];
        if (name.is("shell")) ok = onShell();
        else if (name.is("exec")) ok = r.str().text(cmd, sizeof(cmd)) && r.ok && onExec(cmd);
        else if (name.is("subsystem")) ok = r.str().is("sftp") && onSftp();
        running_ = ok;
    }
    if (reply) answer(ok);
}

void Server::exit(int code) {
    if (!channelOpen()) return;
    Buf b;
    beginRequest(b, "exit-status", false);
    b.num((u32)code);
    send(b);
    sendEof();
    closeChannel();
}
}

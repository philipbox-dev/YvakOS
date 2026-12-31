// ЫвакОС - SSH: сторона клиента (см. session.hpp).
#include "session.hpp"

namespace yvak::net::ssh {
namespace {
constexpr int MAX_ASKS = 3;

// Чужой текст в терминал: без управляющих символов, кроме перевода строки и табуляции.
void clean(char* s) {
    char* o = s;
    for (; *s; ++s) if ((u8)*s >= 32 ? *s != 127 : *s == '\n' || *s == '\t') *o++ = *s;
    *o = 0;
}
}

void Client::beginAuth(Buf& b, const char* method) {
    b.byte(M_AUTH_REQUEST); b.str(setup.user); b.str("ssh-connection"); b.str(method);
}
void Client::onReady() {
    Buf b;
    b.byte(M_SERVICE_REQUEST); b.str("ssh-userauth");
    send(b);
}

// Подписываем номер разговора и сам запрос: подпись не годится ни для другого сервера, ни повторно.
void Client::tryKey(const Key& k) {
    Buf b, blob, sig, signedPart;
    beginAuth(b, "publickey");
    b.flag(true); b.str("ssh-ed25519");
    blob.str("ssh-ed25519"); blob.str(k.pub, 32);
    b.str(blob);
    signedPart.str(session_, HASH);
    signedPart.put(b.p(), b.size());
    u8 s[64];
    if (signedPart.bad || !edSign(s, signedPart.p(), signedPart.size(), k.secret)) { fail("не хватило памяти"); return; }
    sig.str("ssh-ed25519"); sig.str(s, 64);
    b.str(sig);
    method_ = PUBKEY;
    send(b);
}

void Client::nextAuth(Span methods, bool partial) {
    auto has = [&](const char* m) { return inList(methods, { reinterpret_cast<const u8*>(m), len(m) }); };
    if (partial) notice("Сервер принял это и просит ещё одно подтверждение.\n");
    else if (asked_) notice("Не подошло, попробуйте ещё раз.\n");
    if (has("publickey") && nextKey_ < setup.nkeys) { asked_ = false; tryKey(setup.keys[nextKey_++]); return; }
    if (has("keyboard-interactive") && tries_ < MAX_ASKS && kbd_ < MAX_ASKS) {
        ++kbd_;
        Buf b;
        beginAuth(b, "keyboard-interactive"); b.str(""); b.str("");
        method_ = KEYBOARD;
        asked_ = false;
        send(b);
        return;
    }
    if (has("password") && tries_ < MAX_ASKS) {
        ++tries_;
        char pass[256];
        if (!ask("Пароль: ", false, pass, sizeof(pass))) { disconnect(14, "вход отменён"); return; }
        Buf b;
        beginAuth(b, "password"); b.flag(false); b.str(pass);
        wipe(pass, sizeof(pass));
        method_ = PASSWORD;
        asked_ = true;
        send(b);
        return;
    }
    bool byKeys = !has("password") && !has("keyboard-interactive");
    disconnect(14, byKeys ? (setup.nkeys ? "сервер пускает только по ключу, а ваш ключ ему не знаком" : "сервер пускает только по ключу: создайте его командой ssh-keygen")
                          : "вход не удался: сервер не принял ни ключ, ни пароль");
}

void Client::infoRequest(Reader r) {
    char name[200], text[1000], q[300], a[256];
    r.str().text(name, sizeof(name));
    r.str().text(text, sizeof(text));
    r.str();
    u32 n = r.num();
    if (!r.ok || n > 16) { disconnect(2, "испорченный пакет"); return; }
    clean(name); clean(text);
    if (name[0]) { notice(name); notice("\n"); }
    if (text[0]) { notice(text); notice("\n"); }
    Buf b;
    b.byte(M_AUTH_61); b.num(n);
    for (u32 i = 0; i < n; ++i) {
        if (!r.str().text(q, sizeof(q))) scopy(q, "Ответ: ", sizeof(q));
        bool echo = r.flag();
        if (!r.ok) { disconnect(2, "испорченный пакет"); return; }
        clean(q);
        if (!ask(q, echo, a, sizeof(a))) { disconnect(14, "вход отменён"); return; }
        b.str(a);
        wipe(a, sizeof(a));
        asked_ = true;
    }
    send(b);
}

void Client::onPacket(u8 type, Reader r, Span) {
    if (type == M_EXT_INFO) return;
    if (authed_) {
        if (type == M_CH_OPEN_OK && !channelOpen() && !channelDone()) {
            r.num();
            u32 id = r.num(), win = r.num(), max = r.num();
            if (!r.ok) { disconnect(2, "испорченный пакет"); return; }
            openWith(id, win, max);
            onOpen();
            return;
        }
        if (type == M_CH_OPEN_FAIL) { disconnect(11, "сервер не дал открыть сеанс"); return; }
        if (type == M_CH_OPEN) {                  // сервер не должен ничего открывать у нас
            r.str();
            u32 id = r.num();
            Buf b;
            b.byte(M_CH_OPEN_FAIL); b.num(id); b.num(1); b.str("no"); b.str("");
            send(b);
            return;
        }
        if (!channelPacket(type, r)) disconnect(2, "неожиданный пакет");
        return;
    }
    switch (type) {
        case M_SERVICE_ACCEPT: {
            Buf b;
            beginAuth(b, "none");
            method_ = NONE;
            send(b);
            return;
        }
        case M_AUTH_BANNER: {
            char t[2000];
            Span s = r.str();
            if (s.n >= sizeof(t)) s.n = sizeof(t) - 1;
            if (s.text(t, sizeof(t))) { clean(t); notice(t); }
            return;
        }
        case M_AUTH_FAILURE: {
            Span m = r.str();
            bool partial = r.flag();
            if (!r.ok) { disconnect(2, "испорченный пакет"); return; }
            nextAuth(m, partial);
            return;
        }
        case M_AUTH_60:
            if (method_ == KEYBOARD) { infoRequest(r); return; }
            if (method_ == PASSWORD) { disconnect(14, "сервер требует сменить пароль, сделайте это с другого компьютера"); return; }
            break;
        case M_AUTH_SUCCESS: {
            authed_ = true;
            Buf b;
            b.byte(M_CH_OPEN); b.str("session"); b.num(0); b.num(WINDOW); b.num(CHUNK);
            send(b);
            return;
        }
        default: break;
    }
    disconnect(2, "неожиданный пакет");
}

void Client::askStart() {
    Buf b;
    if (setup.goal == SHELL) beginRequest(b, "shell", true);
    else if (setup.goal == EXEC) { beginRequest(b, "exec", true); b.str(setup.command); }
    else { beginRequest(b, "subsystem", true); b.str("sftp"); }
    send(b);
}
void Client::onOpen() {
    if (setup.goal != SFTP && setup.pty) {
        Buf b;
        beginRequest(b, "pty-req", false);
        b.str(setup.term);
        b.num((u32)setup.cols); b.num((u32)setup.rows); b.num(0); b.num(0);
        b.str("");
        send(b);
    }
    askStart();
}
void Client::onReply(bool ok) {
    if (started_) return;
    if (!ok) { disconnect(11, setup.goal == SFTP ? "на сервере выключена передача файлов (sftp)" : "сервер не запустил команду"); return; }
    started_ = true;
}
void Client::resize(int cols, int rows) {
    setup.cols = cols; setup.rows = rows;
    if (!channelOpen() || !setup.pty || setup.goal == SFTP) return;
    Buf b;
    beginRequest(b, "window-change", false);
    b.num((u32)cols); b.num((u32)rows); b.num(0); b.num(0);
    send(b);
}
void Client::onRequest(Span name, bool reply, Reader r) {
    bool known = true;
    if (name.is("exit-status")) exitCode = (int)(r.num() & 0xFF);
    else if (name.is("exit-signal")) r.str().text(exitSignal, sizeof(exitSignal));
    else known = false;
    if (reply) answer(known);
}
}

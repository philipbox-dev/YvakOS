// ЫвакОС - клиент Telegram: вход, чаты, сообщения, файлы. Работает в одном потоке
// и держит по соединению на каждый дата-центр, который понадобился: файлы часто
// лежат не там, где аккаунт.
#include "client_state.hpp"
#include "io.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"

namespace yvak::tg {
struct Default { int dc; u32 ip; };
#ifdef TG_TEST_DC
const Default DEFAULT_DC[] = {
    { 1, 149u << 24 | 154u << 16 | 175u << 8 | 10u },
    { 2, 149u << 24 | 154u << 16 | 167u << 8 | 40u },
    { 3, 149u << 24 | 154u << 16 | 175u << 8 | 117u },
};
#else
const Default DEFAULT_DC[MAX_DC - 1] = {
    { 1, 149u << 24 | 154u << 16 | 175u << 8 | 53u },
    { 2, 149u << 24 | 154u << 16 | 167u << 8 | 51u },
    { 3, 149u << 24 | 154u << 16 | 175u << 8 | 100u },
    { 4, 149u << 24 | 154u << 16 | 167u << 8 | 91u },
    { 5, 91u << 24 | 108u << 16 | 56u << 8 | 130u },
};
#endif

void scopy(char* d, const char* s, int cap) {
    int i = 0;
    if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    // Обрезка не должна оставлять половину буквы: UTF-8 потом рисуется мусором.
    if (s && s[i]) while (i > 0 && ((u8)d[i] & 0xC0) == 0x80) --i;
    d[i] = 0;
}

char* dupText(const char* s) {
    u64 n = strlen(s);
    char* d = (char*)io::alloc(n + 1);
    if (d) memcpy(d, s, n + 1);
    return d;
}

Ring<Cmd> g_cmds;
Ring<Event> g_events;
State* g = nullptr;

Cmd* newCmd(int type) {
    Cmd* c = (Cmd*)io::alloc(sizeof(Cmd));
    if (!c) return nullptr;
    memset((void*)c, 0, sizeof(Cmd));
    c->type = type;
    return c;
}

void pushCmd(Cmd* c) { if (c) while (!g_cmds.push(c)) io::yield(); }

void pushEvent(Event* e) { while (!g_events.push(e)) io::yield(); }

Event* newEvent(int type) {
    Event* e = (Event*)io::alloc(sizeof(Event));
    if (!e) return nullptr;
    *e = Event{};
    e->type = type;
    return e;
}

void emitText(int type, const char* s, int a) {
    Event* e = newEvent(type);
    if (!e) return;
    e->a = a;
    scopy(e->text, s, sizeof(e->text));
    pushEvent(e);
}

void setAuth(int st) {
    if (g->auth == st) return;
    g->auth = st;
    Event* e = newEvent(EV_STATE);
    if (!e) return;
    e->a = st;
    pushEvent(e);
}

// Что хранится на диске: ключи дата-центров. С ними можно войти в аккаунт, поэтому
// файл лежит вне досягаемости обычных приложений, это проверяет окно.
struct __attribute__((packed)) Blob {
    u32 magic;
    int apiId, mainDc;
    char apiHash[HASH_LEN];
    u32 ips[MAX_DC + 1];
    u8 have[MAX_DC + 1], authed[MAX_DC + 1];
    AuthKey keys[MAX_DC + 1];
};

void saveState() {
    Blob* b = (Blob*)io::alloc(sizeof(Blob));
    if (!b) return;
    memset((void*)b, 0, sizeof(Blob));
    b->magic = BLOB_MAGIC;
    b->apiId = g->apiId;
    b->mainDc = g->mainDc;
    scopy(b->apiHash, g->apiHash, HASH_LEN);
    for (int i = 0; i <= MAX_DC; ++i) {
        b->ips[i] = g->ips[i];
        b->have[i] = g->links[i].haveKey;
        b->authed[i] = g->links[i].authed;
        b->keys[i] = g->links[i].key;
    }
    Event* e = newEvent(EV_SAVE);
    if (!e) { io::release(b); return; }
    e->data = (u8*)b;
    e->size = sizeof(Blob);
    pushEvent(e);
}

u32 peerHash(PeerKey k) { return (u32)(((u64)k.id * 0x9E3779B97F4A7C15ull) >> 40) ^ k.kind; }

Peer* findPeer(PeerKey k, bool create) {
    if (!g->peers) return nullptr;
    u32 at = peerHash(k) % MAX_PEERS;
    for (int i = 0; i < MAX_PEERS; ++i) {
        Peer& p = g->peers[(at + (u32)i) % MAX_PEERS];
        if (p.key == k) return &p;
        if (p.key.kind == P_NONE) {
            if (!create) return nullptr;
            p.key = k;
            return &p;
        }
    }
    return nullptr;
}

void emitMsg(Msg* m, int kind) {
    if (!m) return;
    // В "Избранном" сервер не ставит out, а чужих там не бывает. Без этого своё же
    // сообщение выглядело входящим, не находило заглушку и в ленте их было два.
    if (m->chat.kind == P_USER && g->selfId && m->chat.id == g->selfId) m->out = true;
    Event* e = newEvent(EV_MESSAGE);
    if (!e) { io::release(m->text); io::release(m); return; }
    e->msg = m;
    e->peer = m->chat;
    e->a = kind;
    pushEvent(e);
}

// Обёртка нужна на первом запросе каждого соединения: так сервер узнаёт слой схемы.
void wrapInit(Out& o, const Out& inner) {
    o.u32le(F_invokeWithLayer).u32le(LAYER);
    o.u32le(F_initConnection).u32le(0).u32le((u32)g->apiId).str("YvakOS").str("0.1").str("0.1").str("ru").str("").str("ru");
    o.raw(inner.data(), inner.size());
}

int freeReq() {
    for (int i = 0; i < MAX_REQ; ++i) if (g->reqs[i].type == R_NONE) return i;
    return -1;
}

#ifdef TG_HOST_TAP
void (*g_requestTap)(const u8*, u32) = nullptr;
#endif

u64 call(int link, const Out& q, int type, PeerKey peer, int a, u64 token) {
#ifdef TG_HOST_TAP
    if (g_requestTap) { g_requestTap(q.data(), q.size()); return 1; }
#endif
    int r = freeReq();
    if (r < 0) return 0;
    u64 id = g->links[link].sess.call(q);
    if (!id) return 0;
    g->reqs[r] = Req{ id, link, type, peer, a, token };
    return id;
}

// Пауза растёт: 3, 6, 12, 24, 48 с, дальше раз в минуту. Сдаваться нельзя: на школьной
// сети связь возвращается сама, и клиент должен вернуться вместе с ней.
constexpr u64 RECONNECT_MAX_MS = 60000;
u64 reconnectDelay(int fails) {
    int sh = fails > 1 ? fails - 1 : 0;
    if (sh > 5) sh = 5;
    u64 d = (u64)RECONNECT_MS << sh;
    return d > RECONNECT_MAX_MS ? RECONNECT_MAX_MS : d;
}

void dropLink(int dc, const char* why = "переподключаюсь") {
    Link& l = g->links[dc];
    l.conn.close(why);
    l.ready = false;
    ++l.fails;
    l.retryAt = io::nowMs() + reconnectDelay(l.fails);
}

// Куда стучаться на этой попытке. Сеть, которая режет Телеграм, обычно режет один
// адрес или порт: после двух неудач подряд берём адрес из встроенного списка, потом
// порты 80 и 5222 (сервер слушает и их).
struct Endpoint { u32 ip; u16 port; };
Endpoint pickEndpoint(int dc) {
    static const u16 PORTS[] = { 443, 80, 5222 };
    u32 ips[2] = { g->ips[dc], 0 };
    int nip = ips[0] ? 1 : 0;
    for (const Default& x : DEFAULT_DC)
        if (x.dc == dc && x.ip != ips[0]) ips[nip++] = x.ip;
    if (!nip) return { 0, 443 };
    int n = nip * (int)(sizeof(PORTS) / sizeof(PORTS[0]));
    int k = (g->links[dc].fails / 2) % n;
    return { ips[k % nip], PORTS[k / nip] };
}

void noteEndpoint(int dc, Endpoint e) {
    static Endpoint last[MAX_DC + 1];
    if (last[dc].ip == e.ip && last[dc].port == e.port) return;
    last[dc] = e;
    char line[80];
    int n = 0;
    auto put = [&](const char* s) { while (*s && n < 78) line[n++] = *s++; };
    auto num = [&](u32 v) { char b[12]; int k = 0; do { b[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k && n < 78) line[n++] = b[--k]; };
    put("tg: DC"); num((u32)dc); put(" адрес ");
    num(e.ip >> 24); put("."); num(e.ip >> 16 & 255); put("."); num(e.ip >> 8 & 255); put("."); num(e.ip & 255);
    put(":"); num(e.port);
    line[n] = 0;
    io::log(line);
}

// Подключиться и, если надо, договориться о ключе. Занимает пару секунд, поток
// при этом стоит, но интерфейса это не трогает.
bool ensureLink(int dc) {
    Link& l = g->links[dc];
    if (l.ready && l.conn.isOpen()) return true;
    if (io::nowMs() < l.retryAt) return false;
    Endpoint ep = pickEndpoint(dc);
    u32 ip = ep.ip;
    if (!ip) { dropLink(dc, "адрес дата-центра неизвестен"); return false; }
    noteEndpoint(dc, ep);
    if (dc == g->mainDc) {
        if (!l.conn.open(ip, ep.port, dc)) { dropLink(dc); return false; }
    } else {
        // Чужой дата-центр может не отвечать секундами, а поток один на всё: пока он
        // ждал соединения, вставали и чаты, и файлы. Поэтому здесь только заглядываем.
        u64 now = io::nowMs();
        if (l.pendSock < 0) {
            l.pendSock = io::connectStart(ip, ep.port);
            l.pendAt = now;
            netlog::begin(l.pendTrace, ip, dc, now);
            if (l.pendSock < 0) { netlog::end(l.pendTrace, "сокет не открылся", now); dropLink(dc); }
            return false;
        }
        int st = io::connectState(l.pendSock);
        if (st == 0 && now - l.pendAt < LINK_CONNECT_MS) return false;
        int sock = l.pendSock;
        l.pendSock = -1;
        if (st <= 0) {
            io::connectAbort(sock);
            netlog::end(l.pendTrace, st < 0 ? "TCP не соединился" : "TCP не соединился за отведённое время", io::nowMs());
            dropLink(dc);
            return false;
        }
        bool adopted = l.conn.adopt(sock, dc, 8000, &l.pendTrace);
        l.pendTrace = netlog::Trace{};
        if (!adopted) { dropLink(dc); return false; }
    }
    if (!l.haveKey) {
        char err[ERR_LEN] = "";
        if (!createAuthKey(l.conn, dc, l.key, l.delta, err)) {
            emitText(EV_ERROR, err);
            dropLink(dc, "ключ не выработан");
            return false;
        }
        l.conn.note("ключ выработан");
        l.haveKey = true;
        saveState();
    }
    l.sess.bind(&l.conn, l.key, l.delta);
    Out cfg, wrapped;
    cfg.u32le(F_help_getConfig);
    wrapInit(wrapped, cfg);
    if (!call(dc, wrapped, R_CONFIG)) { dropLink(dc, "первый запрос не ушёл"); return false; }
    l.sess.resendAll();
    l.ready = true;
    l.conn.note("сессия готова");
    return true;
}

void afterLogin() {
    resetUpdates();
    g->links[g->mainDc].authed = true;
    setAuth(AS_READY);
    saveState();
    startSession();
}

void sendCodeReq() {
    Out o;
    o.u32le(F_auth_sendCode).str(g->phone).u32le((u32)g->apiId).str(g->apiHash).u32le(C_codeSettings).u32le(0);
    call(g->mainDc, o, R_SENDCODE);
}

bool startsWith(const char* s, const char* p) { while (*p) if (*s++ != *p++) return false; return true; }

int trailingNumber(const char* s) {
    int n = (int)strlen(s), v = 0, mul = 1;
    while (n > 0 && s[n - 1] >= '0' && s[n - 1] <= '9') { v += (s[n - 1] - '0') * mul; mul *= 10; --n; }
    return v;
}

void moveMainDc(int dc) {
    if (dc <= 0 || dc > MAX_DC - 1) return;
    g->mainDc = dc;
    saveState();
}

void finishTransfer(Transfer& t, bool ok) {
    Event* e = newEvent(EV_FILE);
    if (e) {
        e->token = t.token;
        e->a = ok;
        if (ok) { e->data = t.buf; e->size = (u32)t.got; t.buf = nullptr; }
        pushEvent(e);
    }
    if (t.buf) io::release(t.buf);
    t = Transfer{};
}

void nextChunk(int slot);

void linkAuthorized(int dc) {
    for (int i = 0; i < MAX_TRANSFER; ++i)
        if (g->xfer[i].used && g->xfer[i].waitingLink && g->xfer[i].link == dc) { g->xfer[i].waitingLink = false; nextChunk(i); }
}

// Файл в другом дата-центре: тамошний сервер про наш вход не знает, поэтому
// просим у основного разовый билет и предъявляем его там.
void startImport(int dc) {
    Link& l = g->links[dc];
    if (l.importing) return;
    if (dc == g->mainDc || l.authed) return;
    l.importing = true;
    Out o;
    o.u32le(F_auth_exportAuthorization).u32le((u32)dc);
    if (!call(g->mainDc, o, R_EXPORT, {}, dc)) l.importing = false;
}

void putLocation(Out& o, const FileRef& f) {
    if (f.kind == F_PHOTO) {
        o.u32le(C_inputPhotoFileLocation).i64le(f.id).i64le(f.access).bytes(f.ref, f.nref).str(f.thumb);
    } else if (f.kind == F_DOC) {
        o.u32le(C_inputDocumentFileLocation).i64le(f.id).i64le(f.access).bytes(f.ref, f.nref).str(f.thumb);
    } else {
        o.u32le(C_inputPeerPhotoFileLocation).u32le(0);
        putInputPeer(o, f.peer);
        o.i64le(f.id);
    }
}

void nextChunk(int slot) {
    Transfer& t = g->xfer[slot];
    if (!ensureLink(t.link)) { t.waitingLink = true; return; }
    Link& l = g->links[t.link];
    if (t.link != g->mainDc && !l.authed) { t.waitingLink = true; startImport(t.link); return; }
    // Размер из описания файла бывает приблизительным, поэтому конец определяем только
    // по короткому ответу. Без известного размера идём по одному куску.
    int want = t.f.size ? DL_WINDOW : 1;
    while (t.inflight < want && !t.eof && (t.next < t.f.size || t.inflight == 0)) {
        Out o;
        o.u32le(F_upload_getFile).u32le(0);
        putLocation(o, t.f);
        o.i64le((i64)t.next).u32le(DL_PART);
        // Смещение едет в поле адресата запроса: у файлов адресата нет.
        if (!call(t.link, o, R_FILE, PeerKey{ 0, (i64)t.next }, slot, t.token)) { finishTransfer(t, false); return; }
        t.next += DL_PART;
        ++t.inflight;
    }
}

void restartTransfer(Transfer& t);

// Ссылка живёт несколько часов, а история лежит на диске днями: поэтому старые треки падали
// сразу, на нуле байт. Сервер отдаёт свежую вместе с самим сообщением.
void refreshReference(int slot) {
    Transfer& t = g->xfer[slot];
    Out o;
    if (t.f.peer.kind == P_CHANNEL) {
        o.u32le(F_channels_getMessages);
        putChannel(o, t.f.peer);
    } else {
        o.u32le(F_messages_getMessages);
    }
    o.vec(1);
    o.u32le(C_inputMessageID).u32le((u32)t.f.msg);
    t.refreshing = t.refreshed = true;
    t.staleErrors = 0;
    if (!call(g->mainDc, o, R_REFRESH, t.f.peer, slot, t.token)) finishTransfer(t, false);
}

void onReference(const Req& r, const Obj* o) {
    Transfer& t = g->xfer[r.a];
    if (!t.used || t.token != r.token) return;
    t.refreshing = false;
    const Vec* v = o->vec("messages");
    bool found = false;
    for (int i = 0; v && i < v->n && !found; ++i) {
        Msg* m = v->items[i].o ? buildMsg(v->items[i].o) : nullptr;
        if (!m) continue;
        const FileRef* fresh = m->file.id == t.f.id ? &m->file : m->thumb.id == t.f.id ? &m->thumb : nullptr;
        if (fresh && fresh->nref) {
            t.f.nref = fresh->nref;
            memcpy(t.f.ref, fresh->ref, fresh->nref);
            found = true;
        }
        if (m->text) io::release(m->text);
        io::release(m);
    }
    if (!found) { finishTransfer(t, false); return; }
    restartTransfer(t);
    nextChunk(r.a);
}

void restartTransfer(Transfer& t) {
    t.got = t.done = t.next = 0;
    t.inflight = 0;
    t.eof = false;
}

void onChunk(const Req& r, const Obj* o) {
    int slot = r.a;
    Transfer& t = g->xfer[slot];
    if (!t.used || t.token != r.token) return;
    if (!o || o->id != C_upload_file) { finishTransfer(t, false); return; }
    Bytes b = o->bytes("bytes");
    u64 at = (u64)r.peer.id, end = at + b.n;
    if (end > MAX_FILE) { finishTransfer(t, false); return; }
    if (end > t.cap) {
        u64 cap = t.cap ? t.cap * 2 : (t.f.size ? t.f.size : (u64)DL_PART);
        while (cap < end) cap *= 2;
        u8* nb = (u8*)io::alloc(cap);
        if (!nb) { finishTransfer(t, false); return; }
        if (t.got) memcpy(nb, t.buf, t.got);
        if (t.buf) io::release(t.buf);
        t.buf = nb;
        t.cap = cap;
    }
    if (b.n) memcpy(t.buf + at, b.p, b.n);
    if (end > t.got) t.got = end;
    t.done += b.n;
    --t.inflight;
    if ((int)b.n < DL_PART) t.eof = true;
    if (t.eof && t.inflight == 0) { finishTransfer(t, true); return; }
    Event* e = newEvent(EV_PROGRESS);
    if (e) { e->token = t.token; e->a = (int)(t.done >> 10); e->b = (int)(t.f.size >> 10); pushEvent(e); }
    nextChunk(slot);
}

void failUpload(u32 state, const char* why);

void sendUploadPart() {
    Upload& u = g->up;
    u32 n = u.size - u.sent < (u32)PART ? u.size - u.sent : (u32)PART;
    Out o;
    if (u.size > BIG_FILE) o.u32le(F_upload_saveBigFilePart).i64le(u.fileId).u32le((u32)u.part).u32le((u32)u.total);
    else o.u32le(F_upload_saveFilePart).i64le(u.fileId).u32le((u32)u.part);
    o.bytes(u.data + u.sent, n);
    u.sent += n;
    ++u.part;
    u.lastAt = io::nowMs();
    if (!call(g->mainDc, o, R_PART)) failUpload(UP_FAILED, "Не получилось отправить кусок файла");
}

void emitUpload(u64 token, u32 state, int doneKb, int totalKb, const char* err) {
    if (!token) return;
    Event* e = newEvent(EV_UPLOAD);
    if (!e) return;
    e->token = token;
    e->size = state;
    e->a = doneKb;
    e->b = totalKb;
    if (err) scopy(e->text, err, sizeof(e->text));
    pushEvent(e);
}

void clearUpload() {
    Upload& u = g->up;
    if (u.data) io::release(u.data);
    if (u.caption) io::release(u.caption);
    u = Upload{};
}

// Раньше при отказе сервера g->up оставался занятым навсегда: файл молча висел, а все
// следующие вставали за ним в очередь. Снаружи это выглядело как "картинки не посылаются".
void failUpload(u32 state, const char* why) {
    Upload& u = g->up;
    if (!u.used) return;
    emitUpload(u.token, state, (int)(u.sent >> 10), (int)(u.size >> 10), why);
    clearUpload();
}

void cancelToken(u64 token) {
    for (int i = 0; i < MAX_TRANSFER; ++i)
        if (g->xfer[i].used && g->xfer[i].token == token) { finishTransfer(g->xfer[i], false); return; }
    if (g->up.used && g->up.token == token) { failUpload(UP_CANCELLED, nullptr); return; }
    // Отправка ещё в очереди команд: CM_UPLOAD сверится со списком, когда дойдёт.
    g->upCancelled[g->upCancelNext++ % UP_CANCELLED_N] = token;
}

void sendUploadedMedia() {
    Upload& u = g->up;
    Out o;
    i64 rnd;
    io::random(&rnd, 8);
    o.u32le(F_messages_sendMedia).u32le(0);
    putInputPeer(o, u.peer);
    if (u.photo) {
        o.u32le(C_inputMediaUploadedPhoto).u32le(0);
    } else {
        o.u32le(C_inputMediaUploadedDocument).u32le(0);
    }
    if (u.size > BIG_FILE) o.u32le(C_inputFileBig).i64le(u.fileId).u32le((u32)u.total).str(u.name);
    else o.u32le(C_inputFile).i64le(u.fileId).u32le((u32)u.total).str(u.name).str("");
    if (u.voice) {
        // documentAttributeAudio: flags.10 voice, flags.2 waveform.
        o.str(u.mime).vec(1).u32le(C_documentAttributeAudio)
         .u32le((1u << 10) | (u.waveLen ? (1u << 2) : 0u)).u32le((u32)u.duration);
        if (u.waveLen) o.bytes(u.wave, (u64)u.waveLen);
    } else if (!u.photo) o.str(u.mime).vec(1).u32le(C_documentAttributeFilename).str(u.name);
    o.str(u.caption ? u.caption : "").i64le(rnd);
    u64 token = u.token;
    int kb = (int)(u.size >> 10);
    if (call(g->mainDc, o, R_MEDIA, u.peer, 0, token)) {
        emitUpload(token, UP_RUNNING, kb, kb, nullptr);
        clearUpload();
    } else {
        failUpload(UP_FAILED, "Сервер не принял запрос");
    }
}

void onError(const Req& r, const Obj* e) {
    int code = (int)e->num("error_code");
    const char* msg = e->str("error_message");
    if (r.type == R_PART) { failUpload(UP_FAILED, msg); return; }
    if (r.type == R_MEDIA) {
        emitUpload(r.token, UP_FAILED, 0, 0, msg);
        if (code != 401) return;
    }
    if (code == 303) {
        int dc = trailingNumber(msg);
        if (r.type == R_FILE) {
            Transfer& t = g->xfer[r.a];
            if (!t.used || t.token != r.token || r.link != t.link || dc <= 0 || dc >= MAX_DC) return;
            t.link = dc;
            restartTransfer(t);
            nextChunk(r.a);
            return;
        }
        if (r.type == R_SENDCODE || r.type == R_SIGNIN) {
            moveMainDc(dc);
            ensureLink(dc);
            sendCodeReq();
            return;
        }
    }
    if (r.type == R_CONFIG) {
        if (code == 401 && r.link == g->mainDc) { g->links[r.link].authed = false; setAuth(AS_NEED_PHONE); }
        else if (code == 400 && startsWith(msg, "API_ID")) { setAuth(AS_NEED_KEYS); emitText(EV_ERROR, "Telegram не принял api_id и api_hash."); }
        return;
    }
    if (r.type == R_FILE) {
        Transfer& t = g->xfer[r.a];
        if (!t.used || t.token != r.token || r.link != t.link) return;
        // Сохранённый билет в чужой дата-центр протух. Основной вход тут ни при чём,
        // значит берём новый билет, а не выбрасываем человека из аккаунта.
        if (code == 401 && r.link != g->mainDc) {
            g->links[r.link].authed = false;
            restartTransfer(t);
            t.waitingLink = true;
            startImport(r.link);
            return;
        }
        if (startsWith(msg, "FILE_REFERENCE_")) {
            if (t.refreshing) return;
            if (t.f.msg && !t.refreshed) { restartTransfer(t); refreshReference(r.a); return; }
            // Пачка кусков ушла со старой ссылкой, их ответы ещё догоняют новую.
            if (t.refreshed && ++t.staleErrors < DL_WINDOW) return;
        }
        // Причину показываю: "не скачалось" без неё не разобрать.
        emitText(EV_ERROR, msg, code);
        finishTransfer(t, false);
        return;
    }
    if (r.type == R_REFRESH) {
        Transfer& t = g->xfer[r.a];
        if (t.used && t.token == r.token) finishTransfer(t, false);
        return;
    }
    if (r.type == R_SIGNIN && !strcmp(msg, "SESSION_PASSWORD_NEEDED")) {
        Out o;
        o.u32le(F_account_getPassword);
        call(g->mainDc, o, R_GETPW);
        return;
    }
    if (r.type == R_DIALOGS) {
        g->dialogsBusy = false;
        if (startsWith(msg, "FLOOD_WAIT_")) { onFloodDialogs(trailingNumber(msg)); return; }
    }
    if (r.type == R_DIFF || r.type == R_CHANDIFF) { updatesFailed(r, code); return; }
    // Эти запросы фоновые: человек их не просил, и окно с ошибкой тут только мешает.
    if (r.type == R_READDATE || r.type == R_PINNED || r.type == R_FETCH || r.type == R_NOTIFY_GET) return;
    if (code == 401) {
        g->links[g->mainDc].authed = false;
        setAuth(AS_NEED_PHONE);
        saveState();
        return;
    }
    if (startsWith(msg, "API_ID")) setAuth(AS_NEED_KEYS);
    emitText(EV_ERROR, msg, code);
}

void onSentCode(const Obj* o) {
    if (o->id == C_auth_sentCodeSuccess) { afterLogin(); return; }
    scopy(g->phoneHash, o->str("phone_code_hash"), sizeof(g->phoneHash));
    setAuth(AS_NEED_CODE);
}

void onAuthorization(const Obj* o) {
    if (o->id == C_auth_authorizationSignUpRequired) { setAuth(AS_NEED_NAME); return; }
    if (const Obj* u = o->obj("user")) addUser(u);
    afterLogin();
}

void emitShort(const Obj* o, PeerKey chat, PeerKey from) {
    Msg* m = (Msg*)io::alloc(sizeof(Msg));
    if (!m) return;
    *m = Msg{};
    m->id = (int)o->num("id");
    m->date = (int)o->num("date");
    m->out = o->flag("out");
    m->chat = chat;
    m->from = m->out && g->selfId ? PeerKey{ P_USER, g->selfId } : from;
    if (Peer* p = findPeer(m->from, false)) scopy(m->fromName, p->name, NAME_LEN);
    m->text = dupText(o->str("message"));
    readEntities(*m, o->vec("entities"));
    if (const Obj* r = o->obj("reply_to")) m->replyTo = (int)r->num("reply_to_msg_id");
    m->mentioned = o->flag("mentioned");
    avatarOf(m->from, m->fromPhoto);
    emitMsg(m, newMessageKind());
}

void handleUpdates(const Obj* o) {
    noteUpdateDate((int)o->num("date"));
    if (o->id == C_updates || o->id == C_updatesCombined) {
        addPeers(o);
        const Vec* v = o->vec("updates");
        for (int i = 0; v && i < v->n; ++i) if (v->items[i].o) handleUpdate(v->items[i].o);
    } else if (o->id == C_updateShort) {
        if (const Obj* u = o->obj("update")) handleUpdate(u);
    } else if (o->id == C_updateShortMessage) {
        noteUpdatePts(o);
        PeerKey p{ P_USER, o->num("user_id") };
        emitShort(o, p, p);
    } else if (o->id == C_updateShortChatMessage) {
        noteUpdatePts(o);
        emitShort(o, { P_CHAT, o->num("chat_id") }, { P_USER, o->num("from_id") });
    } else if (o->id == C_updateShortSentMessage) {
        noteUpdatePts(o);
    } else if (o->id == C_updatesTooLong) {
        g->diffAt = io::nowMs();
    }
}

void onConfig(int link, const Obj* o) {
    const Vec* dcs = o->vec("dc_options");
    for (int i = 0; dcs && i < dcs->n; ++i) {
        const Obj* d = dcs->items[i].o;
        int id = d ? (int)d->num("id") : 0;
        if (!d || id <= 0 || id > MAX_DC - 1 || d->flag("ipv6") || d->flag("cdn") || d->flag("media_only") || d->flag("tcpo_only") || d->has("secret")) continue;
        u32 ip = 0, part = 0, dots = 0;
        for (const char* s = d->str("ip_address"); *s; ++s) {
            if (*s == '.') { ip = ip << 8 | part; part = 0; ++dots; }
            else part = part * 10 + (u32)(*s - '0');
        }
        if (dots == 3 && d->num("port") == 443) g->ips[id] = ip << 8 | part;
    }
    if (link != g->mainDc) { if (g->links[link].authed) linkAuthorized(link); return; }
    if (g->links[link].authed) {
        setAuth(AS_READY);
        startSession();
    } else if (g->auth == AS_CONNECTING) {
        setAuth(AS_NEED_PHONE);
    }
}

class Router : public Handler {
public:
    void onResult(u64 id, const Obj* o) override {
        for (int i = 0; i < MAX_REQ; ++i) {
            if (g->reqs[i].id != id || g->reqs[i].type == R_NONE || g->reqs[i].link != link) continue;
            Req r = g->reqs[i];
            g->reqs[i] = Req{};
            finish(r, o);
            return;
        }
    }
    void onUpdate(const Obj* o) override { handleUpdates(o); }
    int link = 0;
private:
    void finish(const Req& r, const Obj* o) {
        if (o && o->id == C_rpc_error) { onError(r, o); return; }
        if (!o) {
            if ((r.type == R_FILE || r.type == R_REFRESH) && g->xfer[r.a].used) finishTransfer(g->xfer[r.a], false);
            if (r.type == R_DIALOGS) g->dialogsBusy = false;
            if (r.type == R_PART) failUpload(UP_FAILED, "Ответ сервера не разобрался");
            updatesLost(r);
            return;
        }
        switch (r.type) {
            case R_CONFIG: g->links[r.link].fails = 0; onConfig(r.link, o); break;
            case R_SENDCODE: onSentCode(o); break;
            case R_SIGNIN: case R_SIGNUP: case R_CHECKPW: onAuthorization(o); break;
            case R_GETPW: setAuth(AS_NEED_PASSWORD); onPassword(o); break;
            case R_STATE: onUpdatesState(o); break;
            case R_FILE: onChunk(r, o); break;
            case R_REFRESH: onReference(r, o); break;
            case R_PART:
                if (g->up.used) {
                    emitUpload(g->up.token, UP_RUNNING, (int)(g->up.sent >> 10), (int)(g->up.size >> 10), nullptr);
                    if (g->up.sent < g->up.size) sendUploadPart();
                    else sendUploadedMedia();
                }
                break;
            case R_EXPORT: {
                Out q;
                int dc = r.a;
                Link& l = g->links[dc];
                q.u32le(F_auth_importAuthorization).i64le(o->num("id"));
                Bytes b = o->bytes("bytes");
                q.bytes(b.p, b.n);
                if (ensureLink(dc)) call(dc, q, R_IMPORT, {}, dc);
                else l.importing = false;
                break;
            }
            case R_IMPORT:
                g->links[r.a].importing = false;
                g->links[r.a].authed = true;
                saveState();
                linkAuthorized(r.a);
                break;
            case R_LOGOUT: {
                for (int dc = 1; dc <= MAX_DC; ++dc) g->links[dc].authed = false;
                setAuth(AS_NEED_PHONE);
                saveState();
                resetUpdates();
                break;
            }
            default: chatResult(r, o); break;
        }
    }
    void onPassword(const Obj* o) {
        // Хранить пароль негде и незачем: дальше SRP считает работа входа, а тут
        // только запоминаем параметры до того, как человек его введёт.
        srpRemember(o);
    }
};

Router g_router;

void handleCmd(Cmd* c) {
    int dc = g->mainDc;
    switch (c->type) {
        case CM_KEYS:
            g->apiId = c->a;
            scopy(g->apiHash, c->s1, HASH_LEN);
            setAuth(AS_CONNECTING);
            saveState();
            break;
        case CM_PHONE:
            scopy(g->phone, c->s1, PHONE_LEN);
            sendCodeReq();
            break;
        case CM_CODE: {
            Out o;
            o.u32le(F_auth_signIn).u32le(1).str(g->phone).str(g->phoneHash).str(c->s1);
            call(dc, o, R_SIGNIN);
            break;
        }
        case CM_PASSWORD: {
            Out o;
            if (srpAnswer(c->s1, o)) call(dc, o, R_CHECKPW);
            else emitText(EV_ERROR, "Не получилось посчитать пароль.");
            memset(c->s1, 0, sizeof(c->s1));
            break;
        }
        case CM_NAME: {
            Out o;
            o.u32le(F_auth_signUp).u32le(0).str(g->phone).str(g->phoneHash).str(c->s1).str(c->s2);
            call(dc, o, R_SIGNUP);
            break;
        }
        case CM_LOGOUT: {
            Out o;
            o.u32le(F_auth_logOut);
            call(dc, o, R_LOGOUT);
            break;
        }
        case CM_DOWNLOAD: {
            int slot = -1;
            for (int i = 0; i < MAX_TRANSFER; ++i) if (!g->xfer[i].used) { slot = i; break; }
            if (slot < 0) {
                // Занято: вернуть в конец очереди, а не потерять.
                g_cmds.push(c);
                return;
            }
            Transfer& t = g->xfer[slot];
            t = Transfer{};
            t.used = true;
            t.token = c->token;
            t.f = c->file;
            t.link = c->file.dc > 0 && c->file.dc < MAX_DC ? c->file.dc : dc;
            nextChunk(slot);
            break;
        }
        case CM_CANCEL: cancelToken(c->token); break;
        case CM_UPLOAD: {
            bool dropped = false;
            for (u64 tk : g->upCancelled) dropped = dropped || (c->token && tk == c->token);
            if (dropped) {
                emitUpload(c->token, UP_CANCELLED, 0, 0, nullptr);
                io::release(c->data);
                break;
            }
            if (g->up.used) { g_cmds.push(c); return; }
            Upload& u = g->up;
            u.used = true;
            u.token = c->token;
            u.peer = c->peer;
            scopy(u.name, c->s1, FILE_NAME_LEN);
            u.voice = c->s2[0] == 1;
            if (u.voice) {
                scopy(u.mime, "audio/ogg", MIME_LEN);
                u.duration = c->a;
                u.waveLen = (u8)c->s2[1] <= 64 ? (u8)c->s2[1] : 0;
                memcpy(u.wave, c->s2 + 2, (u32)u.waveLen);
            } else scopy(u.mime, c->s2, MIME_LEN);
            u.caption = c->text;
            c->text = nullptr;
            u.data = c->data;
            u.size = c->size;
            u.photo = c->flag;
            u.total = (int)((c->size + PART - 1) / PART);
            io::random(&u.fileId, 8);
            sendUploadPart();
            break;
        }
        default: handleChatCmd(c); break;
    }
    if (c->text) io::release(c->text);
    if (c->data && c->type != CM_UPLOAD) io::release(c->data);
    io::release(c);
}

void loadBlob(const u8* d, u32 n) {
    for (const Default& x : DEFAULT_DC) g->ips[x.dc] = x.ip;
    if (n != sizeof(Blob)) return;
    Blob* b = (Blob*)io::alloc(sizeof(Blob));
    if (!b) return;
    memcpy((void*)b, d, sizeof(Blob));
    if (b->magic == BLOB_MAGIC) {
        g->apiId = b->apiId;
        g->mainDc = b->mainDc > 0 && b->mainDc < MAX_DC ? b->mainDc : 2;
        scopy(g->apiHash, b->apiHash, HASH_LEN);
        for (int i = 0; i <= MAX_DC; ++i) {
            if (b->ips[i]) g->ips[i] = b->ips[i];
            g->links[i].haveKey = b->have[i];
            g->links[i].authed = b->authed[i];
            g->links[i].key = b->keys[i];
        }
    }
    io::release(b);
}
#ifdef TG_TEST_DC
i64 testSelfId() { return g ? g->selfId : 0; }
#endif

void freeEvent(Event* e) {
    if (e->data) io::release(e->data);
    if (e->dialog) io::release(e->dialog);
    if (e->msg) {
        if (e->msg->text) io::release(e->msg->text);
        io::release(e->msg);
    }
    io::release(e);
}

void setKeys(int apiId, const char* hash) {
    Cmd* c = newCmd(CM_KEYS);
    if (c) { c->a = apiId; scopy(c->s1, hash, PASS_LEN); }
    pushCmd(c);
}

void textCmd(int type, const char* a, const char* b) {
    Cmd* c = newCmd(type);
    if (c) { scopy(c->s1, a, PASS_LEN); scopy(c->s2, b, PASS_LEN); }
    pushCmd(c);
}

void sendPhone(const char* s) { textCmd(CM_PHONE, s, ""); }
void sendCode(const char* s) { textCmd(CM_CODE, s, ""); }
void sendPassword(const char* s) { textCmd(CM_PASSWORD, s, ""); }
void sendName(const char* a, const char* b) { textCmd(CM_NAME, a, b); }
void logout() { pushCmd(newCmd(CM_LOGOUT)); }

void download(u64 token, const FileRef& f) {
    Cmd* c = newCmd(CM_DOWNLOAD);
    if (c) { c->token = token; c->file = f; }
    pushCmd(c);
}

void upload(PeerKey p, const char* name, const char* mime, u8* data, u32 size, bool asPhoto, const char* caption, u64 token) {
    Cmd* c = newCmd(CM_UPLOAD);
    if (!c) { io::release(data); return; }
    c->peer = p;
    scopy(c->s1, name, PASS_LEN);
    scopy(c->s2, mime, PASS_LEN);
    c->data = data;
    c->size = size;
    c->flag = asPhoto;
    c->text = caption && caption[0] ? dupText(caption) : nullptr;
    c->token = token;
    pushCmd(c);
}

void uploadVoice(PeerKey p, u8* data, u32 size, int durationSec, const u8* wave100, u64 token) {
    Cmd* c = newCmd(CM_UPLOAD);
    if (!c) { io::release(data); return; }
    c->peer = p;
    scopy(c->s1, "voice.ogg", PASS_LEN);
    // s2: "\x01" метка голосового, дальше волна упакованная по 5 бит (63 байта).
    memset(c->s2, 0, PASS_LEN);
    c->s2[0] = 1;
    if (wave100) {
        for (int i = 0; i < 100; ++i) {
            u32 v = wave100[i] > 31 ? 31 : wave100[i];
            int bit = i * 5;
            u32 at = 2 + bit / 8, sh = bit % 8;
            u16 cur = (u16)((u8)c->s2[at] | ((u8)c->s2[at + 1] << 8));
            cur |= (u16)(v << sh);
            c->s2[at] = (char)(cur & 0xFF); c->s2[at + 1] = (char)(cur >> 8);
        }
        c->s2[1] = 63;
    }
    c->a = durationSec;
    c->data = data;
    c->size = size;
    c->flag = false;
    c->text = nullptr;
    c->token = token;
    pushCmd(c);
}

void cancelTransfer(u64 token) {
    Cmd* c = newCmd(CM_CANCEL);
    if (c) c->token = token;
    pushCmd(c);
}

namespace {
int g_resumePts = 0, g_resumeQts = 0, g_resumeDate = 0;
}

Event* nextEvent() { return g_events.pop(); }

void setResumeState(int pts, int qts, int date) {
    g_resumePts = pts;
    g_resumeQts = qts;
    g_resumeDate = date;
}

void workerInit(const u8* blob, u32 size) {
    if (g) return;
    g = (State*)io::alloc(sizeof(State));
    if (!g) return;
    new ((void*)g) State();
    g->peers = (Peer*)io::alloc(sizeof(Peer) * MAX_PEERS);
    if (g->peers) memset((void*)g->peers, 0, sizeof(Peer) * MAX_PEERS);
    loadBlob(blob, size);
    g->pts = g_resumePts;
    g->qts = g_resumeQts;
    g->updDate = g_resumeDate;
    g->auth = -1;
    setAuth(g->apiId ? AS_CONNECTING : AS_NEED_KEYS);
}

void workerStep() {
    if (!g) return;
    for (int i = 0; i < 16; ++i) {
        Cmd* c = g_cmds.pop();
        if (!c) break;
        handleCmd(c);
    }
    if (!g->apiId) { io::sleepMs(50); return; }
    // Сеть поменялась (адрес по DHCP, кабель, Wi-Fi): старое соединение, скорее всего,
    // мертво, а пауза между попытками могла дорасти до минуты. Пробуем сразу.
    static u64 netVer = 0;
    u64 nv = io::netVersion();
    if (nv != netVer) {
        netVer = nv;
        for (int dc = 1; dc < MAX_DC; ++dc) g->links[dc].retryAt = 0;
    }
    ensureLink(g->mainDc);
    if (g->dialogsPending && io::nowMs() >= g->dialogsAt) requestDialogs();
    updatesTick();
    if (g->up.used && io::nowMs() - g->up.lastAt > UPLOAD_SILENCE_MS) failUpload(UP_FAILED, "Сервер не отвечает");
    for (int i = 0; i < MAX_TRANSFER; ++i) if (g->xfer[i].used && g->xfer[i].waitingLink) { g->xfer[i].waitingLink = false; nextChunk(i); }
    bool any = false, busy = false;
    for (int i = 0; i < MAX_TRANSFER; ++i) busy = busy || g->xfer[i].used;
    for (int dc = 1; dc < MAX_DC; ++dc) {
        Link& l = g->links[dc];
        if (!l.conn.isOpen()) {
            if (l.ready) dropLink(dc);
            continue;
        }
        any = true;
        g_router.link = dc;
        // Ждать на каждом соединении по очереди можно, только пока качать нечего:
        // иначе молчащий основной канал тормозит файл из соседнего.
        if (!l.sess.poll(busy ? 1 : POLL_MS, g_router)) dropLink(dc, "сессия оборвалась");
    }
    if (!any) io::sleepMs(50);
}
}

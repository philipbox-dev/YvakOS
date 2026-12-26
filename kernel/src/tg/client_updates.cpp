// ЫвакОС - догон пропущенного. Сервер нумерует обновления: общий счётчик pts на личные
// чаты и обычные группы и свой у каждого канала. Зная номер, можно спросить всё, что
// было после него: выключенный компьютер, обрыв связи и дыра в номерах чинятся одинаково.
#include "client_state.hpp"

namespace yvak::tg {
namespace {
constexpr u64 GAP_WAIT_MS = 700;           // обновления приходят вперемешку, дыра может закрыться сама
constexpr u64 IDLE_DIFF_MS = 15 * 60 * 1000;
constexpr u64 SAVE_EVERY_MS = 120 * 1000;
constexpr int CHANNEL_LIMIT = 100;

void emitState() {
    Event* e = newEvent(EV_UPDATES_STATE);
    if (!e) return;
    e->a = g->pts;
    e->b = g->qts;
    e->token = (u64)(u32)g->updDate;
    pushEvent(e);
    g->stateChanged = false;
    g->stateSaveAt = io::nowMs() + SAVE_EVERY_MS;
}

void askState() {
    Out o;
    o.u32le(F_updates_getState);
    call(g->mainDc, o, R_STATE);
}

void askDifference() {
    Out o;
    o.u32le(F_updates_getDifference).u32le(0).u32le((u32)g->pts).u32le((u32)g->updDate).u32le((u32)g->qts);
    if (!call(g->mainDc, o, R_DIFF)) g->diffBusy = false;
}

void startDifference(bool boot) {
    if (g->auth != AS_READY || g->diffBusy || !g->pts) return;
    g->diffBusy = true;
    g->diffBoot = boot;
    g->diffAt = 0;
    g->lastDiffAt = io::nowMs();
    askDifference();
}

void catchUpDone() {
    if (g->diffBusy || g->chanBusy || g->chanCount) return;
    if (g->diffBoot) {
        g->diffBoot = false;
        Event* e = newEvent(EV_CATCHUP_DONE);
        if (e) pushEvent(e);
    }
    emitState();
}

void askChannel(const Peer& p) {
    Out o;
    o.u32le(F_updates_getChannelDifference).u32le(0);
    o.u32le(C_inputChannel).i64le(p.key.id).i64le(p.access);
    o.u32le(C_channelMessagesFilterEmpty).u32le((u32)p.pts).u32le(CHANNEL_LIMIT);
    if (!call(g->mainDc, o, R_CHANDIFF, p.key)) g->chanBusy = false;
}

void nextChannel() {
    while (!g->chanBusy && g->chanCount) {
        PeerKey k{ P_CHANNEL, g->chanQueue[g->chanHead] };
        g->chanHead = (g->chanHead + 1) % MAX_CHAN_QUEUE;
        --g->chanCount;
        Peer* p = findPeer(k, false);
        // Без номера спрашивать нечего: такой канал поправит перечитывание списка.
        if (!p || !p->pts) continue;
        g->chanBusy = true;
        askChannel(*p);
    }
    catchUpDone();
}

void emitAll(const Vec* v) {
    int kind = newMessageKind();
    for (int i = 0; v && i < v->n; ++i) if (v->items[i].o) emitMsg(buildMsg(v->items[i].o), kind);
}

// Внутри ответа те же обновления, что и в живом потоке, но дырой они не считаются.
void applyOther(const Vec* v) {
    g->applyingDiff = true;
    for (int i = 0; v && i < v->n; ++i) if (v->items[i].o) handleUpdate(v->items[i].o);
    g->applyingDiff = false;
}

void takeState(const Obj* s) {
    if (!s) return;
    g->pts = (int)s->num("pts");
    g->qts = (int)s->num("qts");
    noteUpdateDate((int)s->num("date"));
    g->stateChanged = true;
}

// Флаг занятости снимаю в самом конце: updateChannelTooLong внутри ответа иначе
// запустил бы очередь каналов раньше времени и закончил догон на полуслове.
void onDifference(const Obj* o) {
    if (o->id == C_updates_differenceEmpty) {
        noteUpdateDate((int)o->num("date"));
    } else if (o->id == C_updates_differenceTooLong) {
        // Пропущено слишком много: сервер отдаёт только номер, остальное скажет список.
        g->pts = (int)o->num("pts");
        g->stateChanged = true;
        restartDialogs();
    } else if (o->id == C_updates_difference || o->id == C_updates_differenceSlice) {
        addPeers(o);
        emitAll(o->vec("new_messages"));
        applyOther(o->vec("other_updates"));
        bool more = o->id == C_updates_differenceSlice;
        takeState(o->obj(more ? "intermediate_state" : "state"));
        if (more) { askDifference(); return; }
    }
    g->diffBusy = false;
    nextChannel();
}

void onChannelDifference(const Req& r, const Obj* o) {
    Peer* p = findPeer(r.peer, false);
    if (o->id == C_updates_channelDifferenceTooLong) {
        if (const Obj* d = o->obj("dialog")) if (p) p->pts = (int)d->num("pts");
        addPeers(o);
        restartDialogs();
    } else {
        if (o->id == C_updates_channelDifference) {
            addPeers(o);
            emitAll(o->vec("new_messages"));
            applyOther(o->vec("other_updates"));
        }
        if (p) p->pts = (int)o->num("pts");
        if (p && !o->flag("final") && o->id == C_updates_channelDifference) { askChannel(*p); return; }
    }
    g->chanBusy = false;
    nextChannel();
}

i64 channelOf(const Obj* u) {
    if (u->has("channel_id")) return u->num("channel_id");
    if (u->id != C_updateNewChannelMessage && u->id != C_updateEditChannelMessage) return 0;
    const Obj* m = u->obj("message");
    return m ? peerOf(m->obj("peer_id")).id : 0;
}
}

// Номера смотрю только у обновлений с pts_count: у updateReadChannelInbox тоже есть pts,
// но без шага, и каждое прочтение выглядело бы дырой.
void noteUpdatePts(const Obj* u) {
    if (!g || !u->has("pts") || !u->has("pts_count")) return;
    int pts = (int)u->num("pts"), count = (int)u->num("pts_count");
    if (i64 ch = channelOf(u)) {
        Peer* p = findPeer({ P_CHANNEL, ch }, false);
        if (!p) return;
        if (p->pts && pts - count > p->pts && !g->applyingDiff) enqueueChannel(ch);
        if (pts > p->pts) p->pts = pts;
        return;
    }
    if (g->pts && pts - count > g->pts && !g->applyingDiff && !g->diffAt) g->diffAt = io::nowMs() + GAP_WAIT_MS;
    if (pts > g->pts) { g->pts = pts; g->stateChanged = true; }
}

void noteUpdateDate(int date) {
    if (date > g->updDate) { g->updDate = date; g->stateChanged = true; }
}

void enqueueChannel(i64 id) {
    for (int i = 0; i < g->chanCount; ++i) if (g->chanQueue[(g->chanHead + i) % MAX_CHAN_QUEUE] == id) return;
    if (g->chanCount >= MAX_CHAN_QUEUE) return;
    g->chanQueue[(g->chanHead + g->chanCount++) % MAX_CHAN_QUEUE] = id;
    if (!g->diffBusy) nextChannel();
}

int newMessageKind() { return g->diffBoot ? MK_MISSED : MK_NEW; }

void onUpdatesState(const Obj* o) {
    // Свой номер важнее серверного: он как раз и показывает, откуда догонять.
    if (g->pts) g->catchUpPending = true;
    else takeState(o);
    g->lastDiffAt = io::nowMs();
    restartDialogs();
}

// Имена и настройки тишины берутся из списка, поэтому догон идёт только после него.
void onDialogsRead() {
    if (!g->catchUpPending) return;
    g->catchUpPending = false;
    startDifference(true);
}

void resetUpdates() {
    g->pts = g->qts = g->updDate = 0;
    g->catchUpPending = g->diffBoot = false;
    g->chanCount = 0;
    emitState();
}

void updatesTick() {
    if (g->auth != AS_READY) return;
    u64 now = io::nowMs();
    // Пока читается список, идёт начальный догон: мелкая дыра дождётся его.
    bool idle = g->lastDiffAt && now - g->lastDiffAt > IDLE_DIFF_MS;
    if (!g->catchUpPending && ((g->diffAt && now >= g->diffAt) || idle)) startDifference(false);
    if (g->stateChanged && now >= g->stateSaveAt) emitState();
}

void updatesLost(const Req& r) {
    if (r.type == R_DIFF) { g->diffBusy = false; g->diffBoot = false; }
    if (r.type == R_CHANDIFF) { g->chanBusy = false; nextChannel(); }
}

void updatesFailed(const Req& r, int code) {
    if (r.type == R_CHANDIFF) { g->chanBusy = false; nextChannel(); return; }
    g->diffBusy = g->diffBoot = false;
    // 400 значит, что сервер не признаёт наш номер (устарел или чужой): начинаем заново.
    if (code == 400) {
        g->pts = 0;
        askState();
    }
}

bool updatesResult(const Req& r, const Obj* o) {
    if (r.type == R_DIFF) onDifference(o);
    else onChannelDifference(r, o);
    return true;
}
}

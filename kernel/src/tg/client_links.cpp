// ЫвакОС - ссылки t.me внутри клиента: имя превращается в чат, приглашение в вопрос
// "вступить?". Раньше всё это уходило в браузер, а там чат не открыть.
#include "client_state.hpp"

namespace yvak::tg {
namespace {
void openPeer(PeerKey k, int msgId) {
    if (!k.kind) { emitText(EV_ERROR, "По этой ссылке ничего не нашлось."); return; }
    auto* info = (DialogInfo*)io::alloc(sizeof(DialogInfo));
    if (!info) return;
    *info = DialogInfo{};
    info->peer = k;
    fillDialog(*info);
    Event* e = newEvent(EV_OPEN_PEER);
    if (!e) { io::release(info); return; }
    e->dialog = info;
    e->peer = k;
    e->a = msgId;
    pushEvent(e);
}

PeerKey keyOfChat(const Obj* c) {
    if (!c) return {};
    bool channel = c->id == C_channel || c->id == C_channelForbidden;
    return PeerKey{ channel ? P_CHANNEL : P_CHAT, c->num("id") };
}

void askInvite(const Obj* o, const char* hash) {
    Event* e = newEvent(EV_INVITE);
    if (!e) return;
    u64 n = strlen(hash) + 1;
    e->data = (u8*)io::alloc(n);
    if (!e->data) { io::release(e); return; }
    memcpy(e->data, hash, n);
    e->size = (u32)n;
    scopy(e->text, o->str("title"), sizeof(e->text));
    e->a = (int)o->num("participants_count");
    e->b = o->flag("request_needed") ? 1 : 0;
    pushEvent(e);
}

// Хэш приглашения, о котором спросили: в ответе сервера его нет.
char g_hash[PASS_LEN] = {};

void joined(const Obj* o) {
    const Obj* upd = o->obj("updates");
    if (!upd) return;
    addPeers(upd);
    handleUpdates(upd);
    const Vec* chats = upd->vec("chats");
    if (chats && chats->n) openPeer(keyOfChat(chats->items[0].o), 0);
    restartDialogs();
}

void named(int type, const char* s, int a) {
    if (!s || !s[0]) return;
    Cmd* c = newCmd(type);
    if (!c) return;
    scopy(c->s1, s, sizeof(c->s1));
    c->a = a;
    pushCmd(c);
}
}

bool handleLinkCmd(Cmd* c) {
    Out o;
    switch (c->type) {
        case CM_RESOLVE:
            o.u32le(F_contacts_resolveUsername).u32le(0).str(c->s1);
            call(g->mainDc, o, R_RESOLVE, {}, c->a);
            return true;
        case CM_INVITE:
            scopy(g_hash, c->s1, sizeof(g_hash));
            o.u32le(F_messages_checkChatInvite).str(c->s1);
            call(g->mainDc, o, R_INVITE);
            return true;
        case CM_JOIN:
            o.u32le(F_messages_importChatInvite).str(c->s1);
            call(g->mainDc, o, R_JOIN);
            return true;
        default:
            return false;
    }
}

bool linkResult(const Req& r, const Obj* o) {
    switch (r.type) {
        case R_RESOLVE:
            addPeers(o);
            openPeer(peerOf(o->obj("peer")), r.a);
            return true;
        case R_INVITE:
            // Уже внутри или чат показывают без вступления: открываем сразу.
            if (const Obj* chat = o->obj("chat")) { addChat(chat); openPeer(keyOfChat(chat), 0); }
            else askInvite(o, g_hash);
            return true;
        case R_JOIN: joined(o); return true;
        default: return false;
    }
}

void resolveName(const char* username, int msgId) { named(CM_RESOLVE, username, msgId); }
void openInvite(const char* hash) { named(CM_INVITE, hash, 0); }
void joinInvite(const char* hash) { named(CM_JOIN, hash, 0); }

int netState() {
    if (!g || !g->inited) return NET_DOWN;
    const Link& l = g->links[g->mainDc];
    if (l.ready) return NET_READY;
    return l.fails > 2 ? NET_DOWN : NET_CONNECTING;
}
}

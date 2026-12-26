// ЫвакОС - профиль собеседника и общие медиа: то, что Telegram Desktop показывает в
// боковой панели по щелчку на шапку чата. Отдельно от client_chat.cpp, тот и так большой.
#include "client_state.hpp"

namespace yvak::tg {
namespace {
constexpr int SEARCH_PAGE = 60;

const u32 FILTER_IDS[MF_COUNT] = {
    C_inputMessagesFilterPhotos, C_inputMessagesFilterVideo, C_inputMessagesFilterDocument, C_inputMessagesFilterMusic,
    C_inputMessagesFilterUrl, C_inputMessagesFilterVoice, C_inputMessagesFilterGif,
};

int filterIndex(u32 id) {
    for (int i = 0; i < MF_COUNT; ++i) if (FILTER_IDS[i] == id) return i;
    return -1;
}

void putInputUser(Out& o, PeerKey k) {
    Peer* p = findPeer(k, false);
    if (k.id == g->selfId) o.u32le(C_inputUserSelf);
    else o.u32le(C_inputUser).i64le(k.id).i64le(p ? p->access : 0);
}

// Имя пользователя бывает в двух местах: обычное поле и список коллекционных, у которых
// поле пустое. Беру первое активное.
void usernameOf(const Obj* u, char* out, int cap) {
    scopy(out, u->str("username"), cap);
    if (out[0]) return;
    const Vec* v = u->vec("usernames");
    for (int i = 0; v && i < v->n; ++i) {
        const Obj* n = v->items[i].o;
        if (n && n->flag("active")) { scopy(out, n->str("username"), cap); return; }
    }
}

const Obj* findById(const Vec* v, i64 id) {
    for (int i = 0; v && i < v->n; ++i) if (v->items[i].o && v->items[i].o->num("id") == id) return v->items[i].o;
    return nullptr;
}

void emitInfo(const PeerInfo& info) {
    Event* e = newEvent(EV_PEER_INFO);
    if (!e) return;
    e->peer = info.peer;
    e->data = (u8*)io::alloc(sizeof(PeerInfo));
    if (!e->data) { io::release(e); return; }
    memcpy(e->data, &info, sizeof(PeerInfo));
    e->size = sizeof(PeerInfo);
    pushEvent(e);
}

void userInfo(const Req& r, const Obj* o) {
    addPeers(o);
    PeerInfo info{};
    info.peer = r.peer;
    if (const Obj* full = o->obj("full_user")) {
        scopy(info.about, full->str("about"), sizeof(info.about));
        info.common = (int)full->num("common_chats_count");
        info.blocked = full->flag("blocked");
        if (const Obj* b = full->obj("birthday")) {
            info.bdDay = (int)b->num("day");
            info.bdMonth = (int)b->num("month");
            info.bdYear = (int)b->num("year");
        }
    }
    if (const Obj* u = findById(o->vec("users"), r.peer.id)) {
        scopy(info.phone, u->str("phone"), sizeof(info.phone));
        usernameOf(u, info.username, sizeof(info.username));
    }
    emitInfo(info);
}

void chatInfo(const Req& r, const Obj* o) {
    addPeers(o);
    PeerInfo info{};
    info.peer = r.peer;
    if (const Obj* full = o->obj("full_chat")) {
        scopy(info.about, full->str("about"), sizeof(info.about));
        info.members = (int)full->num("participants_count");
        const Obj* parts = full->obj("participants");
        const Vec* list = parts ? parts->vec("participants") : nullptr;
        if (!info.members && list) info.members = list->n;
    }
    if (const Obj* c = findById(o->vec("chats"), r.peer.id)) usernameOf(c, info.username, sizeof(info.username));
    emitInfo(info);
}

void counters(const Req& r, const Obj* o) {
    Event* e = newEvent(EV_MEDIA_COUNTS);
    if (!e) return;
    e->peer = r.peer;
    int* n = (int*)io::alloc(sizeof(int) * MF_COUNT);
    if (!n) { io::release(e); return; }
    for (int i = 0; i < MF_COUNT; ++i) n[i] = -1;
    const Vec* v = o->id == C_VECTOR && o->f ? o->f[0].v : nullptr;
    for (int i = 0; v && i < v->n; ++i) {
        const Obj* c = v->items[i].o;
        const Obj* f = c ? c->obj("filter") : nullptr;
        int k = f ? filterIndex(f->id) : -1;
        if (k >= 0) n[k] = (int)c->num("count");
    }
    e->data = (u8*)n;
    e->size = sizeof(int) * MF_COUNT;
    pushEvent(e);
}

void searchDone(const Req& r, const Obj* o) {
    addPeers(o);
    const Vec* v = o->vec("messages");
    int got = 0, last = 0;
    for (int i = 0; v && i < v->n; ++i) {
        if (!v->items[i].o) continue;
        Msg* m = buildMsg(v->items[i].o);
        if (!m) continue;
        last = m->id;
        ++got;
        Event* e = newEvent(EV_MESSAGE);
        if (!e) { io::release(m->text); io::release(m); continue; }
        e->msg = m;
        e->peer = m->chat;
        e->a = MK_SEARCH;
        e->token = r.token;
        pushEvent(e);
    }
    Event* e = newEvent(EV_SEARCH_DONE);
    if (!e) return;
    // У messages.messages счётчика нет: там всё сразу, сколько пришло, столько и есть.
    e->a = o->has("count") ? (int)o->num("count") : got;
    e->b = got;
    e->token = r.token;
    e->peer = r.peer;
    e->size = (u32)last;
    pushEvent(e);
}

void commonChats(const Req& r, const Obj* o) {
    const Vec* v = o->vec("chats");
    int n = v ? (v->n < MAX_COMMON ? v->n : MAX_COMMON) : 0;
    Event* e = newEvent(EV_COMMON);
    if (!e) return;
    e->peer = r.peer;
    auto* list = (CommonChat*)io::alloc(sizeof(CommonChat) * (u64)(n ? n : 1));
    if (!list) { io::release(e); return; }
    int k = 0;
    for (int i = 0; i < n; ++i) {
        const Obj* c = v->items[i].o;
        if (!c) continue;
        bool channel = c->id == C_channel || c->id == C_channelForbidden;
        list[k].peer = PeerKey{ channel ? P_CHANNEL : P_CHAT, c->num("id") };
        scopy(list[k].name, c->str("title"), NAME_LEN);
        ++k;
    }
    e->data = (u8*)list;
    e->size = (u32)k;
    pushEvent(e);
}
}

bool handleInfoCmd(Cmd* c) {
    int dc = g->mainDc;
    Out o;
    switch (c->type) {
        case CM_PEER_INFO:
            if (c->peer.kind == P_USER) {
                o.u32le(F_users_getFullUser);
                putInputUser(o, c->peer);
                call(dc, o, R_FULL_USER, c->peer);
            } else if (c->peer.kind == P_CHANNEL) {
                o.u32le(F_channels_getFullChannel);
                putChannel(o, c->peer);
                call(dc, o, R_FULL_CHAT, c->peer);
            } else {
                o.u32le(F_messages_getFullChat).i64le(c->peer.id);
                call(dc, o, R_FULL_CHAT, c->peer);
            }
            return true;
        case CM_COUNTERS:
            o.u32le(F_messages_getSearchCounters).u32le(0);
            putInputPeer(o, c->peer);
            o.vec(MF_COUNT);
            for (u32 f : FILTER_IDS) o.u32le(f);
            call(dc, o, R_COUNTERS, c->peer);
            return true;
        case CM_SEARCH: {
            int f = c->a >= 0 && c->a < MF_COUNT ? c->a : MF_PHOTOS;
            o.u32le(F_messages_search).u32le(0);
            putInputPeer(o, c->peer);
            o.str("").u32le(FILTER_IDS[f]).u32le(0).u32le(0).u32le(c->size).u32le(0).u32le(SEARCH_PAGE).u32le(0).u32le(0).i64le(0);
            call(dc, o, R_SEARCH, c->peer, f, c->token);
            return true;
        }
        case CM_COMMON:
            o.u32le(F_messages_getCommonChats);
            putInputUser(o, c->peer);
            o.i64le(0).u32le(MAX_COMMON);
            call(dc, o, R_COMMON, c->peer);
            return true;
        default:
            return handleLinkCmd(c);
    }
}

bool infoResult(const Req& r, const Obj* o) {
    switch (r.type) {
        case R_FULL_USER: userInfo(r, o); return true;
        case R_FULL_CHAT: chatInfo(r, o); return true;
        case R_COUNTERS: counters(r, o); return true;
        case R_SEARCH: searchDone(r, o); return true;
        case R_COMMON: commonChats(r, o); return true;
        default: return false;
    }
}

void loadPeerInfo(PeerKey p) {
    Cmd* c = newCmd(CM_PEER_INFO);
    if (c) { c->peer = p; pushCmd(c); }
}

void loadMediaCounts(PeerKey p) {
    Cmd* c = newCmd(CM_COUNTERS);
    if (c) { c->peer = p; pushCmd(c); }
}

void searchMedia(u64 token, PeerKey p, int filter, int offsetId) {
    Cmd* c = newCmd(CM_SEARCH);
    if (!c) return;
    c->peer = p;
    c->a = filter;
    c->size = (u32)offsetId;
    c->token = token;
    pushCmd(c);
}

void loadCommonChats(PeerKey user) {
    Cmd* c = newCmd(CM_COMMON);
    if (c) { c->peer = user; pushCmd(c); }
}
}

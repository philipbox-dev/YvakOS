// ЫвакОС - команды интерфейса, которые становятся запросами к серверу о чатах.
#include "client_state.hpp"

namespace yvak::tg {
void putIds(Out& o, const int* ids, int n) {
    o.vec((u32)n);
    for (int i = 0; i < n; ++i) o.u32le((u32)ids[i]);
}
void putChannel(Out& o, PeerKey k) {
    Peer* p = findPeer(k, false);
    o.u32le(C_inputChannel).i64le(k.id).i64le(p ? p->access : 0);
}
void putScope(Out& o, int scope, PeerKey k) {
    if (scope == NS_USERS) o.u32le(C_inputNotifyUsers);
    else if (scope == NS_CHATS) o.u32le(C_inputNotifyChats);
    else if (scope == NS_BROADCASTS) o.u32le(C_inputNotifyBroadcasts);
    else { o.u32le(C_inputNotifyPeer); putInputPeer(o, k); }
}

namespace {
constexpr int MUTE_FOREVER = 0x7FFFFFFF;

void putNotifySettings(Out& o, int muteUntil, bool previews) {
    o.u32le(C_inputPeerNotifySettings).u32le(1 << 0 | 1 << 2).boolean(previews).u32le((u32)muteUntil);
}

// Текст из поля ввода без разметки. Память освобождается на выходе из разбора команды.
struct Marked {
    char* block;
    const char* text = "";
    TextSpan spans[MAX_SPANS];
    int n = 0;
    explicit Marked(const char* in) {
        if (!in) in = "";
        block = (char*)io::alloc(strlen(in) + 2);
        if (block) { n = parseMarkdown(in, block, spans, MAX_SPANS); text = block; }
        else text = in;
    }
    ~Marked() { if (block) io::release(block); }
};
}

bool handleChatCmd(Cmd* c) {
    int dc = g->mainDc;
    Out o;
    const int* ids = (const int*)c->data;
    switch (c->type) {
        case CM_DIALOGS:
            restartDialogs();
            return true;
        case CM_HISTORY:
            o.u32le(F_messages_getHistory);
            putInputPeer(o, c->peer);
            o.u32le((u32)c->a).u32le(0).u32le(0).u32le(HISTORY_PAGE).u32le(0).u32le(0).i64le(0);
            call(dc, o, R_HISTORY, c->peer);
            return true;
        case CM_TEXT: {
            i64 rnd;
            io::random(&rnd, 8);
            Marked t(c->text);
            o.u32le(F_messages_sendMessage).u32le((c->a ? 1u : 0u) | (t.n ? 1u << 3 : 0u));
            putInputPeer(o, c->peer);
            if (c->a) o.u32le(C_inputReplyToMessage).u32le(0).u32le((u32)c->a);
            o.str(t.text).i64le(rnd);
            if (t.n) putEntities(o, t.text, t.spans, t.n);
            call(dc, o, R_SEND, c->peer);
            return true;
        }
        case CM_READ:
            if (c->peer.kind == P_CHANNEL) {
                o.u32le(F_channels_readHistory);
                putChannel(o, c->peer);
                o.u32le((u32)c->a);
            } else {
                o.u32le(F_messages_readHistory);
                putInputPeer(o, c->peer);
                o.u32le((u32)c->a);
            }
            call(dc, o, R_READ, c->peer);
            return true;
        case CM_EDIT: {
            // Список передаётся всегда, пустой тоже: так снимают прежнее выделение.
            Marked t(c->text);
            o.u32le(F_messages_editMessage).u32le(1u << 11 | 1u << 3);
            putInputPeer(o, c->peer);
            o.u32le((u32)c->a).str(t.text);
            putEntities(o, t.text, t.spans, t.n);
            call(dc, o, R_UPDATES, c->peer);
            return true;
        }
        case CM_DELETE:
            if (c->peer.kind == P_CHANNEL) {
                o.u32le(F_channels_deleteMessages);
                putChannel(o, c->peer);
            } else {
                o.u32le(F_messages_deleteMessages).u32le(c->flag ? 1 : 0);
            }
            putIds(o, ids, (int)c->size);
            call(dc, o, R_IGNORE, c->peer);
            return true;
        case CM_FORWARD: {
            o.u32le(F_messages_forwardMessages).u32le(0);
            putInputPeer(o, c->peer);
            putIds(o, ids, (int)c->size);
            o.vec(c->size);
            for (u32 i = 0; i < c->size; ++i) { i64 r; io::random(&r, 8); o.i64le(r); }
            putInputPeer(o, c->peer2);
            call(dc, o, R_UPDATES, c->peer2);
            return true;
        }
        case CM_PIN:
            o.u32le(F_messages_updatePinnedMessage).u32le(c->flag ? 2 : 0);
            putInputPeer(o, c->peer);
            o.u32le((u32)c->a);
            call(dc, o, R_UPDATES, c->peer);
            return true;
        case CM_REACT:
            o.u32le(F_messages_sendReaction).u32le(1 << 0 | 1 << 2);
            putInputPeer(o, c->peer);
            o.u32le((u32)c->a);
            if (c->s1[0]) o.vec(1).u32le(C_reactionEmoji).str(c->s1);
            else o.vec(0);
            call(dc, o, R_UPDATES, c->peer);
            return true;
        case CM_READ_DATE:
            o.u32le(F_messages_getOutboxReadDate);
            putInputPeer(o, c->peer);
            o.u32le((u32)c->a);
            call(dc, o, R_READDATE, c->peer, c->a, c->token);
            return true;
        case CM_FETCH:
            if (c->peer.kind == P_CHANNEL) {
                o.u32le(F_channels_getMessages);
                putChannel(o, c->peer);
            } else {
                o.u32le(F_messages_getMessages);
            }
            o.vec(c->size);
            for (u32 i = 0; i < c->size; ++i) o.u32le(C_inputMessageID).u32le((u32)ids[i]);
            call(dc, o, R_FETCH, c->peer);
            return true;
        case CM_PINNED:
            o.u32le(F_messages_search).u32le(0);
            putInputPeer(o, c->peer);
            o.str("").u32le(C_inputMessagesFilterPinned).u32le(0).u32le(0).u32le(0).u32le(0).u32le(1).u32le(0).u32le(0).i64le(0);
            call(dc, o, R_PINNED, c->peer);
            return true;
        case CM_MUTE: {
            o.u32le(F_account_updateNotifySettings);
            putScope(o, NS_PEER, c->peer);
            putNotifySettings(o, c->flag ? MUTE_FOREVER : 0, true);
            call(dc, o, R_IGNORE);
            return true;
        }
        case CM_SCOPE:
            o.u32le(F_account_updateNotifySettings);
            putScope(o, c->a, {});
            putNotifySettings(o, c->flag ? 0 : MUTE_FOREVER, c->size != 0);
            call(dc, o, R_IGNORE);
            return true;
        case CM_DIALOG_PIN:
            o.u32le(F_messages_toggleDialogPin).u32le(c->flag ? 1 : 0).u32le(C_inputDialogPeer);
            putInputPeer(o, c->peer);
            call(dc, o, R_IGNORE);
            return true;
        default:
            return handleInfoCmd(c);
    }
}
}

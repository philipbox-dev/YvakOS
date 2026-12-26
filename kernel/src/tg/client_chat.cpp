// ЫвакОС - клиент Telegram, вторая половина: люди, чаты, сообщения и всё, что с ними
// делают. Соединения и вход живут в client.cpp.
#include "client_state.hpp"
#include "io.hpp"
#include "../lib/string.h"
#include "../fs/filename.hpp"

namespace yvak::tg {
namespace {
constexpr int MAX_IDS = 100, DIALOG_DELAY_MS = 250;

void joinName(char* out, int cap, const char* a, const char* b) {
    scopy(out, a, cap);
    if (!b[0]) return;
    int n = (int)strlen(out);
    if (n && n < cap - 1) out[n++] = ' ';
    scopy(out + n, b, cap - n);
}

void readStatus(const Obj* s, u8& kind, int& date) {
    kind = US_NONE;
    date = 0;
    if (!s) return;
    if (s->id == C_userStatusOnline) { kind = US_ONLINE; date = (int)s->num("expires"); }
    else if (s->id == C_userStatusOffline) { kind = US_OFFLINE; date = (int)s->num("was_online"); }
    else if (s->id == C_userStatusRecently) kind = US_RECENTLY;
    else if (s->id == C_userStatusLastWeek) kind = US_WEEK;
    else if (s->id == C_userStatusLastMonth) kind = US_MONTH;
}

}
void addChat(const Obj* c) {
    PeerKey k;
    bool isChannel = c->id == C_channel || c->id == C_channelForbidden;
    if (isChannel) k = { P_CHANNEL, c->num("id") };
    else if (c->id == C_chat || c->id == C_chatForbidden) k = { P_CHAT, c->num("id") };
    else return;
    Peer* p = findPeer(k, true);
    if (!p) return;
    if (isChannel && (!c->flag("min") || !p->access)) p->access = c->num("access_hash");
    scopy(p->name, c->str("title"), NAME_LEN);
    const Obj* ph = c->obj("photo");
    p->photoId = ph && ph->id == C_chatPhoto ? ph->num("photo_id") : 0;
    p->photoDc = ph ? (int)ph->num("dc_id") : 0;
    p->channel = isChannel && !c->flag("megagroup");
    p->group = !p->channel;
    p->readOnly = p->channel && !c->flag("creator") && !c->has("admin_rights");
    p->verified = c->flag("verified");
    if (c->has("participants_count")) p->members = (int)c->num("participants_count");
}
namespace {

void fileFromPhoto(FileRef& out, const Obj* ph, const char* size, u64 bytes) {
    out.kind = F_PHOTO;
    out.id = ph->num("id");
    out.access = ph->num("access_hash");
    out.dc = (int)ph->num("dc_id");
    out.size = bytes;
    Bytes r = ph->bytes("file_reference");
    out.nref = (u8)(r.n > REF_LEN ? 0 : r.n);
    if (out.nref) memcpy(out.ref, r.p, out.nref);
    scopy(out.thumb, size, sizeof(out.thumb));
}

// Для ленты нужен средний размер: 'm' и 'x' есть почти всегда, а большой слишком
// долго качать. Заодно отсюда и размер картинки в сообщении.
void pickPhoto(Msg& m, const Obj* ph) {
    const Vec* sz = ph->vec("sizes");
    int bestArea = 0;
    for (int i = 0; sz && i < sz->n; ++i) {
        const Obj* s = sz->items[i].o;
        if (!s || (s->id != C_photoSize && s->id != C_photoSizeProgressive)) continue;
        int w = (int)s->num("w"), h = (int)s->num("h");
        int bytes = 0;
        if (s->id == C_photoSize) bytes = (int)s->num("size");
        else if (const Vec* v = s->vec("sizes")) if (v->n) bytes = (int)v->items[v->n - 1].i;
        const char* t = s->str("type");
        if (w * h > bestArea && w <= 1280 && h <= 1280) { bestArea = w * h; m.w = w; m.h = h; fileFromPhoto(m.file, ph, t, (u64)bytes); }
        if (t[0] == 'm' || (!m.thumb.kind && t[0] == 's')) fileFromPhoto(m.thumb, ph, t, (u64)bytes);
    }
}

void readDocument(Msg& m, const Obj* d) {
    m.media = M_FILE;
    m.file.kind = F_DOC;
    m.file.id = d->num("id");
    m.file.access = d->num("access_hash");
    m.file.dc = (int)d->num("dc_id");
    m.file.size = (u64)d->num("size");
    Bytes r = d->bytes("file_reference");
    m.file.nref = (u8)(r.n > REF_LEN ? 0 : r.n);
    if (m.file.nref) memcpy(m.file.ref, r.p, m.file.nref);
    scopy(m.mime, d->str("mime_type"), MIME_LEN);
    const Vec* at = d->vec("attributes");
    for (int i = 0; at && i < at->n; ++i) {
        const Obj* a = at->items[i].o;
        if (!a) continue;
        if (a->id == C_documentAttributeFilename) {
            const char* fn = a->str("file_name");
            fs::fitName(m.fileName, FILE_NAME_LEN, fn ? fn : "");
        }
        else if (a->id == C_documentAttributeAudio) {
            m.media = a->flag("voice") ? M_VOICE : M_MUSIC;
            m.seconds = (int)a->num("duration");
            scopy(m.title, a->str("title"), FILE_NAME_LEN);
            scopy(m.performer, a->str("performer"), NAME_LEN);
        } else if (a->id == C_documentAttributeVideo) {
            m.media = M_VIDEO;
            m.w = (int)a->num("w");
            m.h = (int)a->num("h");
        } else if (a->id == C_documentAttributeImageSize) {
            m.w = (int)a->num("w");
            m.h = (int)a->num("h");
        } else if (a->id == C_documentAttributeSticker) {
            m.media = M_STICKER;
            scopy(m.title, a->str("alt"), FILE_NAME_LEN);
        }
    }
    const Vec* th = d->vec("thumbs");
    for (int i = 0; th && i < th->n; ++i) {
        const Obj* s = th->items[i].o;
        if (!s || s->id != C_photoSize) continue;
        m.thumb = m.file;
        scopy(m.thumb.thumb, s->str("type"), sizeof(m.thumb.thumb));
        m.thumb.size = (u64)s->num("size");
    }
}

const char* serviceText(const Obj* a) {
    if (!a) return "Служебное сообщение";
    switch (a->id) {
        case C_messageActionChatCreate: return "Группа создана";
        case C_messageActionChannelCreate: return "Канал создан";
        case C_messageActionChatEditTitle: return "Название изменено";
        case C_messageActionChatEditPhoto: return "Фото изменено";
        case C_messageActionChatDeletePhoto: return "Фото удалено";
        case C_messageActionChatAddUser: return "Участник добавлен";
        case C_messageActionChatDeleteUser: return "Участник вышел";
        case C_messageActionChatJoinedByLink: return "Участник вступил по ссылке";
        case C_messageActionPinMessage: return "Сообщение закреплено";
        case C_messageActionPhoneCall: return "Звонок";
        default: return "Служебное сообщение";
    }
}

void readReactions(Msg& m, const Obj* rs) {
    m.nreactions = 0;
    const Vec* v = rs ? rs->vec("results") : nullptr;
    for (int i = 0; v && i < v->n && m.nreactions < MAX_REACTIONS; ++i) {
        const Obj* c = v->items[i].o;
        const Obj* r = c ? c->obj("reaction") : nullptr;
        if (!r) continue;
        ReactionCount& out = m.reactions[m.nreactions];
        // Свои картинки реакций мы не покажем, а платную звезду покажем эмодзи.
        if (r->id == C_reactionEmoji) scopy(out.emoji, r->str("emoticon"), EMOTICON_LEN);
        else if (r->id == C_reactionPaid) scopy(out.emoji, "⭐", EMOTICON_LEN);
        else scopy(out.emoji, "✨", EMOTICON_LEN);
        out.count = (int)c->num("count");
        out.mine = c->has("chosen_order");
        ++m.nreactions;
    }
}

void readForward(Msg& m, const Obj* f) {
    if (!f) return;
    if (f->has("from_name")) { scopy(m.fwdName, f->str("from_name"), NAME_LEN); return; }
    if (Peer* p = findPeer(peerOf(f->obj("from_id")), false)) scopy(m.fwdName, p->name, NAME_LEN);
    if (!m.fwdName[0]) scopy(m.fwdName, "скрытый автор", NAME_LEN);
}



void emitPeerEvent(int type, PeerKey k, int a = 0, int b = 0) {
    Event* e = newEvent(type);
    if (!e) return;
    e->peer = k;
    e->a = a;
    e->b = b;
    pushEvent(e);
}

void emitDeleted(PeerKey k, const Vec* v) {
    if (!v || !v->n) return;
    int* ids = (int*)io::alloc(sizeof(int) * (u64)v->n);
    if (!ids) return;
    for (int i = 0; i < v->n; ++i) ids[i] = (int)v->items[i].i;
    Event* e = newEvent(EV_DELETED);
    if (!e) { io::release(ids); return; }
    e->peer = k;
    e->data = (u8*)ids;
    e->size = (u32)v->n;
    pushEvent(e);
}

void emitNotify(int scope, PeerKey k, const Obj* s) {
    if (!s) return;
    Event* e = newEvent(EV_NOTIFY);
    if (!e) return;
    e->peer = k;
    e->a = scope;
    e->b = s->has("mute_until") ? (int)s->num("mute_until") : MUTE_UNSET;
    // show_previews хранится как Bool: нет поля - значит как обычно, показывать.
    e->token = s->has("show_previews") && !s->flag("show_previews") ? 0 : 1;
    pushEvent(e);
}

int inputPeers(const Vec* v, PeerKey* out, int cap) {
    int n = 0;
    for (int i = 0; v && i < v->n && n < cap; ++i) {
        const Obj* p = v->items[i].o;
        if (!p) continue;
        if (p->id == C_inputPeerUser) out[n++] = { P_USER, p->num("user_id") };
        else if (p->id == C_inputPeerChat) out[n++] = { P_CHAT, p->num("chat_id") };
        else if (p->id == C_inputPeerChannel) out[n++] = { P_CHANNEL, p->num("channel_id") };
        else if (p->id == C_inputPeerSelf) out[n++] = { P_USER, g->selfId };
    }
    return n;
}

void emitFolders(const Obj* o) {
    FolderSet* fs = (FolderSet*)io::alloc(sizeof(FolderSet));
    if (!fs) return;
    memset((void*)fs, 0, sizeof(FolderSet));
    const Vec* v = o->vec("filters");
    for (int i = 0; v && i < v->n && fs->n < MAX_FOLDERS; ++i) {
        const Obj* d = v->items[i].o;
        if (!d) continue;
        if (d->id == C_dialogFilterDefault) { fs->allPos = fs->n; continue; }
        if (d->id != C_dialogFilter && d->id != C_dialogFilterChatlist) continue;
        Folder& f = fs->items[fs->n++];
        f.id = (int)d->num("id");
        if (const Obj* t = d->obj("title")) scopy(f.title, t->str("text"), sizeof(f.title));
        f.contacts = d->flag("contacts");
        f.nonContacts = d->flag("non_contacts");
        f.groups = d->flag("groups");
        f.broadcasts = d->flag("broadcasts");
        f.bots = d->flag("bots");
        f.excludeMuted = d->flag("exclude_muted");
        f.excludeRead = d->flag("exclude_read");
        f.excludeArchived = d->flag("exclude_archived");
        f.npin = inputPeers(d->vec("pinned_peers"), f.pin, FOLDER_PINS);
        f.ninc = inputPeers(d->vec("include_peers"), f.inc, FOLDER_PEERS);
        f.nexc = inputPeers(d->vec("exclude_peers"), f.exc, FOLDER_PEERS);
    }
    Event* e = newEvent(EV_FOLDERS);
    if (!e) { io::release(fs); return; }
    e->data = (u8*)fs;
    e->size = sizeof(FolderSet);
    pushEvent(e);
}

void askFolders() {
    Out o;
    o.u32le(F_messages_getDialogFilters);
    call(g->mainDc, o, R_FILTERS);
}

void emitProfile() {
    Profile* p = (Profile*)io::alloc(sizeof(Profile));
    if (!p) return;
    *p = Profile{};
    p->self = { P_USER, g->selfId };
    if (Peer* me = findPeer(p->self, false)) scopy(p->name, me->name, NAME_LEN);
    scopy(p->phone, g->selfPhone, sizeof(p->phone));
    scopy(p->username, g->selfUsername, sizeof(p->username));
    avatarOf(p->self, p->photo);
    Event* e = newEvent(EV_PROFILE);
    if (!e) { io::release(p); return; }
    e->data = (u8*)p;
    e->size = sizeof(Profile);
    pushEvent(e);
}

void emitPinned(PeerKey chat, const Obj* o) {
    const Vec* v = o->vec("messages");
    Msg* m = v && v->n && v->items[0].o ? buildMsg(v->items[0].o) : nullptr;
    Event* e = newEvent(EV_PINNED);
    if (e) {
        e->peer = chat;
        e->a = m ? m->id : 0;
        if (m) msgPreview(*m, e->text, sizeof(e->text));
        pushEvent(e);
    }
    if (m) { if (m->text) io::release(m->text); io::release(m); }
}


void askScope(int scope) {
    Out o;
    o.u32le(F_account_getNotifySettings);
    putScope(o, scope, {});
    call(g->mainDc, o, R_NOTIFY_GET, {}, scope);
}

}

void addUser(const Obj* u) {
    if (u->id != C_user) return;
    PeerKey k{ P_USER, u->num("id") };
    Peer* p = findPeer(k, true);
    if (!p) return;
    // У min-записей access_hash не годится для запросов, старый лучше.
    if (!u->flag("min") || !p->access) p->access = u->num("access_hash");
    if (u->flag("self")) {
        g->selfId = k.id;
        scopy(g->selfPhone, u->str("phone"), sizeof(g->selfPhone));
        scopy(g->selfUsername, u->str("username"), sizeof(g->selfUsername));
    }
    joinName(p->name, NAME_LEN, u->str("first_name"), u->str("last_name"));
    if (!p->name[0]) scopy(p->name, u->flag("deleted") ? "Удалённый аккаунт" : "Без имени", NAME_LEN);
    const Obj* ph = u->obj("photo");
    p->photoId = ph && ph->id == C_userProfilePhoto ? ph->num("photo_id") : 0;
    p->photoDc = ph ? (int)ph->num("dc_id") : 0;
    p->contact = u->flag("contact");
    p->bot = u->flag("bot");
    p->verified = u->flag("verified");
    if (u->has("status")) readStatus(u->obj("status"), p->status, p->statusDate);
}

void addPeers(const Obj* o) {
    const Vec* u = o->vec("users");
    for (int i = 0; u && i < u->n; ++i) if (u->items[i].o) addUser(u->items[i].o);
    const Vec* c = o->vec("chats");
    for (int i = 0; c && i < c->n; ++i) if (c->items[i].o) addChat(c->items[i].o);
}

PeerKey peerOf(const Obj* p) {
    if (!p) return {};
    if (p->id == C_peerUser) return { P_USER, p->num("user_id") };
    if (p->id == C_peerChat) return { P_CHAT, p->num("chat_id") };
    if (p->id == C_peerChannel) return { P_CHANNEL, p->num("channel_id") };
    return {};
}

void putInputPeer(Out& o, PeerKey k) {
    Peer* p = findPeer(k, false);
    if (k.kind == P_USER && k.id == g->selfId) o.u32le(C_inputPeerSelf);
    else if (k.kind == P_USER) o.u32le(C_inputPeerUser).i64le(k.id).i64le(p ? p->access : 0);
    else if (k.kind == P_CHAT) o.u32le(C_inputPeerChat).i64le(k.id);
    else if (k.kind == P_CHANNEL) o.u32le(C_inputPeerChannel).i64le(k.id).i64le(p ? p->access : 0);
    else o.u32le(C_inputPeerEmpty);
}

void avatarOf(PeerKey k, FileRef& out) {
    Peer* p = findPeer(k, false);
    if (!p || !p->photoId) return;
    out.kind = F_AVATAR;
    out.id = p->photoId;
    out.dc = p->photoDc;
    out.peer = k;
}

void msgPreview(const Msg& m, char* out, int cap) {
    const char* s = m.text && m.text[0] ? m.text : m.media == M_PHOTO ? "Фото" : m.media == M_MUSIC ? "Музыка" : m.media == M_VOICE ? "Голосовое сообщение" :
                    m.media == M_VIDEO ? "Видео" : m.media == M_STICKER ? "Наклейка" : m.media ? "Файл" : "";
    int i = 0;
    for (; s[i] && i < cap - 1; ++i) out[i] = s[i] == '\n' ? ' ' : s[i];
    while (i > 0 && s[i] && ((u8)s[i] & 0xC0) == 0x80) --i;
    out[i] = 0;
}

Msg* buildMsg(const Obj* o) {
    if (o->id != C_message && o->id != C_messageService) return nullptr;
    Msg* m = (Msg*)io::alloc(sizeof(Msg));
    if (!m) return nullptr;
    *m = Msg{};
    m->id = (int)o->num("id");
    m->date = (int)o->num("date");
    m->out = o->flag("out");
    m->chat = peerOf(o->obj("peer_id"));
    m->from = peerOf(o->obj("from_id"));
    if (m->from.kind == P_NONE) m->from = m->chat;
    if (m->out && g->selfId) m->from = { P_USER, g->selfId };
    if (Peer* p = findPeer(m->from, false)) scopy(m->fromName, p->name, NAME_LEN);
    avatarOf(m->from, m->fromPhoto);
    m->service = o->id == C_messageService;
    m->text = dupText(m->service ? serviceText(o->obj("action")) : o->str("message"));
    m->pinned = o->flag("pinned");
    m->post = o->flag("post");
    m->mentioned = o->flag("mentioned");
    m->views = (int)o->num("views");
    if (!o->flag("edit_hide")) m->editDate = (int)o->num("edit_date");
    scopy(m->postAuthor, o->str("post_author"), NAME_LEN);
    if (const Obj* r = o->obj("reply_to")) m->replyTo = (int)r->num("reply_to_msg_id");
    m->groupId = o->num("grouped_id");
    readEntities(*m, o->vec("entities"));
    readForward(*m, o->obj("fwd_from"));
    readReactions(*m, o->obj("reactions"));
    const Obj* med = o->obj("media");
    if (!med || med->id == C_messageMediaEmpty) return m;
    if (med->id == C_messageMediaPhoto) {
        if (const Obj* ph = med->obj("photo")) {
            if (ph->id == C_photo) { m->media = M_PHOTO; pickPhoto(*m, ph); }
        }
    } else if (med->id == C_messageMediaDocument) {
        if (const Obj* d = med->obj("document")) if (d->id == C_document) readDocument(*m, d);
    } else {
        m->media = M_OTHER;
        scopy(m->title, tlName(med->id), FILE_NAME_LEN);
    }
    return m;
}

void requestDialogs() {
    if (g->dialogsBusy || g->dialogsEnd) return;
    g->dialogsBusy = true;
    g->dialogsPending = false;
    Out o;
    // Без folder_id сервер мешает архив с основным списком, и закреплённое в архиве
    // вылезает наверх. Поэтому оба списка читаем раздельно, 0 и потом 1.
    o.u32le(F_messages_getDialogs).u32le(1 << 1).u32le((u32)g->dialogsFolder).u32le((u32)g->dialogsDate).u32le((u32)g->dialogsId);
    putInputPeer(o, g->dialogsPeer);
    o.u32le(DIALOG_PAGE).i64le(0);
    call(g->mainDc, o, R_DIALOGS);
}

void restartDialogs() {
    g->dialogsDate = g->dialogsId = g->dialogsFolder = g->dialogsSeq = 0;
    g->dialogsPeer = {};
    g->dialogsEnd = false;
    if (g->dialogsBusy) { g->reloadDialogs = true; return; }
    requestDialogs();
}

void onFloodDialogs(int seconds) {
    g->dialogsPending = true;
    g->dialogsAt = io::nowMs() + (u64)seconds * 1000 + 500;
}

void fillDialog(DialogInfo& info) {
    info.self = info.peer.kind == P_USER && info.peer.id == g->selfId;
    const Peer* p = findPeer(info.peer, false);
    if (!p) return;
    scopy(info.name, p->name, NAME_LEN);
    info.group = p->group;
    info.channel = p->channel;
    info.readOnly = p->readOnly;
    info.contact = p->contact;
    info.bot = p->bot;
    info.verified = p->verified;
    info.status = p->status;
    info.statusDate = p->statusDate;
    info.members = p->members;
    avatarOf(info.peer, info.photo);
}

void emitDialogs(const Obj* o) {
    const Vec* ds = o->vec("dialogs");
    const Vec* ms = o->vec("messages");
    if (!ds) return;
    for (int i = 0; i < ds->n; ++i) {
        const Obj* d = ds->items[i].o;
        if (!d || d->id != C_dialog) continue;
        DialogInfo* info = (DialogInfo*)io::alloc(sizeof(DialogInfo));
        if (!info) return;
        *info = DialogInfo{};
        info->peer = peerOf(d->obj("peer"));
        info->unread = (int)d->num("unread_count");
        info->topId = (int)d->num("top_message");
        info->pinned = d->flag("pinned");
        info->readOutbox = (int)d->num("read_outbox_max_id");
        info->folder = g->dialogsFolder;
        info->order = g->dialogsSeq++;
        if (const Obj* ns = d->obj("notify_settings")) if (ns->has("mute_until")) info->muteUntil = (int)ns->num("mute_until");
        Peer* p = findPeer(info->peer, false);
        if (p && d->has("pts")) p->pts = (int)d->num("pts");
        fillDialog(*info);
        for (int k = 0; ms && k < ms->n; ++k) {
            const Obj* m = ms->items[k].o;
            if (!m || m->num("id") != info->topId || !(peerOf(m->obj("peer_id")) == info->peer)) continue;
            info->date = (int)m->num("date");
            info->out = m->flag("out");
            if (Msg* b = buildMsg(m)) {
                msgPreview(*b, info->preview, PREVIEW_LEN);
                info->previewMedia = !(b->text && b->text[0]) || b->service;
                if (info->group && !b->service) {
                    if (b->out) scopy(info->previewFrom, "Вы", NAME_LEN);
                    else scopy(info->previewFrom, b->fromName, NAME_LEN);
                }
                if (b->text) io::release(b->text);
                io::release(b);
            }
            g->dialogsDate = info->date;
            g->dialogsId = info->topId;
            g->dialogsPeer = info->peer;
            break;
        }
        Event* e = newEvent(EV_DIALOG);
        if (!e) { io::release(info); return; }
        e->dialog = info;
        pushEvent(e);
    }
    if (g->reloadDialogs) { g->reloadDialogs = false; restartDialogs(); return; }
    bool end = o->id != C_messages_dialogsSlice || ds->n < DIALOG_PAGE;
    if (!end) {
        // Состав папки считается по всем чатам сразу, поэтому читаем список до конца
        // в фоне, с паузой: сервер не любит частые запросы диалогов.
        g->dialogsPending = true;
        g->dialogsAt = io::nowMs() + DIALOG_DELAY_MS;
    } else if (g->dialogsFolder == 0) {
        g->dialogsFolder = 1;
        g->dialogsDate = g->dialogsId = 0;
        g->dialogsPeer = {};
        g->dialogsPending = true;
        g->dialogsAt = io::nowMs() + DIALOG_DELAY_MS;
    } else {
        g->dialogsEnd = true;
    }
    // Страниц много, а окну важно знать, когда список дочитан до конца.
    emitText(EV_DIALOGS_DONE, g->dialogsEnd ? "1" : "");
    if (g->dialogsEnd) onDialogsRead();
}

// Что надо спросить сразу после входа и после каждого переподключения.
void startSession() {
    Out st, self;
    st.u32le(F_updates_getState);
    call(g->mainDc, st, R_STATE);
    self.u32le(F_users_getFullUser).u32le(C_inputUserSelf);
    call(g->mainDc, self, R_SELF);
    askFolders();
    askScope(NS_USERS);
    askScope(NS_CHATS);
    askScope(NS_BROADCASTS);
}

void handleUpdate(const Obj* u) {
    noteUpdatePts(u);
    switch (u->id) {
        case C_updateNewMessage: case C_updateNewChannelMessage:
            if (const Obj* m = u->obj("message")) emitMsg(buildMsg(m), newMessageKind());
            break;
        case C_updateChannelTooLong:
            enqueueChannel(u->num("channel_id"));
            break;
        case C_updateEditMessage: case C_updateEditChannelMessage:
            if (const Obj* m = u->obj("message")) emitMsg(buildMsg(m), MK_EDIT);
            break;
        case C_updateReadHistoryInbox:
            emitPeerEvent(EV_READ, peerOf(u->obj("peer")), (int)u->num("max_id"), (int)u->num("still_unread_count"));
            break;
        case C_updateReadChannelInbox:
            emitPeerEvent(EV_READ, { P_CHANNEL, u->num("channel_id") }, (int)u->num("max_id"), (int)u->num("still_unread_count"));
            break;
        case C_updateReadHistoryOutbox:
            emitPeerEvent(EV_READ_OUT, peerOf(u->obj("peer")), (int)u->num("max_id"));
            break;
        case C_updateReadChannelOutbox:
            emitPeerEvent(EV_READ_OUT, { P_CHANNEL, u->num("channel_id") }, (int)u->num("max_id"));
            break;
        case C_updateDeleteMessages:
            // Без чата: номера сообщений в личных чатах и группах сквозные на аккаунт.
            emitDeleted({}, u->vec("messages"));
            break;
        case C_updateDeleteChannelMessages:
            emitDeleted({ P_CHANNEL, u->num("channel_id") }, u->vec("messages"));
            break;
        case C_updateMessageReactions: {
            Msg* m = (Msg*)io::alloc(sizeof(Msg));
            if (!m) break;
            *m = Msg{};
            m->chat = peerOf(u->obj("peer"));
            m->id = (int)u->num("msg_id");
            readReactions(*m, u->obj("reactions"));
            Event* e = newEvent(EV_REACTIONS);
            if (!e) { io::release(m); break; }
            e->msg = m;
            e->peer = m->chat;
            pushEvent(e);
            break;
        }
        case C_updateUserStatus: {
            u8 kind;
            int date;
            readStatus(u->obj("status"), kind, date);
            PeerKey k{ P_USER, u->num("user_id") };
            if (Peer* p = findPeer(k, false)) { p->status = kind; p->statusDate = date; }
            emitPeerEvent(EV_STATUS, k, kind, date);
            break;
        }
        case C_updateNotifySettings: {
            const Obj* n = u->obj("peer");
            if (!n) break;
            const Obj* s = u->obj("notify_settings");
            if (n->id == C_notifyPeer) emitNotify(NS_PEER, peerOf(n->obj("peer")), s);
            else if (n->id == C_notifyUsers) emitNotify(NS_USERS, {}, s);
            else if (n->id == C_notifyChats) emitNotify(NS_CHATS, {}, s);
            else if (n->id == C_notifyBroadcasts) emitNotify(NS_BROADCASTS, {}, s);
            break;
        }
        case C_updateDialogFilter: case C_updateDialogFilterOrder: case C_updateDialogFilters:
            askFolders();
            break;
        case C_updateDialogPinned: case C_updatePinnedDialogs:
            restartDialogs();
            break;
        case C_updatePinnedMessages:
            emitPeerEvent(EV_PIN_CHANGED, peerOf(u->obj("peer")));
            break;
        case C_updatePinnedChannelMessages:
            emitPeerEvent(EV_PIN_CHANGED, { P_CHANNEL, u->num("channel_id") });
            break;
        default: break;
    }
}

bool chatResult(const Req& r, const Obj* o) {
    switch (r.type) {
        case R_DIALOGS:
            g->dialogsBusy = false;
            addPeers(o);
            emitDialogs(o);
            return true;
        case R_HISTORY: {
            addPeers(o);
            const Vec* v = o->vec("messages");
            int last = 0;
            for (int i = 0; v && i < v->n; ++i) {
                if (!v->items[i].o) continue;
                Msg* m = buildMsg(v->items[i].o);
                if (m) { last = m->id; emitMsg(m, MK_HISTORY); }
            }
            Event* e = newEvent(EV_HISTORY_DONE);
            if (e) { e->peer = r.peer; e->a = last; e->b = v ? v->n : 0; pushEvent(e); }
            return true;
        }
        case R_SEND: case R_MEDIA: {
            handleUpdates(o);
            if (r.type == R_MEDIA) emitUpload(r.token, UP_DONE, 0, 0, nullptr);
            Event* e = newEvent(EV_SENT);
            if (e) { e->peer = r.peer; e->a = (int)o->num("id"); e->b = (int)o->num("date"); pushEvent(e); }
            return true;
        }
        case R_UPDATES:
            handleUpdates(o);
            return true;
        case R_DIFF: case R_CHANDIFF:
            return updatesResult(r, o);
        case R_FILTERS:
            emitFolders(o);
            return true;
        case R_SELF:
            addPeers(o);
            emitProfile();
            return true;
        case R_NOTIFY_GET:
            emitNotify(r.a, {}, o);
            return true;
        case R_FETCH: {
            addPeers(o);
            const Vec* v = o->vec("messages");
            for (int i = 0; v && i < v->n; ++i) if (v->items[i].o) emitMsg(buildMsg(v->items[i].o), MK_REPLY_TARGET);
            return true;
        }
        case R_PINNED:
            addPeers(o);
            emitPinned(r.peer, o);
            return true;
        case R_READDATE: {
            Event* e = newEvent(EV_READ_DATE);
            if (e) { e->token = r.token; e->a = (int)o->num("date"); pushEvent(e); }
            return true;
        }
        default:
            return infoResult(r, o) || linkResult(r, o);
    }
}

namespace {
Cmd* peerCmd(int type, PeerKey p, int a = 0) {
    Cmd* c = newCmd(type);
    if (c) { c->peer = p; c->a = a; }
    return c;
}

void withIds(Cmd* c, const int* ids, int n) {
    if (!c) return;
    if (n > MAX_IDS) n = MAX_IDS;
    c->data = (u8*)io::alloc(sizeof(int) * (u64)n);
    if (c->data) { memcpy(c->data, ids, sizeof(int) * (u64)n); c->size = (u32)n; }
}
}

void loadDialogs(bool) { pushCmd(newCmd(CM_DIALOGS)); }
void loadHistory(PeerKey p, int offsetId) { pushCmd(peerCmd(CM_HISTORY, p, offsetId)); }
void markRead(PeerKey p, int maxId) { pushCmd(peerCmd(CM_READ, p, maxId)); }
void loadPinned(PeerKey p) { pushCmd(peerCmd(CM_PINNED, p)); }

void sendText(PeerKey p, const char* text, int replyTo) {
    Cmd* c = peerCmd(CM_TEXT, p, replyTo);
    if (c) c->text = dupText(text);
    pushCmd(c);
}

void editText(PeerKey p, int id, const char* text) {
    Cmd* c = peerCmd(CM_EDIT, p, id);
    if (c) c->text = dupText(text);
    pushCmd(c);
}

void deleteMessages(PeerKey p, const int* ids, int n, bool forAll) {
    Cmd* c = peerCmd(CM_DELETE, p);
    if (c) c->flag = forAll;
    withIds(c, ids, n);
    pushCmd(c);
}

void forwardMessages(PeerKey from, const int* ids, int n, PeerKey to) {
    Cmd* c = peerCmd(CM_FORWARD, from);
    if (c) c->peer2 = to;
    withIds(c, ids, n);
    pushCmd(c);
}

void pinMessage(PeerKey p, int id, bool unpin) {
    Cmd* c = peerCmd(CM_PIN, p, id);
    if (c) c->flag = unpin;
    pushCmd(c);
}

void react(PeerKey p, int id, const char* emoji) {
    Cmd* c = peerCmd(CM_REACT, p, id);
    if (c) scopy(c->s1, emoji, PASS_LEN);
    pushCmd(c);
}

void askReadDate(u64 token, PeerKey p, int id) {
    Cmd* c = peerCmd(CM_READ_DATE, p, id);
    if (c) c->token = token;
    pushCmd(c);
}

void fetchMessages(PeerKey p, const int* ids, int n) {
    Cmd* c = peerCmd(CM_FETCH, p);
    withIds(c, ids, n);
    pushCmd(c);
}

void setMute(PeerKey p, bool mute) {
    Cmd* c = peerCmd(CM_MUTE, p);
    if (c) c->flag = mute;
    pushCmd(c);
}

void setScopeNotify(int scope, bool enabled, bool previews) {
    Cmd* c = newCmd(CM_SCOPE);
    if (c) { c->a = scope; c->flag = enabled; c->size = previews; }
    pushCmd(c);
}

void setDialogPin(PeerKey p, bool pinned) {
    Cmd* c = peerCmd(CM_DIALOG_PIN, p);
    if (c) c->flag = pinned;
    pushCmd(c);
}
}

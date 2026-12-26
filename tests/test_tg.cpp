// Тест основы клиента Telegram: векторы криптографии, TL и разбор мусора.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "tg/client_state.hpp"
#include "tg/crypto.hpp"
#include "tg/io.hpp"
#include "tg/mtproto.hpp"
#include "tg/tl.hpp"

using namespace yvak;
using namespace yvak::tg;

static std::vector<u8> unhex(const char* s) {
    std::vector<u8> o;
    for (; s[0] && s[1]; s += 2) { unsigned v; sscanf(s, "%2x", &v); o.push_back((u8)v); }
    return o;
}

static std::vector<u8> readFile(const char* p) {
    FILE* f = fopen(p, "rb");
    assert(f);
    std::vector<u8> d;
    u8 b[4096]; size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) d.insert(d.end(), b, b + n);
    fclose(f);
    return d;
}

// Эталон AES-IGE посчитан отдельно через openssl enc -aes-256-ecb.
static void igeVector() {
    u8 key[32], iv[32], plain[32] = {}, out[32];
    for (int i = 0; i < 32; ++i) key[i] = iv[i] = (u8)i;
    auto want = unhex("4a7f16441cee6781e8374f261edeb88dc77147ebd5121de8d0fae7762423b6bf");
    aesIgeEncrypt(key, iv, plain, out, 32);
    assert(!memcmp(out, want.data(), 32));
    // На месте результат обязан быть тем же, иначе сломается расшифровка пакетов.
    u8 same[32];
    memcpy(same, out, 32);
    aesIgeDecrypt(key, iv, same, same, 32);
    assert(!memcmp(same, plain, 32));
    aesIgeEncrypt(key, iv, same, same, 32);
    assert(!memcmp(same, want.data(), 32));
}

static void pqVector() {
    u32 p, q;
    assert(factorPq(0x17ED48941A08F981ull, p, q));
    assert(p == 0x494C553B && q == 0x53911073);
    assert(!factorPq(1, p, q));
}

static void modMath() {
    u8 m[4] = { 0, 0, 0, 101 }, a[4] = { 0, 0, 0, 57 }, b[4] = { 0, 0, 0, 88 }, r[4];
    modMul(r, a, b, m, 4);
    assert(r[3] == 57 * 88 % 101);
    modAdd(r, a, b, m, 4);
    assert(r[3] == (57 + 88) % 101);
    modSub(r, a, b, m, 4);
    assert(r[3] == 101 + 57 - 88);
    u8 e[1] = { 7 }, out[4];
    assert(modPow(out, a, 4, e, 1, m, 4));
    unsigned long v = 1;
    for (int i = 0; i < 7; ++i) v = v * 57 % 101;
    assert(out[3] == v);
}

static void tlRound(const std::vector<u8>& table) {
    assert(tlInit(table.data(), table.size()));
    assert(!strcmp(tlName(C_user), "user"));
    assert(!strcmp(tlName(C_resPQ), "resPQ"));

    // Поля с флагами: у pong их нет, у rpc_error строка.
    Out o;
    o.u32le(C_rpc_error).u32le(420).str("FLOOD_WAIT_17");
    Arena a;
    Reader r(o.data(), o.size());
    const Obj* e = tlParse(r, a);
    assert(e && e->id == C_rpc_error);
    assert(e->num("error_code") == 420);
    assert(!strcmp(e->str("error_message"), "FLOOD_WAIT_17"));
    assert(!e->has("нет такого"));

    // Длинная строка с заголовком 254 и выравнивание.
    std::string big(300, 'x');
    Out s;
    s.bytes(big.data(), big.size());
    assert(s.size() % 4 == 0);
    Reader rs(s.data(), s.size());
    Bytes b = rs.bytes();
    assert(rs.ok && b.n == 300 && !rs.left());

    // Поле с флагом: у inputPeerNotifySettings бит 0 это show_previews.
    Out f;
    f.u32le(C_inputPeerNotifySettings).u32le(1).u32le(C_boolTrue);
    Reader rf(f.data(), f.size());
    Arena a2;
    const Obj* n = tlParse(rf, a2);
    assert(n && n->flag("show_previews") && !n->has("silent") && !n->has("mute_until"));

    // Ответ Bool (upload.saveFilePart, messages.setTyping) весит ровно 4 байта. Порог в 8
    // байт делал из него "ответ не разобрался", и фото не отправлялись с первого куска.
    Out t;
    t.u32le(C_boolTrue);
    Reader rt(t.data(), t.size());
    Arena a3;
    const Obj* yes = tlParse(rt, a3);
    assert(yes && yes->id == C_boolTrue && rt.ok && !rt.left());
}

// Сетевые данные враждебны: портим настоящие сообщения и шлём чистый мусор.
static void fuzz() {
    srand(7);
    Out o;
    o.u32le(C_rpc_error).u32le(420).str("FLOOD_WAIT_17");
    std::vector<u8> base(o.data(), o.data() + o.size());
    for (int i = 0; i < 200000; ++i) {
        std::vector<u8> d = base;
        d.resize((size_t)(rand() % 64) + 1);
        for (auto& c : d) if (rand() % 3 == 0) c = (u8)rand();
        if (i % 4 == 0) { u32 id = C_VECTOR; memcpy(d.data(), &id, std::min<size_t>(4, d.size())); }
        Arena a;
        Reader r(d.data(), d.size());
        tlParse(r, a);
    }
}

static void rsaPadShape() {
    u8 out[256], data[144] = { 1, 2, 3 };
    assert(rsaPad(out, data, 144));
    assert(!rsaPad(out, data, 145));
}

// Наши исходящие запросы разбираются тем же кодом, что ответы сервера, только по
// таблице с методами: лишнее или пропущенное поле тут же сдвинет всё, что за ним.
namespace yvak::tg { extern void (*g_requestTap)(const u8*, u32); }

static std::vector<std::vector<u8>> g_sent;
static void tap(const u8* d, u32 n) { g_sent.emplace_back(d, d + n); }

static const Obj* parseWhole(const std::vector<u8>& d, Arena& a) {
    Reader r(d.data(), d.size());
    const Obj* o = tlParse(r, a);
    assert(o && r.ok && r.left() == 0);
    return o;
}

// Прогнать очередь команд и вернуть единственный запрос, что из них вышел.
static const Obj* oneRequest(Arena& a) {
    g_sent.clear();
    workerStep();
    assert(g_sent.size() == 1);
    return parseWhole(g_sent[0], a);
}

static void requests(const std::vector<u8>& all) {
    assert(tlInit(all.data(), all.size()));
    workerInit(nullptr, 0);
    g_requestTap = tap;
    PeerKey user{ P_USER, 77 }, chan{ P_CHANNEL, 88 }, chat{ P_CHAT, 99 };
    int ids[3] = { 5, 6, 7 };
    Arena a;

    editText(user, 42, "новый текст");
    const Obj* o = oneRequest(a);
    assert(o->id == F_messages_editMessage && o->num("id") == 42 && !strcmp(o->str("message"), "новый текст"));

    deleteMessages(chat, ids, 3, true);
    o = oneRequest(a);
    assert(o->id == F_messages_deleteMessages && o->flag("revoke") && o->vec("id")->n == 3);
    assert(o->vec("id")->items[2].i == 7);

    deleteMessages(chan, ids, 2, true);
    o = oneRequest(a);
    assert(o->id == F_channels_deleteMessages && o->obj("channel")->num("channel_id") == 88 && o->vec("id")->n == 2);

    forwardMessages(user, ids, 2, chat);
    o = oneRequest(a);
    assert(o->id == F_messages_forwardMessages && o->obj("from_peer")->num("user_id") == 77);
    assert(o->vec("id")->n == 2 && o->vec("random_id")->n == 2 && o->obj("to_peer")->num("chat_id") == 99);

    pinMessage(chan, 9, true);
    o = oneRequest(a);
    assert(o->id == F_messages_updatePinnedMessage && o->flag("unpin") && o->num("id") == 9);

    react(user, 11, "❤");
    o = oneRequest(a);
    assert(o->id == F_messages_sendReaction && o->num("msg_id") == 11 && o->vec("reaction")->n == 1);
    assert(!strcmp(o->vec("reaction")->items[0].o->str("emoticon"), "❤"));
    react(user, 11, "");
    o = oneRequest(a);
    assert(o->id == F_messages_sendReaction && o->vec("reaction")->n == 0);

    askReadDate(1, user, 12);
    o = oneRequest(a);
    assert(o->id == F_messages_getOutboxReadDate && o->num("msg_id") == 12);

    fetchMessages(chan, ids, 2);
    o = oneRequest(a);
    assert(o->id == F_channels_getMessages && o->vec("id")->n == 2);
    fetchMessages(user, ids, 1);
    o = oneRequest(a);
    assert(o->id == F_messages_getMessages && o->vec("id")->items[0].o->num("id") == 5);

    loadPinned(user);
    o = oneRequest(a);
    assert(o->id == F_messages_search && o->obj("filter")->id == C_inputMessagesFilterPinned && o->num("limit") == 1);

    // Боковая панель профиля: карточка, счётчики общих медиа, поиск по типу, общие группы.
    loadPeerInfo(user);
    o = oneRequest(a);
    assert(o->id == F_users_getFullUser && o->obj("id")->id == C_inputUser && o->obj("id")->num("user_id") == 77);
    loadPeerInfo(chan);
    o = oneRequest(a);
    assert(o->id == F_channels_getFullChannel && o->obj("channel")->num("channel_id") == 88);
    loadPeerInfo(chat);
    o = oneRequest(a);
    assert(o->id == F_messages_getFullChat && o->num("chat_id") == 99);
    loadMediaCounts(user);
    o = oneRequest(a);
    assert(o->id == F_messages_getSearchCounters && o->vec("filters")->n == MF_COUNT);
    assert(o->vec("filters")->items[MF_MUSIC].o->id == C_inputMessagesFilterMusic);
    searchMedia(5, chan, MF_LINKS, 1234);
    o = oneRequest(a);
    assert(o->id == F_messages_search && o->obj("filter")->id == C_inputMessagesFilterUrl);
    assert(o->num("offset_id") == 1234 && o->num("limit") == 60 && o->obj("peer")->num("channel_id") == 88);
    loadCommonChats(user);
    o = oneRequest(a);
    assert(o->id == F_messages_getCommonChats && o->obj("user_id")->num("user_id") == 77 && o->num("limit") == MAX_COMMON);

    setMute(user, true);
    o = oneRequest(a);
    assert(o->id == F_account_updateNotifySettings && o->obj("settings")->num("mute_until") == 0x7FFFFFFF);
    setScopeNotify(NS_CHATS, true, false);
    o = oneRequest(a);
    assert(o->obj("peer")->id == C_inputNotifyChats && o->obj("settings")->num("mute_until") == 0 && !o->obj("settings")->flag("show_previews"));

    setDialogPin(user, true);
    o = oneRequest(a);
    assert(o->id == F_messages_toggleDialogPin && o->flag("pinned") && o->obj("peer")->id == C_inputDialogPeer);

    sendText(user, "ответ", 15);
    o = oneRequest(a);
    assert(o->id == F_messages_sendMessage && o->obj("reply_to")->num("reply_to_msg_id") == 15 && !strcmp(o->str("message"), "ответ"));

    // Список просим раздельно: без folder_id архив смешался бы с основным.
    loadDialogs(false);
    o = oneRequest(a);
    assert(o->id == F_messages_getDialogs && o->has("folder_id") && o->num("folder_id") == 0);
    g_requestTap = nullptr;
    while (Event* e = nextEvent()) freeEvent(e);
}

static void drain() { while (Event* e = nextEvent()) freeEvent(e); }

// Разметка из поля ввода: смещения в байтах, адреса за нулём текста.
static void markup() {
    TextSpan sp[MAX_SPANS];
    char out[256];
    int n = parseMarkdown("😀 **жирно** и `код` [тут](https://ya.ru) ~~нет~~ ||тайна|| __к__", out, sp, MAX_SPANS);
    assert(!strcmp(out, "😀 жирно и код тут нет тайна к"));
    assert(n == 6);
    assert(sp[0].kind == SP_BOLD && sp[0].from == 5 && sp[0].to == 15);
    assert(sp[1].kind == SP_CODE && sp[2].kind == SP_LINK && !strcmp(out + sp[2].url, "https://ya.ru"));
    assert(sp[3].kind == SP_STRIKE && sp[4].kind == SP_SPOILER && sp[5].kind == SP_ITALIC);
    char back[256];
    markdownOf(out, sp, n, back, sizeof(back));
    assert(!strcmp(back, "😀 **жирно** и `код` [тут](https://ya.ru) ~~нет~~ ||тайна|| __к__"));

    // Непарное остаётся как написано, иначе пропадали бы обычные символы.
    n = parseMarkdown("2 ** 3 и __нет и `нет и [нет](ftp://x)", out, sp, MAX_SPANS);
    assert(n == 0 && !strcmp(out, "2 ** 3 и __нет и `нет и [нет](ftp://x)"));
    n = parseMarkdown("```cpp\nint x;\n``` конец", out, sp, MAX_SPANS);
    assert(n == 1 && sp[0].kind == SP_PRE && !strcmp(out, "int x; конец"));
    markdownOf(out, sp, n, back, sizeof(back));
    assert(!strcmp(back, "```\nint x;\n``` конец"));
    n = parseMarkdown("", out, sp, MAX_SPANS);
    assert(n == 0 && !out[0]);
    // Обрыв на середине знака из вставленного мусора не должен выйти за строку.
    n = parseMarkdown("\xF0", out, sp, MAX_SPANS);
    assert(n == 0);
}

static void putMessage(Out& o, int id, const char* text, i64 group) {
    o.u32le(C_message).u32le(1u << 7 | (group ? 1u << 17 : 0u)).u32le(0).u32le((u32)id);
    o.u32le(C_peerUser).i64le(77).u32le(1000).str(text);
    // Смайл занимает две единицы UTF-16: "жирно" начинается с 3, а не с 2.
    o.vec(2).u32le(C_messageEntityBold).u32le(3).u32le(5);
    o.u32le(C_messageEntityTextUrl).u32le(9).u32le(6).str("https://ya.ru/x");
    if (group) o.i64le(group);
}

static void catchUp(const std::vector<u8>& all) {
    assert(tlInit(all.data(), all.size()));
    Arena a;
    g_requestTap = tap;
    PeerKey user{ P_USER, 77 };
    sendText(user, "**да**", 0);
    const Obj* o = oneRequest(a);
    assert(o->id == F_messages_sendMessage && !strcmp(o->str("message"), "да"));
    assert(o->vec("entities")->n == 1 && o->vec("entities")->items[0].o->id == C_messageEntityBold);
    assert(o->vec("entities")->items[0].o->num("length") == 2);
    sendText(user, "😀 [ссылка](https://ya.ru)", 0);
    o = oneRequest(a);
    const Obj* link = o->vec("entities")->items[0].o;
    assert(link->id == C_messageEntityTextUrl && link->num("offset") == 3 && link->num("length") == 6);
    assert(!strcmp(link->str("url"), "https://ya.ru"));
    sendText(user, "просто", 0);
    o = oneRequest(a);
    assert(!o->has("entities"));
    editText(user, 3, "без выделения");
    o = oneRequest(a);
    assert(o->has("entities") && o->vec("entities")->n == 0);

    drain();
    Peer* chan = findPeer({ P_CHANNEL, 88 }, true);
    chan->pts = 50;
    chan->access = 1;
    g->auth = AS_READY;
    g->pts = 100;
    g->qts = 1;
    g->updDate = 5;
    g->catchUpPending = true;
    g_sent.clear();
    onDialogsRead();
    assert(g_sent.size() == 1);
    o = parseWhole(g_sent[0], a);
    assert(o->id == F_updates_getDifference && o->num("pts") == 100 && o->num("date") == 5 && o->num("qts") == 1);

    Out d;
    d.u32le(C_updates_difference).vec(1);
    putMessage(d, 500, "😀 жирно ссылка", 9001);
    d.vec(0).vec(1).u32le(C_updateChannelTooLong).u32le(0).i64le(88);
    d.vec(0).vec(0);
    d.u32le(C_updates_state).u32le(120).u32le(2).u32le(900).u32le(1).u32le(0);
    std::vector<u8> bytes(d.data(), d.data() + d.size());
    Req q{};
    q.type = R_DIFF;
    g_sent.clear();
    assert(chatResult(q, parseWhole(bytes, a)));
    assert(g->pts == 120 && g->qts == 2 && g->updDate == 900);
    assert(g_sent.size() == 1);
    o = parseWhole(g_sent[0], a);
    assert(o->id == F_updates_getChannelDifference && o->num("pts") == 50 && o->obj("channel")->num("channel_id") == 88);
    Event* e = nextEvent();
    assert(e && e->type == EV_MESSAGE && e->a == MK_MISSED && e->msg->groupId == 9001);
    assert(!strcmp(e->msg->text, "😀 жирно ссылка") && e->msg->nspans == 2);
    assert(e->msg->spans[0].kind == SP_BOLD && e->msg->spans[0].from == 5 && e->msg->spans[0].to == 15);
    assert(e->msg->spans[1].kind == SP_LINK && !strcmp(e->msg->text + e->msg->spans[1].url, "https://ya.ru/x"));
    freeEvent(e);
    // Пока не дочитан канал, догон не окончен.
    assert(!nextEvent());

    Out c;
    c.u32le(C_updates_channelDifferenceEmpty).u32le(1).u32le(55);
    bytes.assign(c.data(), c.data() + c.size());
    Req qc{};
    qc.type = R_CHANDIFF;
    qc.peer = { P_CHANNEL, 88 };
    assert(chatResult(qc, parseWhole(bytes, a)));
    assert(chan->pts == 55);
    e = nextEvent();
    assert(e && e->type == EV_CATCHUP_DONE);
    freeEvent(e);
    e = nextEvent();
    assert(e && e->type == EV_UPDATES_STATE && e->a == 120 && e->b == 2 && e->token == 900);
    freeEvent(e);
    assert(newMessageKind() == MK_NEW);

    // Шаг в одно обновление не дыра, скачок дыра, а дубликат ничего не ломает.
    Out u1;
    u1.u32le(C_updateDeleteMessages).vec(0).u32le(121).u32le(1);
    bytes.assign(u1.data(), u1.data() + u1.size());
    g->diffAt = 0;
    noteUpdatePts(parseWhole(bytes, a));
    assert(!g->diffAt && g->pts == 121);
    Out u2;
    u2.u32le(C_updateDeleteMessages).vec(0).u32le(140).u32le(1);
    bytes.assign(u2.data(), u2.data() + u2.size());
    noteUpdatePts(parseWhole(bytes, a));
    assert(g->diffAt && g->pts == 140);
    g->diffAt = 0;
    Out u3;
    u3.u32le(C_updateDeleteMessages).vec(0).u32le(130).u32le(1);
    bytes.assign(u3.data(), u3.data() + u3.size());
    noteUpdatePts(parseWhole(bytes, a));
    assert(!g->diffAt && g->pts == 140);

    // Сервер не признал номер: обнуляем и спрашиваем заново, а не молчим вечно.
    g->diffBusy = true;
    g_sent.clear();
    Req bad{};
    bad.type = R_DIFF;
    updatesFailed(bad, 400);
    assert(!g->pts && !g->diffBusy && g_sent.size() == 1);
    // В запросе нет полей: разбор такого не вернёт, но конструктор виден и так.
    assert(g_sent[0].size() == 4 && !memcmp(g_sent[0].data(), &F_updates_getState, 4));
    g->auth = AS_NEED_KEYS;
    g_requestTap = nullptr;
    drain();
}

// Ответы сервера превращаются в события так, как их ждёт окно.
// Ответ getSearchCounters это голый вектор: счётчики должны лечь по своим фильтрам.
static void mediaCounters(const std::vector<u8>& table) {
    assert(tlInit(table.data(), table.size()));
    Arena a;
    Out o;
    o.vec(2);
    o.u32le(C_messages_searchCounter).u32le(0).u32le(C_inputMessagesFilterMusic).u32le(302);
    o.u32le(C_messages_searchCounter).u32le(1 << 1).u32le(C_inputMessagesFilterPhotos).u32le(2398);
    std::vector<u8> d(o.data(), o.data() + o.size());
    Req r{};
    r.type = R_COUNTERS;
    r.peer = PeerKey{ P_USER, 77 };
    assert(infoResult(r, parseWhole(d, a)));
    Event* e = nextEvent();
    assert(e && e->type == EV_MEDIA_COUNTS && e->size == sizeof(int) * MF_COUNT);
    const int* n = (const int*)e->data;
    assert(n[MF_MUSIC] == 302 && n[MF_PHOTOS] == 2398 && n[MF_VIDEOS] == -1);
    freeEvent(e);

    Out b;
    b.u32le(C_birthday).u32le(0).u32le(11).u32le(4);
    d.assign(b.data(), b.data() + b.size());
    const Obj* bd = parseWhole(d, a);
    assert(bd->num("day") == 11 && bd->num("month") == 4 && bd->num("year") == 0);
}

static void responses(const std::vector<u8>& table) {
    assert(tlInit(table.data(), table.size()));
    Arena a;
    Out o;
    o.u32le(C_updateMessageReactions).u32le(0).u32le(C_peerUser).i64le(77).u32le(50);
    o.u32le(C_messageReactions).u32le(0).vec(2);
    o.u32le(C_reactionCount).u32le(1).u32le(3).u32le(C_reactionEmoji).str("❤").u32le(2);
    o.u32le(C_reactionCount).u32le(0).u32le(C_reactionEmoji).str("🔥").u32le(5);
    std::vector<u8> d(o.data(), o.data() + o.size());
    handleUpdate(parseWhole(d, a));
    Event* e = nextEvent();
    assert(e && e->type == EV_REACTIONS && e->msg->id == 50 && e->msg->nreactions == 2);
    assert(e->msg->reactions[0].mine && e->msg->reactions[0].count == 2 && !e->msg->reactions[1].mine);
    assert(!strcmp(e->msg->reactions[1].emoji, "🔥"));
    freeEvent(e);

    Out r;
    r.u32le(C_updateReadHistoryOutbox).u32le(C_peerUser).i64le(77).u32le(61).u32le(1).u32le(1);
    d.assign(r.data(), r.data() + r.size());
    handleUpdate(parseWhole(d, a));
    e = nextEvent();
    assert(e && e->type == EV_READ_OUT && e->a == 61 && e->peer.id == 77);
    freeEvent(e);

    Out x;
    x.u32le(C_updateDeleteChannelMessages).i64le(88).vec(2).u32le(1).u32le(2).u32le(1).u32le(1);
    d.assign(x.data(), x.data() + x.size());
    handleUpdate(parseWhole(d, a));
    e = nextEvent();
    assert(e && e->type == EV_DELETED && e->size == 2 && ((int*)e->data)[1] == 2 && e->peer.kind == P_CHANNEL);
    freeEvent(e);

    Out n;
    n.u32le(C_updateNotifySettings).u32le(C_notifyChats).u32le(C_peerNotifySettings).u32le(1 << 2).u32le(1234);
    d.assign(n.data(), n.data() + n.size());
    handleUpdate(parseWhole(d, a));
    e = nextEvent();
    assert(e && e->type == EV_NOTIFY && e->a == NS_CHATS && e->b == 1234 && e->token == 1);
    freeEvent(e);

    Out ff;
    ff.u32le(C_messages_dialogFilters).u32le(0).vec(2).u32le(C_dialogFilterDefault);
    ff.u32le(C_dialogFilter).u32le(1 << 2 | 1 << 13).u32le(4).u32le(C_textWithEntities).str("бука").vec(0);
    ff.vec(1).u32le(C_inputPeerChannel).i64le(88).i64le(1);
    ff.vec(1).u32le(C_inputPeerUser).i64le(77).i64le(2);
    ff.vec(0);
    d.assign(ff.data(), ff.data() + ff.size());
    Req q{};
    q.type = R_FILTERS;
    assert(chatResult(q, parseWhole(d, a)));
    e = nextEvent();
    assert(e && e->type == EV_FOLDERS);
    const FolderSet* fs = (const FolderSet*)e->data;
    assert(fs->n == 1 && fs->allPos == 0 && !strcmp(fs->items[0].title, "бука"));
    assert(fs->items[0].groups && fs->items[0].excludeArchived && !fs->items[0].bots);
    assert(fs->items[0].npin == 1 && fs->items[0].pin[0].id == 88 && fs->items[0].ninc == 1 && fs->items[0].inc[0].id == 77);
    freeEvent(e);
}

int main(int argc, char** argv) {
    auto table = readFile(argc > 1 ? argv[1] : "kernel/assets/tl.bin");
    igeVector();
    pqVector();
    modMath();
    tlRound(table);
    fuzz();
    rsaPadShape();
    if (argc > 2) {
        requests(readFile(argv[2]));
        markup();
        catchUp(readFile(argv[2]));
        responses(table);
        mediaCounters(table);
    }
    puts("tg: OK");
    return 0;
}

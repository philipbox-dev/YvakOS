// ЫвакОС - ссылки Телеграма: t.me/имя, t.me/имя/номер, t.me/c/чат/номер, приглашения и
// tg://. Всё, что умеет открыть сам клиент, открывается в нём, остальное идёт в браузер.
#include "tg_app.hpp"
#include "applist.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/widgets.hpp"

namespace yvak::desk {
using namespace yvak::ui;
using namespace yvak::tg;
namespace {
constexpr int PART_CAP = 64;

char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool skip(const char*& s, const char* word) {
    const char* p = s;
    for (; *word; ++word, ++p) if (low(*p) != *word) return false;
    s = p;
    return true;
}
// Кусок пути до / ? # &.
void part(const char*& s, char* out) {
    int n = 0;
    while (*s && *s != '/' && *s != '?' && *s != '#' && *s != '&') { if (n < PART_CAP - 1) out[n++] = *s; ++s; }
    out[n] = 0;
    if (*s == '/') ++s;
}
i64 number(const char* s) {
    if (!*s) return 0;
    i64 v = 0;
    for (; *s; ++s) { if (*s < '0' || *s > '9' || v > 1ll << 50) return 0; v = v * 10 + (*s - '0'); }
    return v;
}
bool isName(const char* s) {
    int n = (int)strlen(s);
    if (n < 4 || n > 32 || (s[0] >= '0' && s[0] <= '9')) return false;
    for (; *s; ++s) if (!((low(*s) >= 'a' && low(*s) <= 'z') || (*s >= '0' && *s <= '9') || *s == '_')) return false;
    return true;
}
// Служебные адреса t.me: наклейки, прокси, темы. Клиент их не умеет.
bool reserved(const char* s) {
    static const char* const WORDS[] = { "addstickers", "addemoji", "addlist", "addtheme", "share", "proxy", "socks", "login", "setlanguage",
                                         "boost", "giftcode", "invoice", "confirmphone", "contact", "nft", "call", "auction" };
    for (const char* w : WORDS) { const char* p = s; if (skip(p, w) && !*p) return true; }
    return false;
}
// Значение ключа из ?a=1&b=2.
bool query(const char* s, const char* key, char* out) {
    while (*s && *s != '?') ++s;
    while (*s) {
        ++s;
        if (skip(s, key) && *s == '=') { ++s; part(s, out); return out[0] != 0; }
        while (*s && *s != '&') ++s;
    }
    return false;
}

bool openTmePath(const char* s) {
    char a[PART_CAP], b[PART_CAP], c[PART_CAP];
    if (*s == '+') { ++s; part(s, a); if (!a[0] || number(a)) return false; openInvite(a); return true; }
    part(s, a);
    if (!strcmp(a, "joinchat")) { part(s, b); if (!b[0]) return false; openInvite(b); return true; }
    if (!strcmp(a, "c")) {
        part(s, b); part(s, c);
        PeerKey k{ P_CHANNEL, number(b) };
        const DialogInfo* d = k.id ? tgInfo(k) : nullptr;
        if (!d) return false;
        tgOpenLinked(*d, (int)number(c));
        return true;
    }
    if (!strcmp(a, "s")) part(s, a);          // предпросмотр канала в вебе
    if (!isName(a) || reserved(a)) return false;
    // У форума между именем и сообщением стоит номер темы.
    part(s, b); part(s, c);
    resolveName(a, (int)number(c[0] ? c : b));
    return true;
}
}

bool tgOpenLink(const char* url) {
    if (g_tg.auth != AS_READY) return false;
    const char* s = url;
    char v[PART_CAP], id[PART_CAP] = "";
    if (skip(s, "tg:")) {
        while (*s == '/') ++s;
        if (skip(s, "resolve") && query(s, "domain", v) && isName(v)) { query(s, "post", id); resolveName(v, (int)number(id)); return true; }
        if (skip(s, "join") && query(s, "invite", v)) { openInvite(v); return true; }
        return false;
    }
    if (!skip(s, "https://")) skip(s, "http://");
    skip(s, "www.");
    if (skip(s, "t.me/") || skip(s, "telegram.me/") || skip(s, "telegram.dog/")) return *s && openTmePath(s);
    return false;
}

void tgOpenLinked(const DialogInfo& d, int msgId) {
    if (!tgFind(d.peer)) g_tg.guest = d;
    tgOpenChat(d.peer);
    if (msgId > 0) {
        g_tg.seekId = msgId;
        g_tg.seekPages = 0;
        // Чат уже открыт: листаем сразу, иначе это сделает пришедшая история.
        if (!g_tg.historyBusy && !g_tg.view.scrollToId(msgId) && !g_tg.historyEnd) { g_tg.historyBusy = true; loadHistory(g_tg.open, g_tg.oldest); }
    }
    tgRepaint();
}

void tgAskInvite(const char* title, int people, bool request, const char* hash) {
    if (!tgWindow()) return;
    char* copy = (char*)allocBytes(strlen(hash) + 1);
    if (!copy) return;
    memcpy(copy, hash, strlen(hash) + 1);
    char text[300];
    int n = 0;
    auto put = [&](const char* s) { while (*s && n < (int)sizeof(text) - 1) text[n++] = *s++; text[n] = 0; };
    put(title);
    put("\nУчастников: ");
    char num[12]; int k = 0;
    u32 v = people > 0 ? (u32)people : 0;
    do { num[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) { char one[2] = { num[--k], 0 }; put(one); }
    if (request) put("\nВход по заявке, её одобряет администратор.");
    messageBox(tgWindow(), "Ывакграм", text, request ? "Подать заявку|Отмена" : "Вступить|Отмена", DLG_QUESTION, [copy](int r) {
        if (r == 0) joinInvite(copy);
        freeBytes(copy);
    });
}
}

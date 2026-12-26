// ЫвакОС - общие мелочи Телеграма: аватары, поиск чата, даты по часам сервера.
#include "applist.hpp"
#include "tg_app.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace tg;
TgApp g_tg;

namespace {
constexpr int MAX_AVATAR_REQ = 3, AVATAR_SLOTS = 1024, AVATAR_PX = 96;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void itoa(int v, char* out) {
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; ++i) out[i] = t[n - 1 - i];
    out[n] = 0;
}

// Токены с высоким битом отличаются от файлов ленты. Раньше в токене лежал индекс
// в отсортированном массиве чатов: за время загрузки чат уезжал, и аватар ложился
// на соседа. Теперь у аватара свой слот, привязанный к собеседнику.
constexpr u64 AVATAR_TOKEN = 1ull << 62;
struct AvatarSlot {
    PeerKey who;
    Surface img;
    u8 state;             // 0 не просили, 1 качается, 2 есть, 3 не вышло
    FileRef file;
};
AvatarSlot* g_avatars = nullptr;
int g_avatarsBusy = 0;

AvatarSlot* avatarSlot(PeerKey who) {
    if (!g_avatars) {
        g_avatars = (AvatarSlot*)allocBytes(sizeof(AvatarSlot) * AVATAR_SLOTS);
        if (!g_avatars) return nullptr;
        memset((void*)g_avatars, 0, sizeof(AvatarSlot) * AVATAR_SLOTS);
    }
    u32 h = (u32)((u64)who.id * 2654435761u >> 7) ^ who.kind;
    for (int i = 0; i < AVATAR_SLOTS; ++i) {
        AvatarSlot& s = g_avatars[(h + (u32)i) % AVATAR_SLOTS];
        if (s.who == who) return &s;
        if (s.who.kind == P_NONE) { s.who = who; return &s; }
    }
    return nullptr;
}

void paintLetter(Painter& p, const char* name, i64 id, Rect r) {
    p.fillCircle(r.x + r.w / 2.0f, r.y + r.h / 2.0f, r.w / 2.0f, tgPeerColor(id));
    char first[5] = {};
    u32 cp;
    int n = name[0] ? utf8Decode(name, (int)strlen(name), cp) : 0;
    for (int i = 0; i < n && i < 4; ++i) first[i] = name[i];
    p.textIn(r, first, r.w > 40 ? fonts().sub : fonts().bodySemi, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
}
}

void tgAvatar(Painter& p, PeerKey who, const FileRef& photo, const char* name, Rect r) {
    AvatarSlot* s = who.kind ? avatarSlot(who) : nullptr;
    if (s && s->state == 0 && photo.kind && g_avatarsBusy < MAX_AVATAR_REQ) {
        s->state = 1;
        u64 token = AVATAR_TOKEN | (u64)(s - g_avatars);
        s->file = photo;
        u8* data = nullptr;
        u32 size = 0;
        if (tgCacheRead(photo, data, size)) {
            if (!tgDecode(token, data, size, AVATAR_PX, AVATAR_PX)) s->state = 3;
        } else {
            ++g_avatarsBusy;
            download(token, photo);
        }
    }
    if (s && s->state == 2) { p.blitScaledRound(s->img, r, r.w / 2.0f); return; }
    paintLetter(p, name, who.id, r);
}

bool tgAvatarDone(Event* e) {
    if (!(e->token & AVATAR_TOKEN)) return false;
    int i = (int)(e->token & 0xFFFF);
    if (g_avatarsBusy > 0) --g_avatarsBusy;
    AvatarSlot& s = g_avatars[i];
    s.state = 3;
    if (e->a && e->data) {
        tgCacheWrite(s.file, e->data, e->size);
        if (tgDecode(e->token, e->data, e->size, AVATAR_PX, AVATAR_PX)) s.state = 1;
    } else if (e->data) {
        freeBytes(e->data);
    }
    e->data = nullptr;
    return true;
}

bool tgAvatarReady(u64 token, Surface& img, bool ok) {
    if (!(token & AVATAR_TOKEN)) return false;
    AvatarSlot& s = g_avatars[(int)(token & 0xFFFF)];
    s.state = 3;
    if (ok) { s.img = img; s.state = 2; tgRepaint(); }
    return true;
}

Color tgPeerColor(i64 id) {
    static const u32 C[] = { 0xE17076, 0x7BC862, 0xE5A64E, 0x65AADD, 0xA695E7, 0xEE7AAE, 0x6EC9CB };
    return rgb(C[(u64)id % 7]);
}

TgDialog* tgFind(PeerKey p) {
    for (int i = 0; i < g_tg.n; ++i) if (g_tg.list[i].d.peer == p) return &g_tg.list[i];
    return nullptr;
}

const DialogInfo* tgInfo(PeerKey p) {
    TgDialog* d = tgFind(p);
    if (d) return &d->d;
    return p.kind && g_tg.guest.peer == p ? &g_tg.guest : nullptr;
}

int tgNow() { return serverNow(); }

// Своя настройка чата важнее общей. Пока сервер её не прислал, действует общая
// для этого вида чатов из облака.
bool tgMuted(const DialogInfo& d) {
    int scope = d.channel ? NS_BROADCASTS : d.group ? NS_CHATS : NS_USERS;
    int until = d.muteUntil != MUTE_UNSET ? d.muteUntil : g_tg.scopeMute[scope];
    return until > tgNow();
}

rtc::DateTime tgLocal(int t) {
    constexpr i64 UNIX_2000 = 946684800;
    return rtc::localFromEpoch((u64)((i64)t > UNIX_2000 ? (i64)t - UNIX_2000 : 0));
}

int tgDayOf(int t) { return (int)(((i64)t + rtc::tzOffset() * 60) / 86400); }

void tgTime(int t, char* out) {
    rtc::DateTime d = tgLocal(t);
    out[0] = (char)('0' + d.hour / 10); out[1] = (char)('0' + d.hour % 10); out[2] = ':';
    out[3] = (char)('0' + d.minute / 10); out[4] = (char)('0' + d.minute % 10); out[5] = 0;
}

void tgDateShort(int t, char* out, int cap) {
    int dayNow = tgDayOf(tgNow()), day = tgDayOf(t);
    if (day == dayNow) { tgTime(t, out); return; }
    if (dayNow - day < 7) {
        static const char* const DAYS[] = { "чт", "пт", "сб", "вс", "пн", "вт", "ср" };
        scopy(out, DAYS[day % 7], cap);
        return;
    }
    rtc::DateTime d = tgLocal(t);
    int y = d.year % 100;
    out[0] = (char)('0' + d.day / 10); out[1] = (char)('0' + d.day % 10); out[2] = '.';
    out[3] = (char)('0' + d.month / 10); out[4] = (char)('0' + d.month % 10); out[5] = '.';
    out[6] = (char)('0' + y / 10); out[7] = (char)('0' + y % 10); out[8] = 0;
}

void tgPlural(int n, const char* one, const char* few, const char* many, char* out, int cap) {
    itoa(n, out);
    int k = (int)strlen(out);
    out[k++] = ' ';
    int a = n % 100, b = n % 10;
    scopy(out + k, a >= 11 && a <= 14 ? many : b == 1 ? one : b >= 2 && b <= 4 ? few : many, cap - k);
}

void tgSpinner(Painter& p, float cx, float cy, float r, float done, Color ring, Color cross) {
    constexpr float TWO_PI = 6.2831853f, MIN_ARC = 0.12f, CROSS = 0.42f, RING_W = 2.5f, CROSS_W = 2;
    constexpr u32 TURN_MS = 1400;
    float a0 = (float)(wm::nowMs() % TURN_MS) / (float)TURN_MS * TWO_PI;
    float f = done < 0 ? 0 : done > 1 ? 1 : done;
    p.arc(cx, cy, r, RING_W, a0, a0 + (MIN_ARC + (1 - MIN_ARC) * f) * TWO_PI, ring);
    float d = r * CROSS;
    p.line(cx - d, cy - d, cx + d, cy + d, CROSS_W, cross);
    p.line(cx + d, cy - d, cx - d, cy + d, CROSS_W, cross);
}

namespace {
void putTenths(char*& o, u64 tenths) {
    char b[12];
    int n = 0;
    u64 whole = tenths / 10;
    do { b[n++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
    while (n) *o++ = b[--n];
    *o++ = ',';
    *o++ = (char)('0' + tenths % 10);
}
}

void tgSizePair(int doneKb, int totalKb, char* out, int cap) {
    if (cap < 40) { if (cap) out[0] = 0; return; }
    bool big = totalKb >= 1024;
    u64 div = big ? 1024 : 1;
    char* o = out;
    putTenths(o, (u64)doneKb * 10 / div);
    *o++ = ' '; *o++ = '/'; *o++ = ' ';
    putTenths(o, (u64)totalKb * 10 / div);
    *o = 0;
    scopy(o, big ? " МБ" : " КБ", 8);
}

// Строка под именем в шапке чата и в профиле: в сети, был(а) недавно, сколько участников.
void tgStatusLine(const tg::DialogInfo& d, char* out, int cap) {
    using namespace tg;
    out[0] = 0;
    if (d.self) return;
    if (d.channel) { if (d.members) tgPlural(d.members, "подписчик", "подписчика", "подписчиков", out, cap); else scopy(out, "канал", cap); return; }
    if (d.group) { if (d.members) tgPlural(d.members, "участник", "участника", "участников", out, cap); else scopy(out, "группа", cap); return; }
    if (d.bot) { scopy(out, "бот", cap); return; }
    switch (d.status) {
        case US_ONLINE: scopy(out, "в сети", cap); break;
        case US_RECENTLY: scopy(out, "был(а) недавно", cap); break;
        case US_WEEK: scopy(out, "был(а) на этой неделе", cap); break;
        case US_MONTH: scopy(out, "был(а) в этом месяце", cap); break;
        case US_OFFLINE: {
            char when[12];
            tgDateShort(d.statusDate, when, sizeof(when));
            scopy(out, "был(а) ", cap);
            int k = (int)strlen(out);
            scopy(out + k, when, cap - k);
            break;
        }
        default: scopy(out, "был(а) давно", cap); break;
    }
}
}

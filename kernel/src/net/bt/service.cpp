// ЫвакОС - Bluetooth в системе (см. service.hpp). Протокол живёт в одном потоке, драйвер USB
// кладёт принятое в очередь и забирает готовое: ждать друг друга им не приходится.
#include "service.hpp"
#include "loader.hpp"
#include "pan.hpp"
#include "pipe.hpp"
#include "sound.hpp"
#include "wire.hpp"
#include "../tls.hpp"
#include "../../cpu/pit.hpp"
#include "../../drivers/hidinput_kernel.hpp"
#include "../../fs/ramfs.hpp"
#include "../../lib/klog.hpp"
#include "../../lib/mutex.hpp"
#include "../../lib/new.hpp"
#include "../../lib/string.h"
#include "../../mem/heap.hpp"
#include "../../sched/sched.hpp"

namespace yvak::net::bt::service {
namespace {
constexpr const char* FILE = "/etc/bluetooth.conf";
constexpr u32 MAGIC = 0x31425459;                                  // "YTB1"
constexpr int TICK_MS = 5, IDLE_MS = 200, BIG = 1100;

struct Hid { bool used = false, byMap = false; hidinput::Map map; u8 prev[8] = {}, media[keyboard::USB_MEDIA] = {}; };

struct Glue : Events {
    void changed() override;
    void bondsChanged() override;
    void hidOpen(int link, const u8* desc, int n) override;
    void hidReport(int link, const u8* p, int n) override;
    void hidClosed(int link) override;
};

struct Ears : Sound { void frame(int, const u8* f, int n) override { pan::frame(f, n); } };

struct State {
    Mutex lock;                                                    // протокол и всё ниже
    Host host;
    Glue glue;
    Loader loader;
    Profiles prof;
    Ears sound;
    u32 user = NOBODY;                                             // кто за компьютером
    u32 smsSeen[MAX_LINKS] = {}; u8 netSeen[MAX_LINKS] = {};
    int asked[MAX_LINKS] = {};                                     // что уже запустили на этой связи: 1 интернет, 2 сообщения
    Hid hid[MAX_LINKS];
    Pipe<24 * 1024> in;
    Pipe<24 * 1024> out;
    char state[160] = {};
    bool on = true, begun = false, loaded = false, dirty = false;
};
State* g = nullptr;                                                // заводится с первым адаптером
Adapter g_adapter;
volatile bool g_plugged = false, g_fresh = false;
volatile u32 g_version = 1;
volatile int g_up = 0;                                             // устройств на связи
int g_thread = -1;

u64 nowMs() { const u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
void bump() { g_version = g_version + 1; }
void say(const char* t) { klog::f("bluetooth: %s\n", t); }
void setState(const char* t) { copyText(g->state, t, sizeof(g->state)); bump(); }
bool sendCommand(void*, const u8* p, int n) { return g->out.push((u8)Packet::COMMAND, p, n); }
bool sendAcl(void*, const u8* p, int n) { return g->out.push((u8)Packet::ACL, p, n); }
bool sendFirmware(const u8* p, int n) { return g->out.push((u8)Packet::FIRMWARE, p, n); }
void random(u8* p, int n) { tls::randomBytes(p, n); }

void Glue::changed() { bump(); }
void Glue::bondsChanged() { g->dirty = true; bump(); }

void release(Hid& h) {
    const u8 none[keyboard::USB_MEDIA] = {};
    keyboard::usbReset(h.prev);
    keyboard::usbMedia(none, h.media);
    if (h.map.mouse.mouseLayout) mouse::resetUsbState();
}
void Glue::hidOpen(int link, const u8* desc, int n) {
    Hid& h = g->hid[link];
    if (h.used) release(h);
    h = Hid();
    h.used = true;
    h.byMap = hidinput::parse(desc, n, h.map) && (h.map.keys || h.map.media || h.map.mouse.mouseLayout);
    klog::f("bluetooth: ввод подключён,%s%s%s\n", h.map.keys ? " клавиши" : "", h.map.media ? " кнопки звука" : "", h.map.mouse.mouseLayout ? " мышь" : "");
}
void Glue::hidReport(int link, const u8* p, int n) {
    Hid& h = g->hid[link];
    if (!h.used || n < 1) return;
    if (h.byMap) { hidinput::deliver(h.map, p, n, h.prev, h.media); return; }
    if (n >= 9 && p[0] == 1) keyboard::usbReport(p + 1, h.prev);          // описания нет: отчёты загрузочного вида
    else if (n >= 4 && p[0] == 2) mouse::injectRel((i8)p[2], (i8)p[3], n > 4 ? (i32)(i8)p[4] : 0, p[1] & 1, p[1] & 2, p[1] & 4);
}
void Glue::hidClosed(int link) {
    Hid& h = g->hid[link];
    if (h.used) release(h);
    h = Hid();
}

// --- знакомые устройства -------------------------------------------------
// В файле ключи связи: кто их прочтёт, прикинется клавиатурой. Поэтому только root.

void own(fs::Node* f) { f->mode = 0600; f->uid = f->gid = 0; }

void load() {
    if (g->loaded) return;
    g->loaded = true;
    fs::Node* f = fs::resolve(FILE, nullptr);
    if (!f || f->isDir || !f->data || f->size < 8) return;
    own(f);
    const u8* d = reinterpret_cast<const u8*>(f->data);
    // В версии 2.0 запись кончалась на hasIrk: читаем и такую, иначе знакомые устройства пропали бы.
    constexpr usize OLD_USED = __builtin_offsetof(Bond, net), OLD = (OLD_USED + 3) / 4 * 4;
    static_assert(OLD != sizeof(Bond));
    const usize one = rd16(d + 4);
    if (rd32(d) != MAGIC || (one != sizeof(Bond) && one != OLD)) return;
    g->on = d[6];
    const int n = d[7];
    if (n > MAX_BONDS || f->size != 8 + (u64)n * one) return;
    for (int i = 0; i < n; ++i) {
        Bond b;
        memcpy(static_cast<void*>(&b), d + 8 + (usize)i * one, one == OLD ? OLD_USED : sizeof(Bond));
        b.name[NAME - 1] = 0;
        g->host.loadBond(b);
    }
}
void store() {
    g->dirty = false;
    static u8 d[8 + MAX_BONDS * sizeof(Bond)];
    int n = 0;
    for (int i = 0; i < MAX_BONDS; ++i) {
        if (!g->host.bond(i).used) continue;
        memcpy(d + 8 + (usize)n++ * sizeof(Bond), static_cast<const void*>(&g->host.bond(i)), sizeof(Bond));
    }
    wr32(d, MAGIC); wr16(d + 4, sizeof(Bond)); d[6] = g->on; d[7] = (u8)n;
    fs::mkdirs("/etc");
    if (fs::Node* f = fs::writePath(FILE, reinterpret_cast<const char*>(d), 8 + (u64)n * sizeof(Bond))) own(f);
    memset(d, 0, sizeof(d));
}

// --- поток ---------------------------------------------------------------

void stopHost() { pan::down(); g->host.stop(); g->begun = false; g_up = 0; }
void startHost() {
    g->begun = true;
    setState("");
    const Io io{ nullptr, sendCommand, sendAcl, random, say };
    g->prof.begin(&g->host, &g->sound);
    g->host.setUpper(&g->prof);
    g->host.begin(io, &g->glue, "ЫвакОС", nowMs());
}

void takeIn() {
    static u8 buf[BIG];
    u8 k;
    for (int guard = 0; guard < 64; ++guard) {
        const int n = g->in.pop(k, buf, BIG);
        if (!n) return;
        if (g->loader.busy()) { g->loader.event(buf, n, nowMs()); continue; }
        if (!g->begun) continue;
        if (k == (u8)Packet::EVENT) g->host.event(buf, n, nowMs()); else g->host.acl(buf, n, nowMs());
    }
}

// Включённое для телефона раньше заводится само, как только он вернулся и рассказал о службах.
void extras() {
    for (int i = 0; i < MAX_LINKS; ++i) {
        const Link& l = g->host.link(i);
        if (!l.used || l.step != Step::READY || l.bond < 0) { g->asked[i] = 0; continue; }
        const Bond& b = g->host.bond(l.bond);
        if (b.net && !(g->asked[i] & 1) && g->prof.services(i)) { g->asked[i] |= 1; g->prof.startNet(i); bump(); }
        const bool mine = g->user != NOBODY && b.owner == g->user;
        if (b.sms && mine && !(g->asked[i] & 2) && g->prof.services(i)) { g->asked[i] |= 2; g->prof.startSms(i); bump(); }
        Messages* m = g->prof.sms(i);
        if (m && (g->asked[i] & 2) && !(b.sms && mine)) { g->asked[i] &= ~2; m->stop(); bump(); }   // вышел хозяин телефона
        if (m) { const u32 v = m->version() * 8 + (u32)m->state(); if (v != g->smsSeen[i]) { g->smsSeen[i] = v; bump(); } }
        if (Bnep* n = g->prof.net(i); n && (u8)n->state() != g->netSeen[i]) { g->netSeen[i] = (u8)n->state(); bump(); }
    }
    pan::tick(g->host, g->prof);
}

void step() {
    if (g_fresh) {
        g_fresh = false;
        if (g->begun) stopHost();
        g->in.clear(); g->out.clear();
        load();
        g->loader.begin(g_adapter.vid, g_adapter.pid, { [](const u8* p, int n) { return sendCommand(nullptr, p, n); }, sendFirmware, say }, nowMs());
    }
    if (!g_plugged || !g->on) {
        if (g->begun) { stopHost(); bump(); }
        return;
    }
    takeIn();
    if (g->loader.busy()) {
        g->loader.tick(nowMs());
        if (strcmp(g->state, g->loader.status())) setState(g->loader.status());
        return;
    }
    if (!g->loader.ok()) return;
    if (!g->begun) startHost();
    g->host.tick(nowMs());
    g->prof.tick(nowMs());
    g->sound.tick(nowMs());
    extras();
    int up = 0;
    for (int i = 0; i < MAX_LINKS; ++i) up += g->host.link(i).used && g->host.link(i).step == Step::READY;
    if (up != g_up) { g_up = up; bump(); }
    if (g->sound.changed) { g->sound.changed = false; bump(); }
    if (g->dirty) store();
}

void run() {
    for (;;) {
        if (g_plugged || g_fresh || g->begun) { MutexGuard m(g->lock); step(); }
        sched::nap(g->loader.busy() ? 1 : g->begun ? TICK_MS : IDLE_MS);
    }
}
}

// --- драйвер USB ---------------------------------------------------------

bool plug(const Adapter& a) {
    if (g_plugged) return false;
    if (!g) {
        void* m = heap::kmalloc(sizeof(State));
        if (!m) return false;
        g = new (m) State();
    }
    g_adapter = a;
    klog::f("bluetooth: адаптер %04x:%04x на %s\n", a.vid, a.pid, a.bus);
    g->in.clear(); g->out.clear();
    g_fresh = true;
    g_plugged = true;
    bump();
    return true;
}
void unplug() {
    if (!g_plugged) return;
    g_plugged = false;
    klog::f("bluetooth: адаптер отключён\n");
    bump();
}
void received(Packet kind, const u8* p, int n) {
    if (!g_plugged || n <= 0) return;
    g->in.push((u8)kind, p, n);
    if (g_thread >= 0) sched::wake(g_thread);                                         // мышь не должна ждать конца сна
}
bool loading() { return g && g->loader.busy(); }
bool waiting() {
    if (!g_plugged) return false;
    // Поток заводим отсюда, а не из plug: адаптер находится при загрузке, раньше планировщика.
    if (g_thread < 0) {
        g_thread = sched::create(run, 64 * 1024);
        sched::setName(g_thread, "Bluetooth");
        sched::setAnyCpu(g_thread);
    }
    return g->out.used;
}
int take(Packet& kind, u8* out, int cap) { u8 k = 0; const int n = g_plugged ? g->out.pop(k, out, cap) : 0; kind = (Packet)k; return n; }

// --- настройки и команды -------------------------------------------------

u32 version() { return g_version; }
bool present() { return g_plugged; }
bool connected() {
    return g_plugged && g_up;
}
bool usable() { return g_plugged && g->on; }

void view(View& v) {
    v = View();
    v.present = g_plugged;
    if (!g) return;
    MutexGuard m(g->lock);
    v.on = g->on;
    if (!v.present) return;
    copyText(v.state, g->state, sizeof(v.state));
    if (!g->begun) return;
    const Host& h = g->host;
    v.ready = h.ready(); v.searching = h.searching();
    copyText(v.error, h.lastError(), sizeof(v.error));
    v.ask = h.question();
    auto add = [&](const Addr& a, const char* name, What w, bool known) {
        if (v.n >= MAX_ITEMS) return;
        Item& x = v.item[v.n++];
        x.a = a; x.what = w; x.known = known; x.step = h.step(a);
        x.input = w == What::KEYBOARD || w == What::MOUSE || w == What::GAMEPAD;
        copyText(x.name, name, NAME);
        for (int i = 0; i < MAX_LINKS && known; ++i) {
            const Link& l = h.link(i);
            if (!l.used || l.bond < 0 || !same(h.bond(l.bond).a, a)) continue;
            const Bond& b = h.bond(l.bond);
            x.net = b.net; x.sms = b.sms; x.mine = g->user != NOBODY && b.owner == g->user;
            if (const sdp::Services* s = g->prof.services(i)) { x.canNet = s->net; x.canSms = s->boxes > 0; }
            if (Bnep* n = g->prof.net(i)) x.netUp = n->state() == Bnep::State::UP;
            if (Messages* m = g->prof.sms(i)) x.box = m->state();
        }
        if (v.ask.kind != Ask::NONE && same(a, v.ask.a)) copyText(v.askName, name, NAME);
    };
    for (int i = 0; i < MAX_BONDS; ++i) if (h.bond(i).used) add(h.bond(i).a, h.bond(i).name, h.bond(i).what(), true);
    const int known = v.n;
    for (int i = 0; i < h.foundCount(); ++i) {
        const Found& f = h.found(i);
        bool old = false;
        for (int k = 0; k < known; ++k) old |= same(v.item[k].a, f.a);
        if (old) continue;
        add(f.a, f.name, f.what(), false);
        if (v.n) { v.item[v.n - 1].rssi = f.rssi; v.item[v.n - 1].input |= f.hid; }
    }
}

namespace { template <typename F> void with(F f, bool change = true) { if (!g || !g_plugged) return; MutexGuard m(g->lock); if (g->begun) f(g->host); if (change) bump(); } }
void setOn(bool on) {
    if (!g) return;
    MutexGuard m(g->lock);
    if (g->on == on) return;
    g->on = on;
    store();
    if (on && g_plugged) g_fresh = true;
    bump();
}
void search(bool on) { with([&](Host& h) { h.search(on); }); }
void connect(const Addr& a) { with([&](Host& h) { h.connect(a); }); }
void disconnect(const Addr& a) { with([&](Host& h) { h.disconnect(a); }); }
void forget(const Addr& a) { with([&](Host& h) { h.forget(a); }); }
void answer(bool yes, u32 digits) { with([&](Host& h) { h.answer(yes, digits); }); }

void media(Media& m) {
    m = Media();
    with([&](Host& h) {
        const Music* s = g->sound.active();
        if (!s) return;
        m.up = true; m.receive = s->role() == Music::Role::RECEIVE; m.controls = m.receive && s->controls();
        m.playing = m.receive ? s->playing() : g->sound.sounding();
        copyText(m.name, h.link(s->link()).name, NAME);
        copyText(m.title, s->track().title, sizeof(m.title)); copyText(m.artist, s->track().artist, sizeof(m.artist));
    }, false);
}
bool press(u8 key) { bool ok = false; with([&](Host&) { if (Music* s = g->sound.active()) ok = s->role() == Music::Role::RECEIVE && s->press(key); }, false); return ok; }
void setOurs(const char* title, bool playing) { with([&](Host&) { g->sound.setOurs(title, playing); }, false); }

// Имя вошедшего храним отпечатком: в файле знакомых устройств людям делать нечего.
void setUser(const char* login) {
    if (!g) return;
    u32 h = 2166136261u;
    for (const char* c = login; *c; ++c) h = (h ^ (u8)*c) * 16777619u;
    if (!login[0] || h == NOBODY) h = NOBODY;
    if (h == g->user) return;
    MutexGuard m(g->lock);
    g->user = h; g->host.setOwner(h);
    bump();
}
namespace {
int linkOf(Host& h, const Addr& a) { for (int i = 0; i < MAX_LINKS; ++i) { const Link& l = h.link(i); if (l.used && l.bond >= 0 && same(h.bond(l.bond).a, a)) return i; } return -1; }
Messages* myBox(Host& h, int* link = nullptr) {
    for (int i = 0; i < MAX_LINKS; ++i) {
        const Link& l = h.link(i);
        if (!l.used || l.bond < 0 || g->user == NOBODY || h.bond(l.bond).owner != g->user || !h.bond(l.bond).sms) continue;
        if (Messages* m = g->prof.sms(i)) { if (link) *link = i; return m; }
    }
    return nullptr;
}
}
void setNet(const Addr& a, bool on) {
    with([&](Host& h) {
        const int i = linkOf(h, a);
        if (i < 0) return;
        h.setBondNet(h.link(i).bond, on); g->asked[i] &= ~1;
        if (Bnep* n = g->prof.net(i); n && !on) n->stop();
    });
}
void setSms(const Addr& a, bool on) {
    with([&](Host& h) {
        const int i = linkOf(h, a);
        if (i < 0 || g->user == NOBODY || h.bond(h.link(i).bond).owner != g->user) return;
        h.setBondSms(h.link(i).bond, on);
        if (on) g->asked[i] &= ~2;
    });
}
void inbox(Inbox& b) {
    b.any = b.sending = false; b.state = Messages::State::OFF; b.name[0] = 0; b.n = b.sent = 0; b.version = b.fresh = 0;   // целиком слишком велик для стека
    with([&](Host& h) {
        int i = -1;
        Messages* m = myBox(h, &i);
        if (!m) return;
        b.any = true; b.state = m->state(); b.n = m->count(); b.sent = m->sent(); b.sending = b.sent == 1; b.version = m->version(); b.fresh = m->fresh();
        copyText(b.name, h.link(i).name, NAME);
        for (int k = 0; k < b.n; ++k) b.sms[k] = m->sms(k);
    }, false);
}
void openSms(const char* handle) { with([&](Host& h) { if (Messages* m = myBox(h)) m->open(handle); }, false); }
bool sendSms(const char* number, const char* text) { bool ok = false; with([&](Host& h) { if (Messages* m = myBox(h)) ok = m->send(number, text); }); return ok; }

const char* whatName(What w) {
    switch (w) {
        case What::KEYBOARD: return "Клавиатура";
        case What::MOUSE: return "Мышь";
        case What::GAMEPAD: return "Геймпад";
        case What::AUDIO: return "Звук";
        case What::PHONE: return "Телефон";
        case What::COMPUTER: return "Компьютер";
        default: return "Устройство";
    }
}
const char* whatIcon(What w) {
    switch (w) {
        case What::KEYBOARD: return "keyboard";
        case What::MOUSE: return "mouse";
        case What::GAMEPAD: return "gamepad-2";
        case What::AUDIO: return "headphones";
        case What::PHONE: return "smartphone";
        case What::COMPUTER: return "monitor";
        default: return "bluetooth";
    }
}
const char* stepName(Step s, bool known) {
    switch (s) {
        case Step::CONNECTING: return "соединяюсь";
        case Step::SECURING: return "проверяю ключи";
        case Step::ASKING: return "ждёт ответа";
        case Step::OPENING: return "открываю каналы";
        case Step::READY: return "подключено";
        default: return known ? "не на связи" : "";
    }
}
}

// ЫвакОС - Wi-Fi со стороны системы (см. wifi.hpp).
#include "wifi.hpp"
#include "wpa.hpp"
#include "../fs/ramfs.hpp"
#include "../cpu/pit.hpp"
#include "../lib/lock.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::net::wifi {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }

constexpr int MAX_AP = 48, MAX_SAVED = 32;

Lock g_lk;
Driver g_drv;
bool g_haveDrv = false;
bool g_demo = false;
bool g_radio = true;
int g_state = ST_NONE;
Ap g_aps[MAX_AP];
int g_nap = 0;
volatile u64 g_ver = 1;
char g_err[128] = {};
char g_cur[33] = {};
char g_pend[64] = {};
int g_rssi = -100;
u64 g_demoAt = 0;
int g_demoNext = ST_NONE;
bool g_byHand = false;                 // человек отключился сам: не лезть обратно

struct Saved { char ssid[33]; char pass[64]; };
Saved g_saved[MAX_SAVED];
int g_nsaved = -1;

void bump() { g_ver = g_ver + 1; }

void loadSaved() {
    if (g_nsaved >= 0) return;
    g_nsaved = 0;
    fs::Node* f = fs::resolve("/etc/wifi.conf", nullptr);
    if (!f || f->isDir || !f->data) return;
    f->mode = 0600; f->uid = f->gid = 0;                 // от прошлых версий файл лежит открытым
    const char* d = f->data;
    u64 n = f->size;
    for (u64 i = 0; i < n && g_nsaved < MAX_SAVED;) {
        u64 s = i; while (i < n && d[i] != '\n') ++i;
        u64 e = i; ++i;
        u64 t = s; while (t < e && d[t] != '\t') ++t;
        if (t == s || t >= e) continue;
        Saved& sv = g_saved[g_nsaved++];
        int a = (int)(t - s < 32 ? t - s : 32), b = (int)(e - t - 1 < 63 ? e - t - 1 : 63);
        memcpy(sv.ssid, d + s, (usize)a); sv.ssid[a] = 0;
        memcpy(sv.pass, d + t + 1, (usize)b); sv.pass[b] = 0;
    }
}

void storeSaved() {
    char buf[MAX_SAVED * 100];
    int k = 0;
    for (int i = 0; i < g_nsaved; ++i) {
        for (const char* p = g_saved[i].ssid; *p; ++p) buf[k++] = *p;
        buf[k++] = '\t';
        for (const char* p = g_saved[i].pass; *p; ++p) buf[k++] = *p;
        buf[k++] = '\n';
    }
    fs::mkdirs("/etc");
    if (fs::Node* f = fs::writePath("/etc/wifi.conf", buf, (u64)k)) { f->mode = 0600; f->uid = f->gid = 0; }
}

Saved* findSaved(const char* ssid) {
    loadSaved();
    for (int i = 0; i < g_nsaved; ++i) if (!strcmp(g_saved[i].ssid, ssid)) return &g_saved[i];
    return nullptr;
}

void remember(const char* ssid, const char* pass) {
    for (const char* c = ssid; *c; ++c) if ((u8)*c < 32) return;      // такое имя сломало бы файл
    Saved* s = findSaved(ssid);
    if (!s) {
        if (g_nsaved >= MAX_SAVED) { for (int i = 1; i < g_nsaved; ++i) g_saved[i - 1] = g_saved[i]; --g_nsaved; }
        s = &g_saved[g_nsaved++];
        scopy(s->ssid, ssid, sizeof(s->ssid));
    }
    scopy(s->pass, pass ? pass : "", sizeof(s->pass));
    storeSaved();
}

void demoTick() {
    if (!g_demo || !g_demoAt || nowMs() < g_demoAt) return;
    g_demoAt = 0;
    if (g_demoNext == ST_IDLE) {
        static const struct { const char* s; int ch, rssi; bool sec; } NETS[] = {
            { "Дом-5G", 36, -48, true }, { "Ывак Inc.", 6, -55, true }, { "Кафе \"Ромашка\"", 11, -67, false },
            { "TP-Link_3F2A", 1, -72, true }, { "Соседи", 6, -84, true }, { "HUAWEI-P30", 11, -60, true },
        };
        g_nap = 0;
        for (auto& n : NETS) {
            Ap& a = g_aps[g_nap++];
            a = Ap{};
            scopy(a.ssid, n.s, sizeof(a.ssid));
            a.channel = n.ch; a.rssi = n.rssi; a.secure = n.sec; a.wpa2 = n.sec;
            a.bssid[0] = 0x02; a.bssid[5] = (u8)g_nap;
        }
        g_state = ST_IDLE;
    } else if (g_demoNext == ST_CONNECTED) {
        g_state = ST_CONNECTED;
        g_rssi = -52;
        if (g_pend[0]) { remember(g_cur, g_pend); memset(g_pend, 0, sizeof(g_pend)); }
        klog::f("wifi(демо): подключено к %s\n", g_cur);
    } else if (g_demoNext == ST_FAILED) {
        g_state = ST_FAILED;
        scopy(g_err, "неверный пароль (в демо-режиме верный - 12345678)", sizeof(g_err));
        g_cur[0] = 0;
        memset(g_pend, 0, sizeof(g_pend));
    }
    bump();
}
}

bool available() { return g_haveDrv || g_demo; }
const char* cardName() { return g_haveDrv ? g_drv.name : g_demo ? "демонстрация (без карты)" : "нет"; }

int state() { Guard g(g_lk); demoTick(); return g_state; }

const char* stateText() {
    static char b[96];
    int st = state();
    switch (st) {
        case ST_NONE: scopy(b, "Wi-Fi карты нет", sizeof(b)); break;
        case ST_OFF: scopy(b, "Wi-Fi выключен", sizeof(b)); break;
        case ST_IDLE: scopy(b, "не подключено", sizeof(b)); break;
        case ST_SCANNING: scopy(b, "ищу сети…", sizeof(b)); break;
        case ST_CONNECTING: scopy(b, "подключаюсь к ", sizeof(b)); scat(b, g_cur, sizeof(b)); scat(b, "…", sizeof(b)); break;
        case ST_CONNECTED: scopy(b, "подключено к ", sizeof(b)); scat(b, g_cur, sizeof(b)); break;
        case ST_FAILED: scopy(b, "не подключилось", sizeof(b)); break;
    }
    return b;
}

const char* lastError() { return g_err; }
bool radioOn() { return g_radio; }

void setRadio(bool on) {
    if (g_haveDrv && g_drv.setRadio) g_drv.setRadio(on);
    Guard g(g_lk);
    g_radio = on;
    if (!on) { g_state = ST_OFF; g_nap = 0; g_cur[0] = 0; }
    else if (g_state == ST_OFF) g_state = ST_IDLE;
    bump();
}

void scan() {
    if (!g_radio) return;
    if (g_haveDrv && g_drv.scan) {
        bool ok = g_drv.scan();
        Guard g(g_lk);
        if (ok) { if (g_state != ST_CONNECTED) g_state = ST_SCANNING; }
        else scopy(g_err, "драйвер пока не умеет искать сети", sizeof(g_err));
        bump();
        return;
    }
    Guard g(g_lk);
    if (g_demo) { if (g_state != ST_CONNECTED) g_state = ST_SCANNING; g_demoAt = nowMs() + 1200; g_demoNext = ST_IDLE; }
    bump();
}

int apCount() { Guard g(g_lk); demoTick(); return g_nap; }

bool apAt(int i, Ap& out) {
    Guard g(g_lk);

    bool used[MAX_AP] = {};
    for (int k = 0; k <= i; ++k) {
        int best = -1;
        for (int j = 0; j < g_nap; ++j) if (!used[j] && (best < 0 || g_aps[j].rssi > g_aps[best].rssi)) best = j;
        if (best < 0) return false;
        used[best] = true;
        if (k == i) { out = g_aps[best]; return true; }
    }
    return false;
}

u64 version() { Guard g(g_lk); demoTick(); return g_ver; }

bool known(const char* ssid) { Guard g(g_lk); return findSaved(ssid) != nullptr; }

bool connect(const char* ssid, const char* pass) {
    Ap ap;
    bool found = false;
    g_byHand = false;
    {
        Guard g(g_lk);
        for (int i = 0; i < g_nap; ++i) if (!strcmp(g_aps[i].ssid, ssid)) { ap = g_aps[i]; found = true; break; }
        if (!pass) { Saved* s = findSaved(ssid); pass = s ? s->pass : nullptr; }
    }
    g_err[0] = 0;
    if (!found) { scopy(g_err, "сеть не видна - найдите заново", sizeof(g_err)); bump(); return false; }
    if (ap.secure && !ap.wpa2) { scopy(g_err, "эта сеть с WPA1/WEP - не поддерживается", sizeof(g_err)); bump(); return false; }
    if (ap.secure && (!pass || strlen(pass) < 8)) { scopy(g_err, "пароль Wi-Fi - от 8 символов", sizeof(g_err)); bump(); return false; }
    u8 pmk[32] = {};
    if (ap.secure) wpa::pmk(pass, reinterpret_cast<const u8*>(ap.ssid), (int)strlen(ap.ssid), pmk);
    char passCopy[64]; scopy(passCopy, pass ? pass : "", sizeof(passCopy));
    pass = passCopy;
    if (g_haveDrv && g_drv.connect) {
        { Guard g(g_lk); scopy(g_cur, ap.ssid, sizeof(g_cur)); scopy(g_pend, ap.secure ? pass : "", sizeof(g_pend)); g_state = ST_CONNECTING; bump(); }
        bool ok = g_drv.connect(ap, pmk);
        memset(pmk, 0, sizeof(pmk));
        Guard g(g_lk);
        if (!ok) { scopy(g_err, "драйвер пока не умеет подключаться", sizeof(g_err)); g_state = ST_FAILED; g_cur[0] = 0; memset(g_pend, 0, sizeof(g_pend)); bump(); return false; }
        bump();
        return true;
    }
    Guard g(g_lk);
    scopy(g_cur, ap.ssid, sizeof(g_cur));
    if (g_demo) {
        g_state = ST_CONNECTING;
        bool ok = !ap.secure || !strcmp(pass, "12345678");
        g_demoAt = nowMs() + 2000; g_demoNext = ok ? ST_CONNECTED : ST_FAILED;
        scopy(g_pend, ap.secure ? pass : "", sizeof(g_pend));
    } else { scopy(g_err, "Wi-Fi карты нет", sizeof(g_err)); bump(); return false; }
    memset(pmk, 0, sizeof(pmk));
    memset(passCopy, 0, sizeof(passCopy));
    bump();
    return true;
}

void disconnect() {
    g_byHand = true;
    if (g_haveDrv && g_drv.disconnect) g_drv.disconnect();
    Guard g(g_lk);
    g_cur[0] = 0;
    g_state = g_radio ? ST_IDLE : ST_OFF;
    bump();
}

void forget(const char* ssid) {
    Guard g(g_lk);
    loadSaved();
    for (int i = 0; i < g_nsaved; ++i) if (!strcmp(g_saved[i].ssid, ssid)) {
        for (int k = i + 1; k < g_nsaved; ++k) g_saved[k - 1] = g_saved[k];
        --g_nsaved;
        storeSaved();
        break;
    }
    bump();
}

void save(const char* ssid, const char* pass) { Guard g(g_lk); remember(ssid, pass); bump(); }

namespace {
// Сеть с сохранённым паролем должна его просить: одноимённая открытая точка - подделка.
bool pickSaved(char ssid[33]) {
    int best = -1;
    for (int i = 0; i < g_nap; ++i) {
        const Saved* s = findSaved(g_aps[i].ssid);
        if (s && g_aps[i].secure == (s->pass[0] != 0) && (best < 0 || g_aps[i].rssi > g_aps[best].rssi)) best = i;
    }
    if (best < 0) return false;
    scopy(ssid, g_aps[best].ssid, 33);
    return true;
}
}

void autoTick() {
    constexpr u64 LOOK_MS = 1000, SOON_MS = 30000, LATER_MS = 300000;
    constexpr int SOON_TRIES = 5;
    static u64 look = 0, next = 0;
    static int tries = 0;
    static bool scanned = false;
    u64 t = nowMs();
    if (t < look) return;
    look = t + LOOK_MS;
    if (!available() || !g_radio || g_byHand || !savedCount()) return;
    int st = state();
    if (st == ST_CONNECTED) { tries = 0; scanned = false; next = 0; return; }
    if ((st != ST_IDLE && st != ST_FAILED) || t < next) return;
    if (!scanned) { scanned = true; scan(); return; }
    scanned = false;
    next = t + (++tries < SOON_TRIES ? SOON_MS : LATER_MS);
    char ssid[33];
    { Guard g(g_lk); if (!pickSaved(ssid)) return; }
    connect(ssid, nullptr);
}

int savedCount() { Guard g(g_lk); loadSaved(); return g_nsaved; }

bool savedAt(int i, char ssid[33]) {
    Guard g(g_lk);
    loadSaved();
    if (i < 0 || i >= g_nsaved) return false;
    scopy(ssid, g_saved[i].ssid, 33);
    return true;
}

const char* connectedSsid() { return state() == ST_CONNECTED ? g_cur : ""; }

int signalBars() {
    if (state() != ST_CONNECTED) return 0;
    return g_rssi > -55 ? 4 : g_rssi > -65 ? 3 : g_rssi > -75 ? 2 : 1;
}

void registerDriver(const Driver& d) {
    Guard g(g_lk);
    g_drv = d; g_haveDrv = true;
    g_state = g_radio ? ST_IDLE : ST_OFF;
    bump();
}

void unregisterDriver(const char* name) {
    Guard g(g_lk);
    if (!g_haveDrv || strcmp(g_drv.name, name)) return;
    g_haveDrv = false; g_drv = Driver{}; g_state = ST_NONE; g_nap = 0;
    g_cur[0] = 0; memset(g_pend, 0, sizeof(g_pend)); bump();
}

void reportScanStart() { Guard g(g_lk); if (g_state != ST_CONNECTED && g_state != ST_CONNECTING) g_state = ST_SCANNING; g_nap = 0; bump(); }

void reportAp(const Ap& ap) {
    Guard g(g_lk);
    for (int i = 0; i < g_nap; ++i) if (!memcmp(g_aps[i].bssid, ap.bssid, 6)) { g_aps[i] = ap; bump(); return; }

    for (int i = 0; i < g_nap; ++i) if (ap.ssid[0] && !strcmp(g_aps[i].ssid, ap.ssid)) { if (ap.rssi > g_aps[i].rssi) g_aps[i] = ap; bump(); return; }
    if (g_nap < MAX_AP) g_aps[g_nap++] = ap;
    bump();
}

void reportScanDone() { Guard g(g_lk); if (g_state == ST_SCANNING) g_state = ST_IDLE; bump(); }

void reportState(int st, const char* err) {
    Guard g(g_lk);
    g_state = st;
    if (err) scopy(g_err, err, sizeof(g_err));
    if (st == ST_CONNECTED && g_pend[0]) remember(g_cur, g_pend);
    if (st != ST_CONNECTING) memset(g_pend, 0, sizeof(g_pend));
    if (st != ST_CONNECTED && st != ST_CONNECTING) g_cur[0] = 0;
    bump();
}

void reportSignal(int rssi) { g_rssi = rssi; bump(); }

void demo(bool on) {
    Guard g(g_lk);
    g_demo = on;
    if (on && !g_haveDrv) { g_state = ST_IDLE; g_nap = 0; }
    if (!on && !g_haveDrv) { g_state = ST_NONE; g_nap = 0; g_cur[0] = 0; }
    bump();
}
}

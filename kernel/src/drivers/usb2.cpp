// ЫвакОС - устройства на EHCI и UHCI: опознание, флешки (Bulk-Only + SCSI),
// клавиатуры и мыши (HID boot). Контроллеры прячутся за HcOps (usb2_hc.hpp).
#include "usb2.hpp"
#include "usb2_hc.hpp"
#include "hidinput_kernel.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"
#include "pci.hpp"
#include "btusb.hpp"
#include "../net/bt/ath3k.hpp"
#include "../net/bt/service.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::usb2 {
namespace {

constexpr int MAX_HC = 12, MAX_DEV = 24, MAX_HID = MAX_INTR - 2;
constexpr int PORTS = 16;
constexpr int KIND_KBD = 1, KIND_MOUSE = 2;

Hc g_hc[MAX_HC];
int g_nhc = 0;
bool g_inited = false;
u8 g_nextAddr[MAX_HC];
bool g_seen[MAX_HC][PORTS];        // порт уже обходили хоть раз

constexpr int HIDS = 3;            // интерфейсов ввода у одного устройства
struct Dev {
    bool used = false;
    int hc = 0, port = 0;
    int parent = -1;               // за каким хабом (номер в g_dev), -1 - прямо в порту
    int hub = 0;                   // сам хаб: сколько портов
    u32 seen = 0;                  // порты хаба, которые уже обходили
    bool multiTt = false;
    u8 depth = 0, ttAddr = 0, ttPort = 0;
    char path[24] = {};            // "0 порт 1.3"
    u8 speed = 0;
    u16 vid = 0, pid = 0;
    Pipe ep0;
    int disk = -1;
    int hid[HIDS] = {-1, -1, -1};
    char line[200] = {};
};
Dev g_dev[MAX_DEV];

struct Disk {
    bool present = false;
    int dev = -1;
    u8 iface = 0, lun = 0;
    Pipe in, out;
    u32 blocks = 0, tag = 0, gen = 0;
    char vendor[9] = {}, product[17] = {};
};
Disk g_disk[MAX_DISKS];
u32 g_gen = 1;

struct Hid {
    bool used = false;
    int dev = -1, kind = 0;
    u16 len = 8;
    u8 ep = 0;
    hidinput::Map in;
    bool byMap = false;
    u8 prev[8] = {}, media[keyboard::USB_MEDIA] = {};
};
Hid g_hid[MAX_HID];

// --- мелочи ---

void scat(char* d, int cap, const char* s) {
    int n = (int)strlen(d);
    while (*s && n < cap - 1) d[n++] = *s++;
    d[n] = 0;
}
void shex(char* d, int cap, u32 v, int digits) {
    char t[9]; const char* h = "0123456789abcdef";
    for (int i = 0; i < digits; ++i) t[i] = h[(v >> ((digits - 1 - i) * 4)) & 15];
    t[digits] = 0;
    scat(d, cap, t);
}
void snum(char* d, int cap, u64 v) {
    char t[21]; int i = 20; t[i] = 0;
    do { t[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    scat(d, cap, t + i);
}
u32 be32(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
u32 le32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
void putLe32(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
void putBe32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

const char* speedName(u8 s) { return s == SPEED_HIGH ? "480" : s == SPEED_FULL ? "12" : "1,5"; }

// Строка сводки об устройстве: и в журнал, и в usb.
void note(Dev& d, const char* what) {
    d.line[0] = 0;
    scat(d.line, sizeof(d.line), g_hc[d.hc].ops->kind);
    scat(d.line, sizeof(d.line), " ");
    scat(d.line, sizeof(d.line), d.path);
    scat(d.line, sizeof(d.line), ", ");
    scat(d.line, sizeof(d.line), speedName(d.speed));
    scat(d.line, sizeof(d.line), " Мбит/с");
    if (d.vid || d.pid) {
        scat(d.line, sizeof(d.line), ", ");
        shex(d.line, sizeof(d.line), d.vid, 4); scat(d.line, sizeof(d.line), ":"); shex(d.line, sizeof(d.line), d.pid, 4);
    }
    scat(d.line, sizeof(d.line), ": ");
    scat(d.line, sizeof(d.line), what);
    klog::f("usb2: %s\n", d.line);
}

// --- запросы ---

void clearTt(const Dev& d, const Pipe& p, bool control);
void detach(Dev& d);
void attach(int hci, int port, int speed, int parent);
void pollHid();
volatile bool g_threadRuns = false;

Pipe pipeOf(const Dev& d, u8 ep, bool in, u16 mps) {
    Pipe p;
    p.addr = d.ep0.addr; p.ep = ep; p.speed = d.speed; p.in = in; p.mps = mps;
    p.ttAddr = d.ttAddr; p.ttPort = d.ttPort;
    return p;
}

int ctrlNL(Dev& d, u8 rt, u8 req, u16 val, u16 idx, u16 len, void* data) {
    Hc& h = g_hc[d.hc];
    Setup s{rt, req, val, idx, len};
    const int r = h.ops->control(h.ctx, d.ep0, s, data);
    if (r == X_ERR || r == X_TIMEOUT) clearTt(d, d.ep0, true);
    return r;
}
int ctrl(Dev& d, u8 rt, u8 req, u16 val, u16 idx, u16 len, void* data) {
    MutexGuard g(g_hc[d.hc].lock);
    return ctrlNL(d, rt, req, val, idx, len, data);
}

void clearHalt(Dev& d, Pipe& p) {
    ctrlNL(d, 0x02, 1, 0, (u16)(p.ep | (p.in ? 0x80 : 0)), 0, nullptr);
    p.toggle = 0;
    g_hc[d.hc].ops->pipeClose(g_hc[d.hc].ctx, p);
}

u8 newAddr(int hc) {
    for (int t = 0; t < 127; ++t) {
        u8 a = (u8)(g_nextAddr[hc] % 127 + 1);
        g_nextAddr[hc] = a;
        bool busy = false;
        for (auto& d : g_dev) busy = busy || (d.used && d.hc == hc && d.ep0.addr == a);
        if (!busy) return a;
    }
    return 0;
}

// --- накопитель: Bulk-Only Transport ---

void resetRecovery(Disk& k) {
    Dev& d = g_dev[k.dev];
    clearTt(d, k.in, false);
    clearTt(d, k.out, false);
    ctrlNL(d, 0x21, 0xFF, 0, k.iface, 0, nullptr);
    clearHalt(d, k.in);
    clearHalt(d, k.out);
}

// Одна команда SCSI. Байт данных или <0. Замок контроллера держит вызывающий.
int bot(Disk& k, const u8* cb, int cbLen, bool in, void* data, u32 len) {
    Dev& d = g_dev[k.dev];
    Hc& h = g_hc[d.hc];
    u8 cbw[31] = {};
    putLe32(cbw, 0x43425355);
    putLe32(cbw + 4, ++k.tag);
    putLe32(cbw + 8, len);
    cbw[12] = in ? 0x80 : 0;
    cbw[13] = k.lun;
    cbw[14] = (u8)cbLen;
    memcpy(cbw + 15, cb, (u32)cbLen);
    int r = h.ops->bulk(h.ctx, k.out, cbw, 31);
    if (r != 31) { resetRecovery(k); return X_ERR; }
    u32 got = 0;
    Pipe& dp = in ? k.in : k.out;
    while (got < len) {
        u32 n = len - got > h.ops->maxXfer ? h.ops->maxXfer : len - got;
        r = h.ops->bulk(h.ctx, dp, static_cast<u8*>(data) + got, n);
        if (r == X_STALL) { clearHalt(d, dp); break; }
        if (r < 0) { resetRecovery(k); return X_ERR; }
        got += (u32)r;
        if ((u32)r < n) break;
    }
    u8 csw[13] = {};
    r = h.ops->bulk(h.ctx, k.in, csw, 13);
    if (r == X_STALL) { clearHalt(d, k.in); r = h.ops->bulk(h.ctx, k.in, csw, 13); }
    if (r != 13 || le32(csw) != 0x53425355) { resetRecovery(k); return X_ERR; }
    if (csw[12] == 2) { resetRecovery(k); return X_ERR; }
    return csw[12] == 0 ? (int)got : X_STALL;
}

int scsi(Disk& k, const u8* cb, int cbLen, bool in, void* data, u32 len) {
    MutexGuard g(g_hc[g_dev[k.dev].hc].lock);
    return bot(k, cb, cbLen, in, data, len);
}

void trimCopy(char* dst, const u8* src, int n) {
    int k = 0;
    for (int i = 0; i < n; ++i) dst[k++] = (src[i] >= 0x20 && src[i] < 0x7F) ? (char)src[i] : ' ';
    while (k && dst[k - 1] == ' ') --k;
    dst[k] = 0;
}

bool mscStart(Disk& k) {
    u8 buf[36] = {};
    u8 inq[6] = {0x12, 0, 0, 0, 36, 0};
    if (scsi(k, inq, 6, true, buf, 36) < 0) return false;
    trimCopy(k.vendor, buf + 8, 8);
    trimCopy(k.product, buf + 16, 16);
    // Флешка после включения отвечает "не готова" ещё несколько сотен миллисекунд.
    u8 tur[6] = {};
    u8 sense[18];
    u8 rs[6] = {0x03, 0, 0, 0, 18, 0};
    bool ready = false;
    for (int t = 0; t < 30 && !ready; ++t) {
        ready = scsi(k, tur, 6, false, nullptr, 0) == 0;
        if (!ready) { scsi(k, rs, 6, true, sense, 18); sleepMs(100); }
    }
    u8 cap[8] = {};
    u8 rc[10] = {0x25};
    for (int t = 0; t < 5; ++t) {
        if (scsi(k, rc, 10, true, cap, 8) == 8) break;
        scsi(k, rs, 6, true, sense, 18);
        sleepMs(100);
    }
    u32 last = be32(cap), bs = be32(cap + 4);
    if (!last || bs != 512) {
        klog::f("usb2: накопитель %s %s: ёмкость не прочитана (последний %u, блок %u)\n",
                k.vendor, k.product, last, bs);
        return false;
    }
    k.blocks = last + 1;
    return true;
}

DiskStats g_stats;

bool rw(int i, u32 lba, void* buf, u32 count, bool write) {
    if (i < 0 || i >= MAX_DISKS || !g_disk[i].present) return false;
    Disk& k = g_disk[i];
    u32 per = g_hc[g_dev[k.dev].hc].ops->maxXfer / 512 * 2;   // за команду: две передачи
    u8* p = static_cast<u8*>(buf);
    while (count) {
        u32 n = count > per ? per : count;
        u8 cb[10] = {(u8)(write ? 0x2A : 0x28), 0};
        putBe32(cb + 2, lba);
        cb[7] = (u8)(n >> 8); cb[8] = (u8)n;
        int r = -1;
        for (int t = 0; t < 3 && r != (int)(n * 512); ++t) {
            if (!k.present) return false;
            u64 from = nowMs();
            r = scsi(k, cb, 10, !write, p, n * 512);
            u32 took = (u32)(nowMs() - from);
            ++g_stats.requests; g_stats.totalMs += took;
            if (took > g_stats.maxMs) g_stats.maxMs = took;
            if (t) ++g_stats.retries;
        }
        if (r != (int)(n * 512)) { ++g_stats.failed; return false; }
        lba += n; count -= n; p += n * 512;
    }
    return true;
}

// --- опознание ---

struct IfaceInfo { u8 num, cls, sub, proto; u8 epIn, epOut, epInt; u16 mpsIn, mpsOut, mpsInt; u16 repLen; };

int parseConfig(const u8* c, int total, IfaceInfo* out, int max) {
    int n = 0, cur = -1;
    for (int off = 0; off + 2 <= total;) {
        int len = c[off], type = c[off + 1];
        if (len < 2 || off + len > total) break;
        if (type == 4 && len >= 9 && n < max) {
            cur = n++;
            out[cur] = IfaceInfo{c[off + 2], c[off + 5], c[off + 6], c[off + 7], 0, 0, 0, 0, 0, 0, 0};
        } else if (type == 0x21 && len >= 9 && cur >= 0) {
            out[cur].repLen = (u16)(c[off + 7] | (c[off + 8] << 8));
        } else if (type == 5 && len >= 7 && cur >= 0) {
            u8 a = c[off + 2], attr = c[off + 3] & 3;
            u16 mps = (u16)((c[off + 4] | (c[off + 5] << 8)) & 0x7FF);
            IfaceInfo& f = out[cur];
            if (attr == 2 && (a & 0x80) && !f.epIn) { f.epIn = a & 0xF; f.mpsIn = mps; }
            else if (attr == 2 && !(a & 0x80) && !f.epOut) { f.epOut = a & 0xF; f.mpsOut = mps; }
            else if (attr == 3 && (a & 0x80) && !f.epInt) { f.epInt = a & 0xF; f.mpsInt = mps; }
        }
        off += len;
    }
    return n;
}

void startDisk(Dev& d, const IfaceInfo& f) {
    int slot = -1;
    for (int i = 0; i < MAX_DISKS; ++i) if (!g_disk[i].present && g_disk[i].dev < 0) { slot = i; break; }
    if (slot < 0) { note(d, "накопитель, но мест для дисков нет"); return; }
    Disk& k = g_disk[slot];
    k = Disk{};
    k.dev = (int)(&d - g_dev);
    k.iface = f.num;
    k.in = pipeOf(d, f.epIn, true, f.mpsIn);
    k.out = pipeOf(d, f.epOut, false, f.mpsOut);
    d.disk = slot;
    if (!mscStart(k)) { note(d, "накопитель не отвечает"); k.dev = -1; d.disk = -1; return; }
    k.gen = ++g_gen;
    k.present = true;
    char t[96] = "накопитель ";
    scat(t, sizeof(t), k.vendor); scat(t, sizeof(t), " "); scat(t, sizeof(t), k.product);
    scat(t, sizeof(t), ", "); snum(t, sizeof(t), (u64)k.blocks / 2048); scat(t, sizeof(t), " МБ");
    note(d, t);
}

void startHid(Dev& d, const IfaceInfo& f, int which) {
    int slot = -1;
    for (int i = 0; i < MAX_HID; ++i) if (!g_hid[i].used) { slot = i; break; }
    if (slot < 0) return;
    // Описание отчётов нужно тем, кто шлёт в одном интерфейсе разное: беспроводным приёмникам.
    // Остальным хватает протокола загрузки: клавиатура 8 байт, мышь - кнопки, x, y и колесо.
    static u8 desc[2048];
    hidinput::Map in;
    if (f.repLen && f.repLen <= sizeof(desc) && ctrl(d, 0x81, 6, 0x2200, f.num, f.repLen, desc) == f.repLen) hidinput::parse(desc, f.repLen, in);
    bool boot = f.sub == 1 && (f.proto == 1 || f.proto == 2);
    bool byMap = boot ? (in.ids || in.needsReports()) && (f.proto == 1 ? in.keys : in.mouse.mouseLayout) : in.keys || in.media || in.mouse.mouseLayout;
    if (!boot && !byMap) return;                         // служебный канал
    if (f.sub == 1) ctrl(d, 0x21, 0x0B, byMap ? 1 : 0, f.num, 0, nullptr);
    ctrl(d, 0x21, 0x0A, 0, f.num, 0, nullptr);
    Hid& h = g_hid[slot];
    h.dev = (int)(&d - g_dev);
    h.kind = (boot ? f.proto == 1 : !in.mouse.mouseLayout) ? KIND_KBD : KIND_MOUSE;
    h.in = in; h.byMap = byMap;
    h.len = f.mpsInt ? f.mpsInt : 8;
    h.ep = f.epInt;
    Pipe p = pipeOf(d, f.epInt, true, h.len);
    Hc& hc = g_hc[d.hc];
    if (!hc.ops->intrOpen(hc.ctx, slot, p, h.len)) { note(d, "клавиатура или мышь: точка опроса не открылась"); d.hid[which] = -2; return; }
    h.used = true;
    d.hid[which] = slot;
}

#include "usb2_bt.inc"

// Ожидание посреди опознания: клавиатура, мышь и Bluetooth в это время не стоят.
void rest(u32 ms) {
    const u64 end = nowMs() + ms;
    do {
        if (g_threadRuns) { pollHid(); if (btRunning()) { btReceive(g_dev[g_radio.dev], BT_EVT); btReceive(g_dev[g_radio.dev], BT_IN); } }
        sleepMs(1);
    } while (nowMs() < end);
}

#include "usb2_hub.inc"

// Где стоит: номер контроллера, порт и дальше порты хабов через точку.
void placeDev(Dev& d, int parent) {
    if (parent < 0) { snum(d.path, sizeof(d.path), (u64)d.hc); scat(d.path, sizeof(d.path), " порт "); }
    else { memcpy(d.path, g_dev[parent].path, sizeof(d.path)); scat(d.path, sizeof(d.path), "."); }
    snum(d.path, sizeof(d.path), (u64)d.port + 1);
    if (parent < 0) return;
    const Dev& h = g_dev[parent];
    d.parent = parent; d.depth = (u8)(h.depth + 1);
    if (h.speed == SPEED_HIGH) { if (d.speed != SPEED_HIGH) { d.ttAddr = h.ep0.addr; d.ttPort = (u8)(d.port + 1); } }
    else { d.ttAddr = h.ttAddr; d.ttPort = h.ttPort; }
}

void attach(int hci, int port, int speed, int parent) {
    int di = -1;
    for (int i = 0; i < MAX_DEV; ++i) if (!g_dev[i].used) { di = i; break; }
    if (di < 0) return;
    Dev& d = g_dev[di];
    d = Dev{};
    d.used = true; d.hc = hci; d.port = port; d.speed = (u8)speed;
    placeDev(d, parent);
    d.ep0 = pipeOf(d, 0, false, (u16)(speed == SPEED_LOW ? 8 : 64));
    Hc& h = g_hc[hci];

    u8 desc[18] = {};
    int r = ctrl(d, 0x80, 6, 0x0100, 0, 8, desc);
    if (r < 8) { note(d, "не ответило на запрос дескриптора"); h.ops->pipeClose(h.ctx, d.ep0); d.used = false; return; }
    u8 addr = newAddr(hci);
    r = ctrl(d, 0x00, 5, addr, 0, 0, nullptr);
    h.ops->pipeClose(h.ctx, d.ep0);
    if (r < 0 || !addr) { note(d, "адрес не принят"); d.used = false; return; }
    sleepMs(10);
    d.ep0.addr = addr;
    d.ep0.mps = desc[7] ? desc[7] : 8;
    if (ctrl(d, 0x80, 6, 0x0100, 0, 18, desc) < 18) { note(d, "дескриптор не прочитан"); return; }
    d.vid = (u16)(desc[8] | (desc[9] << 8));
    d.pid = (u16)(desc[10] | (desc[11] << 8));

    static u8 cfg[512];
    if (ctrl(d, 0x80, 6, 0x0200, 0, 9, cfg) < 9) { note(d, "конфигурация не прочитана"); return; }
    int total = cfg[2] | (cfg[3] << 8);
    if (total > (int)sizeof(cfg)) total = sizeof(cfg);
    if (ctrl(d, 0x80, 6, 0x0200, 0, (u16)total, cfg) < total) { note(d, "конфигурация не прочитана целиком"); return; }
    IfaceInfo ifs[8];
    int nif = parseConfig(cfg, total, ifs, 8);
    if (ctrl(d, 0x00, 9, cfg[5], 0, 0, nullptr) < 0) { note(d, "конфигурация не включилась"); return; }

    if (desc[4] == 9 || (nif && ifs[0].cls == 9)) {
        d.multiTt = desc[6] == 2;
        if (d.multiTt) ctrl(d, 0x01, 11, 1, ifs[0].num, 0, nullptr);   // у каждого порта свой переводчик
        if (d.depth >= MAX_DEPTH) note(d, "хаб, но цепочка хабов слишком длинная"); else startHub(d);
        return;
    }
    if (btusb::Desc bt; btusb::parse(cfg, total, d.vid, desc + 4, bt)) { startBt(d, bt, (u16)(desc[12] | desc[13] << 8)); return; }

    int hids = 0;
    for (int i = 0; i < nif; ++i) {
        const IfaceInfo& f = ifs[i];
        if (f.cls == 8 && f.sub == 6 && f.proto == 0x50 && f.epIn && f.epOut && d.disk < 0) { startDisk(d, f); return; }
        if (f.cls == 3 && f.epInt && hids < HIDS) { startHid(d, f, hids); if (d.hid[hids] != -1) ++hids; }
    }
    for (int s : d.hid) if (s == -2) return;             // причина уже в сводке
    if (hids) {
        bool kbd = false, mouse = false;
        for (int s : d.hid) if (s >= 0) (g_hid[s].kind == KIND_KBD ? kbd : mouse) = true;
        note(d, kbd && mouse ? "клавиатура и мышь" : kbd ? "клавиатура" : "мышь");
        return;
    }
    char t[64] = "класс ";
    shex(t, sizeof(t), nif ? ifs[0].cls : desc[4], 2);
    scat(t, sizeof(t), ": такое не поддерживается");
    note(d, t);
}

void detach(Dev& d) {
    Hc& h = g_hc[d.hc];
    if (d.hub) { d.hub = 0; detachBehind((int)(&d - g_dev), -1); }
    stopBt(d);
    bool hadMouse = false;
    for (int s : d.hid) if (s >= 0 && g_hid[s].used) {
        const u8 none[keyboard::USB_MEDIA] = {};
        keyboard::usbReset(g_hid[s].prev);
        keyboard::usbMedia(none, g_hid[s].media);
        hadMouse |= g_hid[s].kind == KIND_MOUSE;
    }
    if (hadMouse) mouse::resetUsbState();
    if (d.disk >= 0) {
        Disk& k = g_disk[d.disk];
        k.present = false;
        MutexGuard g(h.lock);
        h.ops->pipeClose(h.ctx, k.in);
        h.ops->pipeClose(h.ctx, k.out);
        k.dev = -1;
        ++g_gen;
    }
    for (int s : d.hid) if (s >= 0) { h.ops->intrClose(h.ctx, s); g_hid[s] = Hid{}; }
    {
        MutexGuard g(h.lock);
        h.ops->pipeClose(h.ctx, d.ep0);
    }
    klog::f("usb2: отключено: %s\n", d.line);
    d.used = false;
}

// Компаньон UHCI отпустил порт: вернуть его хозяину EHCI. EHCI и компаньоны сидят в
// одном слоте PCI, компаньоны по порядку функций, у каждого N_PCC портов EHCI.
void reclaimFor(int uhci, int port) {
    const Hc& u = g_hc[uhci];
    int order = 0;
    for (int i = 0; i < g_nhc; ++i)
        if (!g_hc[i].high && g_hc[i].bus == u.bus && g_hc[i].slot == u.slot && g_hc[i].func < u.func) ++order;
    for (int i = 0; i < g_nhc; ++i) {
        Hc& e = g_hc[i];
        if (!e.high || e.bus != u.bus || e.slot != u.slot || !e.ops->reclaim || e.perCompanion <= 0) continue;
        MutexGuard g(e.lock);
        e.ops->reclaim(e.ctx, order * e.perCompanion + port);
    }
}

// Обход портов: новое - опознать, ушедшее - убрать.
void scanHc(int hci) {
    Hc& h = g_hc[hci];
    int np = h.ops->ports(h.ctx);
    for (int p = 0; p < np && p < PORTS; ++p) {
        int st;
        {
            MutexGuard g(h.lock);
            st = h.ops->portStatus(h.ctx, p);
        }
        bool first = !g_seen[hci][p];
        g_seen[hci][p] = true;
        if (!(st & 2) && !(first && (st & 1))) continue;
        for (auto& d : g_dev) if (d.used && d.parent < 0 && d.hc == hci && d.port == p) detach(d);
        if (!(st & 1)) { if (!h.high && !first) reclaimFor(hci, p); continue; }
        rest(100);                    // дребезг контактов при втыкании
        int sp;
        {
            MutexGuard g(h.lock);
            sp = h.ops->portReset(h.ctx, p);
        }
        if (sp == PORT_HANDED_OFF) {
            klog::f("usb2: %s %d порт %d: низкая или полная скорость, отдаю компаньону UHCI\n",
                    h.ops->kind, hci, p + 1);
            continue;
        }
        if (sp < 0) { klog::f("usb2: %s %d порт %d: сброс не прошёл\n", h.ops->kind, hci, p + 1); continue; }
        attach(hci, p, sp, -1);
    }
}

void scanAll(bool hubs = true) {
    for (int i = 0; i < g_nhc; ++i) if (g_hc[i].high) scanHc(i);
    for (int i = 0; i < g_nhc; ++i) if (!g_hc[i].high) scanHc(i);
    if (hubs) scanHubs();
}

int diskCount() { int n = 0; for (auto& k : g_disk) n += k.present; return n; }

void pollHid() {
    for (int s = 0; s < MAX_HID; ++s) {
        Hid& h = g_hid[s];
        if (!h.used) continue;
        Hc& hc = g_hc[g_dev[h.dev].hc];
        static u8 r[INTR_BYTES];
        memset(r, 0, 16);
        int n = hc.ops->intrPoll(hc.ctx, s, r);
        if (n == X_STALL) {
            Dev& d = g_dev[h.dev];
            { MutexGuard g(hc.lock); hc.ops->intrClose(hc.ctx, s); }
            ctrl(d, 0x02, 1, 0, (u16)(0x80 | h.ep), 0, nullptr);
            Pipe p = pipeOf(d, h.ep, true, h.len);
            MutexGuard g(hc.lock);
            hc.ops->intrOpen(hc.ctx, s, p, h.len);
        }
        if (n <= 0) continue;
        if (h.byMap) hidinput::deliver(h.in, r, n, h.prev, h.media);
        else if (h.kind == KIND_KBD) {
            keyboard::usbReport(r, h.prev);
        } else if (n >= 3) {
            i32 dz = n >= 4 ? (i32)(i8)r[3] : 0;
            mouse::injectRel((i8)r[1], (i8)r[2], dz, r[0] & 1, r[0] & 2, r[0] & 4);
        }
    }
}
}

void init() {
    if (g_inited) return;
    g_inited = true;
    // Сначала компаньоны UHCI: им EHCI отдаёт порты с мышами и клавиатурами.
    g_nhc += uhciInit(g_hc + g_nhc, MAX_HC - g_nhc);
    g_nhc += ehciInit(g_hc + g_nhc, MAX_HC - g_nhc);
    if (!g_nhc) return;
    klog::f("usb2: контроллеров %d\n", g_nhc);
    for (int i = 0; i < g_nhc; ++i) if (g_hc[i].high) scanHc(i);
    sleepMs(100);                     // компаньон должен увидеть отданные порты
    for (int i = 0; i < g_nhc; ++i) if (!g_hc[i].high) scanHc(i);
    // Где есть xHCI, наружные порты у него, а за хабами EHCI остаётся мелочь: она подождёт потока.
    pci::Device x;
    if (!pci::findAll(0x0C, 0x03, 0x30, &x, 1)) scanHubs();
    klog::f("usb2: устройств опознано %d, накопителей %d\n",
            [] { int n = 0; for (auto& d : g_dev) n += d.used; return n; }(), diskCount());
}

bool rescanFor(u64 ms) {
    if (!g_nhc) return false;
    int before = diskCount();
    u64 end = nowMs() + ms;
    for (;;) {
        scanAll();
        if (diskCount() > before) return true;
        if (nowMs() >= end) return false;
        sleepMs(100);
    }
}

int controllers() { return g_nhc; }
int devices() { int n = 0; for (auto& d : g_dev) n += d.used; return n; }

// То же, что xhci::pumpInput: опрос клавиатур и мышей до запуска потока.
void pumpInput() { if (!g_threadRuns && g_nhc) pollHid(); }

[[noreturn]] void thread() {
    g_threadRuns = true;
    constexpr u64 SCAN_MS = 300;
    constexpr u64 HUB_PORT_MS = 50;
    u64 lastScan = 0, lastPort = 0;
    for (;;) {
        pollHid();
        serviceBt();
        if (nowMs() - lastScan >= SCAN_MS) { scanAll(false); lastScan = nowMs(); }
        if (nowMs() - lastPort >= HUB_PORT_MS) { scanNextPort(); lastPort = nowMs(); }
        sched::nap(btRunning() ? 1 : 4);
    }
}

bool diskAt(int i) { return i >= 0 && i < MAX_DISKS && g_disk[i].present; }
u64 diskBlocks(int i) { return diskAt(i) ? g_disk[i].blocks : 0; }
u32 diskGen(int i) { return diskAt(i) ? g_disk[i].gen : 0; }
const char* diskVendor(int i) { return diskAt(i) ? g_disk[i].vendor : ""; }
const char* diskProduct(int i) { return diskAt(i) ? g_disk[i].product : ""; }
bool diskRead(int i, u32 lba, void* buf, u32 count) { return rw(i, lba, buf, count, false); }
bool diskWrite(int i, u32 lba, const void* buf, u32 count) { return rw(i, lba, const_cast<void*>(buf), count, true); }

int summary(char* buf, int cap) {
    if (cap <= 0) return 0;
    buf[0] = 0;
    if (!g_nhc) return 0;
    scat(buf, cap, "USB 2.0 (EHCI и UHCI): контроллеров ");
    snum(buf, cap, (u64)g_nhc);
    scat(buf, cap, "\n");
    int n = 0;
    for (auto& d : g_dev) if (d.used) { scat(buf, cap, "  "); scat(buf, cap, d.line); scat(buf, cap, "\n"); ++n; }
    if (!n) scat(buf, cap, "  устройств нет\n");
    return (int)strlen(buf);
}

DiskStats diskStats() { DiskStats s = g_stats; s.lineErrors = g_softRetries; return s; }
}

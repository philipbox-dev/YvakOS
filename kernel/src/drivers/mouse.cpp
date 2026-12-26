// ЫвакОС - драйвер мыши PS/2: VMMouse, тачпады ALPS v7 и v3 Rushmore, Synaptics.

#include "mouse.hpp"
#include "ps2.hpp"
#include "../cpu/interrupts.hpp"
#include "../cpu/pic.hpp"
#include "../cpu/pit.hpp"
#include "hwinfo.hpp"
#include "../io.h"
#include "../lib/klog.hpp"

namespace yvak::mouse {
using yvak::u8;
using yvak::u32;
using yvak::i32;

namespace {
constexpr u32 VM_MAGIC = 0x564D5868;
constexpr u16 VM_PORT  = 0x5658;
constexpr u32 CMD_GETVERSION       = 10;
constexpr u32 CMD_ABSPOINTER_DATA  = 39;
constexpr u32 CMD_ABSPOINTER_STATUS= 40;
constexpr u32 CMD_ABSPOINTER_CMD   = 41;
constexpr u32 ABS_ENABLE   = 0x45414552;
constexpr u32 ABS_ABSOLUTE = 0x53424152;

inline void vmCall(u32& a, u32& b, u32& c, u32& d) {
    asm volatile("inl %%dx, %%eax" : "+a"(a), "+b"(b), "+c"(c), "+d"(d));
}

bool vmDetect() {
    u32 a = VM_MAGIC, b = ~VM_MAGIC, c = CMD_GETVERSION, d = VM_PORT;
    vmCall(a, b, c, d);
    return b == VM_MAGIC;
}

bool vmEnableAbsolute() {
    u32 a, b, c, d;

    a = VM_MAGIC; b = ABS_ENABLE; c = CMD_ABSPOINTER_CMD; d = VM_PORT; vmCall(a, b, c, d);

    a = VM_MAGIC; b = 0; c = CMD_ABSPOINTER_STATUS; d = VM_PORT; vmCall(a, b, c, d);
    if ((a & 0xFFFF0000u) != 0) return false;

    a = VM_MAGIC; b = 1; c = CMD_ABSPOINTER_DATA; d = VM_PORT; vmCall(a, b, c, d);

    a = VM_MAGIC; b = ABS_ABSOLUTE; c = CMD_ABSPOINTER_CMD; d = VM_PORT; vmCall(a, b, c, d);
    return true;
}

bool g_abs = false;
Prefs g_prefs;

volatile bool g_updated = false;
u8 g_packet[4];
u8 g_phase = 0;
bool g_wheel = false;
Info g_info;

volatile i32 g_absX = 0, g_absY = 0;
volatile bool g_left = false, g_right = false, g_middle = false;
volatile u8 g_usbButtons = 0;

struct Ev { i32 dx, dy, x, y, dz; u8 btn; bool motion; };
constexpr int QN = 256;
Ev g_q[QN];
volatile int g_qh = 0, g_qn = 0;
u8 g_lastBtn = 0;

u8 btnBits() { return (u8)((g_left ? 1 : 0) | (g_right ? 2 : 0) | (g_middle ? 4 : 0)); }

void push(i32 dx, i32 dy, i32 dz) {
    u8 b = btnBits();
    bool motion = b == g_lastBtn;
    g_lastBtn = b;
    if (g_qn > 0) {
        Ev& l = g_q[(g_qh + g_qn - 1) % QN];
        if ((motion && l.motion && g_qn >= QN - 16) || g_qn == QN) {
            l.dx += dx; l.dy += dy; l.dz += dz; l.x = g_absX; l.y = g_absY;
            if (!motion) { l.btn = b; l.motion = false; }
            g_updated = true;
            return;
        }
    }
    Ev& e = g_q[(g_qh + g_qn) % QN];
    e.dx = dx; e.dy = dy; e.dz = dz; e.x = g_absX; e.y = g_absY; e.btn = b; e.motion = motion;
    g_qn = g_qn + 1;
    g_updated = true;
}

bool pop(Ev& out) {
    interrupts::disable();
    bool ok = g_qn > 0;
    if (ok) { out = g_q[g_qh]; g_qh = (g_qh + 1) % QN; g_qn = g_qn - 1; }
    if (!g_qn) g_updated = false;
    interrupts::enable();
    return ok;
}

void readAbsolute() {
    u32 a = VM_MAGIC, b = 0, c = CMD_ABSPOINTER_STATUS, d = VM_PORT;
    vmCall(a, b, c, d);
    if (a & 0xFFFF0000u) { vmEnableAbsolute(); return; }
    u32 words = a & 0xFFFF;
    while (words >= 4) {
        u32 ea = VM_MAGIC, eb = 4, ec = CMD_ABSPOINTER_DATA, ed = VM_PORT;
        vmCall(ea, eb, ec, ed);

        g_left   = ea & 0x20;
        g_right  = ea & 0x10;
        g_middle = ea & 0x08;
        g_absX = (i32)(eb & 0xFFFF);
        g_absY = (i32)(ec & 0xFFFF);

        i8 z = (i8)(ed & 0xFF);
        push(0, 0, -(i32)z);
        words -= 4;
    }
}

u32 nowMs() { u32 hz = pit::hz(); return (u32)(pit::ticks() * 1000 / (hz ? hz : 100)); }

// Ожидание ответа мыши по времени, а не по числу чтений порта. 200 тысяч inb под QEMU
// это около секунды на каждый молчащий запрос (а E7/EC обычная мышь как раз молчит), и
// загрузка стояла на мыши 2,5 с. Контроллер 8042 отвечает за единицы миллисекунд, сброс
// мыши (самотест) до полсекунды: старое число чтений переводится в мс как spins / 4000.
constexpr int SPINS_PER_MS = 4000;
inline u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

int auxRead(int spins = 200000) {
    u64 hz = hw::cpu().tscHz;
    if (!hz) {
        for (int i = 0; i < spins; ++i) if (io::inb(0x64) & 1) return io::inb(0x60);
        return -1;
    }
    u64 end = rdtsc() + hz / 1000 * (u64)(spins / SPINS_PER_MS + 1);
    while (rdtsc() < end) if (io::inb(0x64) & 1) return io::inb(0x60);
    return -1;
}

bool send(u8 c) {
    for (int t = 0; t < 3; ++t) {
        ps2::writeMouse(c);
        int r = -1;
        for (int k = 0; k < 4; ++k) { r = auxRead(); if (r < 0 || r == 0xFA || r == 0xFE || r == 0xFC) break; }
        if (r == 0xFA) return true;
        if (r != 0xFE) return false;
    }
    return false;
}

bool getInfo(u8* out) {
    if (!send(0xE9)) return false;
    for (int i = 0; i < 3; ++i) { int r = auxRead(); if (r < 0) return false; out[i] = (u8)r; }
    return true;
}

bool report(u8 c, u8* out) {
    if (!send(0xE8) || !send(0x00)) return false;
    for (int i = 0; i < 3; ++i) if (!send(c)) return false;
    return getInfo(out);
}

const u8 NIBBLE[16][2] = {
    { 0xF0, 0 }, { 0xF6, 0 }, { 0xE7, 0 }, { 0xF3, 0x0A }, { 0xF3, 0x14 }, { 0xF3, 0x28 }, { 0xF3, 0x3C }, { 0xF3, 0x50 },
    { 0xF3, 0x64 }, { 0xF3, 0xC8 }, { 0xF2, 0 }, { 0xE8, 0 }, { 0xE8, 1 }, { 0xE8, 2 }, { 0xE8, 3 }, { 0xE6, 0 },
};

bool nibble(int n) {
    u8 c = NIBBLE[n & 15][0];
    if (!send(c)) return false;
    if (c == 0xF3 || c == 0xE8) return send(NIBBLE[n & 15][1]);
    if (c == 0xF2) auxRead();
    return true;
}

bool setAddr(u16 a) {
    if (!send(0xEC)) return false;
    for (int sh = 12; sh >= 0; sh -= 4) if (!nibble((a >> sh) & 15)) return false;
    return true;
}

int readReg(u16 a) {
    u8 r[3];
    if (!setAddr(a) || !getInfo(r)) return -1;
    if (r[0] != (u8)(a >> 8) || r[1] != (u8)a) return -1;
    return r[2];
}

bool writeCur(u8 v) { return nibble(v >> 4) && nibble(v & 15); }

bool enterCmd() {
    u8 r[3];
    for (int i = 0; i < 3; ++i) if (!send(0xEC)) return false;
    return getInfo(r) && r[0] == 0x88;
}

bool resetDevice() {
    ps2::writeMouse(0xFF);
    int a = auxRead(2000000);
    if (a == 0xFA) a = auxRead(2000000);
    auxRead(200000);
    return a == 0xAA;
}

// База регистров Rushmore. Порядок команд ниже снят с трассы порта PS/2 на
// самом M4800, см. research/alps-v3-rushmore.md.
constexpr u16 RUSH = 0xC2C0;

bool rushWrite(u16 a, u8 v) { return setAddr(a) && writeCur(v); }

bool rushBit(u16 a, u8 set, u8 clr) {
    if (!enterCmd()) return false;
    int r = readReg(a);
    if (r < 0 || !writeCur((u8)((r | set) & ~clr))) return false;
    return send(0xEA);
}

bool rushStickInit() {
    if (!enterCmd()) return false;
    int r = readReg(RUSH + 0x08);
    if (r < 0 || !send(0xEA)) return false;
    if (!(r & 0x80)) return true;

    if (!rushBit(RUSH + 0x08, 0x01, 0)) return false;
    u8 id[3];
    bool ok = report(0xE7, id);
    // Без этих пяти команд тачпад молчит, а трекпоинт шлёт обычные пакеты PS/2.
    if (ok) ok = send(0xE6) && send(0xE6) && send(0xE6) && nibble(9) && nibble(4);
    if (!rushBit(RUSH + 0x08, 0, 0x01)) return false;
    if (!ok) return false;
    // Бит 1: пакеты трекпоинта в том виде, который разбирает alpsByte ниже.
    return rushBit(RUSH + 0x08, 0x02, 0);
}

bool alpsRushInit() {
    if (!send(0xF5)) return false;
    if (!rushStickInit()) return false;
    if (!enterCmd()) return false;
    if (readReg(0xC2D9) < 0 || !rushWrite(0xC2CB, 0x00)) return false;
    if (readReg(0xC2DA) < 0 || readReg(0xC2DB) < 0) return false;
    int r = readReg(0xC2C6);
    if (r < 0 || !writeCur((u8)(r & 0xFD))) return false;
    if (!rushWrite(0xC2C9, 0x64)) return false;
    r = readReg(0xC2C4);
    if (r < 0 || !writeCur((u8)(r | 0x02))) return false;
    if (!send(0xEA)) return false;
    return send(0xF4);
}

bool alpsV7Init() {
    if (!send(0xF5) || !enterCmd()) return false;
    if (readReg(0xC600) < 0) return false;
    if (!setAddr(0xC600) || !writeCur(0x01)) return false;
    int r = readReg(0xC684);
    if (r < 0 || !writeCur((u8)(r | 0x01))) return false;
    return send(0xEA);
}

// Предел по x и y, растёт ли y вверх, делитель хода указателя, шаг прокрутки,
// полоса прокрутки у правого края, порог рывка, порог "палец поехал". У v7 поле
// вдвое крупнее, чем у Rushmore, поэтому числа разные. У v7 начало координат по
// y внизу, у Rushmore наверху - проверено на живом M4800.
struct Geom { int xMax, yMax; bool flipY; int div, step, edge, jump, slop; };
constexpr Geom GEOM_V7   = { 0xFFF, 0x7FF, true,  6, 90, 220, 400, 80 };
constexpr Geom GEOM_RUSH = { 2000, 1400, false, 3, 45, 110, 200, 40 };
// Synaptics: x от ~1472 до ~5472, y от ~1408 до ~4448, начало внизу, как у v7.
constexpr Geom GEOM_SYN  = { 5472, 4448, true, 6, 90, 300, 600, 80 };
Geom g_geom = GEOM_V7;

u8 g_native = 0;
// Паспортный предел Synaptics 5472, но живой тачпад до него часто не дотягивает, и
// полоса прокрутки у края оставалась недостижимой (жалоба с M6400: прокрутки нет, а
// двух пальцев этот тачпад не сообщает). Край считаю от самого дальнего x, где был
// палец; начинаю с осторожной оценки.
int g_seenMaxX = 0;
int edgeFrom(const Geom& g) {
    if (g_native != 40) return g.xMax - g.edge;           // 40 - NATIVE_SYN, ниже по файлу
    int right = g_seenMaxX > g.xMax * 9 / 10 ? g_seenMaxX : g.xMax * 9 / 10;
    return right - g.edge;
}
void seeX(int x) {
    if (g_native != 40 || x <= g_seenMaxX || x > g_geom.xMax + 1500) return;
    g_seenMaxX = x;
    // Журнал отсюда нельзя: это прерывание, а замок журнала уступает процессор.
    // Видно в Настройках, в строке тачпада.
    g_info.edgeMaxX = x;
    g_info.edgeFrom = edgeFrom(g_geom);
}
volatile bool g_fallback = false;
u8 g_ap[6];
int g_an = 0;
u32 g_lastByte = 0, g_good = 0;
u8 g_tpBtn = 0, g_tsBtn = 0, g_tapBtn = 0;

struct Touch {
    bool down = false, moved = false, edge = false, drag = false;
    int f = 0, maxF = 0;
    int lx = 0, ly = 0, cx = 0, cy = 0, sacc = 0, travel = 0;
    u32 t0 = 0, tapAt = 0;
} g_t;

// Ползунки 1..5 в множители. Середина (3) оставляет ход таким, каким его задаёт
// Geom, края дают примерно половину и вдвое больше.
constexpr int TP_MUL[6] = { 0, 2, 3, 4, 6, 9 };

int mul(int v) { return TP_MUL[v < 1 ? 1 : v > 5 ? 5 : v]; }

void setButtons() {
    u8 b = g_tpBtn | g_tsBtn | g_tapBtn;
    g_left = b & 1; g_right = b & 2; g_middle = b & 4;
}

void syncLost() {
    g_info.syncErr = g_info.syncErr + 1;
    if (g_info.syncErr > 40 && g_info.syncErr > g_good) g_fallback = true;
}

// Жесты: ход указателя, прокрутка двумя пальцами и у правого края, касание как
// щелчок. x и y - как их даёт тачпад, начало координат внизу.
void gesture(int f, int x, int y, bool btnChanged) {
    const Geom& g = g_geom;
    Touch& t = g_t;
    u32 now = nowMs();
    int sy = g.flipY ? g.yMax - y : y;
    if (f) seeX(x);
    int step = g.step * 4 / mul(g_prefs.tpScroll);
    if (step < 4) step = 4;
    int mx = 0, my = 0, dz = 0;
    if (!f) {
        if (t.drag) {
            g_tapBtn = 0; setButtons(); push(0, 0, 0);
            btnChanged = false;
        } else if (t.down && !t.moved && !g_tpBtn && now - t.t0 < 220 && g_prefs.tap) {
            g_tapBtn = t.maxF >= 3 ? 4 : t.maxF >= 2 ? 2 : 1;
            setButtons(); push(0, 0, 0);
            g_tapBtn = 0;
            setButtons(); push(0, 0, 0);
            btnChanged = false;
            if (t.maxF == 1) t.tapAt = now;
        }
        t.down = false; t.drag = false;
    } else if (!t.down || f != t.f) {
        if (t.down) t.edge = false;
        if (!t.down) {
            t.t0 = now; t.moved = false; t.maxF = f; t.travel = 0;
            t.edge = f == 1 && x > edgeFrom(g) && g_prefs.edge;
            // Касание, а сразу следом палец вниз - держим левую кнопку, пока ведут.
            t.drag = f == 1 && g_prefs.tap && g_prefs.tpDrag && t.tapAt && now - t.tapAt < 260;
            t.tapAt = 0;
            if (t.drag) { g_tapBtn = 1; setButtons(); btnChanged = true; }
        }
        t.down = true; t.f = f; t.lx = x; t.ly = sy; t.cx = t.cy = 0; t.sacc = 0;
    } else {
        int dx = x - t.lx, dy = sy - t.ly;
        t.lx = x; t.ly = sy;
        if (dx > g.jump || dx < -g.jump || dy > g.jump || dy < -g.jump) dx = dy = 0;
        t.travel += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        if (t.travel > g.slop) t.moved = true;
        if (f == 1 && t.edge) {
            t.sacc -= dy;
            while (t.sacc >= step) { ++dz; t.sacc -= step; }
            while (t.sacc <= -step) { --dz; t.sacc += step; }
        } else if (f == 1) {
            int den = g.div * 4;
            t.cx += dx * mul(g_prefs.tpSpeed);
            t.cy += dy * mul(g_prefs.tpSpeed);
            mx = t.cx / den; my = t.cy / den;
            t.cx -= mx * den; t.cy -= my * den;
        } else if (f == 2) {
            t.sacc += dy;
            while (t.sacc >= step) { ++dz; t.sacc -= step; }
            while (t.sacc <= -step) { --dz; t.sacc += step; }
        }
    }
    if (f > t.maxF) t.maxF = f;
    if (dz && g_prefs.tpNatural) dz = -dz;
    if (mx || my || dz || btnChanged) push(mx, my, dz);
    if (dz) g_info.wheelEvents = g_info.wheelEvents + 1;
}

void touch(const u8* p) {
    u8 p4 = p[4];
    int kind = (p4 & 0x40) ? 2 : (p4 & 0x01) ? 3 : ((p[0] & 0x10) && !(p4 & 0x43)) ? 1 : (p[1] == 0 && p4 == 0) ? 0 : -1;
    if (kind == 1 || kind < 0) return;
    int x0 = ((p[2] & 0x80) << 4) | ((p[2] & 0x3F) << 5) | ((p[3] & 0x30) >> 1) | (p[3] & 0x07);
    int y0 = (p[1] << 3) | (p[0] & 0x07);
    int x1 = ((p[3] & 0x80) << 4) | ((p[4] & 0x80) << 3) | ((p[4] & 0x3F) << 4);
    int y1 = ((p[5] & 0x80) << 3) | ((p[5] & 0x3F) << 4);
    int f = 0;
    if (kind == 2) {
        x1 &= ~0xF; y1 |= 0xF;
        if (y1 == 0x7FF && x1 == 0xFF0) x1 = 0;
        bool has0 = x0 || y0;
        f = (has0 ? 1 : 0) + (x1 ? 1 : 0);
        if (f == 1 && !has0) { x0 = x1; y0 = y1; }
    } else if (kind == 3) f = 3 + (p[5] & 3);

    u8 btn = (u8)(((p[0] & 0x80) ? 1 : 0) | ((p[0] & 0x20) ? 2 : 0) | ((p[0] & 0x10) ? 4 : 0));
    bool btnChanged = btn != g_tpBtn;
    g_tpBtn = btn;
    setButtons();
    g_info.fingers = (u8)f;
    g_info.tx = x0; g_info.ty = y0;

    gesture(f, x0, y0, btnChanged);
}

void stick(const u8* p) {
    i8 x = (i8)((p[2] & 0xBF) | ((p[3] & 0x10) << 2));
    i8 y = (i8)((p[3] & 0x07) | (p[4] & 0xB8) | ((p[3] & 0x20) << 1));
    u8 b = p[1] & 7;
    bool changed = b != g_tsBtn;
    g_tsBtn = b;
    setButtons();
    if (x || y || changed) push(x, -y, 0);
}

int g_rushF = 0;
u32 g_rushMp = 0;
int g_stickX = 0, g_stickY = 0;

void rushTouch(const u8* p) {
    int x = ((p[1] & 0x7F) << 4) | ((p[4] & 0x30) >> 2) | ((p[0] & 0x30) >> 4);
    int y = ((p[2] & 0x7F) << 4) | (p[4] & 0x0F);
    int z = p[5] & 0x7F;
    u32 now = nowMs();
    if (g_rushF > 1 && now - g_rushMp > 150) g_rushF = 1;
    int f = z ? (g_rushF > 1 ? g_rushF : 1) : 0;
    if (!f) g_rushF = 0;

    u8 btn = (u8)(p[3] & 0x07);
    bool btnChanged = btn != g_tpBtn;
    g_tpBtn = btn;
    setButtons();
    g_info.fingers = (u8)f;
    g_info.tx = x; g_info.ty = y;
    gesture(f, x, y, btnChanged);
}

void rushStick(const u8* p) {
    int x = ((p[0] & 0x20) << 2) | (p[1] & 0x7F);
    int y = ((p[0] & 0x10) << 3) | (p[2] & 0x7F);
    if (!x && !y && !(p[4] & 0x7F)) return;
    g_stickX += (i32)(i8)(u8)x;
    g_stickY += (i32)(i8)(u8)y;
    i32 dx = g_stickX / 8, dy = g_stickY / 8;
    g_stickX -= dx * 8; g_stickY -= dy * 8;
    if (dx || dy) push(dx, -dy, 0);
}

void rushByte(u8 b) {
    u32 now = nowMs();
    if (g_an && now - g_lastByte > 60) g_an = 0;
    g_lastByte = now;
    if (g_an == 0) {
        if ((b & 0x8F) != 0x8F) { syncLost(); return; }
    } else if (b & 0x80) {
        g_an = 0;
        syncLost();
        if ((b & 0x8F) == 0x8F) g_ap[g_an++] = b;
        return;
    }
    g_ap[g_an++] = b;
    if (g_an < 6) return;
    g_an = 0;
    ++g_good;
    g_info.packets = g_info.packets + 1;
    for (int i = 0; i < 6; ++i) g_info.raw[i] = g_ap[i];
    if (g_ap[5] & 0x40) {
        int a = g_ap[5] & 3, b2 = (g_ap[5] >> 2) & 3;
        g_rushF = (a > b2 ? a : b2) + 1;
        g_rushMp = now;
    } else if (g_ap[0] & 0x40) rushStick(g_ap);
    else rushTouch(g_ap);
}

// --- Synaptics (Dell Precision M6400 и почти все ноутбуки 2005-2015) ---
// Особая команда: аргумент уходит четырьмя E8 по два бита, перед ними E6.
// Сквозной порт: туда подключён трекпоинт, его пакеты приходят внутри пакетов тачпада.
constexpr u8 NATIVE_SYN = 40;
u8 g_rawSyn[3] = {0, 0, 0}, g_rawE6[3] = {0, 0, 0};
bool g_rawSynOk = false, g_rawE6Ok = false;
bool g_synW = false, g_synMiddle = false, g_synPass = false;

bool synSlices(u8 arg) {
    if (!send(0xE6)) return false;
    for (int sh = 6; sh >= 0; sh -= 2) if (!send(0xE8) || !send((u8)((arg >> sh) & 3))) return false;
    return true;
}
bool synQuery(u8 arg, u8* out) { return synSlices(arg) && getInfo(out); }
// Байт режима: 0x80 абсолютные координаты, 0x40 80 пакетов в секунду, 0x04 без своих
// касаний-щелчков (их считаем сами), 0x01 режим W (число пальцев и сквозной порт).
bool synSetMode(u8 mode) { return synSlices(mode) && send(0xF3) && send(0x14); }
bool synGuestCmd(u8 c) { return synSlices(c) && send(0xF3) && send(0x28); }

void synGuest(const u8* p) {
    u8 b = p[1] & 7;
    i32 dx = (i32)p[4] - ((p[1] & 0x10) ? 256 : 0);
    i32 dy = (i32)p[5] - ((p[1] & 0x20) ? 256 : 0);
    bool changed = b != g_tsBtn;
    g_tsBtn = b;
    setButtons();
    if (dx || dy || changed) push(dx, -dy, 0);
}

void synTouch(const u8* p) {
    int w = ((p[0] & 0x30) >> 2) | ((p[0] & 0x04) >> 1) | ((p[3] & 0x04) >> 2);
    if (g_synW && w == 3) { synGuest(p); return; }
    if (g_synW && w == 2) return;            // расширенный пакет, нам не нужен
    int x = ((p[3] & 0x10) << 8) | ((p[1] & 0x0F) << 8) | p[4];
    int y = ((p[3] & 0x20) << 7) | ((p[1] & 0xF0) << 4) | p[5];
    int z = p[2];
    int f = z < 25 ? 0 : !g_synW ? 1 : w == 0 ? 2 : w == 1 ? 3 : 1;
    u8 btn = (u8)((p[0] & 3) | ((g_synMiddle && ((p[0] ^ p[3]) & 1)) ? 4 : 0));
    bool btnChanged = btn != g_tpBtn;
    g_tpBtn = btn;
    setButtons();
    g_info.fingers = (u8)f;
    g_info.tx = x; g_info.ty = y;
    gesture(f, x, y, btnChanged);
}

void synByte(u8 b) {
    u32 now = nowMs();
    if (g_an && now - g_lastByte > 60) g_an = 0;
    g_lastByte = now;
    if ((g_an == 0 && (b & 0xC8) != 0x80) || (g_an == 3 && (b & 0xC8) != 0xC0)) {
        g_an = 0;
        syncLost();
        return;
    }
    g_ap[g_an++] = b;
    if (g_an < 6) return;
    g_an = 0;
    ++g_good;
    g_info.packets = g_info.packets + 1;
    for (int i = 0; i < 6; ++i) g_info.raw[i] = g_ap[i];
    synTouch(g_ap);
}

void alpsByte(u8 b) {
    u32 now = nowMs();
    if (g_an && now - g_lastByte > 60) g_an = 0;
    g_lastByte = now;
    if (g_an == 0 && (b & 0x48) != 0x48) { syncLost(); return; }
    bool ok = g_an == 2 ? (b & 0x40) != 0 : g_an == 3 ? (b & 0x48) == 0x48 : g_an == 5 ? (b & 0x40) == 0 : true;
    if (!ok) {
        g_an = 0;
        syncLost();
        return;
    }
    g_ap[g_an++] = b;
    if (g_an < 6) return;
    g_an = 0;
    ++g_good;
    g_info.packets = g_info.packets + 1;
    for (int i = 0; i < 6; ++i) g_info.raw[i] = g_ap[i];
    if (g_ap[0] == 0x48 && (g_ap[4] & 0x47) == 0x06) stick(g_ap);
    else touch(g_ap);
}

void onIrq(yvak::interrupts::Registers*) {
    u8 data = ps2::read();
    if (g_abs) { readAbsolute(); return; }
    if (g_native == 7) { alpsByte(data); return; }
    if (g_native == 31) { rushByte(data); return; }
    if (g_native == NATIVE_SYN) { synByte(data); return; }

    if (g_phase == 0 && !(data & 0x08)) return;
    g_packet[g_phase++] = data;
    int need = g_wheel ? 4 : 3;
    if (g_phase < need) return;
    g_phase = 0;
    u8 f = g_packet[0];
    if (f & 0xC0) return;
    i32 dx = (i32)g_packet[1] - ((f & 0x10) ? 256 : 0);
    i32 dy = (i32)g_packet[2] - ((f & 0x20) ? 256 : 0);
    i32 dz = 0;
    if (g_wheel) { i8 z = (i8)(g_packet[3] << 4) >> 4; dz = -z; }
    g_info.packets = g_info.packets + 1;
    if (dz) g_info.wheelEvents = g_info.wheelEvents + 1;
    g_left = f & 0x01; g_right = f & 0x02; g_middle = f & 0x04;
    push(dx, -dy, dz);
}
}

namespace {
// Пока идёт опрос тачпада, клавиатура отключена: её байты идут через тот же
// порт и сдвигают ответы на E7 и EC, после чего тачпад определяется как простая мышь.
struct KbdOff {
    KbdOff()  { ps2::kbdPort(false); for (int i = 0; i < 32 && (io::inb(0x64) & 1); ++i) io::inb(0x60); }
    ~KbdOff() { ps2::kbdPort(true); }
};

void configure(bool native) {
    KbdOff kbdOff;
    g_native = 0; g_an = 0; g_phase = 0; g_wheel = false; g_good = 0;
    g_info.alps = false; g_info.synaptics = false;
    g_info.syncErr = 0; g_info.proto = 0;
    g_tpBtn = g_tsBtn = g_tapBtn = 0; g_t = Touch{};
    g_rushF = 0; g_rushMp = 0; g_stickX = g_stickY = 0;

    if (!resetDevice() && !send(0xF6)) { g_info.id = -1; return; }
    send(0xF3); send(100); send(0xF6);

    // Synaptics отвечает на опознание вторым байтом 0x47. Он ALPS-ом не бывает.
    u8 sid[3] = {0, 0, 0};
    bool sidOk = synQuery(0x00, sid);
    for (int i = 0; i < 3; ++i) g_rawSyn[i] = sid[i];
    g_rawSynOk = sidOk;
    g_info.synaptics = sidOk && sid[1] == 0x47;
    if (g_info.synaptics) {
        for (int i = 0; i < 3; ++i) g_info.synId[i] = sid[i];
        u8 cap[3] = {0, 0, 0};
        if (synQuery(0x02, cap) && cap[1] == 0x47) for (int i = 0; i < 3; ++i) g_info.synCap[i] = cap[i];
        g_info.proto = NATIVE_SYN;
        g_synW = g_info.synCap[0] & 0x80;
        g_synMiddle = g_info.synCap[0] & 0x04;
        g_synPass = g_synW && (g_info.synCap[2] & 0x80);
        if (native) {
            if (synSetMode((u8)(0xC4 | (g_synW ? 0x01 : 0)))) {
                g_geom = GEOM_SYN;
                g_native = NATIVE_SYN;
                if (g_synPass) synGuestCmd(0xF4);   // трекпоинт: включить его пакеты
            } else { resetDevice(); send(0xF6); }
        }
    }

    u8 e7[3] = {0, 0, 0};
    g_rawE6Ok = false;
    if (!g_info.synaptics) {
    // Ответ на E6 (ALPS и Elantech отвечают на него по-своему): только для журнала.
    g_rawE6Ok = report(0xE6, g_rawE6);
    if (report(0xE7, e7)) for (int i = 0; i < 3; ++i) g_info.e7[i] = e7[i];
    send(0xE6);
    g_info.alps = e7[0] == 0x73 && (e7[1] == 0x02 || e7[1] == 0x03);
    if (g_info.alps) {
        u8 ec[3] = {0, 0, 0};
        if (report(0xEC, ec)) for (int i = 0; i < 3; ++i) g_info.ec[i] = ec[i];
        send(0xEA);
        bool v7 = ec[0] == 0x88 && ((ec[1] & 0xF0) == 0xB0 || (ec[1] & 0xF0) == 0xC0);
        if (v7) g_info.proto = 7;
        else if (e7[1] == 0x02 && e7[2] == 0x64 && ec[2] == 0x8A) g_info.proto = 6;
        else if (ec[0] == 0x88 && ec[1] == 0x08) g_info.proto = 31;
        else if (ec[0] == 0x88 && ec[1] == 0x07) g_info.proto = 3;
        else if (e7[1] == 0x03 && (e7[2] == 0x14 || e7[2] == 0x28) && ec[0] == 0x73) g_info.proto = 8;
        else if (e7[1] == 0x03 && e7[2] == 0x50 && ec[0] == 0x73) g_info.proto = 5;
        else if (e7[1] == 0x02) g_info.proto = 2;
        if (native && (g_info.proto == 7 || g_info.proto == 31)) {
            g_geom = g_info.proto == 7 ? GEOM_V7 : GEOM_RUSH;
            if (g_info.proto == 7 ? alpsV7Init() : alpsRushInit()) g_native = g_info.proto;
            else { resetDevice(); send(0xF6); }
        }
    }
    }

    u8 id = 0;
    if (!g_native) {
        auto knock = [&](u8 a, u8 b, u8 c) {
            send(0xF3); send(a); send(0xF3); send(b); send(0xF3); send(c);
            send(0xF2);
            int r = auxRead(); return (u8)(r < 0 ? 0 : r);
        };
        id = knock(200, 100, 80);
        if (id == 3) { u8 id2 = knock(200, 200, 80); if (id2 == 4) id = 4; }
        if (id == 3 || id == 4) g_wheel = true;
    }
    if (!g_native) { send(0xF3); send(200); send(0xE8); send(0x03); send(0xE6); }
    g_info.id = id;
    g_info.wheel = g_wheel;
    g_info.native = g_native != 0;
    send(0xF4);
    for (int i = 0; i < 16 && (io::inb(0x64) & 1); ++i) io::inb(0x60);
}
}

void init() {
    using namespace yvak::interrupts;
    if (!ps2::present()) {
        g_info.id = -1;
        klog::f("PS/2: контроллера нет, мышь и клавиатуру ищу только на USB\n");
        return;
    }
    configure(true);
    // Ответ сбился: подпись ALPS пришла со сдвигом, пробуем ещё раз.
    if (!g_info.alps && (g_info.e7[1] == 0x73 || g_info.e7[2] == 0x73)) {
        klog::f("мышь PS/2: ответ сбился (%02x %02x %02x), опрашиваю заново\n",
                g_info.e7[0], g_info.e7[1], g_info.e7[2]);
        configure(true);
    }
    klog::f("мышь PS/2: id %d, E7 %02x %02x %02x, EC %02x %02x %02x%s\n", g_info.id,
            g_info.e7[0], g_info.e7[1], g_info.e7[2], g_info.ec[0], g_info.ec[1], g_info.ec[2],
            g_native == 7 ? ", ALPS v7, родной режим"
            : g_native == 31 ? ", ALPS v3 Rushmore, родной режим" : g_info.alps ? " (ALPS)" : "");
    klog::f("мышь PS/2: опознание Synaptics %s %02x %02x %02x, E6 %s %02x %02x %02x\n",
            g_rawSynOk ? "ответ" : "нет ответа", g_rawSyn[0], g_rawSyn[1], g_rawSyn[2],
            g_rawE6Ok ? "ответ" : "нет ответа", g_rawE6[0], g_rawE6[1], g_rawE6[2]);
    if (g_info.synaptics)
        klog::f("мышь PS/2: Synaptics %02x %02x %02x, возможности %02x %02x %02x%s%s\n",
                g_info.synId[0], g_info.synId[1], g_info.synId[2],
                g_info.synCap[0], g_info.synCap[1], g_info.synCap[2],
                g_native == NATIVE_SYN ? ", родной режим" : ", режим простой мыши",
                g_synPass ? ", трекпоинт через сквозной порт" : "");

    if (vmDetect() && vmEnableAbsolute()) g_abs = true;

    registerHandler(32 + 12, onIrq);
    pic::setMask(2, false);
    pic::setMask(12, false);
}

void setNative(bool on) {
    if (g_abs || (g_info.proto != 7 && g_info.proto != 31 && g_info.proto != NATIVE_SYN) || on == (g_native != 0)) return;
    pic::setMask(12, true);
    interrupts::disable();
    configure(on);
    g_qn = 0; g_updated = false;
    interrupts::enable();
    pic::setMask(12, false);
    klog::f("мышь: родной режим %s %s\n", g_info.synaptics ? "Synaptics" : "ALPS", g_native ? "включён" : "выключен");
}

bool absolute() { return g_abs; }

Info info() { Info i = g_info; i.abs = g_abs; return i; }

Prefs& prefs() { return g_prefs; }

void rearmAbsolute() {
    if (g_abs) return;
    if (vmDetect() && vmEnableAbsolute()) { interrupts::disable(); g_abs = true; g_qn = 0; g_updated = false; interrupts::enable(); }
}

void injectRel(i32 dx, i32 dy, i32 dz, bool l, bool r, bool mid) {
    interrupts::disable();
    if (g_abs) { g_abs = false; g_qn = 0; }
    g_left = l; g_right = r; g_middle = mid;
    g_usbButtons = btnBits();
    g_info.usbEvents = g_info.usbEvents + 1;
    if (dz) g_info.wheelEvents = g_info.wheelEvents + 1;
    push(dx, dy, dz);
    interrupts::enable();
}

void resetUsbState() {
    interrupts::disable();
    if (!g_usbButtons) { interrupts::enable(); return; }
    // Не переводим VMMouse из абсолютного режима в относительный: здесь
    // сбрасывается только состояние исчезнувшей USB-мыши.
    if (!g_abs) {
        g_left = false;
        g_right = false;
        g_middle = false;
        push(0, 0, 0);
    }
    g_usbButtons = 0;
    interrupts::enable();
}

bool poll(Delta& out) {
    if (g_fallback) {
        g_fallback = false;
        klog::f("мышь: пакеты ALPS не разбираются, перехожу в простой режим\n");
        setNative(false);
    }
    if (!g_updated || g_abs) return false;
    Ev e;
    if (!pop(e)) return false;
    out.dx = e.dx; out.dy = e.dy; out.dz = e.dz;
    out.left = e.btn & 1; out.right = e.btn & 2; out.middle = e.btn & 4;
    return true;
}

bool pollAbs(Abs& out) {
    if (!g_abs) return false;

    if (!g_qn) { interrupts::disable(); readAbsolute(); interrupts::enable(); }
    if (!g_updated) return false;
    Ev e;
    if (!pop(e)) return false;
    out.x = e.x; out.y = e.y; out.dz = e.dz;
    out.left = e.btn & 1; out.right = e.btn & 2; out.middle = e.btn & 4;
    return true;
}
}

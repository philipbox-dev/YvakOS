// ЫвакОС - драйвер NVMe (см. nvme.hpp).
//
// Одна пара очередей на контроллер, одна команда за раз, готовность проверяем опросом:
// команда на таких дисках занимает десятки микросекунд, прерывание стоило бы дороже.
// Данные идут через свой непрерывный буфер, поэтому список страниц (PRP) собран один раз.
#include "nvme.hpp"
#include "pci.hpp"
#include "../cpu/pit.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"

namespace yvak::nvme {
using namespace yvak;

namespace {
constexpr int MAX_CTRL = 4;
constexpr u32 QUEUE = 16;               // записей в очереди
constexpr u32 PAGE = 4096, BUF_PAGES = 64, BUF_BYTES = PAGE * BUF_PAGES;
constexpr u32 R_CAP = 0x00, R_INTMS = 0x0C, R_CC = 0x14, R_CSTS = 0x1C, R_AQA = 0x24, R_ASQ = 0x28, R_ACQ = 0x30;
constexpr u32 CC_EN = 1, CC_SQES = 6u << 16, CC_CQES = 4u << 20, CC_SHN = 1u << 14;
constexpr u32 CSTS_RDY = 1, CSTS_CFS = 2, CSTS_SHST = 3u << 2, CSTS_SHDONE = 2u << 2;
constexpr u8 ADM_CREATE_SQ = 1, ADM_CREATE_CQ = 5, ADM_IDENTIFY = 6, ADM_FEATURES = 9;
constexpr u8 IO_WRITE = 1, IO_READ = 2;
constexpr u32 CMD_TIMEOUT_MS = 8000;

struct Cmd {
    u32 dw0 = 0, nsid = 0;
    u64 rsv = 0, meta = 0, prp1 = 0, prp2 = 0;
    u32 dw10 = 0, dw11 = 0, dw12 = 0, dw13 = 0, dw14 = 0, dw15 = 0;
};
static_assert(sizeof(Cmd) == 64);

struct Queue {
    volatile Cmd* sq = nullptr;
    volatile u32* cq = nullptr;         // по четыре слова на ответ
    u64 sqPhys = 0, cqPhys = 0;
    u32 tail = 0, head = 0, phase = 1, id = 0;
};

struct Ctrl {
    volatile u8* bar = nullptr;
    u32 stride = 4, maxBytes = BUF_BYTES;
    Queue adm, io;
    u64 bufPhys = 0, listPhys = 0;
    u8* buf = nullptr;
    char model[41] = {};
    bool dead = false;
    volatile int busy = 0;
};

struct Disk { Ctrl* c = nullptr; u32 ns = 0; u32 shift = 9; u64 sectors = 0; char model[48] = {}; };

Ctrl g_ctrl[MAX_CTRL];
int g_nctrl = 0;
Disk g_disk[MAX_DISKS];
int g_ndisk = 0;

struct Guard {
    Ctrl& c;
    explicit Guard(Ctrl& x) : c(x) { while (__atomic_exchange_n(&c.busy, 1, __ATOMIC_ACQUIRE)) asm volatile("pause"); }
    ~Guard() { __atomic_store_n(&c.busy, 0, __ATOMIC_RELEASE); }
};

u32 rd(Ctrl& c, u32 off) { return *reinterpret_cast<volatile u32*>(c.bar + off); }
void wr(Ctrl& c, u32 off, u32 v) { *reinterpret_cast<volatile u32*>(c.bar + off) = v; }
void wr64(Ctrl& c, u32 off, u64 v) { wr(c, off, (u32)v); wr(c, off + 4, (u32)(v >> 32)); }

bool waitReady(Ctrl& c, u32 want, u32 ms) {
    for (u32 i = 0;; ++i) {
        u32 s = rd(c, R_CSTS);
        if (s == 0xFFFFFFFF) return false;              // устройство пропало с шины
        if ((s & CSTS_RDY) == want) return true;
        if (want && (s & CSTS_CFS)) return false;
        if (i >= ms) return false;
        pit::spinMs(1);
    }
}

// Отправить команду и дождаться ответа. Возвращает код состояния, 0 - успех, -1 - молчит.
int submit(Ctrl& c, Queue& q, Cmd cmd) {
    if (c.dead) return -1;
    cmd.dw0 = (cmd.dw0 & 0xFFFF) | (q.tail << 16);
    volatile u32* d = reinterpret_cast<volatile u32*>(&q.sq[q.tail]);
    const u32* s = reinterpret_cast<const u32*>(&cmd);
    for (int i = 0; i < 16; ++i) d[i] = s[i];
    q.tail = (q.tail + 1) % QUEUE;
    asm volatile("sfence" ::: "memory");
    wr(c, 0x1000 + 2 * q.id * c.stride, q.tail);

    volatile u32* e = q.cq + q.head * 4;
    // Сначала крутимся: обычный ответ приходит раньше миллисекунды.
    bool got = false;
    for (u32 i = 0; i < 200000 && !(got = ((e[3] >> 16) & 1) == q.phase); ++i) asm volatile("pause");
    for (u32 ms = 0; !got && ms < CMD_TIMEOUT_MS; ++ms) {
        pit::spinMs(1);
        got = ((e[3] >> 16) & 1) == q.phase;
    }
    if (!got) {
        c.dead = true;
        klog::f("nvme: диск \"%s\" не ответил за %u с, больше к нему не обращаюсь\n", c.model, CMD_TIMEOUT_MS / 1000);
        return -1;
    }
    asm volatile("lfence" ::: "memory");
    int status = (int)((e[3] >> 17) & 0x7FF);
    q.head = (q.head + 1) % QUEUE;
    if (!q.head) q.phase ^= 1;
    wr(c, 0x1000 + (2 * q.id + 1) * c.stride, q.head);
    return status;
}

bool makeQueue(Queue& q, u32 id) {
    q = Queue{};
    q.id = id;
    q.sqPhys = pmm::alloc(); q.cqPhys = pmm::alloc();
    if (!q.sqPhys || !q.cqPhys) return false;
    memset(pmm::phys2virt(q.sqPhys), 0, PAGE);
    memset(pmm::phys2virt(q.cqPhys), 0, PAGE);
    q.sq = static_cast<volatile Cmd*>(pmm::phys2virt(q.sqPhys));
    q.cq = static_cast<volatile u32*>(pmm::phys2virt(q.cqPhys));
    return true;
}

int identify(Ctrl& c, u32 what, u32 ns) {
    memset(c.buf, 0, PAGE);
    Cmd k;
    k.dw0 = ADM_IDENTIFY; k.nsid = ns; k.prp1 = c.bufPhys; k.dw10 = what;
    return submit(c, c.adm, k);
}

u32 le32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
u64 le64(const u8* p) { return le32(p) | (u64)le32(p + 4) << 32; }

void addDisk(Ctrl& c, u32 ns, bool several) {
    if (g_ndisk >= MAX_DISKS || identify(c, 0, ns)) return;
    u64 size = le64(c.buf);
    u32 fmt = le32(c.buf + 128 + (c.buf[26] & 15) * 4), shift = (fmt >> 16) & 255;
    if (!size || shift < 9 || shift > 12) return;
    if (fmt & 0xFFFF) { klog::f("nvme: у \"%s\" сектор со служебными байтами, такой не умею\n", c.model); return; }
    Disk& d = g_disk[g_ndisk++];
    d.c = &c; d.ns = ns; d.shift = shift; d.sectors = size << (shift - 9);
    int k = 0;
    for (; c.model[k]; ++k) d.model[k] = c.model[k];
    if (several && ns < 100) { d.model[k++] = ' '; d.model[k++] = '#'; if (ns > 9) d.model[k++] = (char)('0' + ns / 10); d.model[k++] = (char)('0' + ns % 10); }
    d.model[k] = 0;
    klog::f("nvme: \"%s\", %llu МБ, сектор %u\n", d.model, d.sectors >> 11, 1u << shift);
}

void start(const pci::Device& dev) {
    if (g_nctrl >= MAX_CTRL) return;
    Ctrl& c = g_ctrl[g_nctrl];
    pci::enableBusMaster(dev);
    u64 phys = pci::bar(dev, 0);
    if (!phys) return;
    c.bar = static_cast<volatile u8*>(vmm::mapMmio(phys, 0x4000));
    if (!c.bar) return;
    u64 cap = rd(c, R_CAP) | (u64)rd(c, R_CAP + 4) << 32;
    if (cap == ~0ull) return;
    c.stride = 4u << ((cap >> 32) & 15);
    if (0x1000 + 4 * c.stride > 0x4000) c.bar = static_cast<volatile u8*>(vmm::mapMmio(phys, 0x1000 + 4 * c.stride));
    u32 wait = (u32)((cap >> 24) & 255) * 500 + 500;
    if ((cap >> 48) & 15) { klog::f("nvme: контроллер не работает со страницами по 4 КБ\n"); return; }

    wr(c, R_CC, rd(c, R_CC) & ~CC_EN);
    if (!waitReady(c, 0, wait)) { klog::f("nvme: контроллер не остановился\n"); return; }
    c.bufPhys = pmm::allocContiguous(BUF_PAGES);
    c.listPhys = pmm::alloc();
    if (!c.bufPhys || !c.listPhys || !makeQueue(c.adm, 0) || !makeQueue(c.io, 1)) return;
    c.buf = static_cast<u8*>(pmm::phys2virt(c.bufPhys));
    u64* list = static_cast<u64*>(pmm::phys2virt(c.listPhys));
    memset(list, 0, PAGE);
    for (u32 i = 1; i < BUF_PAGES; ++i) list[i - 1] = c.bufPhys + i * PAGE;

    wr(c, R_AQA, (QUEUE - 1) << 16 | (QUEUE - 1));
    wr64(c, R_ASQ, c.adm.sqPhys);
    wr64(c, R_ACQ, c.adm.cqPhys);
    wr(c, R_CC, CC_SQES | CC_CQES | CC_EN);
    if (!waitReady(c, CSTS_RDY, wait)) { klog::f("nvme: контроллер не запустился, CSTS %x\n", rd(c, R_CSTS)); return; }
    wr(c, R_INTMS, 0xFFFFFFFF);

    if (identify(c, 1, 0)) return;
    int k = 40;
    memcpy(c.model, c.buf + 24, 40);
    while (k && (c.model[k - 1] == ' ' || !c.model[k - 1])) --k;
    c.model[k] = 0;
    if (u8 mdts = c.buf[77]; mdts && mdts < 16 && (PAGE << mdts) < c.maxBytes) c.maxBytes = PAGE << mdts;

    Cmd f; f.dw0 = ADM_FEATURES; f.dw10 = 7; submit(c, c.adm, f);          // просим одну пару очередей
    Cmd cq; cq.dw0 = ADM_CREATE_CQ; cq.prp1 = c.io.cqPhys; cq.dw10 = (QUEUE - 1) << 16 | 1; cq.dw11 = 1;
    Cmd sq; sq.dw0 = ADM_CREATE_SQ; sq.prp1 = c.io.sqPhys; sq.dw10 = (QUEUE - 1) << 16 | 1; sq.dw11 = 1u << 16 | 1;
    if (submit(c, c.adm, cq) || submit(c, c.adm, sq)) { klog::f("nvme: \"%s\" не дал очередь\n", c.model); return; }
    ++g_nctrl;

    u32 ids[MAX_DISKS]; int n = 0;
    if (!identify(c, 2, 0)) for (int i = 0; i < MAX_DISKS; ++i) { u32 v = le32(c.buf + i * 4); if (!v) break; ids[n++] = v; }
    if (!n) ids[n++] = 1;                                   // старые контроллеры списка не дают
    for (int i = 0; i < n; ++i) addDisk(c, ids[i], n > 1);
}

// Обмен целыми секторами диска через буфер контроллера.
bool xfer(Disk& d, u64 lba, u32 blocks, bool write) {
    Ctrl& c = *d.c;
    u32 bytes = blocks << d.shift;
    Cmd k;
    k.dw0 = write ? IO_WRITE : IO_READ;
    k.nsid = d.ns;
    k.prp1 = c.bufPhys;
    k.prp2 = bytes <= PAGE ? 0 : bytes <= 2 * PAGE ? c.bufPhys + PAGE : c.listPhys;
    k.dw10 = (u32)lba; k.dw11 = (u32)(lba >> 32); k.dw12 = blocks - 1;
    int st = submit(c, c.io, k);
    if (st > 0) klog::f("nvme: \"%s\", %s сектора %llu: ошибка %x\n", d.model, write ? "запись" : "чтение", lba, st);
    return st == 0;
}

bool rw(int disk, u64 lba, u8* p, u32 count, bool write) {
    if (disk < 0 || disk >= g_ndisk) return false;
    Disk& d = g_disk[disk];
    if (lba > d.sectors || count > d.sectors - lba) return false;
    Guard g(*d.c);
    const u32 per = 1u << (d.shift - 9);                    // секторов по 512 в секторе диска
    while (count) {
        u32 head = (u32)(lba % per), n = d.c->maxBytes / 512 - head;
        if (n > count) n = count;
        u32 blocks = (head + n + per - 1) / per;
        bool part = head || (head + n) % per;
        u8* at = d.c->buf + head * 512;
        if (!write || part) { if (!xfer(d, lba / per, blocks, false)) return false; }
        if (write) { memcpy(at, p, (u64)n * 512); if (!xfer(d, lba / per, blocks, true)) return false; }
        else memcpy(p, at, (u64)n * 512);
        lba += n; p += (u64)n * 512; count -= n;
    }
    return true;
}
}

bool init() {
    pci::Device devs[MAX_CTRL];
    int n = pci::findAll(0x01, 0x08, 0x02, devs, MAX_CTRL);
    for (int i = 0; i < n; ++i) start(devs[i]);
    return g_ndisk > 0;
}

int  diskCount() { return g_ndisk; }
u64  diskSectors(int i) { return i >= 0 && i < g_ndisk ? g_disk[i].sectors : 0; }
u32  diskSector(int i) { return i >= 0 && i < g_ndisk && g_disk[i].shift != 9 ? 1u << g_disk[i].shift : 0; }
const char* diskModel(int i) { return i >= 0 && i < g_ndisk ? g_disk[i].model : ""; }
bool diskRead(int i, u64 lba, void* buf, u32 count) { return rw(i, lba, static_cast<u8*>(buf), count, false); }
bool diskWrite(int i, u64 lba, const void* buf, u32 count) { return rw(i, lba, static_cast<u8*>(const_cast<void*>(buf)), count, true); }

void shutdown() {
    for (int i = 0; i < g_nctrl; ++i) {
        Ctrl& c = g_ctrl[i];
        if (c.dead) continue;
        Guard g(c);
        wr(c, R_CC, (rd(c, R_CC) & ~(3u << 14)) | CC_SHN);
        for (int ms = 0; ms < 3000 && (rd(c, R_CSTS) & CSTS_SHST) != CSTS_SHDONE; ++ms) pit::spinMs(1);
        c.dead = true;
    }
}
}

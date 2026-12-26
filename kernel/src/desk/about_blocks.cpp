// ЫвакОС - "О системе": схема блоков, драйверы и история версий.
#include "about.hpp"
#include "../names.hpp"
#include "../drivers/pci.hpp"
#include "../lib/string.h"

namespace yvak::desk::about {
namespace {

constexpr Color INK_DARK = rgb(0x161B26);

// Слои схемы от ядра наружу. Ыдро рисуется отдельно, сверху.
struct Layer { const char* name; Color color; const char* ids[6]; };
constexpr Layer LAYERS[] = {
    { "Сердце",    rgb(0xF2B229), { "sched", "mem", "guard", "fs", "journal" } },
    { "Железо",    rgb(0x22AFC4), { "port", "holst", "gpu", "zvuk", "svyaz" } },
    { "Экран",     rgb(0x3DBE7E), { "ykran", "kit", "cabinet", "media", "zapusk" } },
    { "Языки",     rgb(0xA98BF0), { "yscript", "cc", "python", "js", "engine" } },
    { "Программы", rgb(0xF07A5A), { "shell", "api", "paket", "yvaks", "razum", "gram" } },
};
constexpr int TILE_H = 54, ROW_GAP = 26, GAP = 10;

int indexOf(const char* id) {
    for (int i = 0; i < names::COUNT; ++i) if (!strcmp(names::BLOCKS[i].id, id)) return i;
    return 0;
}

void tile(Painter& p, Rect r, const names::Block& b, Color c, bool sel) {
    const Theme& t = theme();
    if (sel) r = r.offset(-2, -2);
    p.fillRound(r.offset(sel ? 6 : 4, sel ? 6 : 4), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, c);
    p.strokeRound(r, RADIUS_S, sel ? 3.5f : 2, t.ink);
    const Fonts& F = fonts();
    // Длинные имена (Ывак-Бортжурнал) мельче, чтобы влезли целиком.
    const Face* nf = textWidth(F.bold, b.name) <= r.w - 12 ? F.bold : font(13, 700);
    p.textIn(Rect(r.x + 6, r.y + 6, r.w - 12, 24), b.name, nf, INK_DARK, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(r.x + 6, r.y + 28, r.w - 12, 20), b.latin, F.small, withAlpha(INK_DARK, 170), AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
}

// Огонёк на шине: бежит сверху вниз, показывает, что блоки живые.
void spark(Painter& p, float x, float y, Color c) {
    p.fillCircle(x, y, 7, withAlpha(c, 70));
    p.fillCircle(x, y, 4, c);
}

int detailCard(Painter& p, int x, int y, int w, int sel) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    const names::Block& b = names::BLOCKS[sel];
    Rect r(x, y, w, 150);
    p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, t.card);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    int tx = x + 22;
    p.text(tx, y + 16, b.name, font(30, 800), t.text);
    p.text(tx + textWidth(font(30, 800), b.name) + 14, y + 28, b.latin, F.body, t.textDim);
    p.textWrap(Rect(tx, y + 62, w - 44, 26), b.what, F.bodyMed, t.text, 22);
    char line[160] = {};
    cat(line, "С версии ", 160); cat(line, b.since, 160);
    unsigned n = blockLines(b.id);
    if (n) { cat(line, ", строк кода: ", 160); catGrouped(line, n, 160); }
    p.text(tx, y + 94, line, F.body, t.textDim);
    char code[120] = {};
    cat(code, "В исходниках: ", 120); cat(code, b.code, 120);
    p.textIn(Rect(tx, y + 116, w - 44, 22), code, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    return r.h;
}
}

int pageDevice(Painter& p, int x, int y, int w, int sel, Rect* hits, u64 t) {
    const Theme& th = theme();
    const Fonts& F = fonts();
    int y0 = y;
    p.textWrap(Rect(x, y, w, 44), "Из чего собрана ЫвакОС. В центре Ыдро, вокруг блоки, которые на нём живут. "
               "Нажми на блок, чтобы узнать, что он делает.", F.body, th.textDim, 22);
    y += 56;

    int tw = (w - GAP * 5) / 6;
    int busX = x + w / 2;
    // Ыдро сверху.
    Rect core(busX - imax(tw, 180) / 2, y, imax(tw, 180), TILE_H + 6);
    int coreIdx = indexOf("kernel");
    y += core.h + ROW_GAP;

    int busTop = core.bottom(), busBottom = busTop;
    int rowY[5];
    for (int li = 0; li < 5; ++li) {
        rowY[li] = y;
        y += 22 + 12 + TILE_H + ROW_GAP;
    }
    busBottom = rowY[4] + 22;
    p.fill(Rect(busX - 1, busTop, 3, busBottom - busTop), th.ink);
    // Три огонька на шине, по очереди. Рисуются до плиток: под плиткой их не видно.
    int len = busBottom - busTop;
    if (len > 0)
        for (int k = 0; k < 3; ++k) {
            int pos = (int)((t / 6 + (u64)(k * len / 3)) % (u64)len);
            spark(p, (float)busX + 0.5f, (float)(busTop + pos), th.accent);
        }

    for (int li = 0; li < 5; ++li) {
        const Layer& L = LAYERS[li];
        int n = 0;
        while (n < 6 && L.ids[n]) ++n;
        // В рядах по пять плитки шире: Ывак-Бортжурнал и Ындекс-Движок влезают целиком.
        int rtw = imin(170, (w - GAP * (n - 1)) / n);
        int rowW = n * rtw + (n - 1) * GAP;
        int rx = busX - rowW / 2;
        int ly = rowY[li];
        p.text(x, ly - 2, L.name, F.small, th.textDim);
        int hy = ly + 22;
        p.fill(Rect(rx + rtw / 2, hy - 1, rowW - rtw, 3), th.ink);
        for (int k = 0; k < n; ++k) {
            int bi = indexOf(L.ids[k]);
            Rect r(rx + k * (rtw + GAP), hy + 12, rtw, TILE_H);
            p.fill(Rect(r.x + rtw / 2 - 1, hy, 3, 12), th.ink);
            hits[bi] = r;
            tile(p, r, names::BLOCKS[bi], L.color, bi == sel);
        }
    }
    hits[coreIdx] = core;
    {
        // Ыдро крупнее остальных и в цвете темы.
        Rect r = core;
        bool s = sel == coreIdx;
        if (s) r = r.offset(-2, -2);
        p.fillRound(r.offset(s ? 7 : 5, s ? 7 : 5), RADIUS_S, th.hardShadow);
        p.fillRound(r, RADIUS_S, th.accent);
        p.strokeRound(r, RADIUS_S, s ? 3.5f : 2.5f, th.ink);
        p.textIn(Rect(r.x, r.y + 6, r.w, 30), "Ыдро", font(24, 800), th.onAccent, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(r.x, r.y + 36, r.w, 20), "ядро системы", F.small, th.onAccent, AL_CENTER | AL_VCENTER);
    }
    y += 4;
    y += detailCard(p, x, y, w, sel) + 24;
    return y - y0;
}

namespace {
struct Dev { u8 bus, slot, fn, cls, sub, pif; u16 ven, dev; };
constexpr int MAX_DEVS = 96;
Dev g_devs[MAX_DEVS];
int g_ndev = -1;

// Шина PCI опрашивается один раз: в виртуалке каждое чтение порта дорогое.
void scan() {
    g_ndev = 0;
    for (int bus = 0; bus < 256; ++bus)
        for (int slot = 0; slot < 32; ++slot)
            for (int fn = 0; fn < 8; ++fn) {
                u32 id = pci::read32((u8)bus, (u8)slot, (u8)fn, 0);
                if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                u32 cls = pci::read32((u8)bus, (u8)slot, (u8)fn, 8);
                if (g_ndev < MAX_DEVS)
                    g_devs[g_ndev++] = { (u8)bus, (u8)slot, (u8)fn, (u8)(cls >> 24), (u8)(cls >> 16), (u8)(cls >> 8),
                                         (u16)(id & 0xFFFF), (u16)(id >> 16) };
                if (fn == 0 && !((pci::read32((u8)bus, (u8)slot, 0, 0x0C) >> 16) & 0x80)) break;
            }
}

const char* vendorName(u16 v) {
    switch (v) {
    case 0x8086: return "Intel";
    case 0x10DE: return "NVIDIA";
    case 0x1002: case 0x1022: return "AMD";
    case 0x10EC: return "Realtek";
    case 0x168C: return "Atheros";
    case 0x14E4: return "Broadcom";
    case 0x1B21: return "ASMedia";
    case 0x1912: return "Renesas";
    case 0x1106: return "VIA";
    case 0x197B: return "JMicron";
    case 0x1180: return "Ricoh";
    case 0x1217: return "O2 Micro";
    case 0x104C: return "Texas Instruments";
    case 0x144D: return "Samsung";
    case 0x15B7: return "SanDisk";
    case 0x1987: return "Phison";
    case 0x1C5C: return "SK hynix";
    case 0x1B36: case 0x1AF4: return "QEMU";
    case 0x1234: return "QEMU";
    case 0x15AD: return "VMware";
    case 0x80EE: return "VirtualBox";
    case 0x13F6: return "C-Media";
    default: return "?";
    }
}

const char* className(const Dev& d) {
    switch (d.cls) {
    case 0x01: return d.sub == 0x06 ? "диск SATA" : d.sub == 0x08 ? "диск NVMe" : d.sub == 0x01 ? "диск IDE" : "накопитель";
    case 0x02: return d.sub == 0x80 ? "Wi-Fi" : "сеть";
    case 0x03: return "видеокарта";
    case 0x04: return d.sub == 0x03 ? "звук HDA" : "мультимедиа";
    case 0x06: return "мост";
    case 0x07: return "связь";
    case 0x08: return "системное";
    case 0x0C: return d.sub == 0x03 ? (d.pif == 0x30 ? "USB 3 (xHCI)" : d.pif == 0x20 ? "USB 2 (EHCI)" : d.pif == 0x00 ? "USB 1 (UHCI)" : "USB")
                    : d.sub == 0x05 ? "SMBus" : "шина";
    case 0x0D: return "радио";
    case 0x11: return "датчики";
    default: return "прочее";
    }
}

enum { DRV_OURS, DRV_NONE_NEEDED, DRV_MISSING };

// Кто из наших блоков держит устройство. Честно: если драйвера нет, так и пишем.
const char* driverFor(const Dev& d, int& state) {
    state = DRV_OURS;
    switch (d.cls) {
    case 0x01:
        if (d.sub == 0x06) return "ЫвакФС: AHCI";
        if (d.sub == 0x01) return "ЫвакФС: ATA";
        break;
    case 0x02:
        if (d.ven == 0x8086 && d.sub == 0x00) return "Ывак-Связь: e1000";
        if (d.ven == 0x8086 && d.sub == 0x80 && d.dev >= 0x08B1 && d.dev <= 0x08B4) return "Ывак-Связь: iwlwifi";
        if (d.ven == 0x10EC && d.dev == 0x8125) return "Ывак-Связь: rtl8125";
        if (d.ven == 0x10EC && d.dev == 0x8168) return "Ывак-Связь: rtl8168";
        if (d.ven == 0x168C && d.dev >= 0x0030 && d.dev <= 0x0036) return "Ывак-Связь: ath9k";
        break;
    case 0x03:
        if (d.ven == 0x10DE) return "ЫвакГП: NVIDIA";
        state = DRV_NONE_NEEDED;
        return "Ыхолст: кадр от прошивки";
    case 0x04:
        if (d.sub == 0x03) return "ЫвакЗвук: HDA";
        break;
    case 0x0C:
        if (d.sub == 0x03 && d.pif == 0x30) return "ЫвакПорт: xHCI";
        if (d.sub == 0x03 && d.pif == 0x20) return "ЫвакПорт: EHCI";
        if (d.sub == 0x03 && d.pif == 0x00) return "ЫвакПорт: UHCI";
        if (d.sub == 0x05) { state = DRV_NONE_NEEDED; return "не нужен"; }
        break;
    case 0x06: case 0x08: case 0x11:
        state = DRV_NONE_NEEDED;
        return "не нужен";
    }
    state = DRV_MISSING;
    return "драйвера пока нет";
}

void hex(char* d, u32 v, int digits, int cap) {
    const char hx[] = "0123456789abcdef";
    char b[12]; int k = 0;
    for (int s = (digits - 1) * 4; s >= 0; s -= 4) b[k++] = hx[(v >> s) & 15];
    b[k] = 0;
    cat(d, b, cap);
}
}

int pageDrivers(Painter& p, int x, int y, int w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    if (g_ndev < 0) scan();
    int y0 = y;
    int ours = 0, missing = 0;
    for (int i = 0; i < g_ndev; ++i) {
        int s; driverFor(g_devs[i], s);
        if (s == DRV_OURS) ++ours; else if (s == DRV_MISSING) ++missing;
    }
    char head[128] = {};
    cat(head, "На шине PCI устройств: ", 128); catNum(head, (u64)g_ndev, 128);
    cat(head, ". Наши драйверы держат ", 128); catNum(head, (u64)ours, 128);
    cat(head, ", без драйвера ", 128); catNum(head, (u64)missing, 128); cat(head, ".", 128);
    p.textWrap(Rect(x, y, w, 44), head, F.body, t.textDim, 22);
    y += 44;

    int rowH = 34;
    Rect card(x, y, w, 52 + g_ndev * rowH + 8);
    p.fillRound(card.offset(5, 5), RADIUS_S, t.hardShadow);
    p.fillRound(card, RADIUS_S, t.card);
    p.strokeRound(card, RADIUS_S, 2, t.ink);
    int cAddr = x + 40, cDev = x + 130, cDrv = x + w * 55 / 100;
    p.text(cAddr, y + 16, "Адрес", F.bold, t.text);
    p.text(cDev, y + 16, "Устройство", F.bold, t.text);
    p.text(cDrv, y + 16, "Драйвер", F.bold, t.text);
    p.fill(Rect(x, y + 48, w, 2), t.ink);
    for (int i = 0; i < g_ndev; ++i) {
        const Dev& d = g_devs[i];
        int ry = y + 56 + i * rowH;
        int st;
        const char* drv = driverFor(d, st);
        Color dot = st == DRV_OURS ? rgb(0x3DBE7E) : st == DRV_MISSING ? rgb(0xF07A5A) : t.textFaint;
        p.fillCircle((float)(x + 22), (float)(ry + 13), 6, dot);
        char a[16] = {};
        hex(a, d.bus, 2, 16); cat(a, ":", 16); hex(a, d.slot, 2, 16); cat(a, ".", 16); catNum(a, d.fn, 16);
        p.textIn(Rect(cAddr, ry, 90, 26), a, F.mono, t.textDim, AL_LEFT | AL_VCENTER);
        char dv[96] = {};
        cat(dv, vendorName(d.ven), 96); cat(dv, " ", 96); cat(dv, className(d), 96);
        cat(dv, "  ", 96); hex(dv, d.ven, 4, 96); cat(dv, ":", 96); hex(dv, d.dev, 4, 96);
        p.textIn(Rect(cDev, ry, cDrv - cDev - 12, 26), dv, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(cDrv, ry, x + w - cDrv - 14, 26), drv, st == DRV_OURS ? F.bodyMed : F.body,
                 st == DRV_OURS ? t.text : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    y += card.h + 24;
    p.textWrap(Rect(x, y, w, 70), "USB-устройства (клавиатуры, мыши, флешки, звук, Wi-Fi RT3070) держит ЫвакПорт, "
               "их список в команде lsusb. Видео без своего драйвера идёт через кадр, "
               "который дала прошивка (GOP или VESA).", F.small, t.textDim, 20);
    y += 70;
    return y - y0;
}

int pageHistory(Painter& p, int x, int y, int w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    int y0 = y;
    p.text(x, y, "Как всё начиналось", F.header, t.text);
    y += 50;
    static const char* H[] = {
        "0.1 - Загрузка через Limine, кадровый буфер, свой шрифт с кириллицей.",
        "0.2 - Прерывания, клавиатура US+RU, мышь, первое окно \"Терминал ЫвакОС\".",
        "0.3 - Память и многозадачность: Ыпамять и ЫвакСмена.",
        "0.4 - Рабочий стол, файлы, ЫвакШелл, кольцо 3, диск AHCI.",
        "0.5 - Ыскрипт, ЫвакСС, языковая модель Разум прямо в ядре.",
        "0.6-0.9 - Постоянная ФС, ЫвакАПИ для своих программ, игры, PCI.",
        "0.10-0.12 - USB (ЫвакПорт), обои, звук (ЫвакЗвук), первый запуск.",
        "1.0 \"Брусок\" - Новый рабочий стол Ывак-Кабинет, Ыкран, родное разрешение.",
        "1.1 - Ывак-Связь: TCP/IP, HTTPS, браузер. ЫвакОС вышла в интернет.",
        "1.2-1.3 - Realtek 2,5 Гбит, Wi-Fi, несколько мониторов, Ыпакет, Ывакграм.",
        "1.4-1.7 - ЫвакГП: свой драйвер NVIDIA, GSP, второй монитор, копировщик.",
        "1.8 - Сенсорные панели, свой микшер, API программ второй версии.",
        "1.9 - Ыпитон, слой Ывакс с WebKit, многоядерность, ночной свет.",
        "1.9.5 - Терминал Linux и Claude Code, VPN, Ывак-Бортжурнал.",
        "1.9.6 - Сборки: одно ядро, девять образов.",
        "1.9.7 - Ядро получило имя Ыдро, у блоков свои имена, несколько пользователей.",
        "2.0 \"Брусок\" - Релиз, 26 декабря 2026.",
    };
    constexpr int NH = (int)(sizeof(H) / sizeof(H[0]));
    // Последняя точка - релиз, он впереди. Текущая версия - предпоследняя.
    for (int i = 0; i < NH; ++i) {
        bool now = i == NH - 2, next = i == NH - 1;
        Rect dot(x, y + 4, 22, 22);
        if (!next) p.fillRound(dot.offset(2, 2), 5, t.hardShadow);
        p.fillRound(dot, 5, now ? t.accent : next ? t.window : t.card);
        p.strokeRound(dot, 5, 2, next ? t.textFaint : t.ink);
        if (i < NH - 1) p.fill(Rect(x + 10, y + 28, 2, 38), i == NH - 2 ? t.textFaint : t.ink);
        int h = p.textWrap(Rect(x + 40, y + 2, w - 40, 60), H[i], now ? F.bold : F.body, next ? t.textDim : t.text, 22);
        y += imax(66, h + 22);
    }
    return y - y0;
}

}

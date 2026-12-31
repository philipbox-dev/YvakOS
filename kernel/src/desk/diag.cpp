// ЫвакОС - проверка оборудования при загрузке. Показывает одним экраном, что
// нашлось, а что нет: шина USB, диски и разделы, системный раздел, Wi-Fi.
// Нужна, чтобы не перезагружаться десять раз ради одной строки в журнале.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "desk.hpp"
#include "fileutil.hpp"
#include "diag.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"
#include "../fs/part.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../net/wificard.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int CAP = 64 * 1024;

char* g_buf = nullptr;
int g_len = 0;

void put(const char* s) { s = ui::locale::part(s);
    if (!g_buf || !s) return;
    for (; *s && g_len < CAP - 1; ++s) g_buf[g_len++] = *s;
    g_buf[g_len] = 0;
}
void putNum(u64 v) {
    char t[24]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    char r[24]; int j = 0; while (k) r[j++] = t[--k]; r[j] = 0;
    put(r);
}
void putHex(u64 v, int digits) {
    char r[20]; const char* d = "0123456789abcdef";
    for (int i = 0; i < digits; ++i) r[i] = d[(v >> ((digits - 1 - i) * 4)) & 0xF];
    r[digits] = 0;
    put(r);
}
void putSize(u64 bytes) {
    if (bytes >= 1024ull * 1024 * 1024) { putNum(bytes / (1024ull * 1024 * 1024)); put(" ГиБ"); }
    else if (bytes >= 1024 * 1024) { putNum(bytes / (1024 * 1024)); put(" МиБ"); }
    else { putNum(bytes / 1024); put(" КиБ"); }
}
void line(const char* s) { put(s); put("\n"); }
void mark(bool ok, const char* s) { put(ok ? "  [да]  " : "  [нет] "); line(s); }

bool contains(const char* s, int len, const char* needle) {
    int n = (int)strlen(needle);
    for (int i = 0; i + n <= len; ++i) {
        int k = 0;
        while (k < n && s[i + k] == needle[k]) ++k;
        if (k == n) return true;
    }
    return false;
}

void athLine(const char* s) { put("  "); line(s); }

void collectUsb() {
    line("ШИНА USB");
    int legacy = xhci::legacyControllers();
    put("  контроллеров USB 2.0 и старее: "); putNum((u64)legacy);
    line(legacy ? (usb2::controllers() ? " (свой драйвер EHCI/UHCI)" : " (их порты видны, только если xHCI забрал их себе)") : "");
    {
        static char u2[2048];
        if (usb2::summary(u2, sizeof(u2))) put(u2);
    }
    put("  устройств на xHCI: "); putNum((u64)xhci::devices()); line("");

    int disks = 0;
    for (int i = 0; i < xhci::usbMaxDisks(); ++i) {
        if (!xhci::usbDiskAt(i)) continue;
        ++disks;
        put("  накопитель "); putNum((u64)i); put(": ");
        put(xhci::usbDiskVendor(i)); put(" "); put(xhci::usbDiskProduct(i));
        put(", "); putSize(xhci::usbDiskBlocks(i) * 512ull); line("");
    }
    mark(disks > 0, disks > 0 ? "флешка найдена" : "флешки на шине USB нет");
    line("");
}

void collectUsbLog() {
    line("ПОДРОБНО ПРО USB (что делал драйвер на каждом порту)");
    const char* t = xhci::dbgText();
    if (!t || !t[0]) { line("  драйвер ничего не записал"); line(""); return; }
    int start = 0;
    for (int i = 0;; ++i) {
        if (t[i] && t[i] != '\n') continue;
        if (i > start) {
            put("  ");
            for (int j = start; j < i && g_len < CAP - 1; ++j) g_buf[g_len++] = t[j];
            g_buf[g_len] = 0;
            line("");
        }
        if (!t[i]) break;
        start = i + 1;
    }
    line("");
}

void collectDisks() {
    line("ДИСКИ И РАЗДЕЛЫ");
    int sys = blk::systemDev();
    bool anyYvak = false;
    for (int d = 0; d < blk::MAX_DEV; ++d) {
        blk::Info bi = blk::info(d);
        if (!bi.present) continue;
        put("  диск "); putNum((u64)d); put(" ("); put(blk::kindName(bi.kind)); put("): ");
        put(bi.model); put(", "); putSize(bi.sectors * 512ull);
        if (d == sys) put(", системный");
        line("");
        part::Part ps[part::MAX_PARTS];
        int np = part::scan(d, ps, part::MAX_PARTS);
        put("    таблица "); put(part::tableName(d)); put(", разделов "); putNum((u64)np); line("");
        for (int i = 0; i < np; ++i) {
            put("    раздел "); putNum((u64)ps[i].index); put(" \""); put(ps[i].name); put("\", ");
            putSize(ps[i].count * 512ull); put(", ФС "); putNum((u64)ps[i].fs);
            if (ps[i].esp) put(", EFI");
            if (ps[i].yvak) { put(", это YVAK"); anyYvak = true; }
            line("");
        }
    }
    mark(anyYvak, anyYvak ? "раздел YVAK на месте" : "раздела YVAK не видно");
    mark(fs::mounted(), fs::mounted() ? "система пишет файлы на раздел"
                                      : "система работает только в памяти, после выключения всё забудется");
    line("");
}

void collectWifi() {
    line("WI-FI");
    if (!net::wificard::present()) {
        mark(false, "карта Wi-Fi не найдена");
        line("");
        return;
    }
    net::wificard::info(athLine);
    line("");
}

void collectLog() {
    line("ЖУРНАЛ ЯДРА (только про USB, диски и Wi-Fi)");
    static const char* KEYS[] = { "xhci", "usb", "USB", "YVAK", "ath9k", "iwn:", "iwx:", "wifi:", "blk", "дом:" };
    const char* t = klog::text();
    if (!t) { line("  журнал пуст"); return; }
    int start = 0, i = 0;
    for (;; ++i) {
        if (t[i] && t[i] != '\n') continue;
        int len = i - start;
        if (len > 0) {
            bool hit = false;
            for (const char* k : KEYS) if (contains(t + start, len, k)) { hit = true; break; }
            if (hit) {
                put("  ");
                for (int j = 0; j < len && g_len < CAP - 1; ++j) g_buf[g_len++] = t[start + j];
                g_buf[g_len] = 0;
                line("");
            }
        }
        if (!t[i]) break;
        start = i + 1;
    }
}

void build() {
    if (!g_buf) g_buf = static_cast<char*>(heap::kmalloc(CAP));
    if (!g_buf) return;
    g_len = 0; g_buf[0] = 0;
    collectUsb();
    collectDisks();
    collectUsbLog();
    collectWifi();
    collectLog();
}

int countLines() {
    int n = 1;
    for (int i = 0; i < g_len; ++i) if (g_buf[i] == '\n') ++n;
    return n;
}

class Diag : public Form {
public:
    int scroll = 0;
    int lines = 0;
    Button* again;
    Button* wifi;
    Button* usb;
    Button* save;
    Button* go;
    Button* off;
    char note[120] = {};

    Diag() : Form("Проверка оборудования", wm::screenW(), wm::screenH(),
                  WF_POPUP | WF_TOPMOST | WF_NOTASKBAR | WF_NOSHADOW) {
        frame = Rect(0, 0, wm::screenW(), wm::screenH());
        radius = 0;
        Diag* self = this;
        again = add(new Button("Проверить ещё раз", BTN_SECONDARY, "refresh-cw"));
        again->onClick = [self]() { build(); self->refresh("Проверил ещё раз."); };
        wifi = add(new Button("Включить Wi-Fi", BTN_SECONDARY, "wifi"));
        wifi->onClick = [self]() {
            bool ok = net::wificard::start();
            build();
            self->refresh(ok ? "Wi-Fi включён. Сети видны в Настройках и на панели." : "Wi-Fi: включить не вышло, смотри строки ath9k, iwn или iwx.");
        };
        usb = add(new Button("Искать флешку", BTN_SECONDARY, "usb"));
        usb->onClick = [self]() {
            xhci::rescanFor(3000);
            build();
            self->refresh(xhci::usbDiskPresent() ? "Флешка нашлась." : "Флешку так и не видно.");
        };
        save = add(new Button("Сохранить отчёт", BTN_SECONDARY, "save"));
        save->onClick = [self]() { self->saveReport(); };
        off = add(new Button("Больше не показывать", BTN_GHOST, "x"));
        off->onClick = [self]() { setCfgInt("diag.boot", 0); self->finish(); };
        go = add(new Button("Продолжить", BTN_PRIMARY, "arrow-right"));
        go->onClick = [self]() { self->finish(); };
        setTimer(1000);
        layout();
    }

    void refresh(const char* msg) {
        scopy(note, msg, sizeof(note));
        lines = countLines();
        scroll = 0;
        invalidate();
    }

    static void scopy(char* d, const char* s, int cap) {
        int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
        d[i] = 0;
    }

    void saveReport() {
        fs::Node* dir = homeDir() ? homeDir() : fs::root();
        fs::Node* f = fs::find(dir, "проверка.txt");
        if (!f) f = fs::createFile(dir, "проверка.txt");
        if (!f || f->isDir) { refresh("Не вышло создать файл отчёта."); return; }
        fs::write(f, g_buf, (u64)g_len, false);
        fs::sync();
        refresh(fs::mounted() ? "Отчёт записан: проверка.txt в домашней папке."
                              : "Отчёт записан в память: без раздела он пропадёт после выключения.");
    }

    void finish() {
        close();
        sessionStart();
    }

    void layout() override {
        int y = clientH() - 76;
        int x = 40;
        Button* row[] = { again, usb, wifi, save };
        for (Button* b : row) { b->r = Rect(x, y, 210, 46); x += 222; }
        off->r = Rect(clientW() - 460, y, 230, 46);
        go->r = Rect(clientW() - 210, y, 170, 46);
    }

    Rect textR() const { return Rect(40, 108, clientW() - 80, clientH() - 108 - 96); }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_WHEEL) return;
        scroll -= e.wheel * 3;
        clampScroll();
        invalidate();
    }

    void clampScroll() {
        const Face* f = font(14, REGULAR, MONO);
        int rows = textR().h / lineHeight(f);
        int max = lines - rows;
        if (max < 0) max = 0;
        scroll = iclamp(scroll, 0, max);
    }

    bool onKeyContent(const KeyEvent& e) override {
        const Face* f = font(14, REGULAR, MONO);
        int rows = textR().h / lineHeight(f);
        if (e.key == keyboard::KEY_DOWN) { ++scroll; clampScroll(); invalidate(); return true; }
        if (e.key == keyboard::KEY_UP) { --scroll; clampScroll(); invalidate(); return true; }
        if (e.key == keyboard::KEY_PGDN) { scroll += rows; clampScroll(); invalidate(); return true; }
        if (e.key == keyboard::KEY_PGUP) { scroll -= rows; clampScroll(); invalidate(); return true; }
        return false;
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);

        p.text(40, 28, "Проверка оборудования", font(30, BOLD), t.ink);
        p.text(40, 70, note[0] ? note : "Так выглядит железо с точки зрения системы. Кнопки внизу пробуют ещё раз.",
               font(15, REGULAR), t.textDim);

        Rect tr = textR();
        p.fillRound(tr, RADIUS_L, t.card);
        p.strokeRound(tr, RADIUS_L, 2, t.ink);

        const Face* f = font(14, REGULAR, MONO);
        int lh = lineHeight(f);
        Painter::State st = p.save();
        p.clipRect(tr.inset(12, 10));
        int row = 0, y = tr.y + 10;
        int start = 0;
        for (int i = 0; i <= g_len; ++i) {
            if (i != g_len && g_buf[i] != '\n') continue;
            if (row >= scroll) {
                int yy = y + (row - scroll) * lh;
                if (yy > tr.bottom()) break;
                const char* s = g_buf + start;
                int len = i - start;
                Color c = t.text;
                // Строки с итогом красим: так сразу видно, что не получилось.
                if (contains(s, len, "[нет]")) c = t.danger;
                else if (contains(s, len, "[да]")) c = t.success;
                else if (len && s[0] != ' ') c = t.accent;
                p.text(tr.x + 12, yy, s, f, c, len);
            }
            ++row;
            start = i + 1;
        }
        p.restore(st);
    }
};

Diag* g_diag = nullptr;
}

bool diagEnabled() { return cfgInt("diag.boot", 1) != 0; }

void diagShow() {
    build();
    g_diag = new Diag();
    g_diag->lines = countLines();
    wm::add(g_diag, true);
}
}

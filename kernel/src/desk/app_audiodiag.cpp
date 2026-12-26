// ЫвакОС - стенд проверки звука для панелей Мостех.
// Показывает путь сигнала, состояние HDA и USB Audio, счётчики изохронных пакетов,
// последние строки dmesg и умеет послать в выбранный выход контрольный тон.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../audio/audio.hpp"
#include "../audio/mixer.hpp"
#include "../drivers/board.hpp"
#include "../drivers/hda.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/xhci.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

struct Str {
    char b[512];
    int n = 0;
    Str() { b[0] = 0; }
    Str& s(const char* v) {
        while (v && *v && n < (int)sizeof(b) - 1) b[n++] = *v++;
        b[n] = 0; return *this;
    }
    Str& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < (int)sizeof(t));
        while (k && n < (int)sizeof(b) - 1) b[n++] = t[--k];
        b[n] = 0; return *this;
    }
    Str& x(u32 v, int digits) {
        const char* h = "0123456789abcdef";
        for (int k = digits - 1; k >= 0 && n < (int)sizeof(b) - 1; --k) b[n++] = h[(v >> (k * 4)) & 15];
        b[n] = 0; return *this;
    }
};

constexpr int LOG_LINES = 9;
constexpr int REPORT_CAP = 96 * 1024;
static char g_tone440[48000 * 2];
static char g_tone1000[48000 * 2];
static bool g_tonesReady = false;
static char g_report[REPORT_CAP];

bool has(const char* s, const char* key) {
    if (!s || !key || !*key) return false;
    int n = (int)strlen(key);
    for (int i = 0; s[i]; ++i) {
        int k = 0;
        while (k < n && s[i + k] == key[k]) ++k;
        if (k == n) return true;
    }
    return false;
}

void tone(char* dst, int hz) {
    i16* out = reinterpret_cast<i16*>(dst);
    for (int i = 0; i < 48000; ++i) {
        float phase = 6.283185307f * (float)hz * (float)i / 48000.0f;
        i16 v = (i16)(sinf_(phase) * 10000.0f);
        out[i * 2] = v; out[i * 2 + 1] = v;
    }
}

void ensureTones() {
    if (g_tonesReady) return;
    tone(g_tone440, 440); tone(g_tone1000, 1000);
    g_tonesReady = true;
}

void add(char*& p, const char* s) {
    while (s && *s && p < g_report + REPORT_CAP - 1) *p++ = *s++;
    *p = 0;
}
void addNum(char*& p, u64 v) {
    char t[24]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < (int)sizeof(t));
    while (k && p < g_report + REPORT_CAP - 1) *p++ = t[--k];
    *p = 0;
}
void addHex(char*& p, u32 v, int digits) {
    const char* h = "0123456789abcdef";
    for (int k = digits - 1; k >= 0 && p < g_report + REPORT_CAP - 1; --k) *p++ = h[(v >> (k * 4)) & 15];
    *p = 0;
}
void addLine(char*& p, const char* s) { add(p, s); add(p, "\n"); }

int reportNow() {
    char* p = g_report;
    addLine(p, "ЫвакОС: подробная диагностика звука");
    add(p, "Плата: "); addLine(p, board::name());
    add(p, "Мостех: "); addLine(p, board::mostech() ? "да" : "нет/не определён");
    add(p, "Фактический выход: "); addLine(p, audio::output() == audio::OUT_USB ? "USB Audio" : "HDA/cAVS");
    add(p, "Громкость: "); addNum(p, (u64)audio::volume()); add(p, audio::muted() ? "% (ВЫКЛЮЧЕН)": "%\n");
    if (audio::muted()) addLine(p, "Внимание: общий mute включён");

    addLine(p, "\n--- HDA / cAVS ---");
    add(p, "Контроллеров: "); addNum(p, (u64)hda::deviceCount()); add(p, ", готов: "); addLine(p, hda::ready() ? "да" : "нет");
    for (int i = 0; i < hda::deviceCount(); ++i) {
        add(p, "  "); addNum(p, (u64)i); add(p, ": "); addLine(p, hda::deviceName(i));
    }
    add(p, "Драйвер: "); addLine(p, hda::name());
    add(p, "Текущий контроллер: "); addNum(p, (u64)(hda::currentDevice() < 0 ? 0 : hda::currentDevice()));
    add(p, ", кодек 0x"); addHex(p, hda::codecVendor(), 8); add(p, ", pin "); addNum(p, (u64)(hda::outputPin() < 0 ? 0 : hda::outputPin()));
    add(p, ", DAC "); addNum(p, (u64)(hda::outputDac() < 0 ? 0 : hda::outputDac())); add(p, "\n");
    add(p, "Задержка: "); addNum(p, hda::latencyMs()); add(p, " мс, HDA underruns: "); addNum(p, hda::underruns()); add(p, "\n");
    add(p, "Регистры GCTL/STATESTS/SDCTL: 0x"); addHex(p, hda::dbg(0), 8); add(p, " / 0x"); addHex(p, hda::dbg(1), 4); add(p, " / 0x"); addHex(p, hda::dbg(10), 8); add(p, "\n");
    add(p, "LPIB/writePos/fills/кольцо-пик: "); addNum(p, hda::dbg(9)); add(p, " / "); addNum(p, hda::dbg(13)); add(p, " / "); addNum(p, hda::dbg(15)); add(p, " / "); addNum(p, hda::dbg(14)); add(p, "\n");

    addLine(p, "\n--- USB Audio ---");
    if (!xhci::audioPresent()) addLine(p, "USB Audio устройство не найдено");
    else {
        add(p, "Устройство: "); addLine(p, xhci::audioName());
        add(p, "Формат: "); addNum(p, xhci::audioRate()); add(p, " Гц, каналов "); addNum(p, (u64)xhci::audioChannels()); add(p, "\n");
        add(p, "Пакетов отправлено: "); addNum(p, xhci::audioPackets()); add(p, ", underruns: "); addNum(p, xhci::audioUnderruns()); add(p, ", ошибок: "); addNum(p, xhci::audioErrors()); add(p, "\n");
        addLine(p, xhci::audioErrors() || xhci::audioUnderruns() ? "USB Audio: есть ошибки, см. журнал ниже" : "USB Audio: изохронный поток без ошибок");
    }

    addLine(p, "\n--- Микшер ---");
    audio::mixer::Info streams[audio::mixer::MAX_STREAMS];
    int ns = audio::mixer::list(streams, audio::mixer::MAX_STREAMS);
    add(p, "Потоков: "); addNum(p, (u64)ns); add(p, ", limiter: "); addNum(p, audio::mixer::limited()); add(p, "\n");
    for (int i = 0; i < ns; ++i) {
        add(p, "  "); add(p, streams[i].name); add(p, ": "); addNum(p, streams[i].rate); add(p, " Гц, "); addNum(p, streams[i].channels); add(p, " ch, очередь "); addNum(p, streams[i].queued);
        add(p, ", peak "); addNum(p, (u64)(streams[i].peak < 0 ? -streams[i].peak : streams[i].peak)); add(p, ", underruns "); addNum(p, streams[i].underruns); add(p, "\n");
    }

    addLine(p, "\n--- Журнал USB/HDA/audio ---");
    const char* log = klog::text();
    if (log) {
        int start = 0;
        for (int i = 0;; ++i) {
            if (log[i] && log[i] != '\n') continue;
            int len = i - start;
            if (len > 0) {
                char line[256]; int n = len < (int)sizeof(line) - 1 ? len : (int)sizeof(line) - 1;
                for (int j = 0; j < n; ++j) line[j] = log[start + j]; line[n] = 0;
                if (has(line, "usb") || has(line, "USB") || has(line, "hda") || has(line, "HDA") || has(line, "audio") || has(line, "звук")) addLine(p, line);
            }
            if (!log[i]) break;
            start = i + 1;
        }
    }
    addLine(p, "\n--- Полный xHCI debug ---"); addLine(p, xhci::dbgText());
    return (int)(p - g_report);
}

class AudioDiag : public Window {
    char msg_[160] = "Подключите USB-устройство и нажмите тестовый тон.";
    char logs_[LOG_LINES][220] = {};
    int nlogs_ = 0;

    void copy(char* d, const char* s, int cap) {
        int n = 0; if (s) while (s[n] && n < cap - 1) { d[n] = s[n]; ++n; } d[n] = 0;
    }
    void logRefresh() {
        nlogs_ = 0;
        const char* log = klog::text();
        if (!log) return;
        int start = 0;
        for (int i = 0;; ++i) {
            if (log[i] && log[i] != '\n') continue;
            int len = i - start;
            if (len > 0) {
                char line[220]; int n = len < (int)sizeof(line) - 1 ? len : (int)sizeof(line) - 1;
                for (int j = 0; j < n; ++j) line[j] = log[start + j]; line[n] = 0;
                if (has(line, "usb") || has(line, "USB") || has(line, "hda") || has(line, "HDA") || has(line, "audio") || has(line, "звук")) {
                    if (nlogs_ < LOG_LINES) copy(logs_[nlogs_++], line, sizeof(logs_[0]));
                    else { for (int k = 1; k < LOG_LINES; ++k) copy(logs_[k - 1], logs_[k], sizeof(logs_[0])); copy(logs_[LOG_LINES - 1], line, sizeof(logs_[0])); }
                }
            }
            if (!log[i]) break;
            start = i + 1;
        }
    }
    Rect button(int i) const {
        int gap = 8, w = (clientW() - 36 - gap * 5) / 6;
        return Rect(18 + i * (w + gap), clientH() - 62, w, 44);
    }
    void setMsg(const char* s) { copy(msg_, s, sizeof(msg_)); invalidate(); }
    void drawLine(Painter& p, int& y, int x, int w, const char* s, const Face* f, Color c) {
        p.textIn(Rect(x, y, w, 21), s, f, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS); y += 22;
    }
    void card(Painter& p, Rect r, const char* title) {
        const Theme& t = theme();
        p.fillRound(r, 12, t.card);
        p.textIn(Rect(r.x + 16, r.y + 10, r.w - 32, 24), title, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER);
    }
    void testTone(int hz) {
        ensureTones();
        const i16* data = reinterpret_cast<const i16*>(hz == 440 ? g_tone440 : g_tone1000);
        int id = audio::mixer::openSample(hz == 440 ? "тест 440 Гц" : "тест 1 кГц", data, 48000, 48000, 2, audio::mixer::CAT_SYSTEM);
        if (id < 0) setMsg("Не удалось открыть тестовый поток микшера.");
        else { audio::setMuted(false); setMsg(hz == 440 ? "Отправлен тон 440 Гц на выбранный выход." : "Отправлен тон 1 кГц на выбранный выход."); }
    }
    void choose(int out) {
        if (out == audio::OUT_USB && !xhci::audioPresent()) { setMsg("USB Audio не найден: переключение не выполнено."); return; }
        if (out == audio::OUT_HDA && !hda::ready()) { setMsg("HDA не готов: переключение не выполнено."); return; }
        audio::setOutput(out); setMsg(out == audio::OUT_USB ? "Выход переключён на USB Audio." : "Выход переключён на HDA/cAVS.");
    }
    void save() {
        int n = reportNow();
        bool ok = writeAll(homeDir(), "audio-diagnostic.txt", g_report, n);
        if (ok) { fs::sync(); setMsg("Полный отчёт сохранён: audio-diagnostic.txt в домашней папке."); }
        else setMsg("Не удалось сохранить отчёт: нет доступной файловой системы.");
    }
public:
    AudioDiag() : Window("Проверка звука", 1200, 780, WF_NORMAL) {
        setIcon("app-settings"); setTimer(300); logRefresh();
    }
    void paint(Painter& p) override {
        const Theme& t = theme(); const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), t.window);
        bool usb = xhci::audioPresent(), hda = hda::ready();
        bool live = (audio::output() == audio::OUT_USB) ? usb : hda;
        Str st; st.s(live ? "ВЫХОД РАБОТАЕТ  ·  " : "ВЫХОД НЕ ГОТОВ  ·  ").s(audio::output() == audio::OUT_USB ? "USB Audio" : "HDA/cAVS");
        if (usb) st.s("  ·  USB: ").s(xhci::audioName());
        p.fillRound(Rect(16, 16, W - 32, 58), 12, live ? t.success : t.danger);
        p.textIn(Rect(32, 16, W - 64, 58), st.b, F.sub, 0xFFFFFFFF, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        int cw = (W - 44) / 2;
        Rect left(16, 88, cw, 216), right(28 + cw, 88, cw, 216);
        card(p, left, "МАРШРУТ И USB AUDIO"); card(p, right, "HDA / cAVS И МИКШЕР");
        int y = left.y + 42; Str a;
        a.s("Фактический выход: ").s(audio::output() == audio::OUT_USB ? "USB Audio" : "HDA/cAVS"); drawLine(p, y, left.x + 16, left.w - 32, a.b, F.mono, live ? t.success : t.danger);
        a = Str(); a.s("USB: ").s(usb ? xhci::audioName() : "не найден"); drawLine(p, y, left.x + 16, left.w - 32, a.b, F.mono, usb ? t.text : t.danger);
        a = Str(); a.s("Параметры: "); if (usb) a.u(xhci::audioRate()).s(" Гц, ").u((u64)xhci::audioChannels()).s(" ch"); else a.s("-"); drawLine(p, y, left.x + 16, left.w - 32, a.b, F.mono, t.text);
        a = Str(); a.s("Пакеты: "); if (usb) a.u(xhci::audioPackets()).s("  underrun ").u(xhci::audioUnderruns()).s("  error ").u(xhci::audioErrors()); else a.s("-"); drawLine(p, y, left.x + 16, left.w - 32, a.b, F.mono, usb && (xhci::audioErrors() || xhci::audioUnderruns()) ? t.danger : t.text);
        a = Str(); a.s("Громкость: ").u((u64)audio::volume()).s(audio::muted() ? "%  MUTE" : "%"); drawLine(p, y, left.x + 16, left.w - 32, a.b, F.mono, audio::muted() ? t.danger : t.text);

        y = right.y + 42; a = Str(); a.s("Плата: ").s(board::name()); drawLine(p, y, right.x + 16, right.w - 32, a.b, F.mono, t.text);
        a = Str(); a.s("HDA: ").u((u64)hda::deviceCount()).s(" контроллеров, ").s(hda ? "готов" : "НЕ ГОТОВ"); drawLine(p, y, right.x + 16, right.w - 32, a.b, F.mono, hda ? t.success : t.danger);
        a = Str(); a.s("Кодек: 0x").x(hda::codecVendor(), 8).s("  pin ").u((u64)(hda::outputPin() < 0 ? 0 : hda::outputPin())).s("  DAC ").u((u64)(hda::outputDac() < 0 ? 0 : hda::outputDac())); drawLine(p, y, right.x + 16, right.w - 32, a.b, F.mono, t.text);
        a = Str(); a.s("Задержка: ").u(hda::latencyMs()).s(" мс  HDA underrun: ").u(hda::underruns()); drawLine(p, y, right.x + 16, right.w - 32, a.b, F.mono, hda::underruns() ? t.warning : t.text);
        audio::mixer::Info streams[audio::mixer::MAX_STREAMS]; int ns = audio::mixer::list(streams, audio::mixer::MAX_STREAMS);
        a = Str(); a.s("Микшер: ").u((u64)ns).s(" потоков  limiter: ").u(audio::mixer::limited()); drawLine(p, y, right.x + 16, right.w - 32, a.b, F.mono, t.text);

        Rect lr(16, 316, W - 32, H - 390); card(p, lr, "ПОСЛЕДНИЕ СТРОКИ USB / HDA / AUDIO  ·  полный отчёт сохраняется кнопкой");
        y = lr.y + 42;
        for (int i = 0; i < nlogs_ && y < lr.bottom() - 10; ++i) drawLine(p, y, lr.x + 16, lr.w - 32, logs_[i], F.mono, has(logs_[i], "ошиб") || has(logs_[i], "error") ? t.danger : t.textDim);
        if (!nlogs_) drawLine(p, y, lr.x + 16, lr.w - 32, "Журнал пока пуст.", F.mono, t.textDim);

        p.textIn(Rect(18, H - 88, W - 36, 20), msg_, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const char* labels[6] = { "Тон 440 Гц", "Тон 1 кГц", "Выход HDA", "Выход USB", "Стоп звук", "Сохранить" };
        for (int i = 0; i < 6; ++i) {
            Rect r = button(i); bool disabled = (i == 2 && !hda) || (i == 3 && !usb);
            Color bg = disabled ? t.divider : (i == 5 ? t.accent : t.card);
            Color fg = disabled ? t.textFaint : (i == 5 ? t.onAccent : t.text);
            p.fillRound(r, 8, bg); p.textIn(r, labels[i], F.bodySemi, fg, AL_CENTER | AL_VCENTER);
        }
    }
    void act(int i) {
        if (i == 0) testTone(440);
        else if (i == 1) testTone(1000);
        else if (i == 2) choose(audio::OUT_HDA);
        else if (i == 3) choose(audio::OUT_USB);
        else if (i == 4) { audio::stopAll(); setMsg("Тестовые звуки остановлены."); }
        else save();
    }
    void onTimer() override { logRefresh(); invalidate(); }
    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_UP && e.button == BTN_LEFT) for (int i = 0; i < 6; ++i) if (button(i).contains(e.x, e.y)) { act(i); return; }
    }
    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == keyboard::K_ESC) { close(); return true; }
        if (e.key == '1') { act(0); return true; }
        if (e.key == '2') { act(1); return true; }
        if (e.key == 'h' || e.key == 'H') { act(2); return true; }
        if (e.key == 'u' || e.key == 'U') { act(3); return true; }
        if (e.key == 's' || e.key == 'S') { act(5); return true; }
        if (e.key == 'x' || e.key == 'X') { act(4); return true; }
        return false;
    }
};
}

Window* launchAudioDiag(const char*) {
    AudioDiag* w = new AudioDiag();
    w->centerOn(nullptr);
    wm::add(w, true);
    wm::toggleMaximize(w);
    return w;
}
}

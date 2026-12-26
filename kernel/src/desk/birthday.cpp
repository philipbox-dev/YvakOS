// ЫвакОС - день рождения: виджет с отсчётом и поздравление в сам день. Возраст нигде не
// показываем. Анимация только внутри своего окна и раз в 50 мс: праздник не должен грузить
// компьютер, на слабой машине конфетти стоит, а поздравление можно отключить совсем.
#include "applist.hpp"
#include "birthday.hpp"
#include "widgets_ext.hpp"
#include "../apps/shell.hpp"
#include "../audio/audio.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
constexpr int WIN_W = 640, WIN_H = 420, FRAME_MS = 50, PIECES = 70, RUN_MS = 20000;
const Color PAPER = rgb(0xFBF7EE), GOLD = rgb(0xF2B229), NIGHT = rgb(0x1D2433), INK_TEXT = rgb(0x203C54), RED = rgb(0xC8392E);
const Color CONFETTI[] = { rgb(0xE04A32), rgb(0x3F7FE0), rgb(0xF2B229), rgb(0x3BB273), rgb(0x9B6BE0) };

bool readBirthday(Birthday& b) { return parseBirthday(cfg("user.birthday", ""), b); }

int plainDays(int n) {
    int tens = n % 100, ones = n % 10;
    if (tens >= 11 && tens <= 14) return 2;
    return ones == 1 ? 0 : ones >= 2 && ones <= 4 ? 1 : 2;
}

class PartyWin;
PartyWin* g_party = nullptr;

class PartyWin : public Window {
public:
    bool jubilee;
    u64 started;

    explicit PartyWin(bool jubilee_) : Window("С праздником", WIN_W, WIN_H, WF_DECOR | WF_NOMAX), jubilee(jubilee_), started(wm::nowMs()) {
        setIcon("sparkles");
        if (!wm::lowPower()) setTimer(FRAME_MS);
    }
    ~PartyWin() override { g_party = nullptr; }
    Color background() const override { return jubilee ? NIGHT : PAPER; }

    void onTimer() override {
        if (wm::nowMs() - started > RUN_MS) { setTimer(0); return; }
        invalidate();
    }

    void paint(Painter& p) override {
        int w = clientW(), h = clientH();
        p.fill(Rect(0, 0, w, h), background());
        paintConfetti(p, w, h);
        // Конфетти красивое, но читать поздравление сквозь него нельзя.
        p.fillRound(Rect(40, h / 2 - 136, w - 80, 216), 18, withAlpha(background(), 225));
        Color main = jubilee ? GOLD : INK_TEXT, soft = jubilee ? PAPER : RED;
        char line[96];
        scopyText(line, userName(), sizeof(line));
        p.iconCentered("sparkles", jubilee ? 64 : 48, Rect(0, h / 2 - 130, w, 70), main);
        p.textIn(Rect(16, h / 2 - 54, w - 32, 56), jubilee ? "С юбилеем!" : "С днём рождения!", font(jubilee ? 44 : 38, 800), main, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(16, h / 2 + 6, w - 32, 34), line, font(24, 600), soft, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(16, h / 2 + 46, w - 32, 26), "Хорошего дня и отличного года!", fonts().body, jubilee ? PAPER : INK_TEXT, AL_CENTER | AL_VCENTER);
    }

private:
    static void scopyText(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void paintConfetti(Painter& p, int w, int h) {
        u32 ms = (u32)(wm::lowPower() ? 0 : wm::nowMs() - started);
        int count = jubilee ? PIECES * 2 : PIECES;
        for (int i = 0; i < count; ++i) {
            u32 seed = (u32)(i + 1) * 2654435761u;
            u32 mixed = (seed ^ (seed >> 15)) * 2246822519u;
            int x = (int)((seed >> 8) % (u32)w);
            int speed = 40 + (int)((mixed >> 3) % 70);
            int y = (int)(((mixed >> 11) % 1000) * (u32)h / 1000 + (u64)ms * speed / 1000) % (h + 12) - 12;
            int sway = (int)((ms / 16 + (u32)i * 37) % 40);
            sway = sway > 20 ? 40 - sway : sway;
            int kinds = jubilee ? 5 : 4;
            p.fillRound(Rect(x + sway - 10, y, 7 + (i & 3), 11 - (i & 3)), 2, CONFETTI[(u32)i % (u32)kinds]);
        }
    }
};
}

void birthdayTick() {
    static int checkedDay = 0;
    rtc::DateTime d = rtc::local();
    if (d.day == checkedDay) return;
    checkedDay = d.day;
    Birthday b;
    if (!cfgInt("user.party", 1) || !readBirthday(b) || g_party) return;
    if (daysUntilBirthday(b, d.year, d.month, d.day) != 0 || cfgInt("user.partyYear", 0) == d.year) return;
    setCfgInt("user.partyYear", d.year);
    g_party = new PartyWin(isJubilee(b, d.year));
    g_party->centerOn(nullptr);
    wm::add(g_party, true);
    audio::play(audio::SND_LOGIN);
}

void birthdayPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    Birthday b;
    bool known = readBirthday(b);
    rtc::DateTime d = rtc::local();
    int left = known ? daysUntilBirthday(b, d.year, d.month, d.day) : -1;
    bool small = r.h < 130;
    if (!known) {
        p.iconCentered("sparkles", 28, Rect(r.x, r.y + r.h / 2 - 44, r.w, 34), t.accent);
        p.textIn(Rect(r.x + 12, r.y + r.h / 2 - 6, r.w - 24, 24), "Когда день рождения?", fonts().bodySemi, t.text, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(r.x + 12, r.y + r.h / 2 + 18, r.w - 24, 22), "Нажмите, чтобы указать", fonts().small, t.textDim, AL_CENTER | AL_VCENTER);
        return;
    }
    if (left == 0) {
        bool round = isJubilee(b, d.year);
        p.iconCentered("sparkles", small ? 24 : 40, Rect(r.x, r.y + r.h / 2 - (small ? 40 : 62), r.w, 44), round ? GOLD : t.accent);
        p.textIn(Rect(r.x + 8, r.y + r.h / 2 - 14, r.w - 16, 40), round ? "С юбилеем!" : "С днём рождения!", font(small ? 20 : 26, 800), t.text, AL_CENTER | AL_VCENTER);
        return;
    }
    char num[12];
    numToText(left, num);
    static const char* const WORDS[] = { "день", "дня", "дней" };
    p.textIn(Rect(r.x, r.y + 8, r.w, r.h - 44), num, font(imin(r.h / 2, 88), 800), t.accent, AL_CENTER | AL_VCENTER);
    char line[40] = "";
    int k = 0;
    for (const char* s = WORDS[plainDays(left)]; *s; ++s) line[k++] = *s;
    for (const char* s = " до дня рождения"; *s; ++s) line[k++] = *s;
    line[k] = 0;
    p.textIn(Rect(r.x + 8, r.bottom() - 36, r.w - 16, 24), line, fonts().small, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
}

bool birthdayClick(Rect, int, int, void*) {
    Birthday b;
    if (readBirthday(b)) return false;
    launch("settings", "account");
    return true;
}
}

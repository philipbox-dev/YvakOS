// ЫвакОС - Калькулятор: обычный, с памятью и журналом.
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void fmtNum(double v, char* out, bool group = true) {
    int k = 0;
    if (v != v) { scopy(out, "Не число", 32); return; }
    if (v > 1e300 || v < -1e300) { scopy(out, "Переполнение", 32); return; }
    bool neg = v < 0;
    double a = neg ? -v : v;
    if (neg) out[k++] = '-';
    if (a != 0 && (a >= 1e15 || a < 1e-9)) {
        int e = 0;
        while (a >= 10) { a /= 10; ++e; }
        while (a < 1) { a *= 10; --e; }
        u64 m = (u64)(a * 1e9 + 0.5);
        if (m >= 10000000000ull) { m /= 10; ++e; }
        out[k++] = (char)('0' + m / 1000000000ull);
        u64 f = m % 1000000000ull;
        if (f) {
            out[k++] = ',';
            char d[10]; for (int i = 8; i >= 0; --i) { d[i] = (char)('0' + f % 10); f /= 10; }
            int n = 9; while (n > 0 && d[n - 1] == '0') --n;
            for (int i = 0; i < n; ++i) out[k++] = d[i];
        }
        out[k++] = 'e'; out[k++] = e < 0 ? '-' : '+';
        int ae = e < 0 ? -e : e;
        char t[6]; int q = 0; do { t[q++] = (char)('0' + ae % 10); ae /= 10; } while (ae); while (q) out[k++] = t[--q];
        out[k] = 0;
        return;
    }
    int intDigits = 1;
    { double t = a; while (t >= 10) { t /= 10; ++intDigits; } }
    int dec = 12 - intDigits; if (dec < 0) dec = 0;
    u64 p10 = 1; for (int i = 0; i < dec; ++i) p10 *= 10;
    u64 scaled = (u64)(a * (double)p10 + 0.5);
    u64 ip = scaled / p10, fp = scaled % p10;
    char t[24]; int q = 0;
    do { t[q++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    for (int i = q - 1; i >= 0; --i) {
        out[k++] = t[i];
        if (group && i > 0 && i % 3 == 0) { out[k++] = (char)0xE2; out[k++] = (char)0x80; out[k++] = (char)0xAF; }
    }
    if (fp && dec) {
        char d[16]; for (int i = dec - 1; i >= 0; --i) { d[i] = (char)('0' + fp % 10); fp /= 10; }
        int n = dec; while (n > 0 && d[n - 1] == '0') --n;
        if (n) { out[k++] = ','; for (int i = 0; i < n; ++i) out[k++] = d[i]; }
    }
    out[k] = 0;
    if (neg && out[1] == '0' && out[2] == 0) { out[0] = '0'; out[1] = 0; }
}

double sqrtd(double x) { double r; asm("sqrtsd %1, %0" : "=x"(r) : "x"(x)); return r; }

struct Hist { char expr[96]; char res[48]; double value; };

class Calc : public Form {
public:
    char entry[40];
    double acc = 0;
    int op = 0;
    bool fresh = true;
    double lastB = 0; int lastOp = 0;
    char expr[96];
    bool error = false;
    double mem = 0; bool hasMem = false;
    Hist hist[30]; int nh = 0;
    Button* keys[24];
    Button* memb[5];
    Rect histR;
    int histHover = -1;

    Calc() : Form("Калькулятор", 380, 600) {
        minW = 340; minH = 520;
        scopy(entry, "0", 40); expr[0] = 0;
        static const char* L[24] = { "%", "CE", "C", "⌫", "1/x", "x²", "√x", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "±", "0", ",", "=" };
        Calc* self = this;
        for (int i = 0; i < 24; ++i) {
            bool digit = (i >= 8 && i % 4 != 3 && i < 20) || i == 21 || i == 20 || i == 22;
            keys[i] = add(new Button(i == 3 ? "" : L[i], i == 23 ? BTN_PRIMARY : BTN_SECONDARY, i == 3 ? "delete" : nullptr));
            keys[i]->iconSize = 20;
            keys[i]->font = font(digit ? 20 : 18, digit ? SEMIBOLD : BOLD);
            keys[i]->focusable = false;
            int idx = i;
            keys[i]->onClick = [self, idx]() { self->press(idx); };
        }
        static const char* M[5] = { "MC", "MR", "M+", "M−", "MS" };
        for (int i = 0; i < 5; ++i) {
            memb[i] = add(new Button(M[i], BTN_GHOST));
            memb[i]->font = fonts().bold;
            memb[i]->focusable = false;
            int idx = i;
            memb[i]->onClick = [self, idx]() { self->memory(idx); };
        }
        recolor();
        layout();
    }

    void onThemeChanged() override { recolor(); }

    void recolor() {
        const Theme& t = theme();
        for (int i = 0; i < 24; ++i) {
            bool opk = i < 8 || i % 4 == 3;
            if (i == 23) continue;
            keys[i]->customBg = opk ? (t.dark ? rgb(0x2C3850) : rgb(0xF0E6D2)) : t.card;
        }
    }

    void layout() override {
        int w = clientW(), h = clientH();
        int calcW = w >= 680 ? w - 300 : w;
        histR = w >= 680 ? Rect(calcW, 0, w - calcW, h) : Rect();
        int pad = 14, gap = 8;
        int top = 176;
        for (int i = 0; i < 5; ++i) memb[i]->r = Rect(pad + i * (calcW - 2 * pad) / 5, top - 44, (calcW - 2 * pad) / 5 - 4, 36);
        int kw = (calcW - 2 * pad - 3 * gap) / 4, kh = (h - top - pad - 5 * gap) / 6;
        for (int i = 0; i < 24; ++i) keys[i]->r = Rect(pad + (i % 4) * (kw + gap), top + (i / 4) * (kh + gap), kw, kh);
        invalidate();
    }

    double entryValue() const {
        double v = 0, scale = 0;
        bool neg = false;
        for (const char* p = entry; *p; ++p) {
            if (*p == '-') neg = true;
            else if (*p == ',') scale = 1;
            else if (*p >= '0' && *p <= '9') { if (scale) { scale /= 10; v += (*p - '0') * scale; } else v = v * 10 + (*p - '0'); }
        }
        return neg ? -v : v;
    }
    void setEntry(double v) { char b[64]; fmtNum(v, b, false); scopy(entry, b, 40); if ((u8)b[0] >= 0x80) error = true; }

    const char* opStr(int o) const { return o == '+' ? "+" : o == '-' ? "−" : o == '*' ? "×" : o == '/' ? "÷" : ""; }

    double apply(double a, int o, double b) {
        switch (o) {
            case '+': return a + b;
            case '-': return a - b;
            case '*': return a * b;
            case '/': if (b == 0) { error = true; return 0; } return a / b;
        }
        return b;
    }

    void buildExpr(double a, int o, double b, bool eq) {
        char x[48], y[48];
        fmtNum(a, x); fmtNum(b, y);
        int k = 0;
        auto add = [&](const char* s) { for (; *s && k < 94; ++s) expr[k++] = *s; };
        add(x); add(" "); add(opStr(o));
        if (eq) { add(" "); add(y); add(" ="); }
        expr[k] = 0;
    }

    void clearAll() { scopy(entry, "0", 40); acc = 0; op = 0; fresh = true; expr[0] = 0; error = false; lastOp = 0; }

    void press(int i) {
        if (error && i != 2 && i != 1) clearAll();
        switch (i) {
            case 0: {
                double e = entryValue();
                setEntry((op == '+' || op == '-') ? acc * e / 100 : e / 100);
                fresh = true; break;
            }
            case 1: scopy(entry, "0", 40); fresh = true; error = false; break;
            case 2: clearAll(); break;
            case 3:
                if (fresh) break;
                { int n = (int)strlen(entry); n = utf8Prev(entry, n); entry[n] = 0; if (!entry[0] || (entry[0] == '-' && !entry[1])) scopy(entry, "0", 40); }
                break;
            case 4: { double e = entryValue(); if (e == 0) { error = true; scopy(entry, "Делить на ноль нельзя", 40); } else setEntry(1 / e); fresh = true; break; }
            case 5: { double e = entryValue(); setEntry(e * e); fresh = true; break; }
            case 6: { double e = entryValue(); if (e < 0) { error = true; scopy(entry, "Недопустимый ввод", 40); } else setEntry(sqrtd(e)); fresh = true; break; }
            case 7: binop('/'); break;
            case 11: binop('*'); break;
            case 15: binop('-'); break;
            case 19: binop('+'); break;
            case 20: { if (entry[0] == '-') memmove(entry, entry + 1, strlen(entry)); else if (!(entry[0] == '0' && !entry[1])) { memmove(entry + 1, entry, strlen(entry) + 1); entry[0] = '-'; } break; }
            case 22:
                if (fresh) { scopy(entry, "0,", 40); fresh = false; }
                else { bool has = false; for (const char* p = entry; *p; ++p) if (*p == ',') has = true; if (!has && strlen(entry) < 30) { int n = (int)strlen(entry); entry[n] = ','; entry[n + 1] = 0; } }
                break;
            case 23: equals(); break;
            default: {
                static const int D[24] = { -1,-1,-1,-1,-1,-1,-1,-1, 7,8,9,-1, 4,5,6,-1, 1,2,3,-1, -1,0,-1,-1 };
                int d = D[i];
                if (d < 0) break;
                if (fresh) { entry[0] = (char)('0' + d); entry[1] = 0; fresh = false; }
                else {
                    int digits = 0; for (const char* p = entry; *p; ++p) if (*p >= '0' && *p <= '9') ++digits;
                    if (digits >= 15) break;
                    if (entry[0] == '0' && !entry[1]) entry[0] = (char)('0' + d);
                    else { int n = (int)strlen(entry); entry[n] = (char)('0' + d); entry[n + 1] = 0; }
                }
            }
        }
        invalidate();
    }

    void binop(int o) {
        double e = entryValue();
        if (op && !fresh) { acc = apply(acc, op, e); if (error) { scopy(entry, "Делить на ноль нельзя", 40); return; } setEntry(acc); }
        else if (!op) acc = e;
        op = o;
        fresh = true;
        buildExpr(acc, op, 0, false);
    }

    void equals() {
        double b;
        int o = op;
        if (o) { b = entryValue(); lastB = b; lastOp = o; }
        else if (lastOp) { o = lastOp; b = lastB; acc = entryValue(); }
        else return;
        double a = acc;
        double r = apply(a, o, b);
        buildExpr(a, o, b, true);
        if (error) { scopy(entry, "Делить на ноль нельзя", 40); op = 0; return; }
        setEntry(r);

        if (nh == 30) { for (int i = 1; i < 30; ++i) hist[i - 1] = hist[i]; --nh; }
        scopy(hist[nh].expr, expr, 96); fmtNum(r, hist[nh].res); hist[nh].value = r; ++nh;
        acc = r; op = 0; fresh = true;
    }

    void memory(int i) {
        double e = entryValue();
        switch (i) {
            case 0: mem = 0; hasMem = false; break;
            case 1: if (hasMem) { setEntry(mem); fresh = true; } break;
            case 2: mem += e; hasMem = true; break;
            case 3: mem -= e; hasMem = true; break;
            case 4: mem = e; hasMem = true; break;
        }
        memb[0]->enabled = memb[1]->enabled = hasMem;
        invalidate();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        if (e.mods & M_CTRL) {
            if (e.key == 'c') { char b[64]; fmtNum(entryValue(), b, false); clipboard::set(b, (int)strlen(b)); return true; }
            if (e.key == 'v') {
                const char* s = clipboard::get();
                clearAll();
                for (; *s; ++s) { if (*s >= '0' && *s <= '9') press(*s == '0' ? 21 : (*s >= '7' ? 8 + (*s - '7') : *s >= '4' ? 12 + (*s - '4') : 16 + (*s - '1'))); else if (*s == ',' || *s == '.') press(22); }
                return true;
            }
            return false;
        }
        u32 c = e.cp;
        if (c >= '0' && c <= '9') { int d = c - '0'; press(d == 0 ? 21 : d >= 7 ? 8 + d - 7 : d >= 4 ? 12 + d - 4 : 16 + d - 1); return true; }
        if (c == '+') { press(19); return true; }
        if (c == '-') { press(15); return true; }
        if (c == '*' || c == 'x') { press(11); return true; }
        if (c == '/') { press(7); return true; }
        if (c == '%') { press(0); return true; }
        if (c == ',' || c == '.') { press(22); return true; }
        if (c == '=' || e.key == K_ENTER) { press(23); return true; }
        if (e.key == K_BACKSPACE) { press(3); return true; }
        if (e.key == K_ESC) { press(2); return true; }
        if (e.key == K_DELETE) { press(1); return true; }
        if (c == 'r') { press(4); return true; }
        if (c == 'q') { press(5); return true; }
        if (c == '@') { press(6); return true; }
        if (e.key == K_F9) { press(20); return true; }
        return false;
    }
    void onAccept() override { press(23); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int calcW = histR.empty() ? clientW() : histR.x;

        Rect disp(14, 12, calcW - 28, 112);
        p.fillRound(disp.offset(4, 4), RADIUS_S, t.hardShadow);
        p.fillRound(disp, RADIUS_S, t.card);
        p.strokeRound(disp, RADIUS_S, 2, t.ink);
        p.textIn(Rect(disp.x + 14, disp.y + 8, disp.w - 28, 22), expr, F.body, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
        char shown[64];
        if (error) scopy(shown, entry, 64);
        else {
            double v = entryValue();
            bool trailingComma = entry[strlen(entry) - 1] == ',';
            int commaPos = -1; for (int i = 0; entry[i]; ++i) if (entry[i] == ',') commaPos = i;
            if (commaPos >= 0 && !fresh) {
                double ip = v < 0 ? -v : v; u64 iv = (u64)ip;
                char b[64]; fmtNum(v < 0 ? -(double)iv : (double)iv, b);
                if (v < 0 && iv == 0) { scopy(b, "-0", 64); }
                int l = (int)strlen(b);
                for (int i = commaPos; entry[i] && l < 60; ++i) b[l++] = entry[i];
                b[l] = 0;
                scopy(shown, b, 64);
            } else fmtNum(v, shown);
            (void)trailingComma;
        }
        const Face* big = font(48, BOLD);
        if (textWidth(big, shown) > disp.w - 28) big = font(32, BOLD);
        if (textWidth(big, shown) > disp.w - 28) big = font(20, BOLD);
        p.textIn(Rect(disp.x + 14, disp.y + 34, disp.w - 28, 70), shown, big, error ? t.danger : t.text, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
        if (hasMem) p.textIn(Rect(disp.x + 14, disp.y + 8, 40, 22), "M", F.bold, t.accent, AL_LEFT | AL_VCENTER);

        if (!histR.empty()) {
            p.fill(Rect(histR.x, 0, 2, clientH()), t.ink);
            p.fill(Rect(histR.x + 2, 0, histR.w - 2, clientH()), t.sidebar);
            p.text(histR.x + 20, 18, "Журнал", F.sub, t.text);
            if (!nh) p.textWrap(Rect(histR.x + 20, 60, histR.w - 40, 60), "История вычислений", F.small, t.textDim);
            int y = 56;
            for (int i = nh - 1; i >= 0 && y < clientH() - 60; --i) {
                Rect r(histR.x + 12, y, histR.w - 24, 64);
                if (i == histHover) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, t.ink); }
                p.textIn(Rect(r.x + 10, r.y + 6, r.w - 20, 20), hist[i].expr, F.small, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
                p.textIn(Rect(r.x + 10, r.y + 28, r.w - 20, 30), hist[i].res, F.title, t.text, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
                y += 70;
            }
        }
    }

    int histAt(int x, int y) {
        if (histR.empty() || !histR.contains(x, y) || y < 56) return -1;
        int k = (y - 56) / 70;
        int i = nh - 1 - k;
        return i >= 0 ? i : -1;
    }
    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : histAt(e.x, e.y);
            if (h != histHover) { histHover = h; invalidate(); }
        } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            int i = histAt(e.x, e.y);
            if (i >= 0) { setEntry(hist[i].value); scopy(expr, hist[i].expr, 96); fresh = true; op = 0; invalidate(); }
        }
    }
};
}

Window* launchCalc(const char*) {
    Calc* c = new Calc();
    c->centerOn(nullptr);
    wm::add(c, true);
    return c;
}
}

// ЫвакОС - история буфера обмена (Win+V). Всё скопированное складывается в clip_ring.hpp,
// окно показывает список и вставляет выбранное туда, где работали до него.
// На диск уходит только закреплённый текст: в буфере бывает что угодно, и писать всё
// подряд на флешку без спроса нельзя.
#include "applist.hpp"
#include "clip_ring.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/string.h"
#include "../ui/image.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
constexpr int WIN_W = 440, WIN_H = 560, HEAD_H = 64, FOOT_H = 40;
constexpr int GAP = 10, TEXT_H = 76, IMAGE_H = 128, PAD = 16;
constexpr int PREVIEW = 400;                     // столько байт текста хватает на три строки
constexpr const char* STORE_DIR = "буфер";
constexpr const char* STORE_FILE = "закреплено";

ClipRing g_ring(freeBytes);
bool g_loaded = false;                           // закреплённое этого пользователя уже прочитано

bool enabled() { return cfgInt("clip.history", 1) != 0; }

void loadPinned() {
    if (g_loaded) return;
    g_loaded = true;
    // Прочитанное старше того, что успели скопировать: поднимаю свежее обратно наверх.
    ClipRing fresh(freeBytes);
    for (int i = g_ring.count() - 1; i >= 0; --i) {
        ClipItem x = g_ring.at(i);
        u8* d = (u8*)allocBytes(x.len);
        if (!d) continue;
        memcpy(d, x.data, x.len);
        x.data = d;
        fresh.add(x);
    }
    fs::Node* f = fs::find(appDataDir(STORE_DIR), STORE_FILE);
    int n = 0;
    char* b = f ? readAll(f, &n) : nullptr;
    if (!b) { fresh.clear(false); return; }
    g_ring.clear(false);
    g_ring.load((const u8*)b, (u64)n, allocBytes);
    freeBytes(b);
    for (int i = fresh.count() - 1; i >= 0; --i) {
        ClipItem x = fresh.at(i);
        u8* d = (u8*)allocBytes(x.len);
        if (!d) continue;
        memcpy(d, x.data, x.len);
        x.data = d;
        g_ring.add(x);
    }
    fresh.clear(false);
}

void savePinned() {
    u64 n = g_ring.save(nullptr);
    u8* b = (u8*)allocBytes(n);
    if (!b) return;
    g_ring.save(b);
    if (!writeAll(appDataDir(STORE_DIR), STORE_FILE, (const char*)b, (int)n))
        notify("Буфер обмена", "Закреплённое не сохранилось: диск не дал записать.", "clipboard", N_WARN);
    freeBytes(b);
}

void remember(const char* s, int len, const Surface* img) {
    if (!enabled()) return;
    ClipItem x;
    x.at = rtc::epoch();
    if (img) {
        x.w = img->w; x.h = img->h; x.scale = img->scale;
        x.len = (u64)img->w * (u64)img->h * 4;
        if (x.len > ClipRing::LIMIT / 2) return;
    } else {
        if ((u64)len > ClipRing::TEXT_MAX) return;
        bool blank = true;
        for (int i = 0; i < len && blank; ++i) blank = (u8)s[i] <= ' ';
        if (blank) return;
        x.len = (u64)len;
    }
    x.data = (u8*)allocBytes(x.len);
    if (!x.data) return;
    if (img) for (int y = 0; y < img->h; ++y) memcpy(x.data + (u64)y * (u64)img->w * 4, img->row(y), (u64)img->w * 4);
    else memcpy(x.data, s, x.len);
    g_ring.add(x);
}

void toClipboard(const ClipItem& x) {
    if (!x.image()) { clipboard::set((const char*)x.data, (int)x.len); return; }
    Surface s;
    if (!s.alloc(x.w, x.h)) return;
    s.scale = x.scale;
    for (int y = 0; y < x.h; ++y) memcpy(s.row(y), x.data + (u64)y * (u64)x.w * 4, (u64)x.w * 4);
    clipboard::setImage(s);
}

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

class ClipHistory : public Form {
public:
    explicit ClipHistory(Window* back) : Form("Буфер обмена", WIN_W, WIN_H, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR), back_(back) {
        radius = RADIUS_L;
        Rect a = wm::pointerArea();
        int h = imin(WIN_H, a.h - 2 * GAP);
        Point c = wm::cursorPos();
        frame = Rect(iclamp(c.x - WIN_W / 2, a.x + GAP, imax(a.x + GAP, a.right() - WIN_W - GAP)),
                     iclamp(c.y - 40, a.y + GAP, imax(a.y + GAP, a.bottom() - h - GAP)), WIN_W, h);
        ClipHistory* self = this;
        clear_ = add(new Button("Очистить", BTN_SECONDARY));
        clear_->r = Rect(frame.w - 126, 15, 110, 34);
        clear_->onClick = [self]() { g_ring.clear(true); self->sel_ = 0; self->scroll_ = 0; self->rebuild(); };
        on_ = add(new Switch(enabled()));
        on_->r = Rect(frame.w - PAD - 56, frame.h - FOOT_H + 3, 56, 32);
        on_->onChange = [self]() {
            setCfgInt("clip.history", self->on_->on ? 1 : 0);
            if (!self->on_->on) g_ring.clear(true);
            self->rebuild();
        };
        rebuild();
    }

    void onEscape() override { destroy(); }

    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        if (!e.down) return Form::onKey(e);
        switch (e.key) {
            case K_UP: select(sel_ - 1); return true;
            case K_DOWN: select(sel_ + 1); return true;
            case K_HOME: select(0); return true;
            case K_END: select(n_ - 1); return true;
            case K_ENTER: pick(sel_); return true;
            case K_DELETE: drop(sel_); return true;
            case K_SPACE: pin(sel_); return true;
            default: break;
        }
        if (e.key >= '1' && e.key <= '9') { pick(e.key - '1'); return true; }
        return Form::onKey(e);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) { scrollTo(scroll_ - e.wheel * 60); return; }
        int row = -1;
        Rect list = listRect();
        for (int i = 0; i < n_ && list.contains(e.x, e.y); ++i) if (rowRect(i).contains(e.x, e.y)) row = i;
        if (row != hover_) { hover_ = row; invalidate(); }
        if (e.type != MOUSE_UP || e.button != BTN_LEFT || row < 0) return;
        if (pinRect(row).contains(e.x, e.y)) pin(row);
        else if (dropRect(row).contains(e.x, e.y)) drop(row);
        else pick(row);
    }
    int cursorAt(int x, int y) override { return hover_ >= 0 && listRect().contains(x, y) ? (int)CUR_HAND : Form::cursorAt(x, y); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(PAD + 4, 19, "Буфер обмена", F.sub, t.text);
        p.fill(Rect(0, HEAD_H - 2, frame.w, 2), t.ink);
        Rect foot(0, frame.h - FOOT_H, frame.w, FOOT_H);
        if (!n_) {
            p.iconCentered("clipboard", 32, Rect(0, frame.h / 2 - 60, frame.w, 40), t.textFaint);
            p.textIn(Rect(PAD, frame.h / 2 - 8, frame.w - 2 * PAD, 24), enabled() ? "Здесь появится всё, что вы скопируете" : "История выключена", F.body, t.textDim, AL_CENTER | AL_VCENTER);
        }
        Painter::State was = p.save();
        p.clipRect(listRect());
        for (int i = 0; i < n_; ++i) {
            Rect r = rowRect(i);
            if (r.bottom() < HEAD_H || r.y > foot.y) continue;
            paintRow(p, i, r);
        }
        p.restore(was);
        p.fill(Rect(0, foot.y - 2, frame.w, 2), t.border);
        p.textIn(Rect(PAD + 4, foot.y, frame.w - 110, FOOT_H), "Помнить скопированное до выключения", F.small, t.textDim);
    }

private:
    Window* back_;
    Button* clear_;
    Switch* on_;
    int order_[ClipRing::MAX] = {};      // строка окна -> номер в g_ring: закреплённые сверху
    int n_ = 0, sel_ = 0, hover_ = -1, scroll_ = 0;

    Rect listRect() const { return Rect(0, HEAD_H, frame.w, frame.h - HEAD_H - FOOT_H - 2); }
    const ClipItem& item(int row) const { return g_ring.at(order_[row]); }
    int rowH(int row) const { return item(row).image() ? IMAGE_H : TEXT_H; }
    Rect rowRect(int row) const {
        int y = HEAD_H + GAP - scroll_;
        for (int i = 0; i < row; ++i) y += rowH(i) + GAP;
        return Rect(PAD, y, frame.w - 2 * PAD, rowH(row));
    }
    Rect pinRect(int row) const { Rect r = rowRect(row); return Rect(r.right() - 36, r.y + 6, 30, 30); }
    Rect dropRect(int row) const { Rect r = rowRect(row); return Rect(r.right() - 36, r.y + 38, 30, 30); }

    void rebuild() {
        n_ = 0;
        for (int pinned = 1; pinned >= 0; --pinned)
            for (int i = 0; i < g_ring.count(); ++i) if (g_ring.at(i).pinned == (pinned != 0)) order_[n_++] = i;
        sel_ = iclamp(sel_, 0, imax(0, n_ - 1));
        hover_ = -1;
        scrollTo(scroll_);
    }
    void scrollTo(int v) {
        int total = GAP;
        for (int i = 0; i < n_; ++i) total += rowH(i) + GAP;
        scroll_ = iclamp(v, 0, imax(0, total - listRect().h));
        invalidate();
    }
    void select(int row) {
        if (!n_) return;
        sel_ = iclamp(row, 0, n_ - 1);
        Rect r = rowRect(sel_), l = listRect();
        if (r.y < l.y + GAP) scrollTo(scroll_ - (l.y + GAP - r.y));
        else if (r.bottom() > l.bottom() - GAP) scrollTo(scroll_ + r.bottom() - l.bottom() + GAP);
        invalidate();
    }
    void pin(int row) {
        if (row < 0 || row >= n_) return;
        g_ring.setPinned(order_[row], !item(row).pinned);
        savePinned();
        rebuild();
    }
    void drop(int row) {
        if (row < 0 || row >= n_) return;
        bool was = item(row).pinned;
        g_ring.remove(order_[row]);
        if (was) savePinned();
        rebuild();
    }
    void pick(int row) {
        if (row < 0 || row >= n_) return;
        toClipboard(item(row));
        Window* to = back_;
        destroy();
        if (!alive(to)) return;
        wm::focus(to);
        to->onPaste();
    }

    void paintRow(Painter& p, int row, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const ClipItem& x = item(row);
        bool hot = row == hover_, on = row == sel_;
        p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, hot ? t.window : t.card);
        p.strokeRound(r, RADIUS_S, on ? 3 : 2, on ? t.accent : t.ink);
        Rect in(r.x + 14, r.y + 10, r.w - 62, r.h - 20);
        if (x.image()) {
            Surface s;
            s.px = (u32*)x.data; s.w = x.w; s.h = x.h; s.stride = x.w;
            int w = in.w, h = (int)((i64)x.h * in.w / x.w);
            if (h > in.h) { h = in.h; w = imax(1, (int)((i64)x.w * in.h / x.h)); }
            if (w > x.w) { w = x.w; h = x.h; }
            p.blitScaled(s, Rect(in.x, in.y + (in.h - h) / 2, w, imax(1, h)));
        } else {
            char text[PREVIEW + 4];
            int n = preview(x, text);
            Painter::State was = p.save();
            p.clipRect(in);
            p.textWrap(in, text, F.small, t.text, 19, true, n);
            p.restore(was);
        }
        if (x.pinned || hot || on) p.iconCentered("pin", 18, pinRect(row), x.pinned ? t.accent : t.textFaint);
        if (hot || on) p.iconCentered("x", 18, dropRect(row), t.textFaint);
    }
    // Начало текста: пустые строки и отступы впереди только съедали бы место.
    static int preview(const ClipItem& x, char* out) {
        const char* s = (const char*)x.data;
        u64 i = 0;
        while (i < x.len && (u8)s[i] <= ' ') ++i;
        int k = 0;
        for (; i < x.len && k < PREVIEW; ++i) if (s[i] != '\r') out[k++] = s[i] == '\t' ? ' ' : s[i];
        if (i < x.len) while (k > 0 && ((u8)s[i] & 0xC0) == 0x80) { --k; --i; }
        out[k] = 0;
        return k;
    }
};

Window* g_win = nullptr;
}

void clipHistoryInit() { clipboard::setHook(remember); }
void clipHistoryReset() { g_ring.clear(false); g_loaded = false; }
void clipHistoryToggle() {
    if (alive(g_win)) { g_win->destroy(); g_win = nullptr; return; }
    loadPinned();
    Window* back = wm::focused();
    if (back && (back->flags & WF_SHELL)) back = nullptr;
    g_win = new ClipHistory(back);
    wm::add(g_win, true);
}
}

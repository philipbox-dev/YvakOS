// ЫвакОС - виджет Доски (Мостех).
//
// Небольшой виджет поверх обычного стола. Кнопка "Доска", ряд
// "Флешка, Видео, PDF, Страница" и файлы с вставленной флешки - видео, картинки,
// PDF и HTML открываются одним касанием. Рабочий стол со значками остаётся.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "../fs/mount.hpp"
#include "../drivers/rtc.hpp"
#include "../profile.hpp"

namespace yvak::desk {
namespace {
// У стеклянных тем карточка - полупрозрачный белый, а с альфой 235 он молочный, и светлый
// текст часов на нём пропадал. В тёмной теме подложка из цвета окна.
Color panelFill(const Theme& t, u32 a) { return withAlpha(t.dark ? t.window : t.card, a); }


enum Kind { K_VIDEO, K_IMAGE, K_PDF, K_HTML, K_AUDIO, K_OTHER };
struct Found { fs::Node* node; int kind; };
constexpr int MAX_FOUND = 8;
constexpr int SCAN_DEPTH = 2;       // корень и папки первого уровня: глубже учитель не кладёт
constexpr int TICK_MS = 1000;

bool endsWithCi(const char* s, const char* ext) {
    int n = 0, m = 0;
    while (s[n]) ++n;
    while (ext[m]) ++m;
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = s[n - m + i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
        if (a != ext[i]) return false;
    }
    return true;
}

int kindOf(const char* name) {
    static const char* const VID[] = { ".mp4", ".mpg", ".mpeg", ".mkv", ".webm", ".avi", ".mov", nullptr };
    static const char* const IMG[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".bmp", nullptr };
    static const char* const AUD[] = { ".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".ykl", nullptr };
    for (int i = 0; VID[i]; ++i) if (endsWithCi(name, VID[i])) return K_VIDEO;
    for (int i = 0; IMG[i]; ++i) if (endsWithCi(name, IMG[i])) return K_IMAGE;
    for (int i = 0; AUD[i]; ++i) if (endsWithCi(name, AUD[i])) return K_AUDIO;
    if (endsWithCi(name, ".pdf")) return K_PDF;
    if (endsWithCi(name, ".html") || endsWithCi(name, ".htm")) return K_HTML;
    return K_OTHER;
}

const char* kindIcon(int k) {
    static const char* const I[] = { "play", "image", "book-open", "globe", "music", "file" };
    return I[k];
}

u32 kindColor(int k) {
    static const u32 C[] = { 0xC23B2D, 0x7A52CF, 0x3769C7, 0x1E96C8, 0xCC4772, 0x55617D };
    return C[k];
}

void timeStr(char* hm) {
    rtc::DateTime d = rtc::local();
    hm[0] = static_cast<char>('0' + d.hour / 10); hm[1] = static_cast<char>('0' + d.hour % 10); hm[2] = ':';
    hm[3] = static_cast<char>('0' + d.minute / 10); hm[4] = static_cast<char>('0' + d.minute % 10); hm[5] = 0;
}

void dateStr(char* out, int cap) {
    rtc::DateTime d = rtc::local();
    int n = 0;
    auto put = [&](const char* s) { s = ui::locale::part(s); while (*s && n < cap - 1) out[n++] = *s++; };
    char day[3] = { static_cast<char>('0' + d.day / 10), static_cast<char>('0' + d.day % 10), 0 };
    put(rtc::weekdayShort(d.weekday)); put(", "); put(day[0] == '0' ? day + 1 : day); put(" "); put(rtc::monthName(d.month));
    out[n] = 0;
}

// ---------------------------------------------------------------- виджет Доски

struct Btn { const char* title; const char* icon; u32 color; const char* app; };
const Btn BTNS[] = {
    { "Флешка",   "usb",       0x55617D, nullptr },
    { "Видео",    "play",      0xC23B2D, "video" },
    { "PDF",      "book-open", 0x3769C7, "docs" },
    { "Страница", "globe",     0x1E96C8, "browser" },
    { "Игры",     "star",      0xB8862B, "boardgames" },
};
constexpr int NBTN = sizeof(BTNS) / sizeof(BTNS[0]);
constexpr int W_W = 420, PAD = 16, BIG_H = 96, BTN_H = 64, ROW_H = 40, HEAD_H = 58;

class BoardWidget : public Window {
public:
    BoardWidget() : Window("Доска", W_W, 200, WF_POPUP | WF_NOTASKBAR | WF_BELOW | WF_NOSHADOW | WF_TRANSPARENT) {
        radius = RADIUS_L;
        rescan();
        place();
        setTimer(TICK_MS);
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        Rect all(0, 0, clientW(), clientH());
        p.fillRound(all, RADIUS_L, panelFill(t, 235));
        char hm[8], date[64];
        timeStr(hm);
        dateStr(date, sizeof(date));
        p.textIn(Rect(PAD, 10, 120, 40), hm, font(34, BOLD), t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(PAD + 120, 10, W_W - 2 * PAD - 120, 40), date, font(15, MEDIUM), t.textDim, AL_RIGHT | AL_VCENTER);

        Rect big = bigRect();
        bool hb = hover_ == 0;
        p.fillRound(big, RADIUS, hb ? mix(rgb(0x2D7A55), rgb(0xFFFFFF), 30) : rgb(0x2D7A55));
        p.iconCentered("pencil", 34, Rect(big.x + 14, big.y, 48, big.h), rgb(0xFFFFFF));
        p.textIn(Rect(big.x + 74, big.y + 18, big.w - 84, 32), "Открыть доску", font(22, BOLD), rgb(0xFFFFFF), AL_LEFT | AL_VCENTER);
        p.textIn(Rect(big.x + 74, big.y + 50, big.w - 84, 24), "Рисовать, клетка, линейка", font(14, REGULAR), withAlpha(rgb(0xFFFFFF), 200), AL_LEFT | AL_VCENTER);

        for (int i = 0; i < NBTN; ++i) {
            Rect r = btnRect(i);
            Color c = rgb(BTNS[i].color);
            p.fillRound(r, RADIUS_S, hover_ == 1 + i ? mix(c, rgb(0xFFFFFF), 30) : c);
            p.iconCentered(BTNS[i].icon, 20, Rect(r.x, r.y + 8, r.w, 24), rgb(0xFFFFFF));
            p.textIn(Rect(r.x, r.y + 36, r.w, 20), BTNS[i].title, font(13, SEMIBOLD), rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
        }

        int y = filesTop();
        if (!nfound_) {
            p.textIn(Rect(PAD, y, W_W - 2 * PAD, ROW_H), "Вставьте флешку: видео, картинки, PDF и страницы появятся тут",
                     font(13, REGULAR), t.textFaint, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            return;
        }
        char head[96]; int n = 0;
        for (const char* s = "С флешки "; *s; ++s) head[n++] = *s;
        for (const char* s = usbName_; *s && n < 94; ++s) head[n++] = *s;
        head[n] = 0;
        p.textIn(Rect(PAD, y, W_W - 2 * PAD, 24), head, font(14, BOLD), t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y += 28;
        for (int i = 0; i < nfound_; ++i, y += ROW_H) {
            Rect r(PAD - 6, y, W_W - 2 * PAD + 12, ROW_H - 4);
            if (hover_ == 1 + NBTN + i) p.fillRound(r, RADIUS_S, t.hover);
            p.fillRound(Rect(PAD, y + 4, 28, 28), 7, rgb(kindColor(found_[i].kind)));
            p.iconCentered(kindIcon(found_[i].kind), 16, Rect(PAD, y + 4, 28, 28), rgb(0xFFFFFF));
            p.textIn(Rect(PAD + 38, y, W_W - 2 * PAD - 38, ROW_H - 4), found_[i].node->name, font(14, MEDIUM), t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    void onMouse(const MouseEvent& e) override {
        int h = hit(e.x, e.y);
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int nh = e.type == MOUSE_LEAVE ? -1 : h;
            if (nh != hover_) { hover_ = nh; invalidate(); }
            return;
        }
        if (e.type != MOUSE_UP || h < 0) return;
        if (h == 0) { launch("board"); return; }
        if (h <= NBTN) { press(BTNS[h - 1]); return; }
        int f = h - 1 - NBTN;
        if (f < nfound_) openFile(found_[f].node);
    }

    void onTimer() override {
        if (mountSignature() != sig_) { rescan(); place(); }
        invalidate();
    }

private:
    Found found_[MAX_FOUND];
    int nfound_ = 0;
    char usbName_[64] = "";
    u32 sig_ = 0;
    int hover_ = -1;

    Rect bigRect() const { return Rect(PAD, HEAD_H, W_W - 2 * PAD, BIG_H); }
    Rect btnRect(int i) const {
        int gap = 8, w = (W_W - 2 * PAD - gap * (NBTN - 1)) / NBTN;
        return Rect(PAD + i * (w + gap), HEAD_H + BIG_H + 10, w, BTN_H);
    }
    int filesTop() const { return HEAD_H + BIG_H + 10 + BTN_H + 14; }

    int hit(int x, int y) const {
        if (bigRect().contains(x, y)) return 0;
        for (int i = 0; i < NBTN; ++i) if (btnRect(i).contains(x, y)) return 1 + i;
        int top = filesTop() + 28;
        if (nfound_ && y >= top && x >= PAD - 6 && x < W_W - PAD + 6) {
            int i = (y - top) / ROW_H;
            if (i < nfound_) return 1 + NBTN + i;
        }
        return -1;
    }

    // В правый верхний угол рабочей области, высота по числу файлов.
    void place() {
        int h = filesTop() + (nfound_ ? 28 + nfound_ * ROW_H : ROW_H) + PAD;
        Rect a = wm::workArea();
        setFrame(Rect(a.right() - W_W - 24, a.y + 24, W_W, h));
        invalidate();
    }

    static u32 mountSignature() {
        u32 s = 0;
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->used && m->removable) s = s * 31 + m->gen + static_cast<u32>(i) + 1;
        }
        return s;
    }

    static const mount::Mounted* firstUsb() {
        for (int i = 0; i < mount::count(); ++i) {
            const mount::Mounted* m = mount::at(i);
            if (m && m->used && m->removable && m->root) return m;
        }
        return nullptr;
    }

    void collect(fs::Node* dir, int depth) {
        if (!dir || nfound_ >= MAX_FOUND) return;
        fs::list(dir);
        for (fs::Node* c = dir->firstChild; c && nfound_ < MAX_FOUND; c = c->nextSibling) {
            if (c->name[0] == '.' || (c->flags & fs::NF_HIDDEN)) continue;
            if (c->isDir) { if (depth + 1 < SCAN_DEPTH) collect(c, depth + 1); continue; }
            int k = kindOf(c->name);
            if (k != K_OTHER && k != K_AUDIO) found_[nfound_++] = { c, k };
        }
    }

    void rescan() {
        sig_ = mountSignature();
        nfound_ = 0;
        usbName_[0] = 0;
        const mount::Mounted* m = firstUsb();
        if (!m) return;
        int k = 0;
        for (; m->name[k] && k < static_cast<int>(sizeof(usbName_)) - 1; ++k) usbName_[k] = m->name[k];
        usbName_[k] = 0;
        collect(m->root, 0);
    }

    void press(const Btn& b) {
        if (b.app) { launch(b.app); return; }
        const mount::Mounted* m = firstUsb();
        if (!m) { notify("Флешка", "Флешки не видно. Вставьте её, файлы появятся сами.", "usb", N_INFO); return; }
        char path[200];
        fs::pathOf(m->root, path, sizeof(path));
        launch("files", path);
    }
};

Window* g_board = nullptr;
}

void boardWidgetCreate() {
    if (g_board) return;
    g_board = new BoardWidget();
    wm::add(g_board, false);
}
}

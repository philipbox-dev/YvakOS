// ЫвакОС - Командир. Две панели, операции прямо через fs::, без шелла:
// так копирование не мусорит в консоли и работает, даже если там идёт программа.
#include "../ui/locale.hpp"
#include "text_commander.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::desk::tgrid {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int i = 0; while (d[i]) ++i; for (int k = 0; s && s[k] && i < cap - 1; ++k) d[i++] = s[k]; d[i] = 0; }

// Папки сверху, дальше по имени. Вставками: в папке редко больше пары сотен файлов.
bool before(const fs::Node* a, const fs::Node* b) {
    if (a->isDir != b->isDir) return a->isDir;
    return strcmp(a->name, b->name) < 0;
}

void sizeStr(const fs::Node* n, char* out) {
    if (n->isDir) { scopy(out, "<ПАПКА>", 16); return; }
    u64 s = fs::sizeOf(const_cast<fs::Node*>(n));
    const char* unit = "";
    if (s >= 10ull << 30) { s >>= 30; unit = "G"; }
    else if (s >= 10ull << 20) { s >>= 20; unit = "M"; }
    else if (s >= 100ull << 10) { s >>= 10; unit = "K"; }
    char tmp[24]; int k = 0;
    do { tmp[k++] = static_cast<char>('0' + s % 10); s /= 10; } while (s && k < 20);
    int o = 0;
    while (k) out[o++] = tmp[--k];
    for (const char* u = unit; *u; ++u) out[o++] = *u;
    out[o] = 0;
}

bool isPython(const char* name) {
    int n = 0; while (name[n]) ++n;
    return n > 3 && !strcmp(name + n - 3, ".py");
}
}

fs::Node* Panel::dir() const {
    fs::Node* d = fs::resolve(path, nullptr);
    return d && d->isDir ? d : fs::root();
}

void Panel::load() {
    fs::Node* d = dir();
    fs::pathOf(d, path, sizeof(path));
    fs::list(d);
    up = d != fs::root();
    n = 0;
    for (fs::Node* c = d->firstChild; c && n < MAX; c = c->nextSibling) {
        if (c->flags & fs::NF_HIDDEN) continue;
        int i = n++;
        while (i > 0 && before(c, items[i - 1])) { items[i] = items[i - 1]; --i; }
        items[i] = c;
    }
    int total = n + (up ? 1 : 0);
    if (cur >= total) cur = total ? total - 1 : 0;
}

void Panel::enter(fs::Node* d) {
    fs::Node* from = dir();
    fs::pathOf(d, path, sizeof(path));
    cur = 0; top = 0;
    load();
    // Вышли наверх - встаём на папку, из которой пришли, как в Нортоне.
    for (int i = 0; i < n; ++i) if (items[i] == from) { cur = i + (up ? 1 : 0); break; }
}

fs::Node* Panel::selected() const {
    int i = cur - (up ? 1 : 0);
    return i >= 0 && i < n ? items[i] : nullptr;
}

void Commander::init(const char* left, const char* right) {
    scopy(p_[0].path, left, sizeof(p_[0].path));
    scopy(p_[1].path, right, sizeof(p_[1].path));
    refresh();
}

void Commander::refresh() { p_[0].load(); p_[1].load(); }

void Commander::setStatus(const char* a, const char* b) {
    scopy(status_, a, sizeof(status_));
    if (b) scat(status_, b, sizeof(status_));
}

void Commander::paintPanel(Grid& g, int idx, int c, int r, int w, int h) {
    Panel& P = p_[idx];
    bool act = idx == act_;
    g.box(c, r, w, h, LCYAN, BLUE, true, P.path);
    int rows = h - 4;
    int total = P.n + (P.up ? 1 : 0);
    if (P.cur < P.top) P.top = P.cur;
    if (P.cur >= P.top + rows) P.top = P.cur - rows + 1;
    constexpr int SIZE_W = 9;
    int nameW = w - 3 - SIZE_W;
    g.text(c + 1, r + 1, "Имя", YELLOW, BLUE, nameW);
    g.text(c + 1 + nameW, r + 1, "│", LCYAN, BLUE);
    g.text(c + 2 + nameW, r + 1, " Размер", YELLOW, BLUE, SIZE_W);
    for (int i = 0; i < rows; ++i) {
        int k = P.top + i;
        int y = r + 2 + i;
        bool sel = act && k == P.cur;
        u32 bg = sel ? CYAN : BLUE;
        if (k >= total) {
            g.fill(c + 1, y, w - 2, 1, BLUE);
            g.text(c + 1 + nameW, y, "│", LCYAN, BLUE);
            continue;
        }
        const fs::Node* it = (P.up && k == 0) ? nullptr : P.items[k - (P.up ? 1 : 0)];
        char name[128], sz[16];
        if (!it) { scopy(name, "..", sizeof(name)); scopy(sz, "<ВВЕРХ>", sizeof(sz)); }
        else {
            scopy(name, it->isDir ? "/" : " ", sizeof(name));
            scat(name, it->name, sizeof(name));
            sizeStr(it, sz);
        }
        u32 fg = sel ? BLACK : (!it || it->isDir ? WHITE : (isPython(it->name) ? LGREEN : LCYAN));
        g.text(c + 1, y, name, fg, bg, nameW);
        g.text(c + 1 + nameW, y, "│", sel ? BLACK : LCYAN, bg);
        g.text(c + 2 + nameW, y, sz, fg, bg, SIZE_W);
    }
    g.text(c + 1, r + h - 2, "", LCYAN, BLUE, w - 2);
    char foot[64]; char num[12]; int k = 0, v = P.n;
    do { num[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 10);
    int o = 0; while (k) foot[o++] = num[--k]; foot[o] = 0;
    scat(foot, " файлов и папок", sizeof(foot));
    g.text(c + 2, r + h - 2, foot, GRAY, BLUE, w - 4);
}

void Commander::paint(Grid& g, int c, int r, int w, int h) {
    c_ = c; r_ = r; w_ = w; h_ = h;
    int half = w / 2;
    paintPanel(g, 0, c, r, half, h - 1);
    paintPanel(g, 1, c + half, r, w - half, h - 1);
    // Нижняя строка: вопрос, если он задан, иначе последнее сообщение.
    if (ask_ == ASK_MKDIR) {
        char line[160]; scopy(line, "Новая папка: ", sizeof(line)); scat(line, answer_, sizeof(line)); scat(line, "_", sizeof(line));
        g.text(c, r + h - 1, line, YELLOW, BLACK, w);
    } else if (ask_ == ASK_DELETE) {
        g.text(c, r + h - 1, "Удалить выбранное? Д - да, любая другая клавиша - нет", LRED, BLACK, w);
    } else {
        g.text(c, r + h - 1, status_, GRAY, BLACK, w);
    }
}

Commander::Req Commander::activate(char* cmd, int cap) {
    Panel& P = p_[act_];
    if (P.up && P.cur == 0) { fs::Node* d = P.dir(); P.enter(d->parent ? d->parent : fs::root()); return NONE; }
    fs::Node* s = P.selected();
    if (!s) return NONE;
    if (s->isDir) { P.enter(s); return NONE; }
    char path[256];
    fs::pathOf(s, path, sizeof(path));
    // Python запускаем в консоли, остальное открывается как двойным щелчком в Файлах.
    if (isPython(s->name)) { scopy(cmd, "python \"", cap); scat(cmd, path, cap); scat(cmd, "\"", cap); return RUN; }
    scopy(cmd, path, cap);
    return OPEN;
}

void Commander::copyOrMove(bool move) {
    fs::Node* s = p_[act_].selected();
    fs::Node* dst = p_[1 - act_].dir();
    if (!s) { setStatus("Нечего копировать: выберите файл или папку"); return; }
    if (s->isDir && fs::isAncestor(s, dst)) { setStatus("Нельзя положить папку саму в себя"); return; }
    bool ok = move ? fs::move(s, dst) : fs::copy(s, dst) != nullptr;
    setStatus(ok ? (move ? "Перенесено: " : "Скопировано: ") : "Не вышло: ", s->name);
    refresh();
}

void Commander::finishAsk(bool yes) {
    Ask a = ask_;
    ask_ = ASK_NONE;
    if (!yes) { setStatus("Отменено"); return; }
    if (a == ASK_MKDIR) {
        if (!alen_ || !fs::validName(answer_)) { setStatus("Такое имя не годится"); return; }
        bool ok = fs::mkdir(p_[act_].dir(), answer_) != nullptr;
        setStatus(ok ? "Создана папка " : "Папка не создалась: ", answer_);
    } else if (a == ASK_DELETE) {
        fs::Node* s = p_[act_].selected();
        char name[96]; scopy(name, s ? s->name : "", sizeof(name));
        bool ok = s && fs::remove(s);
        setStatus(ok ? "Удалено: " : "Не удалилось: ", name);
    }
    refresh();
}

Commander::Req Commander::key(const ui::KeyEvent& e, char* cmd, int cap) {
    using namespace keyboard;
    if (!e.down) return NONE;
    if (ask_ == ASK_DELETE) { finishAsk(e.cp == U'д' || e.cp == U'Д' || e.cp == 'y' || e.cp == 'Y' || e.cp == 'l' || e.cp == 'L'); return NONE; }
    if (ask_ == ASK_MKDIR) {
        if (e.key == K_ENTER) finishAsk(true);
        else if (e.key == K_ESC) finishAsk(false);
        else if (e.key == K_BACKSPACE) { while (alen_ > 0 && (static_cast<u8>(answer_[alen_ - 1]) & 0xC0) == 0x80) --alen_; if (alen_) --alen_; answer_[alen_] = 0; }
        else if (e.cp >= ' ' && alen_ < static_cast<int>(sizeof(answer_)) - 5) { alen_ += utf8Encode(e.cp, answer_ + alen_); answer_[alen_] = 0; }
        return NONE;
    }
    Panel& P = p_[act_];
    int total = P.n + (P.up ? 1 : 0);
    int page = imax(1, rowsVisible() - 1);
    switch (e.key) {
        case K_TAB: act_ = 1 - act_; return NONE;
        case K_UP: if (P.cur > 0) --P.cur; return NONE;
        case K_DOWN: if (P.cur + 1 < total) ++P.cur; return NONE;
        case K_PGUP: P.cur = imax(0, P.cur - page); return NONE;
        case K_PGDN: P.cur = imin(total - 1, P.cur + page); return NONE;
        case K_HOME: P.cur = 0; return NONE;
        case K_END: P.cur = imax(0, total - 1); return NONE;
        case K_ENTER: return activate(cmd, cap);
        case K_BACKSPACE: { fs::Node* d = P.dir(); if (d->parent) P.enter(d->parent); return NONE; }
        case K_F3: case K_F4: {
            fs::Node* s = P.selected();
            if (!s || s->isDir) { setStatus("Выберите файл"); return NONE; }
            fs::pathOf(s, cmd, static_cast<u64>(cap));
            return e.key == K_F3 ? VIEW : EDIT;
        }
        case K_F5: copyOrMove(false); return NONE;
        case K_F6: copyOrMove(true); return NONE;
        case K_F7: ask_ = ASK_MKDIR; alen_ = 0; answer_[0] = 0; return NONE;
        case K_F8: case K_DELETE: if (P.selected()) ask_ = ASK_DELETE; return NONE;
        default: return NONE;
    }
}

Commander::Req Commander::click(int col, int row, bool dbl, char* cmd, int cap) {
    int half = w_ / 2;
    int idx = col < c_ + half ? 0 : 1;
    act_ = idx;
    Panel& P = p_[idx];
    int k = P.top + (row - r_ - 2);
    int total = P.n + (P.up ? 1 : 0);
    if (row < r_ + 2 || row >= r_ + 2 + rowsVisible() || k < 0 || k >= total) return NONE;
    P.cur = k;
    return dbl ? activate(cmd, cap) : NONE;
}
}

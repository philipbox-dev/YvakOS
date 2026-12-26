// ЫвакОС - редактор текстового режима. Строки хранятся символами Unicode, на диск
// уходят в UTF-8. Длинная строка обрезается на MAX_LEN: это редактор для конфигов
// и программ на Python, а не для романов.
#include "../ui/locale.hpp"
#include "text_editor.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"

namespace yvak::desk::tgrid {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

bool Editor::open(const char* p) {
    scopy(path_, p, sizeof(path_));
    n_ = 1; len_[0] = 0; row_ = col_ = top_ = left_ = 0; dirty_ = askQuit_ = false; msg_[0] = 0;
    fs::Node* f = fs::resolve(path_, nullptr);
    if (!f || f->isDir) return f == nullptr;   // нового файла нет - это нормально
    if (!f->data && f->ext) fs::load(f);
    if (!f->data) return true;
    const char* s = f->data;
    const char* end = f->data + f->size;
    while (s < end) {
        u32 cp;
        int k = utf8Decode(s, static_cast<int>(end - s), cp);
        if (k <= 0) { ++s; continue; }
        s += k;
        if (cp == '\r') continue;
        if (cp == '\n') { if (n_ < MAX_LINES) { len_[n_] = 0; ++n_; } continue; }
        if (cp == '\t') cp = ' ';
        int& L = len_[n_ - 1];
        if (L < MAX_LEN) text_[n_ - 1][L++] = cp;
    }
    if (n_ > 1 && len_[n_ - 1] == 0) --n_;   // последний перевод строки - не новая строка
    return true;
}

bool Editor::save() {
    u64 cap = static_cast<u64>(n_) * (MAX_LEN * 4 + 1) + 1;
    char* buf = static_cast<char*>(heap::kmalloc(cap));
    if (!buf) { scopy(msg_, "Не хватило памяти на сохранение", sizeof(msg_)); return false; }
    u64 o = 0;
    for (int i = 0; i < n_; ++i) {
        for (int k = 0; k < len_[i]; ++k) o += static_cast<u64>(utf8Encode(text_[i][k], buf + o));
        buf[o++] = '\n';
    }
    bool ok = fs::writePath(path_, buf, o) != nullptr;
    heap::kfree(buf);
    scopy(msg_, ok ? "Сохранено" : "Не сохранилось", sizeof(msg_));
    if (ok) dirty_ = false;
    return ok;
}

void Editor::insertLine(int at) {
    if (n_ >= MAX_LINES) return;
    for (int i = n_; i > at; --i) { len_[i] = len_[i - 1]; for (int k = 0; k < len_[i]; ++k) text_[i][k] = text_[i - 1][k]; }
    len_[at] = 0;
    ++n_;
}

void Editor::removeLine(int at) {
    for (int i = at; i + 1 < n_; ++i) { len_[i] = len_[i + 1]; for (int k = 0; k < len_[i]; ++k) text_[i][k] = text_[i + 1][k]; }
    if (n_ > 1) --n_;
}

void Editor::paint(Grid& g, int c, int r, int w, int h) {
    w_ = w; h_ = h - 2;
    char title[300];
    scopy(title, path_, sizeof(title));
    if (dirty_) { int k = 0; while (title[k]) ++k; if (k < 290) { title[k++] = ' '; title[k++] = '*'; title[k] = 0; } }
    g.box(c, r, w, h - 1, LCYAN, BLUE, false, title);
    int inner = w - 2;
    if (row_ < top_) top_ = row_;
    if (row_ >= top_ + h_ - 1) top_ = row_ - h_ + 2;
    if (col_ < left_) left_ = col_;
    if (col_ >= left_ + inner) left_ = col_ - inner + 1;
    for (int y = 0; y < h_ - 1; ++y) {
        int ln = top_ + y;
        for (int x = 0; x < inner; ++x) {
            int k = left_ + x;
            u32 cp = (ln < n_ && k < len_[ln]) ? text_[ln][k] : ' ';
            bool cur = ln == row_ && k == col_;
            put(c + 1 + x, r + 1 + y, cp, cur ? BLUE : YELLOW, cur ? LCYAN : BLUE);
        }
    }
    char st[160];
    int o = 0;
    auto add = [&](const char* s) { s = ui::locale::part(s); while (*s && o < 150) st[o++] = *s++; };
    auto num = [&](int v) { char t[12]; int k = 0; do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 10); while (k) st[o++] = t[--k]; };
    if (askQuit_) add("Есть несохранённое. F2 - сохранить и выйти, Esc - выйти без сохранения, другая - остаться");
    else {
        add(" Строка "); num(row_ + 1); add(" из "); num(n_); add(", столбец "); num(col_ + 1);
        add("   F2 сохранить, Esc выйти   "); add(msg_);
    }
    st[o] = 0;
    g.text(c, r + h - 1, st, askQuit_ ? YELLOW : BLACK, askQuit_ ? RED : CYAN, w);
}

bool Editor::key(const ui::KeyEvent& e) {
    using namespace keyboard;
    if (!e.down) return true;
    if (askQuit_) {
        askQuit_ = false;
        if (e.key == K_F2) return !save();
        if (e.key == K_ESC) return false;
        return true;
    }
    msg_[0] = 0;
    int& L = len_[row_];
    switch (e.key) {
        case K_ESC: if (dirty_) { askQuit_ = true; return true; } return false;
        case K_F2: save(); return true;
        case K_UP: if (row_ > 0) --row_; break;
        case K_DOWN: if (row_ + 1 < n_) ++row_; break;
        case K_LEFT: if (col_ > 0) --col_; else if (row_ > 0) { --row_; col_ = len_[row_]; } return true;
        case K_RIGHT: if (col_ < L) ++col_; else if (row_ + 1 < n_) { ++row_; col_ = 0; } return true;
        case K_HOME: col_ = 0; return true;
        case K_END: col_ = L; return true;
        case K_PGUP: row_ = row_ > h_ ? row_ - h_ : 0; break;
        case K_PGDN: row_ = row_ + h_ < n_ ? row_ + h_ : n_ - 1; break;
        case K_ENTER: {
            if (n_ >= MAX_LINES) return true;
            insertLine(row_ + 1);
            // Отступ как у строки выше: в Python без этого жить нельзя.
            int ind = 0;
            while (ind < len_[row_] && text_[row_][ind] == ' ') ++ind;
            if (col_ > 0 && col_ <= len_[row_] && text_[row_][col_ - 1] == ':') ind += 4;
            int& NL = len_[row_ + 1];
            for (int i = 0; i < ind && NL < MAX_LEN; ++i) text_[row_ + 1][NL++] = ' ';
            for (int k = col_; k < len_[row_] && NL < MAX_LEN; ++k) text_[row_ + 1][NL++] = text_[row_][k];
            len_[row_] = col_;
            ++row_; col_ = ind; dirty_ = true;
            return true;
        }
        case K_BACKSPACE:
            if (col_ > 0) { for (int k = col_ - 1; k + 1 < L; ++k) text_[row_][k] = text_[row_][k + 1]; --L; --col_; }
            else if (row_ > 0) {
                int prev = row_ - 1, pl = len_[prev];
                for (int k = 0; k < L && len_[prev] < MAX_LEN; ++k) text_[prev][len_[prev]++] = text_[row_][k];
                removeLine(row_); row_ = prev; col_ = pl;
            }
            dirty_ = true;
            return true;
        case K_DELETE:
            if (col_ < L) { for (int k = col_; k + 1 < L; ++k) text_[row_][k] = text_[row_][k + 1]; --L; }
            else if (row_ + 1 < n_) {
                for (int k = 0; k < len_[row_ + 1] && L < MAX_LEN; ++k) text_[row_][L++] = text_[row_ + 1][k];
                removeLine(row_ + 1);
            }
            dirty_ = true;
            return true;
        case K_TAB:
            for (int i = 0; i < 4 && L < MAX_LEN; ++i) { for (int k = L; k > col_; --k) text_[row_][k] = text_[row_][k - 1]; text_[row_][col_++] = ' '; ++L; }
            dirty_ = true;
            return true;
        default:
            if (e.cp >= ' ' && !(e.mods & (M_CTRL | M_ALT)) && L < MAX_LEN) {
                for (int k = L; k > col_; --k) text_[row_][k] = text_[row_][k - 1];
                text_[row_][col_++] = e.cp; ++L; dirty_ = true;
            }
            return true;
    }
    if (col_ > len_[row_]) col_ = len_[row_];
    return true;
}
}

// ЫвакОС - Телеграм текстового режима (text_telegram.hpp).
#include "text_telegram.hpp"
#include "../apps/shell.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"

namespace yvak::desk::tgrid {
using namespace tg;

namespace {
constexpr int EVENTS_PER_TICK = 64;
constexpr int LIST_W = 30;

void scopyN(char* d, const char* s, int cap) {
    int i = 0;
    if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    // Обрезали посреди буквы UTF-8: следующий байт - продолжение, отступаем к её началу.
    if (s && s[i]) while (i > 0 && (static_cast<u8>(s[i]) & 0xC0) == 0x80) --i;
    d[i] = 0;
}

bool sessionPath(char* out, int cap) {
    if (!shell::hasUser()) return false;
    scopyN(out, shell::userHome(), cap);
    int n = static_cast<int>(strlen(out));
    const char* tail = "/.telegram/session";
    for (int i = 0; tail[i] && n < cap - 1; ++i) out[n++] = tail[i];
    out[n] = 0;
    return true;
}
}

// ---------------------------------------------------------------- клиент

void TextTg::startClient() {
    if (started_) return;
    started_ = true;
    char path[256];
    fs::Node* f = sessionPath(path, sizeof(path)) ? fs::lookup(path, nullptr) : nullptr;
    if (f && fs::load(f) && f->data) start(reinterpret_cast<const u8*>(f->data), static_cast<u32>(f->size));
    else start(nullptr, 0);
}

void TextTg::open() { startClient(); }

void TextTg::saveSession(const u8* d, u32 n) {
    char path[256];
    if (sessionPath(path, sizeof(path))) fs::writePath(path, reinterpret_cast<const char*>(d), n);
}

void TextTg::tick() {
    // Сессия есть - клиент поднимается сам, чтобы сообщения шли и без открытого экрана.
    if (!started_) {
        char path[256];
        if (sessionPath(path, sizeof(path)) && fs::lookup(path, nullptr)) startClient();
        if (!started_) return;
    }
    for (int i = 0; i < EVENTS_PER_TICK; ++i) {
        Event* e = nextEvent();
        if (!e) break;
        handle(e);
        freeEvent(e);
    }
}

void TextTg::handle(Event* e) {
    switch (e->type) {
        case EV_STATE:
            auth_ = e->a;
            status_[0] = 0;
            if (auth_ == AS_READY) { ndlg_ = 0; loadDialogs(false); }
            if (auth_ == AS_NEED_KEYS) keyStep_ = 0;
            break;
        case EV_ERROR: scopyN(status_, e->text, sizeof(status_)); break;
        case EV_SAVE: saveSession(e->data, e->size); break;
        case EV_DIALOG: if (e->dialog) onDialog(*e->dialog); break;
        case EV_MESSAGE: if (e->msg) onMessage(*e->msg, e->a); break;
        case EV_READ: if (Dlg* d = find(e->peer)) d->unread = e->b; break;
        case EV_HISTORY_DONE:
            // Открыли чат и история пришла: прочитано до последнего сообщения в ней.
            if (inChat_ && nmsg_ && msgs_ && !markedRead_) { markRead(open_, msgs_[nmsg_ - 1].id); markedRead_ = true; }
            break;
        case EV_DELETED:
            if (inChat_ && e->peer == open_ && msgs_)
                for (int i = 0; i < nmsg_; ++i) if (msgs_[i].id == e->a) { for (int k = i + 1; k < nmsg_; ++k) msgs_[k - 1] = msgs_[k]; --nmsg_; break; }
            break;
        default: break;
    }
}

TextTg::Dlg* TextTg::find(const PeerKey& p) {
    for (int i = 0; i < ndlg_; ++i) if (dlg_[i].peer == p) return &dlg_[i];
    return nullptr;
}

// Закреплённые сверху, дальше по дате. Список короткий, вставками.
void TextTg::sortDialogs() {
    PeerKey keep = (sel_ < ndlg_) ? dlg_[sel_].peer : PeerKey{};
    for (int i = 1; i < ndlg_; ++i) {
        Dlg t = dlg_[i]; int j = i;
        auto above = [](const Dlg& a, const Dlg& b) { return a.pinned != b.pinned ? a.pinned : a.date > b.date; };
        while (j > 0 && above(t, dlg_[j - 1])) { dlg_[j] = dlg_[j - 1]; --j; }
        dlg_[j] = t;
    }
    for (int i = 0; i < ndlg_; ++i) if (dlg_[i].peer == keep) { sel_ = i; break; }
}

void TextTg::onDialog(const DialogInfo& d) {
    if (d.folder != 0) return;                 // архив в тексте не показываем
    Dlg* x = find(d.peer);
    if (!x) { if (ndlg_ >= MAX_DIALOGS) return; x = &dlg_[ndlg_++]; }
    x->peer = d.peer;
    scopyN(x->name, d.name[0] ? d.name : "без имени", sizeof(x->name));
    x->unread = d.unread; x->date = d.date; x->readOnly = d.readOnly; x->pinned = d.pinned;
    sortDialogs();
}

void TextTg::onMessage(const Msg& m, int kind) {
    // Чужой чат: поднять его наверх и прибавить непрочитанное.
    if (Dlg* d = find(m.chat)) {
        if (kind == MK_NEW) { d->date = m.date; if (!m.out && !(inChat_ && m.chat == open_)) ++d->unread; sortDialogs(); }
    }
    if (!inChat_ || !(m.chat == open_) || !msgs_) return;
    if (kind != MK_HISTORY && kind != MK_NEW && kind != MK_EDIT && kind != MK_MISSED) return;
    Line l;
    l.id = m.id; l.out = m.out;
    scopyN(l.from, m.out ? "Я" : (m.fromName[0] ? m.fromName : ""), sizeof(l.from));
    char text[TEXT_LEN];
    if (m.text && m.text[0]) scopyN(text, m.text, sizeof(text));
    else msgPreview(m, text, sizeof(text));
    if (m.service) { scopyN(l.from, "", sizeof(l.from)); }
    scopyN(l.text, text, sizeof(l.text));
    // По номеру: история приходит пачками в обратном порядке, новые - в конец.
    for (int i = 0; i < nmsg_; ++i) if (msgs_[i].id == m.id) { msgs_[i] = l; return; }
    if (nmsg_ >= MAX_MSGS) { for (int k = 1; k < nmsg_; ++k) msgs_[k - 1] = msgs_[k]; --nmsg_; }
    int at = nmsg_;
    while (at > 0 && msgs_[at - 1].id > m.id) --at;
    for (int k = nmsg_; k > at; --k) msgs_[k] = msgs_[k - 1];
    msgs_[at] = l;
    ++nmsg_;
    if (kind == MK_NEW && !m.out) markRead(open_, m.id);
}

void TextTg::openChat(int i) {
    if (i < 0 || i >= ndlg_) return;
    if (!msgs_) msgs_ = static_cast<Line*>(ui::allocBytes(sizeof(Line) * MAX_MSGS));
    if (!msgs_) { scopyN(status_, "Не хватило памяти на переписку", sizeof(status_)); return; }
    open_ = dlg_[i].peer;
    inChat_ = true;
    nmsg_ = 0; scroll_ = 0;
    markedRead_ = false;
    loadHistory(open_, 0);
    if (dlg_[i].unread) dlg_[i].unread = 0;
}

int TextTg::unread() const {
    int n = 0;
    for (int i = 0; i < ndlg_; ++i) n += dlg_[i].unread;
    return n;
}

// ---------------------------------------------------------------- ввод

void TextTg::submit() {
    if (!inputLen_) return;
    switch (auth_) {
        case AS_NEED_KEYS:
            if (keyStep_ == 0) {
                apiId_ = 0;
                for (const char* s = input_; *s >= '0' && *s <= '9'; ++s) apiId_ = apiId_ * 10 + (*s - '0');
                if (!apiId_) { scopyN(status_, "api_id - это число", sizeof(status_)); return; }
                keyStep_ = 1;
            } else {
                if (inputLen_ != 32) { scopyN(status_, "api_hash - ровно 32 символа", sizeof(status_)); return; }
                setKeys(apiId_, input_);
            }
            break;
        case AS_NEED_PHONE: sendPhone(input_); break;
        case AS_NEED_CODE: sendCode(input_); break;
        case AS_NEED_PASSWORD: sendPassword(input_); break;
        case AS_NEED_NAME: {
            char first[128]; int k = 0;
            const char* s = input_;
            while (*s && *s != ' ' && k < 127) first[k++] = *s++;
            first[k] = 0;
            while (*s == ' ') ++s;
            sendName(first, s);
            break;
        }
        case AS_READY:
            if (!inChat_) return;
            if (Dlg* d = find(open_); d && d->readOnly) { scopyN(status_, "В этот канал писать нельзя", sizeof(status_)); return; }
            sendText(open_, input_, 0);
            break;
        default: return;
    }
    inputLen_ = 0; input_[0] = 0;
    status_[0] = 0;
}

bool TextTg::key(const ui::KeyEvent& e) {
    using namespace keyboard;
    if (!started_) startClient();
    bool typing = auth_ != AS_READY && auth_ != AS_CONNECTING;
    if (auth_ == AS_READY && !inChat_) {
        switch (e.key) {
            case K_UP: sel_ = imax(0, sel_ - 1); return true;
            case K_DOWN: sel_ = imin(ndlg_ - 1, sel_ + 1); return true;
            case K_PGUP: sel_ = imax(0, sel_ - 10); return true;
            case K_PGDN: sel_ = imin(ndlg_ - 1, sel_ + 10); return true;
            case K_ENTER: openChat(sel_); return true;
            case K_ESC: return false;
            default: return true;
        }
    }
    if (auth_ == AS_READY && inChat_) {
        if (e.key == K_ESC) { inChat_ = false; return true; }
        if (e.key == K_PGUP) { scroll_ += 5; return true; }
        if (e.key == K_PGDN) { scroll_ = imax(0, scroll_ - 5); return true; }
        typing = true;
    }
    if (!typing) return e.key != K_ESC;
    if (e.key == K_ENTER) { submit(); return true; }
    if (e.key == K_BACKSPACE) {
        while (inputLen_ > 0 && (static_cast<u8>(input_[inputLen_ - 1]) & 0xC0) == 0x80) --inputLen_;
        if (inputLen_) --inputLen_;
        input_[inputLen_] = 0;
        return true;
    }
    if (e.key == K_ESC && auth_ != AS_READY) return false;
    if (e.cp >= ' ' && inputLen_ < INPUT_LEN - 5) { inputLen_ += utf8Encode(e.cp, input_ + inputLen_); input_[inputLen_] = 0; }
    return true;
}

const char* TextTg::keysHint() const {
    if (auth_ != AS_READY) return "Enter - дальше   Esc - выйти";
    if (!inChat_) return "Стрелки - выбрать чат   Enter - открыть   Esc - выйти";
    return "Enter - отправить   PgUp/PgDn - листать   Esc - к списку";
}

// ---------------------------------------------------------------- вывод

void TextTg::paintInput(Grid& g, int c, int r, int w, const char* prompt, bool secret) {
    g.fill(c, r, w, 1, BLUE);
    int pw = cpCount(prompt);
    g.text(c + 1, r, prompt, YELLOW, BLUE);
    int x = c + pw + 2, room = w - pw - 4;
    if (secret) {
        int n = imin(cpCount(input_), room);
        for (int i = 0; i < n; ++i) put(x + i, r, '*', WHITE, BLUE);
        put(x + n, r, '_', LCYAN, BLUE);
        return;
    }
    // Длинная строка: видно её конец, туда и пишем.
    const char* s = input_;
    int len = cpCount(s);
    while (len > room) { u32 cp; s += utf8Decode(s, -1, cp); --len; }
    g.text(x, r, s, WHITE, BLUE);
    put(x + len, r, '_', LCYAN, BLUE);
}

void TextTg::paintLogin(Grid& g, int c, int r, int w, int h) {
    int bw = imin(w - 4, 70), bh = 13;
    int bx = c + (w - bw) / 2, by = r + imax(1, (h - bh) / 2);
    g.box(bx, by, bw, bh, WHITE, BLUE, true, "Ывакграм");
    const char* prompt = "";
    const char* lines[4] = { "", "", "", "" };
    bool secret = false;
    switch (auth_) {
        case AS_CONNECTING: lines[0] = "Подключаюсь к серверам Telegram..."; break;
        case AS_NEED_KEYS:
            lines[0] = "Нужны свои ключи приложения: my.telegram.org,";
            lines[1] = "раздел API development tools. Один раз на флешку.";
            prompt = keyStep_ == 0 ? "api_id:" : "api_hash:";
            break;
        case AS_NEED_PHONE: lines[0] = "Номер телефона в международном виде, например"; lines[1] = "+79991234567"; prompt = "Телефон:"; break;
        case AS_NEED_CODE: lines[0] = "Код пришёл в Telegram на другом устройстве"; lines[1] = "или в SMS."; prompt = "Код:"; break;
        case AS_NEED_PASSWORD: lines[0] = "У аккаунта облачный пароль."; prompt = "Пароль:"; secret = true; break;
        case AS_NEED_NAME: lines[0] = "Новый аккаунт: имя и фамилия через пробел."; prompt = "Имя:"; break;
        default: break;
    }
    for (int i = 0; i < 4; ++i) g.text(bx + 2, by + 2 + i, lines[i], WHITE, BLUE, bw - 4);
    if (prompt[0]) paintInput(g, bx + 1, by + 8, bw - 2, prompt, secret);
    if (status_[0]) g.text(bx + 2, by + 10, status_, YELLOW, BLUE, bw - 4);
}

void TextTg::paintList(Grid& g, int c, int r, int w, int h) {
    g.box(c, r, w, h, LCYAN, BLUE, true, "Чаты");
    int rows = h - 2;
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + rows) top_ = sel_ - rows + 1;
    if (!ndlg_) { g.text(c + 2, r + 1, "Загружаю...", GRAY, BLUE, w - 4); return; }
    for (int i = 0; i < rows && top_ + i < ndlg_; ++i) {
        const Dlg& d = dlg_[top_ + i];
        bool on = top_ + i == sel_;
        u8 fg = on ? BLACK : (d.unread ? WHITE : GRAY), bg = on ? CYAN : BLUE;
        char num[12] = "";
        if (d.unread) { int v = d.unread, k = 0; char t[12]; do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 10); int j = 0; while (k) num[j++] = t[--k]; num[j] = 0; }
        int nw = cpCount(num);
        g.text(c + 1, r + 1 + i, d.name, fg, bg, w - 2 - (nw ? nw + 1 : 0));
        if (nw) g.text(c + w - 1 - nw - 1, r + 1 + i, num, on ? BLACK : YELLOW, bg, nw + 1);
    }
}

void TextTg::paintChat(Grid& g, int c, int r, int w, int h) {
    const Dlg* d = find(open_);
    g.box(c, r, w, h, LCYAN, BLACK, true, d ? d->name : "Чат");
    int inner = w - 4, bottom = r + h - 2;
    // Снизу вверх: последнее сообщение у строки ввода, scroll_ строк назад.
    int skip = scroll_, y = bottom;
    for (int i = nmsg_ - 1; i >= 0 && y > r; --i) {
        const Line& l = msgs_[i];
        // Перенос по словам в столбцы.
        const char* lines[64]; int lens[64]; int nl = 0;
        const char* s = l.text;
        while (*s && nl < 64) {
            const char* start = s; const char* lastSpace = nullptr; int cols = 0;
            while (*s && *s != '\n' && cols < inner) {
                if (*s == ' ') lastSpace = s;
                u32 cp; s += utf8Decode(s, -1, cp); ++cols;
            }
            if (*s && *s != '\n' && lastSpace) s = lastSpace + 1;
            lines[nl] = start; lens[nl] = static_cast<int>(s - start); ++nl;
            if (*s == '\n') ++s;
        }
        int need = nl + (l.from[0] ? 1 : 0);
        for (int k = need - 1; k >= 0 && y > r; --k) {
            if (skip > 0) { --skip; continue; }
            if (l.from[0] && k == 0) g.text(c + 2, y, l.from, l.out ? LGREEN : YELLOW, BLACK, inner);
            else {
                int li = k - (l.from[0] ? 1 : 0);
                char buf[TEXT_LEN];
                int n = imin(lens[li], TEXT_LEN - 1);
                memcpy(buf, lines[li], static_cast<u64>(n)); buf[n] = 0;
                g.text(c + 2, y, buf, l.out ? LCYAN : WHITE, BLACK, inner);
            }
            --y;
        }
        if (y > r && skip <= 0) --y;      // пустая строка между сообщениями
        else if (skip > 0) --skip;
    }
    if (!nmsg_) g.text(c + 2, r + 1, "Загружаю переписку...", GRAY, BLACK, inner);
}

void TextTg::paint(Grid& g, int c, int r, int w, int h) {
    g.fill(c, r, w, h, BLACK);
    if (auth_ != AS_READY) { paintLogin(g, c, r, w, h); return; }
    int lw = imin(LIST_W, w / 3);
    paintList(g, c, r, lw, h - 1);
    if (inChat_) paintChat(g, c + lw, r, w - lw, h - 1);
    else {
        g.box(c + lw, r, w - lw, h - 1, DGRAY, BLACK, true, "");
        g.text(c + lw + 3, r + 2, "Выберите чат слева и нажмите Enter.", GRAY, BLACK, w - lw - 6);
    }
    if (inChat_) paintInput(g, c, r + h - 1, w, "Сообщение:", false);
    else g.fill(c, r + h - 1, w, 1, BLACK);
    if (status_[0]) g.text(c + lw + 2, r + h - 2, status_, YELLOW, BLACK, w - lw - 4);
}
}

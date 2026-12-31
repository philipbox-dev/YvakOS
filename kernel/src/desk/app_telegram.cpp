// ЫвакОС - окно Телеграма. Состояние живёт в g_tg и переживает окно: чаты и
// уведомления работают и когда окно закрыто, а поток сети вообще о нём не знает.
#include "applist.hpp"
#include "tg_split.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "tg_app.hpp"
#include "../drivers/keyboard.hpp"
#include "../fs/ramfs.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/editor.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace tg;
constexpr int W = 1180, H = 780, TOP_H = 60, PIN_H = 46, BAR_H = 48, COMPOSE_H = 60, MAX_SELECT = 100;
constexpr int COMPOSE_LINES = 7, COMPOSE_PAD = 22, FIELD_H = 38, MAX_MESSAGE = 4096;

// Предел сервера считается в единицах UTF-16, а не в байтах.
int textUnits(const char* s) {
    int n = 0;
    for (; *s; ++s) {
        u8 c = (u8)*s;
        if ((c & 0xC0) != 0x80) n += c >= 0xF0 ? 2 : 1;
    }
    return n;
}

class TgWin;
TgWin* g_win = nullptr;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void itoa(int v, char* out) {
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; ++i) out[i] = t[n - 1 - i];
    out[n] = 0;
}
class TgWin : public Form {
public:
    TextField* f1;
    TextField* f2;
    Button* go;
    TextField* search;
    TextEditor* compose;
    Button* sendB;
    Button* attachB;
    Button* emojiB;
    Button* muteB;
    Button* forwardB;
    Button* deleteB;
    Button* cancelB;
    ChatList list;
    int replyId = 0, editId = 0, shownCompose = COMPOSE_H;
    char barTitle[NAME_LEN + 16] = "", barText[PREVIEW_LEN] = "";

    TgWin() : Form("Ывакграм", W, H) {
        setIcon("app-telegram");
        minW = 760;
        minH = 480;
        TgWin* self = this;
        f1 = add(new TextField(""));
        f2 = add(new TextField(""));
        f1->onEnter = [self]() { self->submit(); };
        f2->onEnter = [self]() { self->submit(); };
        go = add(new Button("Дальше", BTN_PRIMARY, "arrow-right"));
        go->onClick = [self]() { self->submit(); };

        search = add(new TextField("Поиск"));
        scopy(search->icon, "search", sizeof(search->icon));
        search->onChange = [self]() { self->invalidate(); };
        compose = add(new TextEditor());
        scopy(compose->placeholder, "Написать сообщение", sizeof(compose->placeholder));
        compose->border = true;
        compose->spell = true;
        compose->autoIndent = false;
        compose->padding = 10;
        compose->onChange = [self]() { self->composeChanged(); };
        compose->onKeyHook = [self](const KeyEvent& e) { return self->composeKey(e); };
        sendB = add(new Button("", BTN_PRIMARY, "send"));
        sendB->onClick = [self]() { self->sendOrVoice(); };
        attachB = add(new Button("", BTN_ICON, "paperclip"));
        attachB->onClick = [self]() { if (tgVoiceActive()) self->voiceCancel(); else self->attach(); };
        emojiB = add(new Button("", BTN_ICON, "smile"));
        emojiB->onClick = [self]() { self->emoji(); };
        muteB = add(new Button("Отключить уведомления", BTN_SECONDARY));
        muteB->onClick = []() { const DialogInfo* d = tgInfo(g_tg.open); if (d) setMute(g_tg.open, !tgMuted(*d)); };
        forwardB = add(new Button("Переслать", BTN_PRIMARY, "forward"));
        forwardB->onClick = [self]() { self->forwardSelected(); };
        deleteB = add(new Button("Удалить", BTN_SECONDARY, "trash-2"));
        deleteB->onClick = [self]() { self->deleteSelected(); };
        cancelB = add(new Button("Отмена", BTN_SECONDARY));
        cancelB->onClick = [self]() { g_tg.view.clearSelection(); self->layout(); self->invalidate(); };
        setTimer(500);
        stateChanged();
    }

    ~TgWin() override { g_win = nullptr; }

    int listW() const { return list.width(); }
    bool ready() const { return g_tg.auth == AS_READY; }
    bool hasBar() const { return replyId || editId; }
    bool hasPin() const { return g_tg.pinId && g_tg.pinId != g_tg.hiddenPin; }
    bool canWrite() const { const DialogInfo* d = tgInfo(g_tg.open); return d && !d->readOnly; }
    bool isAdmin() const { const DialogInfo* d = tgInfo(g_tg.open); return d && (!d->channel || !d->readOnly); }
    int pinH() const { return hasPin() ? PIN_H : 0; }
    int composeH() {
        if (!compose->visible) return COMPOSE_H;
        int lines = iclamp(compose->visualCount(), 1, COMPOSE_LINES);
        return imax(COMPOSE_H, lines * compose->linePx() + COMPOSE_PAD * 2);
    }
    int playerH() const { return tgPlayerVisible() ? TG_PLAYER_H : 0; }
    int bottomH() { return composeH() + (hasBar() ? BAR_H : 0) + tgUploadsH(g_tg.open); }
    Rect chatRect() {
        int y = TOP_H + playerH() + pinH();
        return Rect(listW(), y, clientW() - listW(), clientH() - y - bottomH());
    }

    void submit() {
        switch (g_tg.auth) {
            case AS_NEED_KEYS: {
                int id = 0;
                for (const char* s = f1->value(); *s >= '0' && *s <= '9'; ++s) id = id * 10 + (*s - '0');
                if (!id || f2->length() != 32) { scopy(g_tg.status, "api_id это число, api_hash ровно 32 символа.", sizeof(g_tg.status)); invalidate(); return; }
                setKeys(id, f2->value());
                break;
            }
            case AS_NEED_PHONE: sendPhone(f1->value()); break;
            case AS_NEED_CODE: sendCode(f1->value()); break;
            case AS_NEED_PASSWORD: sendPassword(f1->value()); f1->setText(""); break;
            case AS_NEED_NAME: sendName(f1->value(), f2->value()); break;
            default: break;
        }
        g_tg.status[0] = 0;
        invalidate();
    }

    void stateChanged() {
        bool login = !ready();
        int a = g_tg.auth;
        f1->visible = login && a != AS_CONNECTING;
        f2->visible = login && (a == AS_NEED_KEYS || a == AS_NEED_NAME);
        go->visible = f1->visible;
        search->visible = !login;
        f1->password = a == AS_NEED_PASSWORD;
        if (login) { f1->setText(""); f2->setText(""); }
        const char* p1 = a == AS_NEED_KEYS ? "api_id" : a == AS_NEED_PHONE ? "+7 999 123-45-67" : a == AS_NEED_CODE ? "Код" : a == AS_NEED_PASSWORD ? "Пароль" : "Имя";
        const char* p2 = a == AS_NEED_KEYS ? "api_hash" : "Фамилия, можно пусто";
        scopy(f1->placeholder, p1, sizeof(f1->placeholder));
        scopy(f2->placeholder, p2, sizeof(f2->placeholder));
        if (login && f1->visible) setFocus(f1);
        layout();
        invalidate();
    }

    void layout() override {
        int cx = clientW() / 2 - 180, cy = clientH() / 2 - 40, lw = listW();
        f1->r = Rect(cx, cy, 360, 44);
        f2->r = Rect(cx, cy + 56, 360, 44);
        go->r = Rect(cx, cy + (f2->visible ? 116 : 60), 360, 46);
        bool rail = g_tg.folders && g_tg.folders->n;
        int sx = rail ? ChatList::RAIL_W + 12 : 52;
        search->r = Rect(sx, 11, lw - sx - 12, 38);
        bool chat = ready() && g_tg.open.kind != P_NONE;
        bool selecting = chat && g_tg.view.selecting();
        bool write = chat && canWrite() && !selecting;
        bool voice = write && tgVoiceActive();
        compose->visible = emojiB->visible = write && !voice;
        sendB->visible = attachB->visible = write;
        // Пустое поле: вместо самолётика микрофон, как в Telegram Desktop.
        scopy(sendB->icon, voice || !composeBlank() ? "send" : "mic-vocal", sizeof(sendB->icon));
        scopy(attachB->icon, voice ? "x" : "paperclip", sizeof(attachB->icon));
        muteB->visible = chat && !canWrite() && !selecting;
        forwardB->visible = deleteB->visible = cancelB->visible = selecting;
        int y = clientH() - COMPOSE_H, right = clientW();
        attachB->r = Rect(lw + 10, y + 12, 36, 36);
        // Сколько строк занимает текст, зависит от ширины, поэтому сначала она.
        int fieldW = right - lw - 52 - 104;
        compose->setRect(Rect(lw + 52, y + 11, fieldW, FIELD_H));
        shownCompose = composeH();
        compose->setRect(Rect(lw + 52, clientH() - shownCompose + 11, fieldW, shownCompose - COMPOSE_PAD));
        emojiB->r = Rect(right - 96, y + 12, 36, 36);
        sendB->r = Rect(right - 54, y + 11, 44, 38);
        muteB->r = Rect(lw + (right - lw - 240) / 2, y + 11, 240, 38);
        char label[32];
        if (selecting) {
            scopy(label, "Переслать ", sizeof(label));
            itoa(g_tg.view.selectedCount(), label + strlen(label));
            forwardB->setText(label);
            scopy(label, "Удалить ", sizeof(label));
            itoa(g_tg.view.selectedCount(), label + strlen(label));
            deleteB->setText(label);
        }
        forwardB->r = Rect(lw + 12, y + 11, 160, 38);
        deleteB->r = Rect(lw + 180, y + 11, 150, 38);
        cancelB->r = Rect(right - 112, y + 11, 100, 38);
        if (muteB->visible) {
            const DialogInfo* d = tgInfo(g_tg.open);
            muteB->setText(d && tgMuted(*d) ? "Включить уведомления" : "Отключить уведомления");
        }
    }

    bool composeBlank() {
        for (const char* s = compose->text(); *s; ++s) if (*s != ' ' && *s != '\n' && *s != '\t') return false;
        return true;
    }

    void sendOrVoice() {
        if (tgVoiceActive()) { tgVoiceSend(); voiceDone(); return; }
        if (composeBlank() && g_tg.open.kind != P_NONE && !editId) {
            if (!tgVoiceStart(g_tg.open)) notify("Ывакграм", tgVoiceError(), "app-telegram", N_WARN);
            layout(); invalidate();
            return;
        }
        sendCurrent();
    }
    void voiceCancel() { tgVoiceCancel(); voiceDone(); }
    void voiceDone() {
        if (tgVoiceError()[0]) notify("Ывакграм", tgVoiceError(), "app-telegram", N_WARN);
        layout(); invalidate();
    }

    void paintVoice(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int lw = listW(), y = clientH() - COMPOSE_H;
        Rect r(lw + 52, y + 11, clientW() - lw - 52 - 64, FIELD_H);
        p.fillRound(r, 8, t.card);
        bool blink = (wm::nowMs() / 500) % 2;
        p.fillCircle(r.x + 18.f, r.y + r.h / 2.f, 6.f, blink ? t.danger : t.card);
        char tm[16]; u32 sec = tgVoiceMs() / 1000; int k = 0;
        if (sec / 60 >= 10) tm[k++] = (char)('0' + sec / 600 % 10);
        tm[k++] = (char)('0' + sec / 60 % 10); tm[k++] = ':';
        tm[k++] = (char)('0' + sec % 60 / 10); tm[k++] = (char)('0' + sec % 10); tm[k] = 0;
        p.textIn(Rect(r.x + 34, r.y, 60, r.h), tm, F.bodySemi, t.text, AL_LEFT | AL_VCENTER);
        Rect m(r.x + 100, r.y + r.h / 2 - 3, imax(40, r.w - 360), 6);
        p.fillRound(m, 3, t.window);
        int w = m.w * iclamp(tgVoiceLevel() * 3, 0, 100) / 100;
        if (w > 0) p.fillRound(Rect(m.x, m.y, w, m.h), 3, t.accent);
        p.textIn(Rect(m.right() + 16, r.y, r.right() - m.right() - 24, r.h), "Голосовое. Esc или крестик отменяют",
                 F.small, t.textDim, AL_LEFT | AL_VCENTER);
    }

    void composeChanged() {
        bool mic = !strcmp(sendB->icon, "mic-vocal");
        if (mic != composeBlank()) { layout(); invalidate(); }
        if (composeH() == shownCompose) return;
        layout();
        invalidate();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC && tgVoiceActive()) { voiceCancel(); return true; }
        if (e.down && e.key == keyboard::K_ENTER && tgVoiceActive()) { sendOrVoice(); return true; }
        return Form::onKeyContent(e);
    }

    bool composeKey(const KeyEvent& e) {
        bool ctrl = (e.mods & keyboard::M_CTRL) != 0, shift = (e.mods & keyboard::M_SHIFT) != 0;
        bool sends = cfgInt("tg.ctrlEnter", 0) ? ctrl : !shift;
        if (e.key == keyboard::K_ENTER && sends) { sendCurrent(); return true; }
        if (e.key == 'v' && (e.mods & keyboard::M_CTRL) && clipboard::image()) { pasteImage(); return true; }
        return false;
    }

    void pasteImage() {
        if (const Surface* s = clipboard::image()) tgSendSurface(g_tg.open, *s);
    }

    void clearCompose() {
        compose->setText("", 0);
        composeChanged();
    }

    void clearBar() {
        replyId = editId = 0;
        barTitle[0] = barText[0] = 0;
        layout();
        invalidate();
    }

    void beginReply(int id) {
        const Msg* m = g_tg.view.find(id);
        if (!m) return;
        editId = 0;
        replyId = id;
        const DialogInfo* d = tgInfo(g_tg.open);
        scopy(barTitle, m->out ? "Вы" : m->fromName[0] ? m->fromName : d ? d->name : "", sizeof(barTitle));
        msgPreview(*m, barText, sizeof(barText));
        layout();
        setFocus(compose);
        invalidate();
    }

    void beginEdit(int id) {
        const Msg* m = g_tg.view.find(id);
        if (!m) return;
        replyId = 0;
        editId = id;
        scopy(barTitle, "Редактирование", sizeof(barTitle));
        msgPreview(*m, barText, sizeof(barText));
        fillForEdit(*m);
        layout();
        setFocus(compose);
        invalidate();
    }

    // Выделение возвращается разметкой: иначе правка одной буквы стёрла бы его на сервере.
    void fillForEdit(const Msg& m) {
        const char* text = m.text ? m.text : "";
        int cap = (int)strlen(text) * 2 + 4096;
        char* t = (char*)allocBytes((u64)cap);
        if (!t) { compose->setText(text, -1); return; }
        markdownOf(text, m.spans, m.nspans, t, cap);
        compose->setText(t, -1);
        freeBytes(t);
    }

    // Длинный текст уходит несколькими сообщениями, ответом становится только первое.
    void sendParts(const char* text) {
        static char part[MAX_MESSAGE * 4 + 1];
        auto reply = replyId;
        while (*text) {
            unsigned n = splitChunk(text, MAX_MESSAGE);
            memcpy(part, text, n);
            part[n] = 0;
            g_tg.view.addLocal(part, reply);
            sendText(g_tg.open, part, reply);
            reply = 0;
            text += n;
        }
    }

    void sendCurrent() {
        const char* text = compose->text();
        bool blank = true;
        for (const char* s = text; *s && blank; ++s) blank = *s == ' ' || *s == '\n' || *s == '\t';
        if (blank || g_tg.open.kind == P_NONE) return;
        if (editId) {
            // Правку разрезать нельзя: это одно сообщение. Ошибка сервера пришла бы, когда
            // поле уже очищено, и текст пропал бы.
            if (textUnits(text) > MAX_MESSAGE) {
                notify("Ывакграм", "Правка слишком длинная, предел 4096 знаков.", "app-telegram", N_WARN);
                return;
            }
            editText(g_tg.open, editId, text);
        } else {
            sendParts(text);
        }
        compose->setText("", 0);
        clearBar();
    }

    void attach() {
        PeerKey to = g_tg.open;
        fileDialog(this, FD_OPEN, "Отправить файл", nullptr, nullptr, [to](const char* path) { tgSendFile(to, path); });
    }

    void emoji() {
        Point o = toScreen(clientW() - 8, clientH() - composeH());
        TgWin* self = this;
        tgEmojiPanel(this, o.x, o.y, [self](const char* s) {
            self->compose->insertText(s, (int)strlen(s));
            self->composeChanged();
            self->setFocus(self->compose);
        });
    }

    void forwardSelected() {
        int ids[MAX_SELECT], n = g_tg.view.selectedIds(ids, MAX_SELECT);
        tgForwardPicker(this, g_tg.open, ids, n);
        g_tg.view.clearSelection();
        layout();
        invalidate();
    }

    void deleteSelected() {
        int ids[MAX_SELECT], n = g_tg.view.selectedIds(ids, MAX_SELECT);
        askDelete(ids, n);
    }

    void askDelete(const int* ids, int n) {
        const DialogInfo* d = tgInfo(g_tg.open);
        bool choice = d && !d->channel && !d->self;
        tgDeleteAsk(this, g_tg.open, ids, n, choice);
    }

    void seek(int id) {
        if (g_tg.view.scrollToId(id)) return;
        g_tg.seekId = id;
        g_tg.seekPages = 0;
        if (!g_tg.historyBusy && !g_tg.historyEnd) {
            g_tg.historyBusy = true;
            loadHistory(g_tg.open, g_tg.oldest);
        }
    }

    void statusLine(const DialogInfo& d, char* out, int cap) { tgStatusLine(d, out, cap); }

    void paintLogin(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int a = g_tg.auth, cx = clientW() / 2 - 180, cy = clientH() / 2 - 40;
        p.iconCentered("app-telegram", 64, Rect(0, cy - 190, clientW(), 72), t.text);
        const char* title = a == AS_NEED_KEYS ? "Ключи приложения" : a == AS_CONNECTING ? "Подключаюсь" : a == AS_NEED_PHONE ? "Вход в Телеграм" :
                            a == AS_NEED_CODE ? "Код из Телеграма" : a == AS_NEED_PASSWORD ? "Облачный пароль" : "Новый аккаунт";
        const char* hint = a == AS_NEED_KEYS ? "Нужны свои api_id и api_hash: зайдите на my.telegram.org, раздел API development tools. Хватит одного раза." :
                           a == AS_CONNECTING ? "Договариваюсь о ключах с сервером. Первый раз это пара секунд." :
                           a == AS_NEED_PHONE ? "Номер телефона в международном формате." :
                           a == AS_NEED_CODE ? "Код придёт в другом вашем Телеграме или в СМС." :
                           a == AS_NEED_PASSWORD ? "На аккаунте включена двухэтапная проверка." : "Такого номера ещё нет, как вас зовут?";
        p.textIn(Rect(0, cy - 112, clientW(), 34), title, F.title, t.text, AL_CENTER | AL_VCENTER);
        p.textWrap(Rect(cx, cy - 74, 360, 60), hint, F.small, t.textDim);
        if (g_tg.status[0]) p.textWrap(Rect(cx, go->r.bottom() + 12, 360, 48), g_tg.status, F.small, t.danger);
    }

    // Полоса под списком: есть ли связь с сервером. Без неё непонятно, почему молчит чат.
    static constexpr int NET_H = 28;
    int shownNet = -1;
    void paintNet(Painter& p) {
        const Theme& t = theme();
        int lw = listW(), y = clientH() - NET_H;
        shownNet = netState();
        p.fill(Rect(0, y, lw, NET_H), t.sidebar);
        p.fill(Rect(0, y, lw, 1), t.divider);
        Color c = shownNet == NET_READY ? t.success : shownNet == NET_CONNECTING ? t.warning : t.danger;
        const char* text = shownNet == NET_READY ? "На связи" : shownNet == NET_CONNECTING ? "Соединяюсь с Телеграмом" : "Нет связи, пробую снова";
        p.fillCircle(20.f, (float)y + NET_H / 2.f, 4.f, c);
        p.textIn(Rect(34, y, lw - 40, NET_H), text, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void onTimer() override {
        Form::onTimer();
        if (ready() && netState() != shownNet) invalidate(Rect(0, clientH() - NET_H, listW(), NET_H));
    }

    void paintHeader(Painter& p, const DialogInfo& d) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int x = listW(), w = clientW() - x;
        p.fill(Rect(x, 0, w, TOP_H), t.sidebar);
        char line[64];
        statusLine(d, line, sizeof(line));
        int nameY = line[0] ? 9 : 18;
        p.textIn(Rect(x + 18, nameY, w - 40, 24), d.self ? "Избранное" : d.name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (line[0]) p.textIn(Rect(x + 18, 33, w - 40, 18), line, F.small, d.status == US_ONLINE ? t.accent : t.textDim, AL_LEFT | AL_VCENTER);
        p.fill(Rect(x, TOP_H - 1, w, 1), t.divider);
    }

    void paintPin(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int x = listW(), w = clientW() - x;
        Rect r(x, TOP_H + playerH(), w, PIN_H);
        p.fill(r, t.sidebar);
        p.fill(Rect(x + 16, r.y + 8, 3, r.h - 16), t.accent);
        p.textIn(Rect(x + 28, r.y + 5, w - 80, 18), "Закреплённое сообщение", F.small, t.accent, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(x + 28, r.y + 23, w - 80, 18), g_tg.pinText, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.iconCentered("x", 18, Rect(clientW() - 44, r.y, 36, r.h), t.textDim);
        p.fill(Rect(x, r.bottom() - 1, w, 1), t.divider);
    }

    void paintBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int x = listW(), w = clientW() - x, y = clientH() - composeH() - BAR_H;
        p.fill(Rect(x, y, w, BAR_H), t.sidebar);
        p.icon(editId ? "pencil" : "reply", 20, x + 18, y + 14, t.accent);
        p.fill(Rect(x + 52, y + 9, 3, BAR_H - 18), t.accent);
        p.textIn(Rect(x + 62, y + 6, w - 120, 18), barTitle, F.small, t.accent, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x + 62, y + 24, w - 120, 18), barText, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.iconCentered("x", 18, Rect(clientW() - 44, y, 36, BAR_H), t.textDim);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (!ready()) { paintLogin(p); return; }
        int lw = listW();
        list.paint(p, Rect(0, 0, lw, clientH() - NET_H), search->value());
        paintNet(p);
        const DialogInfo* d = tgInfo(g_tg.open);
        if (!d) {
            p.textIn(Rect(lw, 0, clientW() - lw, clientH()), "Выберите, кому хотели бы написать", F.small, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        ViewContext ctx;
        ctx.group = d->group;
        ctx.channel = d->channel;
        ctx.self = d->self;
        ctx.readOutbox = d->readOutbox;
        g_tg.view.paint(p, chatRect(), ctx);
        paintHeader(p, *d);
        if (playerH()) tgPlayerPaint(p, Rect(lw, TOP_H, clientW() - lw, TG_PLAYER_H));
        if (hasPin()) paintPin(p);
        if (hasBar()) paintBar(p);
        if (int up = tgUploadsH(g_tg.open)) tgUploadPaint(p, Rect(lw, chatRect().bottom(), clientW() - lw, up), g_tg.open);
        int ch = composeH();
        p.fill(Rect(lw, clientH() - ch, clientW() - lw, ch), t.sidebar);
        if (tgVoiceActive() && canWrite()) paintVoice(p);
    }

    void openFromList(PeerKey p) {
        tgOpenChat(p);
    }

    void mouseChat(const MouseEvent& e) {
        Rect c = chatRect();
        int lw = listW();
        bool down = e.type == MOUSE_DOWN && e.button == BTN_LEFT;
        int playH = playerH(), upH = tgUploadsH(g_tg.open);
        // Щелчок по шапке чата открывает профиль, как в Telegram Desktop.
        if (e.type == MOUSE_UP && e.button == BTN_LEFT && e.y < TOP_H && g_tg.open.kind) {
            tgProfileOpen(this, g_tg.open);
            return;
        }
        if (playH && e.y >= TOP_H && e.y < TOP_H + playH) {
            MouseEvent m = e;
            tgPlayerMouse(m, Rect(lw, TOP_H, clientW() - lw, TG_PLAYER_H), toScreen(e.x, e.y));
            invalidate();
            return;
        }
        if (down && upH && e.y >= c.bottom() && e.y < c.bottom() + upH) {
            tgUploadClick(e.x, e.y, Rect(lw, c.bottom(), clientW() - lw, upH), g_tg.open);
            return;
        }
        if (down && hasPin() && e.y >= TOP_H + playH && e.y < TOP_H + playH + PIN_H) {
            if (e.x >= clientW() - 44) { g_tg.hiddenPin = g_tg.pinId; layout(); }
            else seek(g_tg.pinId);
            invalidate();
            return;
        }
        if (down && hasBar() && e.y >= c.bottom() + upH && e.y < clientH() - composeH()) {
            if (e.x >= clientW() - 44) { if (editId) clearCompose(); clearBar(); }
            else if (replyId) { seek(replyId); invalidate(); }
            return;
        }
        if (!c.contains(e.x, e.y) || g_tg.open.kind == P_NONE) return;
        if (e.type == MOUSE_WHEEL) {
            g_tg.view.scrollBy(e.wheel * 80);
            if (g_tg.view.atTop() && !g_tg.historyBusy && !g_tg.historyEnd) {
                g_tg.historyBusy = true;
                loadHistory(g_tg.open, g_tg.oldest);
            }
            invalidate();
        } else if (down) {
            if (g_tg.view.click(e.x - lw, e.y - c.y)) { layout(); invalidate(); }
        } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
            messageMenu(e.x, e.y, g_tg.view.messageAt(e.x - lw, e.y - c.y));
        }
    }

    void messageMenu(int x, int y, int id) {
        const Msg* m = id ? g_tg.view.find(id) : nullptr;
        const DialogInfo* d = tgInfo(g_tg.open);
        if (!m || !d) return;
        bool write = !d->readOnly;
        Point s = toScreen(x, y);
        // Сервер отказывает, если прав нет, поэтому меню только не предлагает заведомо
        // невозможного: в канале без права писать нет ни правки, ни закрепа.
        tgMessageMenu(this, s.x, s.y, m, write, m->out && m->text && !m->media && write, m->out || !d->group || isAdmin(), nullptr);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (!ready()) return;
        int lw = listW();
        Rect lr(0, 0, lw, clientH() - NET_H);
        if (e.x < lw) {
            if (e.type == MOUSE_DOWN && e.y >= lr.bottom()) return;
            if (e.type == MOUSE_WHEEL) {
                list.wheel(e.wheel * 80, lr, search->value());
                invalidate();
                return;
            }
            if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
                PeerKey p = list.at(e.y, lr);
                Point s = toScreen(e.x, e.y);
                if (p.kind) tgChatMenu(this, s.x, s.y, p);
                return;
            }
            bool redraw = false, drawer = false;
            PeerKey p = list.mouse(e, lr, search->value(), redraw, drawer);
            if (drawer) tgDrawer(this);
            if (p.kind) openFromList(p);
            if (redraw) invalidate();
            return;
        }
        mouseChat(e);
    }

    void onFocus(bool f) override {
        Form::onFocus(f);
        // Открытый чат мог накопить непрочитанное, пока окно было в фоне.
        TgDialog* d = f ? tgFind(g_tg.open) : nullptr;
        if (d && d->d.unread) {
            tgMarkRead(g_tg.open, d->d.topId);
            d->d.unread = 0;
            g_tg.listDirty = true;
            invalidate();
        }
    }

    void onEscape() override {
        if (g_tg.view.selecting()) { g_tg.view.clearSelection(); layout(); invalidate(); return; }
        if (hasBar()) { if (editId) clearCompose(); clearBar(); return; }
        tgHistorySave();
        g_tg.open = {};
        g_tg.view.reset({});
        g_tg.pinId = 0;
        layout();
        invalidate();
    }

    void chatChanged() {
        replyId = editId = 0;
        layout();
        if (compose->visible) setFocus(compose);
        invalidate();
    }

};
}

void tgOpenChat(PeerKey p) {
    if (p == g_tg.open) return;
    tgHistorySave();
    g_tg.open = p;
    g_tg.view.reset(p);
    g_tg.historyBusy = true;
    g_tg.historyEnd = false;
    g_tg.oldest = 0;
    g_tg.refreshing = tgHistoryLoad(p);
    if (g_tg.refreshing) { g_tg.view.markSaved(); g_tg.view.requestReplies(); }
    g_tg.seekId = 0;
    g_tg.pinId = g_tg.hiddenPin = 0;
    g_tg.pinText[0] = 0;
    loadHistory(p, 0);
    loadPinned(p);
    if (TgDialog* d = tgFind(p)) {
        if (d->d.unread) tgMarkRead(p, d->d.topId);
        d->d.unread = 0;
        g_tg.listDirty = true;
    }
    if (g_win) g_win->chatChanged();
}

void tgMessageAction(int action, int id) {
    if (!g_win) return;
    const Msg* m = g_tg.view.find(id);
    if (!m) return;
    PeerKey chat = g_tg.open;
    switch (action) {
        case TA_REPLY: g_win->beginReply(id); break;
        case TA_EDIT: g_win->beginEdit(id); break;
        case TA_PIN:
        case TA_UNPIN: {
            bool unpin = action == TA_UNPIN;
            messageBox(g_win, "Ывакграм", unpin ? "Открепить это сообщение?" : "Закрепить это сообщение?", "Да|Нет", DLG_QUESTION,
                       [chat, id, unpin](int r) { if (r == 0) pinMessage(chat, id, unpin); });
            break;
        }
        case TA_COPY:
            if (m->text) clipboard::set(m->text, (int)strlen(m->text));
            break;
        case TA_SAVE:
            fileDialog(g_win, FD_SAVE, "Сохранить как", nullptr, m->fileName[0] ? m->fileName : "photo.jpg",
                       [id](const char* path) { g_tg.view.saveAs(id, path); });
            break;
        case TA_FORWARD: tgForwardPicker(g_win, chat, &id, 1); break;
        case TA_DELETE: g_win->askDelete(&id, 1); break;
        case TA_COPY_IMAGE: g_tg.view.copyImage(id); break;
        case TA_SELECT:
            g_tg.view.select(id);
            g_win->layout();
            g_win->invalidate();
            break;
        default: break;
    }
}

void tgOpenUrl(const char* url, bool ask) {
    if (tgOpenLink(url)) return;
    bool web = !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8);
    if (!web || !launchBrowser) return;
    if (!ask || !g_win) { launchBrowser(url); return; }
    char* copy = (char*)allocBytes(strlen(url) + 1);
    if (!copy) return;
    memcpy(copy, url, strlen(url) + 1);
    char text[300];
    scopy(text, "Открыть ссылку?\n", sizeof(text));
    scopy(text + strlen(text), url, (int)sizeof(text) - (int)strlen(text));
    messageBox(g_win, "Ывакграм", text, "Открыть|Отмена", DLG_QUESTION, [copy](int r) {
        if (r == 0) launchBrowser(copy);
        freeBytes(copy);
    });
}

Window* tgWindow() { return g_win; }
void tgRepaint() { if (g_win) g_win->invalidate(); }
void repaintTelegram() { tgRepaint(); }
bool telegramFocused() { return g_win && wm::focused() == g_win; }
void telegramStateChanged() { if (g_win) g_win->stateChanged(); }

void telegramTrayClick() {
    if (g_win && wm::active() == g_win && !g_win->minimized) { g_win->close(); return; }
    if (g_win && g_win->minimized) wm::restore(g_win);
    launchTelegram(nullptr);
}

Window* launchTelegram(const char*) {
    tgSetQuit(false);
    tgEnsureClient();
    if (g_win) { g_win->requestFocus(); return g_win; }
    g_win = new TgWin();
    g_win->centerOn(nullptr);
    wm::add(g_win, true);
    return g_win;
}
}

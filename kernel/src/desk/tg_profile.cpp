// ЫвакОС - профиль собеседника по щелчку на шапку чата, как боковая панель Telegram
// Desktop: аватар, телефон, о себе, день рождения, общие медиа по видам и общие группы.
// Медиа листаются страницами по 60 через messages.search, картинки идут тем же путём,
// что и в ленте: кеш, скачивание, разбор вне потока интерфейса.
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "fileutil.hpp"
#include "../ui/widgets.hpp"
#include "../drivers/keyboard.hpp"
#include "player.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int AUDIO_TICK_MS = 500;
constexpr int WIN_W = 440, WIN_H = 720, PAD = 20, HEAD_H = 56, ROW_H = 52, INFO_ROW_H = 58;
constexpr int AVATAR = 112, ACTION_W = 116, ACTION_H = 64, ACTION_GAP = 10, GRID_GAP = 3, LIST_ROW = 64;
constexpr int MAX_ITEMS = 600, MAX_THUMB_REQ = 6, LOAD_AHEAD = 400, MAX_ROWS = 16, MAX_INFO = 5;
constexpr int PAGE_MAIN = -1, PAGE_COMMON = MF_COUNT;

struct Kind { const char* icon; const char* one; const char* few; const char* many; const char* title; };
const Kind KINDS[MF_COUNT] = {
    { "image", "фото", "фото", "фото", "Фото" },
    { "play", "видео", "видео", "видео", "Видео" },
    { "file", "файл", "файла", "файлов", "Файлы" },
    { "music", "аудиофайл", "аудиофайла", "аудиофайлов", "Аудио" },
    { "link", "ссылка", "ссылки", "ссылок", "Ссылки" },
    { "mic-vocal", "голосовое", "голосовых", "голосовых", "Голосовые" },
    { "sparkles", "GIF", "GIF", "GIF", "GIF" },
};
const char* const MONTHS[12] = { "января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября", "ноября", "декабря" };

bool gridKind(int page) { return page == MF_PHOTOS || page == MF_VIDEOS || page == MF_GIFS; }

struct Item {
    Msg* m = nullptr;
    Surface img;
    u8 imgState = 0;          // 0 не просили, 1 качается, 2 есть, 3 не вышло
    u64 imgToken = 0, fileToken = 0;
};

struct InfoRow { const char* icon; char value[ABOUT_LEN]; const char* label; bool copy, wrap; };

void append(char* out, int cap, const char* s) {
    int k = (int)strlen(out);
    tgvCopy(out + k, s, cap - k);
}

class ProfileWin;
ProfileWin* g_profile = nullptr;

class ProfileWin : public Window {
public:
    explicit ProfileWin(PeerKey p) : Window("Профиль", WIN_W, WIN_H, WF_DECOR | WF_RESIZE), peer_(p) {
        setIcon("user");
        minW = 360; minH = 480;
        items_ = (Item*)allocBytes(sizeof(Item) * MAX_ITEMS);
        if (items_) for (int i = 0; i < MAX_ITEMS; ++i) new (&items_[i]) Item();
        for (int& c : counts_) c = -1;
        loadPeerInfo(p);
        loadMediaCounts(p);
        if (p.kind == P_USER) loadCommonChats(p);
        setTimer(AUDIO_TICK_MS);
    }

    // Строки с аудио показывают, сколько проиграно: пока трек идёт, перерисовываюсь сам.
    void onTimer() override {
        if (page_ != PAGE_MAIN && page_ != PAGE_COMMON && !gridKind(page_) && tgPlayerMsgId() && player::active()) invalidate();
    }
    ~ProfileWin() override {
        clearItems();
        if (items_) freeBytes(items_);
        g_profile = nullptr;
    }

    PeerKey peer() const { return peer_; }

    void info(const PeerInfo& in) { info_ = in; haveInfo_ = true; invalidate(); }
    void counts(const int* n) { for (int i = 0; i < MF_COUNT; ++i) counts_[i] = n[i]; invalidate(); }
    void common(const CommonChat* list, int n) {
        ncommon_ = imin(n, MAX_COMMON);
        for (int i = 0; i < ncommon_; ++i) common_[i] = list[i];
        invalidate();
    }

    bool message(u64 token, Msg* m) {
        if (!token || token != searchToken_ || !items_) return false;
        if (n_ < MAX_ITEMS) items_[n_++].m = m;
        else { if (m->text) freeBytes(m->text); freeBytes(m); }
        return true;
    }
    void searchDone(u64 token, int total, int got, int last) {
        if (!token || token != searchToken_) return;
        searchToken_ = 0;
        total_ = total;
        lastId_ = last;
        end_ = got == 0 || n_ >= total || n_ >= MAX_ITEMS;
        invalidate();
    }

    bool fileDone(u64 token, u8* data, u32 size, bool ok) {
        for (int i = 0; i < n_; ++i) {
            Item& it = items_[i];
            if (it.imgToken == token) {
                if (busy_ > 0) --busy_;
                if (ok && data) {
                    tgCacheWrite(thumbRef(*it.m), data, size);
                    if (tgDecode(token, data, size, cellSize(), cellSize())) return true;
                } else if (data) {
                    freeBytes(data);
                }
                it.imgToken = 0;
                it.imgState = 3;
                invalidate();
                return true;
            }
            if (it.fileToken == token) {
                it.fileToken = 0;
                if (ok && data) openDownloaded(*it.m, data, size);
                else notify("Ывакграм", "Не скачалось, попробуйте ещё раз.", "app-telegram", N_WARN);
                if (data) freeBytes(data);
                invalidate();
                return true;
            }
        }
        return false;
    }
    bool imageReady(u64 token, Surface& img, bool ok) {
        for (int i = 0; i < n_; ++i) {
            Item& it = items_[i];
            if (it.imgToken != token) continue;
            it.imgToken = 0;
            it.imgState = ok ? 2 : 3;
            if (ok) it.img = img;
            invalidate();
            return ok;
        }
        return false;
    }

    void paint(Painter& p) override {
        p.fill(Rect(0, 0, clientW(), clientH()), theme().window);
        if (page_ == PAGE_MAIN) paintMain(p);
        else paintPage(p);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) {
            scroll_ = iclamp(scroll_ - e.wheel * 60, 0, imax(0, contentH_ - clientH()));
            maybeMore();
            invalidate();
            return;
        }
        if (e.type != MOUSE_UP || e.button != BTN_LEFT) return;
        if (page_ == PAGE_MAIN) clickMain(e.x, e.y);
        else clickPage(e.x, e.y);
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down || e.key != keyboard::K_ESC) return false;
        if (page_ != PAGE_MAIN) openPage(PAGE_MAIN);
        else destroy();
        return true;
    }

private:
    PeerKey peer_;
    PeerInfo info_{};
    bool haveInfo_ = false;
    int counts_[MF_COUNT];
    CommonChat common_[MAX_COMMON];
    int ncommon_ = 0;
    int page_ = PAGE_MAIN, scroll_ = 0, contentH_ = 0;
    Item* items_ = nullptr;
    int n_ = 0, total_ = 0, lastId_ = 0, busy_ = 0;
    bool end_ = false;
    u64 searchToken_ = 0;
    Rect actionR_[3], rowR_[MAX_ROWS], backR_;
    int rowPage_[MAX_ROWS] = {}, nrows_ = 0;
    InfoRow infoRows_[MAX_INFO];
    Rect infoR_[MAX_INFO];
    int ninfo_ = 0;

    const DialogInfo* dialog() const { return tgInfo(peer_); }
    static const FileRef& thumbRef(const Msg& m) { return m.media == M_PHOTO && m.file.kind ? m.file : m.thumb; }
    int cellSize() const { return imax(40, (clientW() - GRID_GAP * 4) / 3); }

    void clearItems() {
        for (int i = 0; i < n_; ++i) {
            if (items_[i].m) {
                if (items_[i].m->text) freeBytes(items_[i].m->text);
                freeBytes(items_[i].m);
            }
            items_[i].img.release();
            items_[i] = Item();
        }
        n_ = total_ = lastId_ = busy_ = 0;
        end_ = false;
    }

    void openPage(int page) {
        clearItems();
        page_ = page;
        scroll_ = 0;
        searchToken_ = 0;
        if (page >= 0 && page < MF_COUNT) more();
        invalidate();
    }

    void more() {
        if (searchToken_ || end_ || page_ < 0 || page_ >= MF_COUNT) return;
        searchToken_ = tgvNextToken();
        searchMedia(searchToken_, peer_, page_, lastId_);
    }

    void maybeMore() {
        if (page_ >= 0 && page_ < MF_COUNT && scroll_ + clientH() + LOAD_AHEAD >= contentH_) more();
    }

    char* addInfo(const char* icon, const char* label, bool copy, bool wrap) {
        InfoRow& r = infoRows_[ninfo_++];
        r.icon = icon; r.label = label; r.copy = copy; r.wrap = wrap; r.value[0] = 0;
        return r.value;
    }

    void buildInfo() {
        ninfo_ = 0;
        if (!haveInfo_) return;
        if (info_.phone[0]) {
            char* v = addInfo("phone", "Телефон", true, false);
            tgvCopy(v, "+", ABOUT_LEN);
            append(v, ABOUT_LEN, info_.phone);
        }
        if (info_.about[0]) tgvCopy(addInfo("info", peer_.kind == P_USER ? "О себе" : "Описание", true, true), info_.about, ABOUT_LEN);
        if (info_.username[0]) {
            char* v = addInfo("user", "Имя пользователя", true, false);
            tgvCopy(v, "@", ABOUT_LEN);
            append(v, ABOUT_LEN, info_.username);
        }
        // Возраст не считаю: в своей системе мы его тоже нигде не показываем.
        if (info_.bdDay && info_.bdMonth >= 1 && info_.bdMonth <= 12) {
            char* v = addInfo("calendar", "День рождения", false, false);
            tgvNum(info_.bdDay, v);
            append(v, ABOUT_LEN, " ");
            append(v, ABOUT_LEN, MONTHS[info_.bdMonth - 1]);
            if (info_.bdYear) {
                char year[8];
                tgvNum(info_.bdYear, year);
                append(v, ABOUT_LEN, " ");
                append(v, ABOUT_LEN, year);
            }
        }
    }

    int infoTextH(const char* s) const {
        int lines = 1 + textWidth(fonts().body, s) / imax(1, clientW() - PAD * 2 - 40);
        return imin(6, lines) * 22 + 6;
    }

    int paintHeader(Painter& p, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const DialogInfo* d = dialog();
        int w = clientW();
        if (d) tgAvatar(p, peer_, d->photo, d->name, Rect((w - AVATAR) / 2, y, AVATAR, AVATAR));
        y += AVATAR + 12;
        p.textIn(Rect(PAD, y, w - 2 * PAD, 30), d ? (d->self ? "Избранное" : d->name) : "", F.title, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        y += 30;
        char line[64] = "";
        if (d) tgStatusLine(*d, line, sizeof(line));
        if (haveInfo_ && info_.members && !line[0]) tgPlural(info_.members, "участник", "участника", "участников", line, sizeof(line));
        p.textIn(Rect(PAD, y, w - 2 * PAD, 20), line, F.small, d && d->status == US_ONLINE ? t.accent : t.textDim, AL_CENTER | AL_VCENTER);
        return y + 36;
    }

    int paintActions(Painter& p, int y) {
        const Theme& t = theme();
        const DialogInfo* d = dialog();
        bool muted = d && tgMuted(*d), pinned = d && d->pinned;
        const char* icons[3] = { "message-circle", muted ? "bell" : "bell-off", pinned ? "pin-off" : "pin" };
        const char* labels[3] = { "Сообщение", muted ? "Со звуком" : "Без звука", pinned ? "Открепить" : "Закрепить" };
        int ax = (clientW() - 3 * ACTION_W - 2 * ACTION_GAP) / 2;
        for (int i = 0; i < 3; ++i) {
            Rect r(ax + i * (ACTION_W + ACTION_GAP), y, ACTION_W, ACTION_H);
            actionR_[i] = r;
            p.fillRound(r, RADIUS_S, mix(t.window, t.text, 14));
            p.iconCentered(icons[i], 22, Rect(r.x, r.y + 8, r.w, 26), t.accent);
            p.textIn(Rect(r.x, r.y + 36, r.w, 20), labels[i], fonts().small, t.text, AL_CENTER | AL_VCENTER);
        }
        return y + ACTION_H + 18;
    }

    int paintRow(Painter& p, int y, const char* icon, const char* text, int page) {
        const Theme& t = theme();
        int w = clientW();
        if (nrows_ < MAX_ROWS) { rowR_[nrows_] = Rect(0, y, w, ROW_H); rowPage_[nrows_] = page; ++nrows_; }
        p.iconCentered(icon, 22, Rect(PAD, y + (ROW_H - 24) / 2, 24, 24), t.textDim);
        p.textIn(Rect(PAD + 40, y, w - PAD * 2 - 40, ROW_H), text, fonts().body, t.text, AL_LEFT | AL_VCENTER);
        return y + ROW_H;
    }

    void paintMain(Painter& p) {
        const Theme& t = theme();
        int w = clientW();
        int y = paintActions(p, paintHeader(p, PAD - scroll_));
        buildInfo();
        for (int i = 0; i < ninfo_; ++i) {
            const InfoRow& r = infoRows_[i];
            int h = r.wrap ? infoTextH(r.value) + 30 : INFO_ROW_H;
            infoR_[i] = Rect(0, y, w, h);
            p.iconCentered(r.icon, 20, Rect(PAD, y + 8, 24, 24), t.textDim);
            p.textWrap(Rect(PAD + 40, y + 6, w - PAD * 2 - 40, h - 30), r.value, fonts().body, t.text);
            p.textIn(Rect(PAD + 40, y + h - 24, w - PAD * 2 - 40, 18), r.label, fonts().small, t.textDim, AL_LEFT | AL_VCENTER);
            y += h;
        }
        if (ninfo_) { p.fill(Rect(0, y + 6, w, 8), mix(t.window, t.text, 10)); y += 20; }
        nrows_ = 0;
        for (int k = 0; k < MF_COUNT; ++k) {
            if (counts_[k] <= 0) continue;
            char text[48];
            tgPlural(counts_[k], KINDS[k].one, KINDS[k].few, KINDS[k].many, text, sizeof(text));
            y = paintRow(p, y, KINDS[k].icon, text, k);
        }
        int common = ncommon_ ? ncommon_ : haveInfo_ ? info_.common : 0;
        if (common) {
            char text[48];
            tgPlural(common, "общая группа", "общие группы", "общих групп", text, sizeof(text));
            y = paintRow(p, y, "users", text, PAGE_COMMON);
        }
        if (!nrows_ && counts_[0] < 0) p.textIn(Rect(PAD, y + 10, w - 2 * PAD, 24), "Загружаю…", fonts().small, t.textDim, AL_CENTER | AL_VCENTER);
        contentH_ = y + scroll_ + PAD;
    }

    void clickMain(int x, int y) {
        for (int i = 0; i < 3; ++i) if (actionR_[i].contains(x, y)) { action(i); return; }
        for (int i = 0; i < ninfo_; ++i) {
            if (!infoR_[i].contains(x, y) || !infoRows_[i].copy) continue;
            clipboard::set(infoRows_[i].value, (int)strlen(infoRows_[i].value));
            notify("Ывакграм", "Скопировано.", "copy", N_OK);
            return;
        }
        for (int i = 0; i < nrows_; ++i) if (rowR_[i].contains(x, y)) { openPage(rowPage_[i]); return; }
    }

    void backToChat() {
        tgOpenChat(peer_);
        if (Window* w = tgWindow()) w->requestFocus();
        destroy();
    }

    void action(int i) {
        if (i == 0) { backToChat(); return; }
        const DialogInfo* d = dialog();
        if (!d) return;
        TgDialog* td = tgFind(peer_);
        if (i == 1) {
            bool mute = !tgMuted(*d);
            setMute(peer_, mute);
            if (td) td->d.muteUntil = mute ? 0x7FFFFFFF : 0;
        } else {
            bool pin = !d->pinned;
            setDialogPin(peer_, pin);
            if (td) td->d.pinned = pin;
        }
        g_tg.listDirty = true;
        tgRepaint();
        invalidate();
    }

    void paintPage(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), y = HEAD_H - scroll_;
        if (page_ == PAGE_COMMON) {
            for (int i = 0; i < ncommon_; ++i, y += LIST_ROW) {
                FileRef none;
                tgAvatar(p, common_[i].peer, none, common_[i].name, Rect(PAD, y + 10, 44, 44));
                p.textIn(Rect(PAD + 58, y, w - PAD * 2 - 58, LIST_ROW), common_[i].name, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
        } else if (gridKind(page_)) {
            int cell = cellSize();
            for (int i = 0; i < n_; ++i) {
                Rect r(GRID_GAP + (i % 3) * (cell + GRID_GAP), y + (i / 3) * (cell + GRID_GAP), cell, cell);
                if (r.bottom() >= HEAD_H && r.y <= clientH()) paintCell(p, items_[i], r);
            }
            y += ((n_ + 2) / 3) * (cell + GRID_GAP);
        } else {
            for (int i = 0; i < n_; ++i, y += LIST_ROW)
                if (y + LIST_ROW >= HEAD_H && y <= clientH()) paintListRow(p, items_[i], Rect(0, y, w, LIST_ROW));
        }
        if (searchToken_) p.textIn(Rect(0, y + 8, w, 24), "Загружаю…", F.small, t.textDim, AL_CENTER | AL_VCENTER);
        else if (!n_ && page_ != PAGE_COMMON) p.textIn(Rect(0, y + 8, w, 24), "Здесь пусто", F.small, t.textDim, AL_CENTER | AL_VCENTER);
        contentH_ = y + scroll_ + PAD;

        p.fill(Rect(0, 0, w, HEAD_H), t.window);
        backR_ = Rect(8, 8, 40, 40);
        p.iconCentered("arrow-left", 22, backR_, t.text);
        p.textIn(Rect(56, 0, w - 72, HEAD_H), page_ == PAGE_COMMON ? "Общие группы" : KINDS[page_].title, F.sub, t.text, AL_LEFT | AL_VCENTER);
        p.fill(Rect(0, HEAD_H - 1, w, 1), t.divider);
    }

    void paintCell(Painter& p, Item& it, Rect r) {
        if (!it.imgState && busy_ < MAX_THUMB_REQ) requestThumb(it);
        if (it.imgState == 2) p.blitScaledRound(it.img, r, 0);
        else p.fill(r, mix(theme().window, theme().text, 24));
        if (it.m->media == M_VIDEO && it.m->seconds > 0) {
            char clock[16];
            tgvClock(it.m->seconds, clock);
            Rect b(r.x + 6, r.bottom() - 26, textWidth(fonts().caption, clock) + 14, 20);
            p.fillRound(b, 10, rgba(0x000000, 140));
            p.textIn(b, clock, fonts().caption, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
        }
        if (it.fileToken) p.iconCentered("download", 28, r, rgb(0xFFFFFF));
    }

    void requestThumb(Item& it) {
        const FileRef& f = thumbRef(*it.m);
        if (!f.kind) { it.imgState = 3; return; }
        it.imgState = 1;
        it.imgToken = tgvNextToken();
        u8* data = nullptr;
        u32 size = 0;
        if (tgCacheRead(f, data, size)) {
            if (!tgDecode(it.imgToken, data, size, cellSize(), cellSize())) { it.imgToken = 0; it.imgState = 3; }
            return;
        }
        ++busy_;
        download(it.imgToken, f);
    }

    // Адрес ссылки: у скрытой ссылки он лежит за текстом, у обычной это кусок текста.
    static void firstUrl(const Msg& m, char* out, int cap) {
        out[0] = 0;
        if (!m.text) return;
        for (int i = 0; i < m.nspans; ++i) {
            const TextSpan& s = m.spans[i];
            if (s.kind == SP_LINK) { tgvCopy(out, m.text + s.url, cap); return; }
            if (s.kind != SP_URL) continue;
            int n = imin(cap - 1, s.to - s.from);
            memcpy(out, m.text + s.from, (u64)n);
            out[n] = 0;
            return;
        }
        tgvCopy(out, m.text, cap);
    }

    void rowTitle(const Msg& m, char* title, int cap) const {
        if (page_ == MF_LINKS) { firstUrl(m, title, cap); return; }
        if (m.performer[0] && m.title[0]) {
            tgvCopy(title, m.performer, cap);
            append(title, cap, " - ");
            append(title, cap, m.title);
            return;
        }
        tgvCopy(title, m.fileName[0] ? m.fileName : m.media == M_VOICE ? "Голосовое сообщение" : "Файл", cap);
    }

    void rowSub(const Msg& m, char* sub, int cap) const {
        if (page_ == MF_LINKS) { tgvCopy(sub, m.text ? m.text : "", cap); return; }
        char when[16], size[24];
        tgDateShort(m.date, when, sizeof(when));
        if (m.seconds > 0) {
            tgvClock(m.seconds, size);
        } else {
            u64 kb = m.file.size >> 10;
            tgvNum((int)(kb >= 1024 ? kb / 1024 : kb), size);
            append(size, sizeof(size), kb >= 1024 ? " МБ" : " КБ");
        }
        tgvCopy(sub, size, cap);
        append(sub, cap, ", ");
        append(sub, cap, when);
    }

    // Как в Telegram Desktop: 01:02, а у играющего трека 00:04 / 01:02.
    static void mmss(int sec, char* out) {
        if (sec < 0) sec = 0;
        int h = sec / 3600, m = sec / 60 % 60, s = sec % 60, k = 0;
        if (h) { tgvNum(h, out); while (out[k]) ++k; out[k++] = ':'; }
        out[k++] = (char)('0' + m / 10); out[k++] = (char)('0' + m % 10); out[k++] = ':';
        out[k++] = (char)('0' + s / 10); out[k++] = (char)('0' + s % 10); out[k] = 0;
    }

    void audioSub(const Msg& m, bool current, char* sub, int cap) const {
        int total = m.seconds > 0 ? m.seconds : 0;
        if (current && player::durMs()) total = (int)(player::durMs() / 1000);
        char a[16], b[16];
        mmss(total, b);
        if (!current) { tgvCopy(sub, b, cap); return; }
        mmss((int)(player::posMs() / 1000), a);
        tgvCopy(sub, a, cap);
        append(sub, cap, " / ");
        append(sub, cap, b);
    }

    void paintListRow(Painter& p, Item& it, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect ic(r.x + PAD, r.y + 10, 44, 44);
        p.fillRound(ic, 22, t.accent);
        bool audio = MessageView::isAudio(*it.m), loading = false;
        bool current = audio && tgPlayerMsgId(&loading) == it.m->id;
        const char* icon = it.fileToken ? "download" : KINDS[page_].icon;
        if (audio) icon = current && loading ? "hourglass" : current && player::active() && !player::paused() ? "pause" : "play";
        p.iconCentered(icon, 20, ic, rgb(0xFFFFFF));
        char title[200], sub[120];
        rowTitle(*it.m, title, sizeof(title));
        if (audio) audioSub(*it.m, current && !loading, sub, sizeof(sub));
        else rowSub(*it.m, sub, sizeof(sub));
        int tx = ic.right() + 14, tw = r.w - tx - PAD;
        p.textIn(Rect(tx, r.y + 10, tw, 22), title, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(tx, r.y + 34, tw, 18), sub, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    int itemAt(int x, int y) const {
        int at = y - HEAD_H + scroll_;
        if (!gridKind(page_)) return at / LIST_ROW;
        int cell = cellSize() + GRID_GAP, col = (x - GRID_GAP) / cell;
        return col >= 0 && col < 3 ? at / cell * 3 + col : -1;
    }

    void clickPage(int x, int y) {
        if (backR_.contains(x, y)) { openPage(PAGE_MAIN); return; }
        if (y < HEAD_H) return;
        int i = itemAt(x, y);
        if (page_ == PAGE_COMMON) {
            if (i < 0 || i >= ncommon_) return;
            peer_ = common_[i].peer;
            backToChat();
            return;
        }
        if (i >= 0 && i < n_) openItem(i);
    }

    void openItem(int i) {
        Item& it = items_[i];
        const Msg& m = *it.m;
        if (page_ == MF_LINKS) {
            char url[256];
            firstUrl(m, url, sizeof(url));
            tgOpenUrl(url, true);
            return;
        }
        if (page_ == MF_PHOTOS) { openPhotos(i); return; }
        if (MessageView::isAudio(m)) {
            // Нажали на тот, что уже играет: пауза и обратно, а не запуск с начала.
            bool loading = false;
            if (tgPlayerMsgId(&loading) == m.id && !loading && player::active()) { player::pause(!player::paused()); invalidate(); repaintTelegram(); return; }
            playAudio(i);
            return;
        }
        if (it.fileToken || !m.file.kind) return;
        it.fileToken = tgvNextToken();
        download(it.fileToken, m.file);
        invalidate();
    }

    // Музыка и голосовые идут в проигрыватель Телеграма, а не в Аудиас: весь список
    // страницы становится очередью, как в настоящем клиенте.
    void playAudio(int at) {
        auto* list = (TgTrack*)allocBytes(sizeof(TgTrack) * (u64)imax(1, n_));
        if (!list) return;
        int k = 0, cur = 0;
        for (int i = 0; i < n_; ++i) {
            const Msg& m = *items_[i].m;
            if (!MessageView::isAudio(m) || !m.file.kind) continue;
            if (i == at) cur = k;
            MessageView::trackOf(m, list[k++]);
        }
        if (k) tgPlayerStartList(list, k, cur);
        freeBytes(list);
        repaintTelegram();
    }

    // Фото листаются в обычном просмотрщике, но своим списком: в ленте их может и не быть.
    void openPhotos(int at) {
        auto* refs = (TgPhotoRef*)allocBytes(sizeof(TgPhotoRef) * (u64)imax(1, n_));
        if (!refs) return;
        int k = 0, cur = 0;
        for (int i = 0; i < n_; ++i) {
            const Msg& m = *items_[i].m;
            if (m.media != M_PHOTO || !m.file.kind) continue;
            if (i == at) cur = k;
            TgPhotoRef& r = refs[k++];
            r.id = m.id; r.date = m.date; r.video = false; r.file = m.file;
            tgvCopy(r.from, m.fromName, sizeof(r.from));
            tgvCopy(r.caption, m.text ? m.text : "", sizeof(r.caption));
        }
        if (k) tgOpenPhotoList(refs, k, cur);
        freeBytes(refs);
    }

    void openDownloaded(const Msg& m, u8* data, u32 size) {
        bool audio = m.media == M_MUSIC || m.media == M_VOICE;
        fs::Node* dir = audio ? tgDownloads() : userDir("Загрузки");
        if (!dir) return;
        char name[FILE_NAME_LEN], uniq[FILE_NAME_LEN];
        int k = 0;
        for (int i = 0; m.fileName[i] && k < FILE_NAME_LEN - 1; ++i) {
            // Имя пришло от чужого человека: никаких путей внутри.
            char c = m.fileName[i];
            name[k++] = c == '/' || c == '\\' ? '_' : c;
        }
        name[k] = 0;
        if (!name[0]) tgvCopy(name, m.media == M_VOICE ? "voice.ogg" : m.media == M_VIDEO ? "video.mp4" : "file", sizeof(name));
        fs::downloadName(dir, name, uniq, sizeof(uniq));
        if (!writeAll(dir, uniq, (const char*)data, (int)size)) { notify("Ывакграм", "Не удалось сохранить файл.", "app-telegram", N_WARN); return; }
        fs::Node* f = fs::find(dir, uniq);
        if (!f) return;
        if (m.media == M_VIDEO) tgOpenVideo(f, m.id);
        else openFile(f);
    }
};
}

void tgProfileOpen(Window* owner, PeerKey p) {
    if (!p.kind) return;
    if (g_profile && g_profile->peer() == p) { g_profile->requestFocus(); return; }
    if (g_profile) g_profile->destroy();
    g_profile = new ProfileWin(p);
    if (owner) {
        // Справа от окна Телеграма, как боковая панель; не влезает - поверх его правого края.
        Rect wa = wm::workAreaFor(owner);
        int x = owner->frame.right() + 8;
        if (x + g_profile->frame.w > wa.right()) x = owner->frame.right() - g_profile->frame.w - 16;
        g_profile->moveTo(imax(wa.x, x), imax(wa.y, owner->frame.y));
    }
    wm::add(g_profile, true);
}

// Всё, что клиент присылает для панели. Ответы закрытой панели просто выбрасываются.
bool tgProfileEvent(Event* e) {
    switch (e->type) {
        case EV_MESSAGE:
            if (e->a != MK_SEARCH) return false;
            if (g_profile && e->msg && g_profile->message(e->token, e->msg)) e->msg = nullptr;
            return true;
        case EV_SEARCH_DONE:
            if (g_profile) g_profile->searchDone(e->token, e->a, e->b, (int)e->size);
            return true;
        case EV_PEER_INFO:
            if (g_profile && e->data && e->peer == g_profile->peer()) g_profile->info(*(const PeerInfo*)e->data);
            return true;
        case EV_MEDIA_COUNTS:
            if (g_profile && e->data && e->peer == g_profile->peer()) g_profile->counts((const int*)e->data);
            return true;
        case EV_COMMON:
            if (g_profile && e->data && e->peer == g_profile->peer()) g_profile->common((const CommonChat*)e->data, (int)e->size);
            return true;
        default:
            return false;
    }
}

bool tgProfileFile(u64 token, u8* data, u32 size, bool ok) { return g_profile && g_profile->fileDone(token, data, size, ok); }
bool tgProfileImageReady(u64 token, Surface& img, bool ok) { return g_profile && g_profile->imageReady(token, img, ok); }
}

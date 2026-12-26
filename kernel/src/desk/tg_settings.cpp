// ЫвакОС - настройки Телеграма. Были одной страницей с пятью переключателями, теперь разделы
// как в настольном клиенте. Правило простое: нет кода, который читает ключ, нет и переключателя.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "api.hpp"
#include "fileutil.hpp"
#include "tg_app.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int WIN_W = 780, WIN_H = 600, NAV_W = 210, NAV_ROW = 44, ROW = 48, TOP = 20, SEG_W = 300, GIB_MIN = 1, GIB_MAX = 16;

enum Page { PG_PROFILE, PG_NOTIFY, PG_CHATS, PG_DATA, PG_COUNT };
const char* const PAGE_NAME[PG_COUNT] = { "Профиль", "Уведомления", "Чаты", "Данные и память" };
const char* const PAGE_ICON[PG_COUNT] = { "user", "bell", "message-circle", "hard-drive" };

// Уведомления по типам чатов хранит сервер, остальное живёт на этой машине.
enum Cloud { C_USERS, C_CHATS, C_CHANNELS, C_TEXT, C_COUNT };
const char* const CLOUD_TEXT[C_COUNT] = { "Личные чаты", "Группы", "Каналы", "Показывать текст сообщения" };
const char* const CLOUD_ICON[C_COUNT] = { "user", "users", "megaphone", "message-circle" };

struct LocalOption { int page; const char* key; int fallback; const char* text; const char* icon; };
const LocalOption LOCAL[] = {
    { PG_NOTIFY, "tg.sound",      1, "Звук на этом компьютере",        "volume-2" },
    { PG_NOTIFY, "tg.popup",      1, "Всплывающие уведомления",        "message-square" },
    { PG_NOTIFY, "tg.notifyOpen", 0, "Уведомлять и об открытом чате",  "eye" },
    { PG_CHATS,  "tg.readMark",   1, "Отмечать сообщения прочитанными", "check-check" },
    { PG_CHATS,  "tg.ctrlEnter",  0, "Отправлять по Ctrl+Enter",       "keyboard" },
    { PG_CHATS,  "tg.compact",    0, "Компактный список чатов",        "list" },
};
constexpr int LOCAL_COUNT = sizeof(LOCAL) / sizeof(LOCAL[0]);

class SettingsWin;
SettingsWin* g_settings = nullptr;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }

void sizeLine(char* out, int cap) {
    char size[24];
    sizeText(tgCacheBytes(), size);
    scopy(out, "Занято на диске: ", cap);
    scat(out, size, cap);
}

class SettingsWin : public Form {
public:
    int page = PG_PROFILE;
    Switch* cloud[C_COUNT];
    Switch* local[LOCAL_COUNT];
    Segmented* textSize;
    Segmented* autoPhoto;
    Slider* cacheLimit;
    Button* bSaved;
    Button* bLogout;
    Button* bFolder;
    Button* bWipe;
    char used[64] = "";

    SettingsWin() : Form("Настройки Телеграма", WIN_W, WIN_H) {
        setIcon("app-telegram");
        g_settings = this;
        makeSwitches();
        makeControls();
        refresh();
        openPage(PG_PROFILE);
    }
    ~SettingsWin() override { if (g_settings == this) g_settings = nullptr; }

    void refresh() {
        int now = tgNow();
        cloud[C_USERS]->on = g_tg.scopeMute[NS_USERS] <= now;
        cloud[C_CHATS]->on = g_tg.scopeMute[NS_CHATS] <= now;
        cloud[C_CHANNELS]->on = g_tg.scopeMute[NS_BROADCASTS] <= now;
        cloud[C_TEXT]->on = g_tg.scopePreview[NS_USERS];
        for (int i = 0; i < LOCAL_COUNT; ++i) local[i]->on = cfgInt(LOCAL[i].key, LOCAL[i].fallback) != 0;
        invalidate();
    }

    void layout() override {
        int right = clientW() - 68, y = TOP + 34;
        for (int i = 0; i < C_COUNT; ++i) cloud[i]->r = Rect(right, y + i * ROW + 12, 48, 24);
        int rows[PG_COUNT] = {};
        rows[PG_NOTIFY] = C_COUNT;
        for (int i = 0; i < LOCAL_COUNT; ++i) {
            int page = LOCAL[i].page;
            int base = page == PG_NOTIFY ? y + 34 : y;
            local[i]->r = Rect(right, base + rows[page]++ * ROW + 12, 48, 24);
        }
        int body = NAV_W + 24, wide = clientW() - body - 24;
        textSize->r = Rect(clientW() - SEG_W - 20, y + rows[PG_CHATS] * ROW + 8, SEG_W, 36);
        autoPhoto->r = Rect(clientW() - SEG_W - 20, y + 8, SEG_W, 36);
        cacheLimit->r = Rect(clientW() - SEG_W - 20, y + 2 * ROW + 12, SEG_W, 24);
        bSaved->r = Rect(body, 150, 220, 40);
        bLogout->r = Rect(body, 200, 220, 40);
        bFolder->r = Rect(body, y + 4 * ROW, imin(wide, 240), 40);
        bWipe->r = Rect(body, y + 5 * ROW, imin(wide, 240), 40);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, NAV_W, clientH()), t.sidebar);
        p.fill(Rect(NAV_W, 0, 1, clientH()), t.divider);
        for (int i = 0; i < PG_COUNT; ++i) paintNav(p, i);
        switch (page) {
            case PG_PROFILE: paintProfile(p); break;
            case PG_NOTIFY: paintNotify(p); break;
            case PG_CHATS: paintChats(p); break;
            default: paintData(p); break;
        }
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || e.x >= NAV_W) return;
        int i = (e.y - TOP) / NAV_ROW;
        if (e.y >= TOP && i < PG_COUNT) openPage(i);
    }

    void onEscape() override { destroy(); }

private:
    Rect navRow(int i) const { return Rect(10, TOP + i * NAV_ROW, NAV_W - 20, NAV_ROW - 4); }

    void makeSwitches() {
        SettingsWin* self = this;
        for (int i = 0; i < C_COUNT; ++i) {
            cloud[i] = add(new Switch(false));
            int which = i;
            cloud[i]->onChange = [self, which]() { self->cloudChanged(which); };
        }
        for (int i = 0; i < LOCAL_COUNT; ++i) {
            local[i] = add(new Switch(false));
            int which = i;
            local[i]->onChange = [self, which]() { self->localChanged(which); };
        }
    }

    void makeControls() {
        SettingsWin* self = this;
        textSize = add(new Segmented());
        textSize->add("Мелкий"); textSize->add("Обычный"); textSize->add("Крупный");
        textSize->selected = iclamp(cfgInt("tg.textSize", 1), 0, 2);
        textSize->onChange = [](int i) { setCfgInt("tg.textSize", i); g_tg.view.relayout(); tgRepaint(); };
        autoPhoto = add(new Segmented());
        autoPhoto->add("Всегда"); autoPhoto->add("В личных"); autoPhoto->add("Вручную");
        autoPhoto->selected = iclamp(cfgInt("tg.autoPhoto", 0), 0, 2);
        autoPhoto->onChange = [](int i) { setCfgInt("tg.autoPhoto", i); };
        cacheLimit = add(new Slider(GIB_MIN, GIB_MAX, iclamp(cfgInt("tg.cacheGb", 4), GIB_MIN, GIB_MAX)));
        cacheLimit->onChange = [self]() { setCfgInt("tg.cacheGb", self->cacheLimit->value); self->invalidate(); };
        bSaved = add(new Button("Открыть Избранное", BTN_SECONDARY, "bookmark"));
        bSaved->onClick = [self]() { if (g_tg.profile.self.kind) tgOpenChat(g_tg.profile.self); self->destroy(); };
        bLogout = add(new Button("Выйти из аккаунта", BTN_SECONDARY, "log-out"));
        bLogout->onClick = [self]() { self->askLogout(); };
        bFolder = add(new Button("Папка загрузок", BTN_SECONDARY, "folder"));
        bFolder->onClick = []() { if (fs::Node* d = tgDownloads()) openFile(d); };
        bWipe = add(new Button("Очистить кеш", BTN_SECONDARY, "trash-2"));
        bWipe->onClick = [self]() { self->askWipe(); };
    }

    void openPage(int next) {
        page = next;
        for (int i = 0; i < C_COUNT; ++i) cloud[i]->visible = page == PG_NOTIFY;
        for (int i = 0; i < LOCAL_COUNT; ++i) local[i]->visible = LOCAL[i].page == page;
        textSize->visible = page == PG_CHATS;
        autoPhoto->visible = cacheLimit->visible = bFolder->visible = bWipe->visible = page == PG_DATA;
        bSaved->visible = bLogout->visible = page == PG_PROFILE;
        if (page == PG_DATA) sizeLine(used, sizeof(used));
        layout();
        invalidate();
    }

    void askLogout() {
        messageBox(this, "Ывакграм", "Выйти из аккаунта на этом компьютере?", "Выйти|Отмена", DLG_QUESTION,
                   [](int r) { if (r == 0) tg::logout(); });
    }

    void askWipe() {
        SettingsWin* self = this;
        messageBox(this, "Ывакграм", "Удалить кеш картинок и сохранённую историю? Сообщения останутся на сервере.",
                   "Очистить|Отмена", DLG_QUESTION, [self](int r) {
            if (r != 0 || g_settings != self) return;
            tgCacheWipe();
            sizeLine(self->used, sizeof(self->used));
            self->invalidate();
        });
    }

    void pushScope(int scope, bool on) {
        bool text = cloud[C_TEXT]->on;
        g_tg.scopeMute[scope] = on ? 0 : 0x7FFFFFFF;
        g_tg.scopePreview[scope] = text;
        g_tg.listDirty = true;
        setScopeNotify(scope, on, text);
    }

    void cloudChanged(int which) {
        if (which == C_USERS || which == C_TEXT) pushScope(NS_USERS, cloud[C_USERS]->on);
        if (which == C_CHATS || which == C_TEXT) pushScope(NS_CHATS, cloud[C_CHATS]->on);
        if (which == C_CHANNELS || which == C_TEXT) pushScope(NS_BROADCASTS, cloud[C_CHANNELS]->on);
        tgRepaint();
    }

    void localChanged(int which) {
        setCfgInt(LOCAL[which].key, local[which]->on ? 1 : 0);
        g_tg.listDirty = true;
        tgRepaint();
    }

    void heading(Painter& p, int y, const char* text) {
        p.textIn(Rect(NAV_W + 24, y, clientW() - NAV_W - 48, 26), text, fonts().bodySemi, theme().accent, AL_LEFT | AL_VCENTER);
    }

    void optionRow(Painter& p, int y, const char* icon, const char* text) {
        const Theme& t = theme();
        int x = NAV_W + 24;
        if (icon) p.iconCentered(icon, 20, Rect(x, y, 24, ROW), t.textDim);
        p.textIn(Rect(x + (icon ? 36 : 0), y, clientW() - x - 110, ROW), text, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void hint(Painter& p, int y, const char* text) {
        int x = NAV_W + 24;
        p.textWrap(Rect(x, y, clientW() - x - 24, 60), text, fonts().small, theme().textDim);
    }

    void paintNav(Painter& p, int i) {
        const Theme& t = theme();
        Rect r = navRow(i);
        bool sel = i == page;
        if (sel) p.fillRound(r, 8, t.accent);
        Color c = sel ? t.onAccent : t.text;
        p.iconCentered(PAGE_ICON[i], 20, Rect(r.x + 10, r.y, 24, r.h), c);
        p.textIn(Rect(r.x + 44, r.y, r.w - 50, r.h), PAGE_NAME[i], fonts().body, c, AL_LEFT | AL_VCENTER);
    }

    void paintProfile(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const Profile& me = g_tg.profile;
        int x = NAV_W + 24, tx = x + 92, w = clientW() - tx - 24;
        tgAvatar(p, me.self, me.photo, me.name, Rect(x, TOP + 6, 72, 72));
        p.textIn(Rect(tx, TOP + 8, w, 26), me.name, F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(tx, TOP + 36, w, 20), me.phone, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!me.username[0]) return;
        char at[50] = "@";
        scat(at, me.username, sizeof(at));
        p.textIn(Rect(tx, TOP + 56, w, 20), at, F.small, t.accent, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintNotify(Painter& p) {
        int y = TOP + 34;
        heading(p, TOP, "В облаке, общие для всех устройств");
        for (int i = 0; i < C_COUNT; ++i) optionRow(p, y + i * ROW, CLOUD_ICON[i], CLOUD_TEXT[i]);
        int base = y + C_COUNT * ROW;
        heading(p, base + 4, "На этом компьютере");
        int row = 0;
        for (int i = 0; i < LOCAL_COUNT; ++i)
            if (LOCAL[i].page == PG_NOTIFY) optionRow(p, base + 34 + row++ * ROW, LOCAL[i].icon, LOCAL[i].text);
    }

    void paintChats(Painter& p) {
        int y = TOP + 34, row = 0;
        heading(p, TOP, "Чаты");
        for (int i = 0; i < LOCAL_COUNT; ++i)
            if (LOCAL[i].page == PG_CHATS) optionRow(p, y + row++ * ROW, LOCAL[i].icon, LOCAL[i].text);
        optionRow(p, y + row * ROW, "type", "Размер текста");
        hint(p, y + (row + 1) * ROW + 8, "Без отметки о прочтении собеседник видит одну галочку. Непрочитанное останется и на других устройствах.");
    }

    void paintData(Painter& p) {
        int y = TOP + 34;
        heading(p, TOP, "Данные и память");
        optionRow(p, y, "image", "Загружать картинки");
        hint(p, y + ROW + 4, "Вручную: картинка скачается, когда вы её откроете.");
        char limit[48] = "Предел кеша: ";
        int k = (int)strlen(limit), v = cacheLimit->value;
        if (v >= 10) limit[k++] = (char)('0' + v / 10);
        limit[k++] = (char)('0' + v % 10);
        limit[k] = 0;
        scat(limit, " ГиБ", sizeof(limit));
        optionRow(p, y + 2 * ROW, "hard-drive", limit);
        optionRow(p, y + 3 * ROW, nullptr, used);
    }
};
}

void tgSettings(Window* owner) {
    if (g_settings) { g_settings->requestFocus(); return; }
    SettingsWin* w = new SettingsWin();
    w->owner = owner;
    w->centerOn(owner);
    wm::add(w, true);
}

void tgSettingsChanged() { if (g_settings) g_settings->refresh(); }
}

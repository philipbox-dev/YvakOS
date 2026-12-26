// ЫвакОС - Разум: окно чата с языковой моделью, которая работает прямо в ядре.

#include "applist.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../ai/service.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"
#include "../drivers/hwinfo.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/pmm.hpp"
#include "../profile.hpp"

namespace yvak::desk {
namespace {
namespace svc = yvak::ai::service;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Msg { int start, len; bool user; };
constexpr int MAX_MSG = 256;

class Razum : public Form {
public:
    Button* bNew;
    ListView* chats;
    Button* bLoad;
    Slider* temp;
    Dropdown* maxTok;
    TextField* ask;
    Button* bSend;
    Msg msgs[MAX_MSG];
    int nmsg = 0;
    u32 lastLen = 0xFFFFFFFF;
    int lastState = -1, lastChat = -1, lastPct = -1;
    int scroll = 0;
    int contentH = 0;
    static constexpr int SIDE_W = 280, HEAD_H = 64, INPUT_H = 76;
    // Сборка "Разум": окно и есть вся система. Сверху строка машины, справа панель
    // с телеметрией модели, панели задач и рабочего стола нет вовсе.
    static constexpr int TOP_H = 48, RIGHT_W = 360;
    bool shell = false;
    Button* bPower = nullptr;
    Button* bSettings = nullptr;
    TextField* sysPrompt = nullptr;

    int top() const { return shell ? TOP_H : 0; }
    int rightW() const { return shell ? RIGHT_W : 0; }

    explicit Razum(bool shellMode)
        : Form("Разум", shellMode ? wm::screenW() : 1120, shellMode ? wm::screenH() : 760,
               shellMode ? u32(WF_POPUP | WF_DESKTOP | WF_NOTASKBAR | WF_NOSHADOW | WF_NOMIN) : WF_NORMAL),
          shell(shellMode) {
        minW = 720; minH = 460;
        Razum* self = this;
        if (shell) {
            radius = 0;
            setFrame(Rect(0, 0, wm::screenW(), wm::screenH()));
            bPower = add(new Button("", BTN_GHOST, "power"));
            bPower->onClick = [self]() { powerMenu(0, 0, self); };
            bSettings = add(new Button("", BTN_GHOST, "settings"));
            bSettings->onClick = []() { launch("settings"); };
            sysPrompt = add(new TextField("Как модели себя вести"));
            scopy(sysPrompt->icon, "message-square", 32);
            sysPrompt->setText(svc::systemPrompt());
            sysPrompt->onEnter = [self]() { svc::setSystemPrompt(self->sysPrompt->value()); notify("Разум", "Подсказка сохранена, действует в новых чатах", "brain", N_OK); };
        }
        bNew = add(new Button("Новый чат", BTN_PRIMARY, "message-square-plus"));
        bNew->onClick = [self]() { if (svc::newChat()) { self->scroll = 0; self->refresh(true); } };
        chats = add(new ListView());
        chats->rowH = 52;
        scopy(chats->emptyText, "Чатов пока нет", 96);
        scopy(chats->emptyIcon, "message-square", 32);
        chats->count = []() { return svc::chatCount(); };
        chats->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintChat(p, i, r, sel, hov); };
        chats->onSelect = [self](int i) { if (i >= 0 && i != svc::currentChat()) { svc::selectChat(i); self->scroll = 0; self->refresh(true); } };
        chats->onContext = [self](int i, int x, int y) { self->chatMenu(i, x, y); };
        bLoad = add(new Button("Загрузить модель", BTN_SECONDARY, "brain"));
        bLoad->onClick = [self]() { self->toggleLoad(); };
        temp = add(new Slider(0, 15, (int)svc::temperatureTenths()));
        temp->onChange = [self]() { svc::setTemperatureTenths((u32)self->temp->value); self->invalidate(); };
        maxTok = add(new Dropdown());
        static const int TOK[] = { 64, 128, 256, 400 };
        int sel = 1;
        for (int i = 0; i < 4; ++i) {
            char b[24]; int k = 0, v = TOK[i]; char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q];
            for (const char* c = " токенов"; *c; ++c) b[k++] = *c; b[k] = 0;
            maxTok->add(b);
            if ((u32)TOK[i] <= svc::maxTokens()) sel = i;
        }
        maxTok->selected = sel;
        maxTok->onChange = [](int i) { static const int T[] = { 64, 128, 256, 400 }; svc::setMaxTokens((u32)T[i]); };
        ask = add(new TextField("Спросите что-нибудь…"));
        scopy(ask->icon, "sparkles", 32);
        ask->onEnter = [self]() { self->send(); };
        bSend = add(new Button("", BTN_PRIMARY, "send"));
        bSend->onClick = [self]() { if (svc::state() == svc::ST_BUSY) svc::stop(); else self->send(); };
        setTimer(80);
        refresh(true);
        layout();
        setFocus(ask);
    }

    void parse() {
        nmsg = 0;
        const char* t = svc::transcript();
        int n = (int)svc::transcriptLen();
        int i = 0;
        while (i < n && nmsg < MAX_MSG) {
            if (t[i] == '>' && i + 1 < n && t[i + 1] == ' ' && (i == 0 || t[i - 1] == '\n')) {
                int s = i + 2, e = s;
                while (e < n && t[e] != '\n') ++e;
                msgs[nmsg++] = { s, e - s, true };
                i = e + 1;

                int a = i, b = i;
                while (b < n && !(t[b] == '\n' && b + 3 < n && t[b + 1] == '\n' && t[b + 2] == '>' && t[b + 3] == ' ')) ++b;
                int len = b - a;
                while (len > 0 && (t[a + len - 1] == '\n' || t[a + len - 1] == ' ')) --len;
                if (nmsg < MAX_MSG) msgs[nmsg++] = { a, len, false };
                i = b + 2;
            } else ++i;
        }
    }

    void refresh(bool force) {
        int st = svc::state();
        u32 len = svc::transcriptLen();
        int ch = svc::currentChat(), pct = svc::progressPercent();
        if (!force && len == lastLen && st == lastState && ch == lastChat && pct == lastPct) return;
        bool grew = len != lastLen;
        lastLen = len; lastState = st; lastChat = ch; lastPct = pct;
        parse();
        chats->selected = ch;
        chats->invalidate();
        bLoad->setText(st == svc::ST_ABSENT ? "Модели нет" : st == svc::ST_UNLOADED ? "Загрузить модель" : st == svc::ST_LOADING ? "Загружается…" : "Выгрузить");
        bLoad->enabled = st == svc::ST_UNLOADED || st == svc::ST_READY;
        bool busy = st == svc::ST_BUSY;
        scopy(bSend->icon, busy ? "square" : "send", 32);
        bSend->kind = busy ? BTN_DANGER : BTN_PRIMARY;
        ask->enabled = st != svc::ST_ABSENT;
        bNew->enabled = !busy;
        if (grew && scroll < 60) scroll = 0;
        setTitle(ch >= 0 && svc::chatTitle(ch)[0] ? svc::chatTitle(ch) : "Разум");
        invalidate();
    }

    void send() {
        int st = svc::state();
        const char* q = ask->value();
        if (!q[0]) return;
        // Пасхалка: работает даже без модели.
        if (!strncmp(q, "думай лучше", 21) || !strncmp(q, "Думай лучше", 21) || !strncmp(q, "ДУМАЙ ЛУЧШЕ", 21)) {
            ask->setText("");
            pashalka("dumay");
            return;
        }
        if (st == svc::ST_ABSENT) { say("Модель не установлена"); return; }
        if (st == svc::ST_UNLOADED) svc::requestLoad();
        if (svc::chatCount() == 0) svc::newChat();
        if (!svc::ask(q)) {
            // Над полем, а не уведомлением: в сборке Разум панели нет, и казалось,
            // что Enter просто не работает. Текст вопроса остаётся в поле.
            say(svc::error()[0] ? svc::error() : st == svc::ST_LOADING ? "Модель ещё загружается, отправьте через пару секунд"
                                                                        : "Разум ещё отвечает. Вопрос остался в поле, отправьте, когда он закончит");
            return;
        }
        ask->setText("");
        scroll = 0;
        refresh(true);
    }

    void toggleLoad() {
        int st = svc::state();
        if (st == svc::ST_UNLOADED) svc::requestLoad();
        else if (st == svc::ST_READY) svc::requestUnload();
        refresh(true);
    }

    void chatMenu(int i, int x, int y) {
        static const MenuItem mi[] = {
            { "Открыть", "message-square", nullptr, 1, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Удалить чат", "trash-2", nullptr, 2, false, false },
        };
        Razum* self = this;
        showMenu(this, x, y, mi, 3, [self, i](int id) {
            if (id == 1) { svc::selectChat(i); self->refresh(true); }
            else if (id == 2) { svc::deleteChat(i); svc::saveChats(); self->refresh(true); }
        });
    }

    void layout() override {
        if (shell) { layoutShell(); return; }
        int H = clientH(), W = clientW();
        bNew->setRect(Rect(16, 16, SIDE_W - 32, 42));
        // Под кнопкой загрузки полоска и строка контекста (до cy + 130), подпись
        // температуры идёт ниже неё, а не поверх.
        int cardH = 272;
        chats->setRect(Rect(8, 70, SIDE_W - 16, H - 70 - cardH - 8));
        int cy = H - cardH;
        temp->setRect(Rect(20, cy + 158, SIDE_W - 40, 24));
        maxTok->setRect(Rect(20, cy + 206, SIDE_W - 40, 38));
        bLoad->setRect(Rect(20, cy + 62, SIDE_W - 40, 36));
        ask->setRect(Rect(SIDE_W + 24, H - INPUT_H + 14, W - SIDE_W - 24 - 24 - 56, 48));
        bSend->setRect(Rect(W - 24 - 48, H - INPUT_H + 14, 48, 48));
    }

    void layoutShell() {
        int H = clientH(), W = clientW();
        int y0 = TOP_H;
        bNew->setRect(Rect(16, y0 + 16, SIDE_W - 32, 42));
        chats->setRect(Rect(8, y0 + 70, SIDE_W - 16, H - y0 - 78));
        int rx = W - RIGHT_W + 20, rw = RIGHT_W - 40;
        bLoad->setRect(Rect(rx, y0 + 112, rw, 38));
        temp->setRect(Rect(rx, H - 236, rw, 24));
        maxTok->setRect(Rect(rx, H - 182, rw, 38));
        sysPrompt->setRect(Rect(rx, H - 104, rw, 44));
        int mid = W - RIGHT_W;
        ask->setRect(Rect(SIDE_W + 24, H - INPUT_H + 14, mid - SIDE_W - 24 - 24 - 56, 48));
        bSend->setRect(Rect(mid - 24 - 48, H - INPUT_H + 14, 48, 48));
        bSettings->setRect(Rect(W - 96, 4, 40, 40));
        bPower->setRect(Rect(W - 50, 4, 40, 40));
    }

    // Верхняя строка: имя машины, часы. Справа кнопки настроек и питания.
    void paintTopBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW();
        p.fill(Rect(0, 0, W, TOP_H), t.sidebar);
        p.fill(Rect(0, TOP_H - 1, W, 1), t.divider);
        p.icon("brain", 20, 16, (TOP_H - 20) / 2, t.accent);
        p.textIn(Rect(46, 0, 400, TOP_H), "ЫвакОС Разум", F.bold, t.text, AL_LEFT | AL_VCENTER);
        rtc::DateTime d = rtc::local();
        char hm[8] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
        p.textIn(Rect(0, 0, W, TOP_H), hm, F.bold, t.text, AL_CENTER | AL_VCENTER);
    }

    // Панель "Машина": всё, что модель делает с железом, крупно и честно.
    void paintMachine(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        int x = W - RIGHT_W;
        p.fill(Rect(x, TOP_H, RIGHT_W, H - TOP_H), t.sidebar);
        p.fill(Rect(x, TOP_H, 1, H - TOP_H), t.divider);
        int rx = x + 20, rw = RIGHT_W - 40, y = TOP_H + 18;
        p.textIn(Rect(rx, y, rw, 26), "Машина", F.headerBold, t.text, AL_LEFT | AL_VCENTER);
        y += 34;
        int st = svc::state();
        const char* s = st == svc::ST_ABSENT ? "модели нет" : st == svc::ST_UNLOADED ? "модель не загружена" : st == svc::ST_LOADING ? svc::progressPhase() : st == svc::ST_BUSY ? "считает ответ" : "готова";
        Color c = st == svc::ST_READY ? t.success : st == svc::ST_BUSY || st == svc::ST_LOADING ? t.warning : t.textFaint;
        p.fillCircle((float)rx + 6, (float)y + 13, 6, c);
        p.textIn(Rect(rx + 20, y, rw - 20, 26), s, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y = bLoad->r.bottom() + 18;

        auto num = [](char* o, u64 v) { char tt[24]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (q) o[k++] = tt[--q]; o[k] = 0; };
        auto row = [&](const char* k, const char* v) {
            p.textIn(Rect(rx, y, rw / 2, 24), k, F.small, t.textDim, AL_LEFT | AL_VCENTER);
            p.textIn(Rect(rx + rw / 2, y, rw / 2, 24), v, F.bodySemi, t.text, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
            y += 28;
        };
        char v[48];
        if (st != svc::ST_ABSENT) {
            sizeText(svc::weightBytes(), v); row("Веса", v);
            u32 L, D, Hh, V;
            if (svc::describe(L, D, Hh, V)) {
                num(v, L); row("Слоёв", v);
                num(v, D); row("Ширина", v);
                num(v, Hh); row("Головы внимания", v);
                num(v, V); row("Словарь", v);
            }
            if (svc::runtimeBytes()) { sizeText(svc::runtimeBytes(), v); row("Память в работе", v); }
            u64 ms = svc::msPerToken();
            if (ms) { num(v, 1000 / ms); int k = 0; while (v[k]) ++k; for (const char* q = " ток/с"; *q; ++q) v[k++] = *q; v[k] = 0; row("Скорость", v); }
            num(v, svc::tokensDone()); row("Сгенерировано", v);
            u32 used = svc::ctxUsed(), size = svc::ctxSize();
            if (size) {
                num(v, used); int k = 0; while (v[k]) ++k; v[k++] = '/'; num(v + k, size); row("Контекст", v);
                Rect pb(rx, y, rw, 8);
                p.fillRound(pb, 4, t.hover);
                p.fillRound(Rect(pb.x, pb.y, (int)((u64)pb.w * used / size), pb.h), 4, t.accent);
                y += 18;
            }
        }
        num(v, (u64)hw::loadNow()); { int k = 0; while (v[k]) ++k; v[k++] = '%'; v[k] = 0; } row("Процессор", v);
        sizeText(pmm::totalBytes() - pmm::freeBytes(), v); row("ОЗУ занято", v);

        char tl[48]; int k = 0;
        for (const char* q = "Температура: "; *q; ++q) tl[k++] = *q;
        u32 tv = svc::temperatureTenths(); tl[k++] = (char)('0' + tv / 10); tl[k++] = ','; tl[k++] = (char)('0' + tv % 10); tl[k] = 0;
        p.text(rx, temp->r.y - 22, tl, F.small, t.textDim);
        p.text(rx, maxTok->r.y - 20, "Длина ответа", F.small, t.textDim);
        p.text(rx, sysPrompt->r.y - 20, "Системная подсказка (Enter - сохранить)", F.small, t.textDim);
    }

    void paintChat(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect rr = r.inset(4);
        if (sel) { p.fillRound(rr.offset(3, 3), RADIUS_S, t.hardShadow); p.fillRound(rr, RADIUS_S, t.card); p.strokeRound(rr, RADIUS_S, 2, t.ink); }
        else if (hov) p.fillRound(rr, RADIUS_S, t.hover);
        p.icon("message-square", 16, rr.x + 12, rr.y + (rr.h - 16) / 2, sel ? t.accent : t.textDim);
        const char* title = svc::chatTitle(i);
        p.textIn(Rect(rr.x + 38, rr.y + 4, rr.w - 50, 22), title[0] ? title : "Новый чат", F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(rr.x + 38, rr.y + 24, rr.w - 50, 18), svc::chatRemembered(i) ? "модель помнит разговор" : "только текст", F.caption, t.textFaint, AL_LEFT | AL_VCENTER);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW() - rightW(), H = clientH();
        int y0 = top();

        if (shell) { paintTopBar(p); paintMachine(p); }
        p.fill(Rect(0, y0, SIDE_W, H - y0), t.sidebar);
        p.fill(Rect(SIDE_W, y0, t.borderPx, H - y0), shell ? t.divider : t.ink);
        if (!shell) paintModelCard(p, Rect(12, H - 272, SIDE_W - 24, 260));

        int st = svc::state();
        int mx = SIDE_W + t.borderPx;
        p.fill(Rect(mx, y0 + HEAD_H - t.borderPx, W - mx, t.borderPx), shell ? t.divider : t.ink);
        int ch = svc::currentChat();
        p.textIn(Rect(mx + 24, y0, W - mx - 220, HEAD_H), ch >= 0 && svc::chatTitle(ch)[0] ? svc::chatTitle(ch) : "Разум", F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!shell) {
            const char* s = st == svc::ST_ABSENT ? "нет модели" : st == svc::ST_UNLOADED ? "не загружена" : st == svc::ST_LOADING ? "загружается" : st == svc::ST_BUSY ? "думает…" : "готова";
            Color c = st == svc::ST_READY ? t.success : st == svc::ST_BUSY || st == svc::ST_LOADING ? t.warning : t.textFaint;
            int tw = textWidth(F.bold, s) + 34;
            Rect b(W - 24 - tw, (HEAD_H - 28) / 2, tw, 28);
            p.fillRound(b.offset(3, 3), 14, t.hardShadow);
            p.fillRound(b, 14, t.card);
            p.strokeRound(b, 14, 2, t.ink);
            p.fillCircle((float)b.x + 15, (float)b.y + 14, 5, c);
            p.textIn(Rect(b.x + 26, b.y, b.w - 30, b.h), s, F.bold, t.text, AL_LEFT | AL_VCENTER);
        }

        Rect area(mx, y0 + HEAD_H, W - mx, H - y0 - HEAD_H - INPUT_H);
        p.fill(Rect(mx, H - INPUT_H, W - mx, t.borderPx), shell ? t.divider : t.ink);
        Painter::State ps = p.save();
        p.clipRect(area);
        if (st == svc::ST_ABSENT) paintNoModel(p, area);
        else if (!nmsg) paintEmpty(p, area);
        else paintMessages(p, area);
        p.restore(ps);
        if (hint_[0] && wm::nowMs() - hintAt_ < 5000) {
            Rect ar = ask->r;
            p.textIn(Rect(ar.x + 4, ar.y - 30, ar.w, 24), hint_, F.bodyMed, rgb(0xF2B229), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    char hint_[128] = "";
    u64 hintAt_ = 0;
    void say(const char* s) {
        int i = 0; for (; s[i] && i < 127; ++i) hint_[i] = s[i]; hint_[i] = 0;
        hintAt_ = wm::nowMs();
        invalidate();
    }

    void paintModelCard(Painter& p, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fillRound(r.offset(4, 4), RADIUS, t.hardShadow);
        p.fillRound(r, RADIUS, t.card);
        p.strokeRound(r, RADIUS, 2, t.ink);
        p.icon("brain", 18, r.x + 14, r.y + 14, t.accent);
        p.text(r.x + 40, r.y + 13, "Модель", F.bold, t.text);
        int st = svc::state();
        char line[96];
        if (st == svc::ST_ABSENT) scopy(line, "не установлена", 96);
        else if (!svc::weightBytes()) scopy(line, "есть, не загружена", 96);
        else {
            char sz[24]; sizeText(svc::weightBytes(), sz);
            int k = 0; for (const char* c = sz; *c; ++c) line[k++] = *c;
            u32 L, D, Hh, V;
            if (svc::describe(L, D, Hh, V)) {
                for (const char* c = " · слоёв: "; *c; ++c) line[k++] = *c;
                char tt[8]; int q = 0; u32 v = L; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) line[k++] = tt[--q];
            }
            line[k] = 0;
        }
        p.textIn(Rect(r.x + 14, r.y + 36, r.w - 28, 18), line, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (st == svc::ST_LOADING) {
            Rect pb(r.x + 14, r.y + 104, r.w - 28, 8);
            p.fillRound(pb, 4, t.hover);
            int pct = svc::progressPercent();
            p.fillRound(Rect(pb.x, pb.y, pb.w * pct / 100, pb.h), 4, t.accent);
            p.textIn(Rect(r.x + 14, r.y + 114, r.w - 28, 16), svc::progressPhase(), F.caption, t.textFaint, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        } else if (st == svc::ST_READY || st == svc::ST_BUSY) {
            u32 used = svc::ctxUsed(), size = svc::ctxSize();
            Rect pb(r.x + 14, r.y + 104, r.w - 28, 8);
            p.fillRound(pb, 4, t.hover);
            if (size) p.fillRound(Rect(pb.x, pb.y, (int)((u64)pb.w * used / size), pb.h), 4, t.accent);
            char sp[64]; int k = 0;
            auto num = [&](u64 v) { char tt[20]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) sp[k++] = tt[--q]; };
            for (const char* c = "контекст "; *c; ++c) sp[k++] = *c; num(used); sp[k++] = '/'; num(size);
            if (svc::msPerToken()) { for (const char* c = " · "; *c; ++c) sp[k++] = *c; num(svc::msPerToken()); for (const char* c = " мс/ток"; *c; ++c) sp[k++] = *c; }
            sp[k] = 0;
            p.textIn(Rect(r.x + 14, r.y + 114, r.w - 28, 16), sp, F.caption, t.textFaint, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        char tl[48]; int k = 0;
        for (const char* c = "Температура: "; *c; ++c) tl[k++] = *c;
        u32 tv = svc::temperatureTenths(); tl[k++] = (char)('0' + tv / 10); tl[k++] = ','; tl[k++] = (char)('0' + tv % 10); tl[k] = 0;
        p.text(r.x + 8, temp->r.y - 22, tl, F.small, t.textDim);
        p.text(r.x + 8, maxTok->r.y - 20, "Длина ответа", F.small, t.textDim);
    }

    void paintNoModel(Painter& p, Rect a) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect c(a.x + (a.w - 560) / 2, a.y + (a.h - 300) / 2, 560, 300);
        p.fillRound(c.offset(8, 8), RADIUS_L, t.hardShadow);
        p.fillRound(c, RADIUS_L, t.card);
        p.strokeRound(c, RADIUS_L, 3, t.ink);
        p.icon("app-razum", 48, c.x + 32, c.y + 32);
        p.text(c.x + 100, c.y + 38, "Модель не установлена", F.title, t.text);
        p.textWrap(Rect(c.x + 32, c.y + 100, c.w - 64, 200),
                   "Разум ищет файл model.ykm в папке /home/.models (её видят все пользователи), "
                   "в вашей домашней папке и в корне вставленной флешки. Положите его туда, "
                   "и окно само это заметит через пару секунд.\n\n"
                   "Модель в model.ykm делается из GGUF на компьютере со сборкой: "
                   "python3 tools/model2ykm.py модель.gguf model.ykm",
                   F.body, t.textDim, 22);
    }

    void paintEmpty(Painter& p, Rect a) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.icon("app-razum", 56, a.x + (a.w - 56) / 2, a.y + a.h / 2 - 110);
        p.textIn(Rect(a.x, a.y + a.h / 2 - 36, a.w, 34), "Чем помочь?", F.headerBold, t.text, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(a.x, a.y + a.h / 2 + 6, a.w, 24), "Модель работает локально, без сети.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
    }

    int bubbleH(const Msg& m, int tw) {
        const char* s = svc::transcript() + m.start;
        int len = m.len ? m.len : 1;
        return measureWrap(tw, m.len ? s : " ", fonts().body, 22, len) + 26;
    }

    void paintMessages(Painter& p, Rect a) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int maxW = imin(720, a.w - 120);

        int total = 24;
        for (int i = 0; i < nmsg; ++i) total += bubbleH(msgs[i], maxW - 32) + 18 + (msgs[i].user ? 0 : 20);
        contentH = total;
        int maxScroll = imax(0, total - a.h);
        if (scroll > maxScroll) scroll = maxScroll;
        int y = a.bottom() - total + scroll + 12;
        if (total < a.h) y = a.y + 12;
        const char* T = svc::transcript();
        bool busy = svc::state() == svc::ST_BUSY;
        for (int i = 0; i < nmsg; ++i) {
            const Msg& m = msgs[i];
            int tw = maxW - 32;
            int h = bubbleH(m, tw);
            int bw = tw + 32;
            if (m.user) {
                int w = textWidth(F.body, T + m.start, m.len) + 32;
                if (w < bw) bw = imax(80, w);
            }
            int extra = m.user ? 0 : 20;
            Rect r(m.user ? a.right() - 28 - bw : a.x + 28 + 0, y + extra, bw, h);
            if (r.bottom() + 10 >= a.y && r.y - 30 <= a.bottom()) {
                if (!m.user) {
                    p.icon("brain", 14, r.x + 2, y + 2, t.accent);
                    p.text(r.x + 22, y, "Разум", F.caption, t.textDim);
                }
                Color bg = m.user ? t.accent : t.card;
                Color fg = m.user ? t.onAccent : t.text;
                p.fillRound(r.offset(5, 5), RADIUS, t.hardShadow);
                p.fillRound(r, RADIUS, bg);
                p.strokeRound(r, RADIUS, 2, t.ink);
                bool last = i == nmsg - 1;
                if (!m.user && m.len == 0 && busy && last) {
                    u64 ms = wm::nowMs();
                    for (int d = 0; d < 3; ++d) {
                        int dy = ((ms / 160 + d) % 3) == 0 ? -3 : 0;
                        p.fillCircle((float)(r.x + 22 + d * 14), (float)(r.y + h / 2 + dy), 4, t.textDim);
                    }
                } else p.textWrap(Rect(r.x + 16, r.y + 12, r.w - 32, r.h - 18), m.len ? T + m.start : "", F.body, fg, 22, true, m.len);
                if (!m.user && busy && last && m.len) p.fill(Rect(r.right() - 22, r.bottom() - 26, 8, 16), ((wm::nowMs() / 400) & 1) ? t.accent : bg);
            }
            y += h + 18 + extra;
        }
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL && e.x > SIDE_W && e.x < clientW() - rightW()) {
            scroll += e.wheel * 60;
            if (scroll < 0) scroll = 0;
            invalidate();
        }
    }

    void onTimer() override {
        Form::onTimer();
        refresh(false);
        if (svc::state() == svc::ST_BUSY) invalidate(Rect(SIDE_W, top() + HEAD_H, clientW() - SIDE_W, clientH() - top() - HEAD_H - INPUT_H));
        // Часы и телеметрия: раз в секунду, а не на каждом тике.
        if (shell) { static u64 last = 0; u64 now = wm::nowMs(); if (now - last >= 1000) { last = now; invalidate(); } }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == keyboard::K_ESC && svc::state() == svc::ST_BUSY) { svc::stop(); return true; }
        if ((e.mods & keyboard::M_CTRL) && e.key == 'n') { bNew->onClick(); return true; }
        return false;
    }
};
}

// Сборка "Разум": окно на весь экран вместо стола и панели (profile_desk.cpp).
void razumShellCreate() {
    Razum* r = new Razum(true);
    wm::add(r, true);
}

Window* launchRazum(const char* arg) {
    Razum* r = new Razum(false);
    if (arg && arg[0]) { r->ask->setText(arg); r->send(); }
    r->centerOn(nullptr);
    wm::add(r, true);
    return r;
}
}

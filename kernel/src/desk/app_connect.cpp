// ЫвакОС - окна Ывак Connect: привязка по QR, список телефонов, что им можно; экран телефона.
#include "applist.hpp"
#include "connect.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/locale.hpp"
extern "C" {
#include "../../third_party/qrcodegen/qrcodegen.h"
}

extern "C" const yvak::u8 yvak_connect_apk_start[], yvak_connect_apk_end[];

namespace yvak::desk {
namespace {
using namespace yvak::ui;

constexpr int QR_MAX = 10, LEFT_W = 340, QUIET = 4, OPT_H = 40;
constexpr int NOPTS = 5;
struct Opt { const char* text; const char* key; int def = 1; };
const Opt OPTS[NOPTS] = {
    { "Принимать подключения", "connect.on" },
    { "Мышь, клавиатура и запуск программ", "connect.input" },
    { "Показывать телефону экран и звук", "connect.screen" },
    { "Файлы домашней папки", "connect.files" },
    { "Камера и микрофон этого компьютера", "connect.watch", 0 },
};

class ConnectWin : public Form {
public:
    ListView* list;
    Button *bPair, *bSend, *bApp;
    Switch* sw[NOPTS];
    connect::Phone ph[connect::MAX_PHONES];
    int n = 0, side = 0;
    u32 seen = 0;
    u8 qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX)] = {};
    bool offline = false;

    ConnectWin() : Form("Ывак Connect", 860, 600) {
        placeKey = "Ывак Connect";
        minW = 760; minH = 560;
        ConnectWin* self = this;
        bPair = add(new Button("Привязать телефон", BTN_PRIMARY, "qr-code"));
        bPair->onClick = [self]() { if (connect::pairing()) self->hideCode(); else self->showCode(); };
        bSend = add(new Button("Отправить файл", BTN_SECONDARY, "send"));
        bSend->onClick = [self]() { fileDialog(self, FD_OPEN, "Что отправить на телефон", nullptr, nullptr, [self](const char* p) { if (p && p[0]) self->give(p); }); };
        bApp = add(new Button("Поставить на телефон", BTN_GHOST, "download"));
        bApp->onClick = [self]() { self->giveApp(); };
        list = add(new ListView());
        list->rowH = 56;
        cp(list->emptyIcon, "smartphone", 32);
        cp(list->emptyText, "Телефонов пока нет", 96);
        cp(list->emptySub, "Нажмите \"Привязать телефон\" и наведите на код камеру.", 128);
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool s, bool h) { self->row(p, i, r, s, h); };
        list->onContext = [self](int i, int x, int y) {
            if (i < 0 || i >= self->n) return;
            MenuItem m[] = { { "Отвязать", "x", nullptr, 1, false, false } };
            showMenu(self, x, y, m, 1, [self, i](int id) { if (id == 1) { connect::forget(i); self->refresh(); } });
        };
        for (int i = 0; i < NOPTS; ++i) {
            sw[i] = add(new Switch(cfgInt(OPTS[i].key, OPTS[i].def) != 0));
            sw[i]->onChange = [self, i]() { bool on = self->sw[i]->on; setCfgInt(OPTS[i].key, on); if (!i && !on) self->hideCode(); self->invalidate(); };
        }
        layout();
        refresh();
        if (!n) showCode();
        setTimer(250);
    }
    ~ConnectWin() override { connect::pairStop(); }
    static void cp(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void showCode() {
        char url[200];
        side = 0;
        offline = !connect::pairStart(url, sizeof(url));
        u8 tmp[sizeof(qr)];
        if (!offline && qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_LOW, 1, QR_MAX, qrcodegen_Mask_AUTO, true)) side = qrcodegen_getSize(qr);
        memset(url, 0, sizeof(url));
        sync();
    }
    void hideCode() { connect::pairStop(); memset(qr, 0, sizeof(qr)); side = 0; offline = false; sync(); }
    void sync() { bPair->setText(connect::pairing() ? "Убрать код" : "Привязать телефон"); invalidate(); }
    void refresh() { seen = connect::version(); n = connect::phones(ph, connect::MAX_PHONES); bSend->enabled = connect::anyOnline(); invalidate(); }
    void give(const char* path) {
        if (connect::sendFile(path)) return;
        notify("Ывак Connect", "Не отправилось. Телефон должен быть подключён.", "smartphone", N_WARN);
    }
    // Приложение лежит в самой системе: телефон скачает его с этого же компьютера, без интернета.
    void giveApp() {
        fs::Node* d = userDir("Загрузки");
        const char* name = "YvakConnect.apk";
        char path[512];
        {
            MutexGuard g(fs::treeLock());
            fs::Node* f = d ? fs::find(d, name) : nullptr;
            if (!f && d) f = fs::createFile(d, name);
            u64 n = (u64)(yvak_connect_apk_end - yvak_connect_apk_start);
            if (!f || !fs::write(f, reinterpret_cast<const char*>(yvak_connect_apk_start), n, false)) { notify("Ывак Connect", "Не хватило места для приложения", "smartphone", N_WARN); return; }
            fs::pathOf(f, path, sizeof(path));
        }
        launch("share", path);
    }
    void onTimer() override {
        Form::onTimer();
        if (side && !connect::pairing()) hideCode();          // код сработал
        if (seen != connect::version()) refresh();
    }
    int onDragOver(int, int, const DragData& d) override { return d.count && connect::anyOnline() ? DROP_COPY : DROP_NONE; }
    void onDrop(int, int, const DragData& d, int) override { for (int i = 0; i < d.count; ++i) give(d.paths[i]); }

    int optsY() const { return clientH() - NOPTS * OPT_H - 16; }
    void layout() override {
        int W = clientW(), H = clientH(), x = LEFT_W + 16;
        bPair->setRect(Rect(LEFT_W / 2 - 110, H - 96, 220, 38));
        bApp->setRect(Rect(LEFT_W / 2 - 110, H - 50, 220, 34));
        bSend->setRect(Rect(W - 16 - 180, 14, 180, 36));
        list->setRect(Rect(x, 60, W - x - 16, optsY() - 70));
        for (int i = 0; i < NOPTS; ++i) sw[i]->setRect(Rect(W - 16 - 52, optsY() + i * OPT_H + 6, 52, 28));
    }
    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        if (i >= n) return;
        const Theme& t = theme();
        if (sel || hov) p.fillRound(r.inset(2), 6, sel ? t.accentSoft : t.hover);
        p.icon("smartphone", 22, r.x + 14, r.y + 17, ph[i].online ? t.accent : t.textDim);
        p.textIn(Rect(r.x + 48, r.y + 8, r.w - 60, 20), ph[i].name, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char when[64];
        dateText(ph[i].seen, when);
        char st[160];
        cp(st, "Подключён", sizeof(st));
        for (int b = 1; b <= connect::MIC_OUT; b <<= 1) if (ph[i].busy & b) { cp(st, locale::tr(connect::busyText((u8)b)), sizeof(st)); break; }
        int more = 0;
        for (int b = 1; b <= connect::MIC_OUT; b <<= 1) more += (ph[i].busy & b) != 0;
        if (more > 1) cp(st, "Подключён, что идёт сейчас, видно слева", sizeof(st));
        p.textIn(Rect(r.x + 48, r.y + 29, r.w - 60, 18), ph[i].online ? st : when, fonts().small, ph[i].online ? t.success : t.textDim, AL_LEFT | AL_VCENTER);
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), t.window);
        p.fill(Rect(0, 0, LEFT_W, H), t.sidebar);
        p.fill(Rect(LEFT_W, 0, t.borderPx, H), t.ink);
        Rect box(30, 24, LEFT_W - 60, LEFT_W - 60);
        if (side) {
            paintQr(p, box);
            p.textWrap(Rect(24, box.bottom() + 14, LEFT_W - 48, 110), "Откройте Ывак Connect на телефоне и наведите камеру. Код работает один раз, не показывайте его посторонним.", F.small, t.text, 20);
        } else if (connect::busy()) {
            p.textIn(Rect(24, 24, LEFT_W - 48, 30), "Сейчас", F.sub, t.text);
            int y = 66;
            for (int b = 1; b <= connect::MIC_OUT; b <<= 1) {
                if (!(connect::busy() & b)) continue;
                const bool in = b == connect::SCREEN_IN || b == connect::SOUND_IN, spy = b == connect::CAM_OUT || b == connect::MIC_OUT;
                Rect c(18, y, LEFT_W - 36, 76);
                p.fillRound(c, RADIUS_S, t.card);
                p.strokeRound(c, RADIUS_S, t.borderPx, spy ? t.danger : t.accent);
                p.iconCentered(connect::busyIcon((u8)b), 24, Rect(c.x + 6, c.y, 44, c.h), spy ? t.danger : t.accent);
                p.textWrap(Rect(c.x + 54, c.y + 10, c.w - 62, 40), connect::busyText((u8)b), F.small, t.text, 19);
                p.textIn(Rect(c.x + 54, c.y + 50, c.w - 62, 18), in ? "телефон → компьютер" : "компьютер → телефон", F.caption, t.textDim, AL_LEFT | AL_VCENTER);
                y += 84;
            }
        } else {
            p.iconCentered(offline ? "wifi-off" : "smartphone", 72, box, t.accent);
            p.textWrap(Rect(24, box.bottom() + 14, LEFT_W - 48, 110), offline ? "Компьютер не в домашней сети. Подключитесь к той же, что и телефон."
                : "Телефон станет мышью и клавиатурой, покажет экран компьютера, передаст файлы, музыку и свою картинку.", F.small, t.text, 20);
        }
        int x = LEFT_W + 20;
        p.textIn(Rect(x, 14, 300, 36), "Телефоны", F.sub, t.text);
        p.fill(Rect(x, optsY() - 6, W - x - 16, 1), t.divider);
        for (int i = 0; i < NOPTS; ++i) p.textIn(Rect(x, optsY() + i * OPT_H, W - x - 90, OPT_H), OPTS[i].text, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paintQr(Painter& p, Rect box) {
        const Theme& t = theme();
        int cell = box.w / (side + QUIET * 2), all = cell * (side + QUIET * 2);
        Rect w(box.x + (box.w - all) / 2, box.y + (box.h - all) / 2, all, all);
        p.fillRound(w, 8, rgb(0xFFFFFF));
        p.strokeRound(w, 8, 2, t.ink);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x)
                if (qrcodegen_getModule(qr, x, y)) p.fill(Rect(w.x + (x + QUIET) * cell, w.y + (y + QUIET) * cell, cell, cell), rgb(0x000000));
    }
};

class PhoneWin : public Form {
public:
    Surface pic;
    u32 seq = 0;
    char name[64] = "";
    PhoneWin() : Form("Экран телефона", 420, 780) {
        placeKey = "Экран телефона";
        minW = 260; minH = 260;
        setTimer(16);
    }
    ~PhoneWin() override { connect::phoneScreenClose(); pic.release(); }
    void onTimer() override {
        Form::onTimer();
        if (!connect::phoneScreenOn()) { close(); return; }
        if (connect::phoneScreen(pic, seq, name, sizeof(name))) invalidate();
    }
    void paintContent(Painter& p) override {
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), rgb(0x000000));
        if (!pic.px) { p.textIn(Rect(0, 0, W, H), "Жду картинку", fonts().body, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER); return; }
        int w = W, h = (int)((i64)W * pic.h / pic.w);
        if (h > H) { h = H; w = (int)((i64)H * pic.w / pic.h); }
        p.blitScaled(pic, Rect((W - w) / 2, (H - h) / 2, w, h));
    }
};
}

Window* launchConnect(const char*) { ConnectWin* w = new ConnectWin(); w->centerOn(nullptr); wm::add(w, true); return w; }
Window* launchPhoneScreen(const char*) {
    if (!connect::phoneScreenOn()) return launchConnect(nullptr);
    PhoneWin* w = new PhoneWin();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}

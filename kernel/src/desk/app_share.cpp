// ЫвакОС - "На телефон": QR с адресом, список файлов и то, что телефон прислал.
#include "applist.hpp"
#include "fileutil.hpp"
#include "share_server.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
extern "C" {
#include "../../third_party/qrcodegen/qrcodegen.h"
}

namespace yvak::desk {
namespace {
using namespace yvak::ui;
class ShareWin;
ShareWin* g_win = nullptr;

constexpr int QR_MAX = 6;                      // адреса хватает с запасом
constexpr int LEFT_W = 340, QUIET = 4;         // белое поле вокруг кода, в модулях

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
const char* leaf(const char* p) { const char* n = p; for (; *p; ++p) if (*p == '/') n = p + 1; return n; }

class ShareWin : public Form {
public:
    ListView* list;
    Button *bAdd, *bCopy, *bFolder, *bRetry;
    char url[96] = "", inbox[400] = "";
    u8 qr[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX)] = {};
    int side = 0;
    u32 seen = 0;
    share::Entry files[share::MAX_FILES];
    share::Got got[share::MAX_LOG];
    int nfiles = 0, ngot = 0;

    ShareWin() : Form("На телефон", 860, 520) {
        g_win = this;
        placeKey = "На телефон";
        minW = 720; minH = 460;
        ShareWin* self = this;
        bAdd = add(new Button("Добавить файл", BTN_PRIMARY, "file-plus"));
        bAdd->onClick = [self]() {
            fileDialog(self, FD_OPEN, "Что отдать телефону", nullptr, nullptr, [self](const char* p) { if (p && p[0]) self->take(p); });
        };
        bFolder = add(new Button("Полученное", BTN_SECONDARY, "folder-open"));
        bFolder->onClick = [self]() { if (self->inbox[0]) launch("files", self->inbox); };
        bCopy = add(new Button("Скопировать адрес", BTN_SECONDARY, "copy"));
        bCopy->onClick = [self]() { clipboard::set(self->url, (int)strlen(self->url)); };
        bRetry = add(new Button("Попробовать снова", BTN_PRIMARY, "refresh-cw"));
        bRetry->onClick = [self]() { self->begin(); };
        list = add(new ListView());
        list->rowH = 52;
        scopy(list->emptyIcon, "smartphone", sizeof(list->emptyIcon));
        scopy(list->emptyText, "Файлов пока нет", sizeof(list->emptyText));
        scopy(list->emptySub, "Перетащите их сюда или пришлите с телефона.", sizeof(list->emptySub));
        list->count = [self]() { return self->ngot + self->nfiles; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->row(p, i, r, sel, hov); };
        list->onContext = [self](int i, int x, int y) {
            if (i < self->ngot || i >= self->ngot + self->nfiles) return;
            int k = i - self->ngot;
            MenuItem m[] = { { "Больше не отдавать", "x", nullptr, 1, false, false } };
            showMenu(self, x, y, m, 1, [k](int id) { if (id == 1) share::removeFile(k); });
        };
        list->onActivate = [self](int i) {
            if (i < self->ngot && self->got[i].state == 1) launch("files", self->inbox);
            else if (i >= self->ngot && i < self->ngot + self->nfiles) openPath(self->files[i - self->ngot].path);
        };
        fs::pathOf(userDir("Загрузки"), inbox, sizeof(inbox));
        begin();
        setTimer(200);
    }
    ~ShareWin() override { share::stop(); if (g_win == this) g_win = nullptr; }

    void begin() {
        side = 0; url[0] = 0;
        if (share::start(inbox)) {
            share::url(url, sizeof(url));
            u8 tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(QR_MAX)];
            if (qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, QR_MAX, qrcodegen_Mask_AUTO, true)) side = qrcodegen_getSize(qr);
            for (int i = 0; i < nfiles; ++i) share::addFile(files[i].path);
        }
        bool on = share::running();
        bRetry->visible = !on;
        bAdd->visible = bCopy->visible = bFolder->visible = list->visible = on;
        refresh();
        layout();
    }
    void take(const char* path) {
        fs::Node* f = fs::resolve(path, nullptr);
        if (f && f->isDir) { notify("На телефон", "Папку сначала сожмите в zip: правый щелчок, \"Сжать в zip\".", "smartphone", N_INFO); return; }
        share::addFile(path);
        refresh();
    }
    void refresh() {
        seen = share::version();
        if (share::running()) { nfiles = share::files(files, share::MAX_FILES); ngot = share::received(got, share::MAX_LOG); }
        invalidate();
    }
    void onTimer() override { Form::onTimer(); if (share::version() != seen) refresh(); }

    int onDragOver(int, int, const DragData& d) override { return d.count && share::running() ? DROP_COPY : DROP_NONE; }
    void onDrop(int, int, const DragData& d, int) override { for (int i = 0; i < d.count; ++i) take(d.paths[i]); requestFocus(); }

    void layout() override {
        int W = clientW(), H = clientH();
        bRetry->setRect(Rect(W / 2 - 100, H / 2 + 70, 200, 38));
        bCopy->setRect(Rect(LEFT_W / 2 - 100, H - 54, 200, 36));
        list->setRect(Rect(LEFT_W + 16, 64, W - LEFT_W - 32, H - 80));
        bFolder->setRect(Rect(W - 16 - 140, 14, 140, 36));
        bAdd->setRect(Rect(W - 16 - 140 - 8 - 170, 14, 170, 36));
    }

    void row(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fillRound(r.inset(2), 6, sel ? t.accentSoft : t.hover);
        bool in = i < ngot;
        if (!in && i - ngot >= nfiles) return;
        const char* name = in ? got[i].name : leaf(files[i - ngot].path);
        u64 size = in ? got[i].size : files[i - ngot].size;
        p.icon(in ? "download" : "file", 20, r.x + 12, r.y + 16, in ? t.accent : t.textDim);
        p.textIn(Rect(r.x + 44, r.y + 6, r.w - 150, 20), name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const char* s = in ? (got[i].state == 0 ? "Телефон отправляет" : got[i].state == 1 ? "Получен с телефона" : "Не дошёл")
                           : files[i - ngot].taken ? "Телефон скачал" : "Можно скачать";
        p.textIn(Rect(r.x + 44, r.y + 27, r.w - 150, 18), s, F.small, in && got[i].state == 2 ? t.danger : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char z[32];
        sizeText(size, z);
        p.textIn(Rect(r.right() - 112, r.y, 100, r.h), z, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        if (in && got[i].state == 0 && size) p.fill(Rect(r.x + 44, r.bottom() - 5, (int)((u64)(r.w - 60) * got[i].done / size), 3), t.accent);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), t.window);
        if (!share::running()) {
            p.iconCentered("wifi-off", 48, Rect(0, H / 2 - 90, W, 56), t.textFaint);
            p.textIn(Rect(0, H / 2 - 20, W, 28), "Компьютер не в сети", F.sub, t.text, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(0, H / 2 + 12, W, 24), "Подключитесь к той же сети, что и телефон.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        p.fill(Rect(0, 0, LEFT_W, H), t.sidebar);
        p.fill(Rect(LEFT_W, 0, t.borderPx, H), t.ink);
        if (side) paintQr(p, Rect(30, 24, LEFT_W - 60, LEFT_W - 60));
        int y = 24 + LEFT_W - 60 + 14;
        p.textWrap(Rect(24, y, LEFT_W - 48, 70), "Наведите камеру телефона на код. Телефон и компьютер должны быть в одной сети.", F.small, t.text, 20);
        p.textIn(Rect(LEFT_W + 20, 14, W - LEFT_W - 360, 36), "Файлы", F.sub, t.text);
    }
    void paintQr(Painter& p, Rect box) {
        const Theme& t = theme();
        int cell = box.w / (side + QUIET * 2), all = cell * (side + QUIET * 2);
        // Код всегда тёмный на белом, в любой теме: иначе камеры его не видят.
        Rect w(box.x + (box.w - all) / 2, box.y + (box.h - all) / 2, all, all);
        p.fillRound(w, 8, rgb(0xFFFFFF));
        p.strokeRound(w, 8, 2, t.ink);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x)
                if (qrcodegen_getModule(qr, x, y)) p.fill(Rect(w.x + (x + QUIET) * cell, w.y + (y + QUIET) * cell, cell, cell), rgb(0x000000));
    }
};
}

// arg - один или несколько путей, через перевод строки. Окно одно: новые файлы добавятся к нему.
Window* launchShare(const char* arg) {
    ShareWin* w = g_win;
    bool fresh = !w || w->dead;
    if (fresh) w = new ShareWin();
    for (const char* p = arg; p && *p;) {
        char one[512];
        int n = 0;
        for (; *p && *p != '\n'; ++p) if (n < (int)sizeof(one) - 1) one[n++] = *p;
        one[n] = 0;
        if (*p) ++p;
        if (n) w->take(one);
    }
    if (fresh) { w->centerOn(nullptr); wm::add(w, true); }
    else { wm::restore(w); wm::focus(w); }
    return w;
}
}

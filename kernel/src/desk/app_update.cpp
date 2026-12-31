// ЫвакОС - окно "Обновление": что стоит, что вышло, ход установки и возврат на прошлую
// версию. Работает служба update/update.hpp, окно только показывает и просит.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/icons.hpp"
#include "../ui/widgets.hpp"
#include "../update/update.hpp"
#include "../version.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
namespace up = yvak::update;

constexpr Color WHITE = 0xFFFFFFFF;
constexpr int PAD = 28, BTN = 42, HERO_H = 104, ROW_H = 60;

struct Text {
    char b[400] = "";
    int n = 0;
    Text& s(const char* t) { while (t && *t && n < 399) b[n++] = *t++; b[n] = 0; return *this; }
    Text& size(u64 bytes) { char t[48]; sizeText(bytes, t); return s(t); }
};

class UpdateWindow : public Form {
public:
    Button *bMain, *bFile, *bNo, *bBack;
    Switch* daily;
    up::Status st;
    const char* refuse;
    bool back = false;
    char file[512] = "";

    UpdateWindow() : Form("Обновление", 780, 560) {
        minW = 680; minH = 520;
        setIcon("app-update");
        UpdateWindow* self = this;
        refuse = up::refuse();
        bMain = add(new Button("Проверить", BTN_PRIMARY, "refresh-cw"));
        bMain->onClick = [self]() { self->press(); };
        bNo = add(new Button("Отменить", BTN_SECONDARY, "x"));
        bNo->onClick = []() { up::cancel(); };
        bFile = add(new Button("Из файла", BTN_SECONDARY, "folder-open"));
        bFile->onClick = [self]() {
            fileDialog(self, FD_OPEN, "Образ ЫвакОС (.iso)", nullptr, nullptr, [self](const char* p) { self->open(p); });
        };
        bBack = add(new Button("Вернуть", BTN_SECONDARY, "rotate-ccw"));
        bBack->onClick = [self]() {
            messageBox(self, "Вернуть прошлую версию?", "Компьютер перезагрузится в неё. Файлы и настройки останутся, а нынешняя версия будет вторым пунктом в меню загрузки.",
                       "Вернуть|Отмена", DLG_QUESTION, [](int b) {
                if (b != 0) return;
                if (up::rollback()) desk::reboot();
                else notify("Обновление", "Не записалась настройка загрузчика, всё осталось как было.", "shield-alert", N_WARN);
            });
        };
        daily = add(new Switch(up::automatic()));
        daily->onChange = [self]() { up::setAutomatic(self->daily->on); };
        back = !refuse && up::canRollback();
        setTimer(200);
        st = up::status();
        sync();
    }

    void open(const char* path) {
        up::checkFile(path);
        onTimer();
    }

    void press() {
        if (st.phase == up::P_READY) { desk::reboot(); return; }
        if (st.phase == up::P_FOUND && !st.trusted) {
            messageBox(this, "Образ без подписи", "Его собрали не в Ывак Inc. или изменили по дороге. Ставьте, только если знаете, откуда он.", "Поставить|Отмена", DLG_WARN,
                       [](int b) { if (b == 0) up::install(); });
            return;
        }
        if (st.phase == up::P_FOUND && st.otherEdition) {
            messageBox(this, "Это другая сборка", "Вид системы и набор программ станут как в ней. Ваши файлы останутся.", "Поставить|Отмена", DLG_QUESTION,
                       [](int b) { if (b == 0) up::install(); });
            return;
        }
        if (st.phase == up::P_FOUND || (st.phase == up::P_FAILED && st.build)) up::install();
        else up::check();
        onTimer();
    }

    void sync() {
        bool busy = st.phase == up::P_WORKING, checking = st.phase == up::P_CHECKING;
        bMain->visible = !refuse && !busy && !checking;
        bNo->visible = busy;
        bFile->visible = !refuse && !busy && !checking && st.phase != up::P_READY;
        bBack->visible = back && !busy && st.phase != up::P_READY;
        daily->visible = !refuse;
        bMain->setText(st.phase == up::P_READY ? "Перезагрузить" : st.phase == up::P_FOUND ? "Обновить" :
                       st.phase == up::P_FAILED ? "Ещё раз" : "Проверить");
        const char* ic = st.phase == up::P_FOUND ? "download" : st.phase == up::P_READY ? "rotate-ccw" : "refresh-cw";
        int i = 0; for (; ic[i] && i < (int)sizeof(bMain->icon) - 1; ++i) bMain->icon[i] = ic[i];
        bMain->icon[i] = 0;
        layout();
        invalidate();
    }

    Rect body() const { return Rect(PAD, PAD + HERO_H + 16, clientW() - PAD * 2, clientH() - PAD * 2 - HERO_H - 32 - rowsH()); }
    int rowsH() const { return refuse ? 0 : (back ? 2 : 1) * ROW_H; }

    void layout() override {
        Rect b = body();
        int y = b.bottom() - 22 - BTN;
        bMain->setRect(Rect(b.x + 24, y, 200, BTN));
        bNo->setRect(Rect(b.x + 24, y, 160, BTN));
        bFile->setRect(Rect(b.x + 236, y, 160, BTN));
        int right = clientW() - PAD - 24, row = clientH() - PAD - rowsH();
        daily->setRect(Rect(right - 52, row + (ROW_H - 28) / 2, 52, 28));
        bBack->setRect(Rect(right - 150, row + ROW_H + (ROW_H - 38) / 2, 150, 38));
    }

    void paintRow(Painter& p, int y, const char* title, const char* sub, int right) {
        int x = PAD + 24, w = clientW() - PAD * 2 - 48 - right;
        p.textIn(Rect(x, y + 9, w, 22), title, fonts().bodySemi, theme().text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x, y + 31, w, 18), sub, fonts().small, theme().textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void describe(Text& title, Text& text) {
        if (refuse) { title.s("Отсюда не обновить"); text.s(refuse); return; }
        switch (st.phase) {
        case up::P_CHECKING: title.s("Проверяю"); text.s("Секунду."); break;
        case up::P_LATEST: title.s("Стоит последняя версия"); text.s("Новее на сайте ничего нет."); break;
        case up::P_FOUND:
            title.s("Можно поставить ").s(st.version);
            if (st.news[0]) text.s(st.news).s("\n");
            if (st.fromFile) text.s("Скопирую с диска ").size(st.need).s(". ");
            else text.s("Скачаю ").size(st.need).s(": только то, что изменилось. ");
            text.s("Файлы, программы и настройки останутся, прошлая версия тоже, на случай если новая не понравится.");
            break;
        case up::P_WORKING: title.s(st.stage); text.s("Можно продолжать работать. Если выключится свет, загрузится нынешняя версия."); break;
        case up::P_READY: title.s("Готово, осталось перезагрузиться"); text.s("Сохраните открытое. Новая версия включится при следующем запуске."); break;
        case up::P_FAILED: title.s("Не вышло"); text.s(st.error).s("\nСистема не изменилась."); break;
        default: title.s("Проверить обновления"); text.s("Новая версия берётся с yvak.ru. Без интернета подойдёт образ .iso с флешки."); break;
        }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect h(PAD, PAD, clientW() - PAD * 2, HERO_H);
        p.iconCentered("app-update", 72, Rect(h.x, h.y, 84, h.h), WHITE);
        p.textIn(Rect(h.x + 104, h.y + 18, h.w - 104, 38), "ЫвакОС " YVAK_VERSION, F.title, t.text, AL_LEFT | AL_VCENTER);
        Text sub;
        if (u64 b = up::currentBuild()) {                 // ГГГГММДДЧЧММ
            char d[] = "00.00.0000";
            u64 day = b / 10000;
            int y = (int)(day / 10000), m = (int)(day / 100 % 100), dd = (int)(day % 100);
            d[0] = (char)('0' + dd / 10); d[1] = (char)('0' + dd % 10);
            d[3] = (char)('0' + m / 10); d[4] = (char)('0' + m % 10);
            for (int i = 9; i >= 6; --i) { d[i] = (char)('0' + y % 10); y /= 10; }
            sub.s("Собрана ").s(d);
        } else sub.s("Установлена на этом компьютере");
        p.textIn(Rect(h.x + 104, h.y + 56, h.w - 104, 22), sub.b, F.body, t.textDim, AL_LEFT | AL_VCENTER);

        Rect b = body();
        p.fillRound(b, RADIUS_L, t.card);
        p.strokeRound(b, RADIUS_L, t.borderPx, t.divider);
        Text title, text;
        describe(title, text);
        p.textIn(Rect(b.x + 24, b.y + 20, b.w - 48, 28), title.b, F.bodySemi, st.phase == up::P_FAILED ? t.danger : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textWrap(Rect(b.x + 24, b.y + 54, b.w - 48, b.h - 54 - BTN - 34), text.b, F.body, t.textDim, 22);
        if (st.phase == up::P_WORKING && st.total) {
            Rect bar(b.x + 24, b.bottom() - 22 - BTN - 34, b.w - 48 - 170, 8);
            p.fillRound(bar, 4, withAlpha(t.textFaint, 70));
            int w = (int)((u64)bar.w * st.done / st.total);
            if (w > 8) p.fillRound(Rect(bar.x, bar.y, imin(w, bar.w), 8), 4, t.accent);
            Text q; q.size(st.done).s(" из ").size(st.total);
            p.textIn(Rect(bar.right() + 10, bar.y - 8, 160, 24), q.b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        }
        if (refuse) return;
        int y = clientH() - PAD - rowsH();
        paintRow(p, y, "Спрашивать сайт раз в день", "Уходят номер версии и название сборки, больше ничего", 80);
        if (back) paintRow(p, y + ROW_H, "Прошлая версия на диске", "Можно вернуться, если с новой что-то не так", 180);
    }

    void onTimer() override {
        Form::onTimer();
        up::Status now = up::status();
        if (now.phase == st.phase && now.done == st.done && now.build == st.build && now.stage == st.stage) return;
        bool moved = now.phase != st.phase;
        st = now;
        if (moved) sync(); else invalidate();
    }
};
}

Window* launchUpdate(const char* arg) {
    UpdateWindow* w = new UpdateWindow();
    w->centerOn(nullptr);
    wm::add(w, true);
    if (arg && *arg && !w->refuse) w->open(arg);
    return w;
}
}

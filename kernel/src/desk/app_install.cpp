// ЫвакОС - Ыустановка: окно поверх fs/install. Три шага: выбрать диск, подтвердить,
// что он будет стёрт целиком, дождаться конца. Диск, с которого загрузились, и
// диски с открытыми разделами выбрать нельзя; без переключателя "понимаю" кнопка
// установки не нажимается.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "../fs/install.hpp"
#include "../fs/part.hpp"
#include "../fs/vol.hpp"
#include "../drivers/blk.hpp"
#include "../profile.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/lock.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk {
namespace {
constexpr int W = 760, H = 540;
constexpr int ROW_H = 64, MAX_ROWS = 6;

int put(char* o, int k, int cap, const char* s) { s = ui::locale::part(s); while (*s && k < cap - 1) o[k++] = *s++; o[k] = 0; return k; }
int putNum(char* o, int k, int cap, u64 v) {
    char d[24]; int q = 0;
    do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v && q < 23);
    while (q && k < cap - 1) o[k++] = d[--q];
    o[k] = 0;
    return k;
}
void sizeText(u64 sectors, char* out, int cap) {
    u64 gb = sectors / 2097152;
    int k = 0;
    if (gb >= 1000) { k = putNum(out, k, cap, gb / 1000); k = put(out, k, cap, ","); k = putNum(out, k, cap, gb % 1000 / 100); put(out, k, cap, " ТБ"); }
    else { k = putNum(out, k, cap, gb); put(out, k, cap, " ГБ"); }
}

// Что лежит на дисках, узнаёт отдельный поток. Раньше таблицу разделов читала сама
// перерисовка окна, и медленная флешка останавливала весь стол.
struct DiskNote { bool ready = false; u32 gen = 0; char text[160] = {}; };
DiskNote g_notes[blk::MAX_DEV];
Lock g_notesLock;
volatile u32 g_wanted = 0;                   // биты дисков, о которых спросили
static_assert(blk::MAX_DEV <= 32);

int diskHead(const blk::Info& inf, char* out, int cap) {
    char sz[24]; sizeText(inf.sectors, sz, sizeof sz);
    int k = put(out, 0, cap, sz);
    k = put(out, k, cap, ", ");
    return put(out, k, cap, blk::kindName(inf.kind));
}

void readDisk(int d) {
    const blk::Info inf = blk::info(d);
    char line[160];
    int k = diskHead(inf, line, sizeof line);
    part::Part ps[part::MAX_PARTS];
    int np = part::scan(d, ps, part::MAX_PARTS);
    if (np) {
        // Диск с чужой системой легко принять за пустой: показываем, что на нём лежит.
        u32 seen = 0;
        for (int i = 0; i < np; ++i) {
            if (!vol::readable(ps[i].fs) || (seen & (1u << ps[i].fs))) continue;
            k = put(line, k, sizeof line, seen ? " и " : ", есть ");
            k = put(line, k, sizeof line, vol::fsName(ps[i].fs));
            seen |= 1u << ps[i].fs;
        }
        k = put(line, k, sizeof line, ", разделов: "); k = putNum(line, k, sizeof line, (u64)np); put(line, k, sizeof line, " - всё будет стёрто");
    } else put(line, k, sizeof line, ", разделов не видно");
    Guard g(g_notesLock);
    g_notes[d].ready = true; g_notes[d].gen = inf.gen;
    memcpy(g_notes[d].text, line, sizeof line);
}

[[noreturn]] void notesThread() {
    for (;;) {
        const u32 want = __atomic_exchange_n(&g_wanted, 0u, __ATOMIC_SEQ_CST);
        for (int d = 0; d < blk::MAX_DEV; ++d) if ((want & (1u << d)) && blk::info(d).present) {
            readDisk(d);
            __atomic_and_fetch(&g_wanted, ~(1u << d), __ATOMIC_SEQ_CST);      // пока читали, спросили ещё раз
        }
        sched::nap(want ? 20 : 200);
    }
}

void askDisk(int d) {
    static bool started = false;
    if (!started) {
        const int t = sched::create(notesThread, 64 * 1024);
        if (t < 0) return;
        sched::setName(t, "Опрос дисков");
        started = true;
    }
    __atomic_or_fetch(&g_wanted, 1u << d, __ATOMIC_SEQ_CST);
}

// Из перерисовки: только то, что уже прочитано.
void diskLine(int d, char* out, int cap) {
    const blk::Info inf = blk::info(d);
    {
        Guard g(g_notesLock);
        if (g_notes[d].ready && g_notes[d].gen == inf.gen) { put(out, 0, cap, g_notes[d].text); return; }
    }
    put(out, diskHead(inf, out, cap), cap, ", смотрю, что на нём");
}

enum Step { S_PICK, S_CONFIRM, S_RUN, S_DONE, S_FAIL };

class Installer : public Form {
public:
    Step step = S_PICK;
    int devs[MAX_ROWS] = {};
    int ndev = 0, sel = -1;
    Button *next, *back, *reboot;
    Switch* understand;

    Installer() : Form("Ыустановка", W, H) {
        next = add(new Button("Дальше", BTN_PRIMARY, "chevron-right"));
        back = add(new Button("Назад", BTN_SECONDARY));
        reboot = add(new Button("Перезагрузить", BTN_PRIMARY, "rotate-ccw"));
        understand = add(new Switch(false));
        Installer* self = this;
        next->onClick = [self]() { self->onNext(); };
        back->onClick = [self]() { self->go(S_PICK); };
        reboot->onClick = []() { desk::reboot(); };
        understand->onChange = [self]() { self->sync(); };
        scan();
        // Подходящий диск один - он и выбран, остаётся нажать "Дальше".
        if (ndev == 1 && !install::refuse(devs[0])) sel = 0;
        go(S_PICK);
        setTimer(300);
    }

    void scan() {
        ndev = 0;
        for (int d = 0; d < blk::MAX_DEV && ndev < MAX_ROWS; ++d)
            if (blk::info(d).present && blk::info(d).kind != blk::K_LOOP && d != install::sourceDev()) devs[ndev++] = d;
        if (sel >= ndev) sel = -1;
        for (int i = 0; i < ndev; ++i) {
            bool known;
            { Guard g(g_notesLock); known = g_notes[devs[i]].ready && g_notes[devs[i]].gen == blk::info(devs[i]).gen; }
            if (!known) askDisk(devs[i]);
        }
    }

    void go(Step s) {
        step = s;
        if (s == S_CONFIRM) understand->on = false;
        sync();
    }

    void sync() {
        int cw = clientW(), ch = clientH();
        next->visible = step == S_PICK || step == S_CONFIRM;
        back->visible = step == S_CONFIRM || step == S_FAIL;
        reboot->visible = step == S_DONE;
        understand->visible = step == S_CONFIRM;
        next->setText(step == S_CONFIRM ? "Стереть и установить" : "Дальше");
        next->kind = step == S_CONFIRM ? BTN_DANGER : BTN_PRIMARY;
        next->enabled = step == S_PICK ? (sel >= 0 && !install::refuse(devs[sel])) : understand->on;
        next->setRect(Rect(cw - 24 - 240, ch - 64, 240, 44));
        back->setRect(Rect(24, ch - 64, 140, 44));
        reboot->setRect(Rect(cw - 24 - 220, ch - 64, 220, 44));
        understand->setRect(Rect(cw - 24 - 60, 330, 60, 36));
        invalidate();
    }

    void onNext() {
        if (step == S_PICK && sel >= 0 && !install::refuse(devs[sel])) { go(S_CONFIRM); return; }
        if (step == S_CONFIRM && understand->on) {
            if (install::start(devs[sel])) go(S_RUN);
            else go(S_FAIL);
        }
    }

    void onTimer() override {
        if (step == S_PICK) {
            int was = ndev;
            scan();
            if (was != ndev) sync(); else invalidate();
        }
        if (step == S_RUN) {
            install::State st = install::state();
            if (st == install::ST_DONE) go(S_DONE);
            else if (st == install::ST_FAILED) go(S_FAIL);
            invalidate();
        }
    }

    Rect rowRect(int i) const { return Rect(24, 96 + i * (ROW_H + 8), clientW() - 48, ROW_H); }

    void onMouseContent(const MouseEvent& e) override {
        if (step != S_PICK || e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        for (int i = 0; i < ndev; ++i) if (rowRect(i).contains(e.x, e.y)) { sel = i; sync(); }
    }

    void paintPick(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(24, 20, "Куда поставить ЫвакОС", F.title, t.text);
        p.text(24, 58, "Система, загрузчик и раздел для ваших файлов займут весь выбранный диск.", F.body, t.textDim);
        if (!ndev) p.textIn(Rect(24, 120, clientW() - 48, 60), "Других дисков нет. Флешка, с которой загрузились, не в счёт.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
        for (int i = 0; i < ndev; ++i) {
            Rect r = rowRect(i);
            const char* why = install::refuse(devs[i]);
            bool on = i == sel;
            p.fillRound(r, RADIUS_S, on ? t.accentSoft : t.card);
            p.strokeRound(r, RADIUS_S, on ? 2.5f : 1.5f, on ? t.accent : t.ink);
            p.icon("hard-drive", 24, r.x + 16, r.y + 20, why ? t.textFaint : t.text);
            blk::Info inf = blk::info(devs[i]);
            p.textIn(Rect(r.x + 56, r.y + 8, r.w - 72, 24), inf.model[0] ? inf.model : "Диск без имени", F.bold, why ? t.textFaint : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char line[160];
            if (why) { int k = put(line, 0, sizeof line, "Нельзя: "); put(line, k, sizeof line, why); }
            else diskLine(devs[i], line, sizeof line);
            p.textIn(Rect(r.x + 56, r.y + 34, r.w - 72, 20), line, F.small, why ? t.danger : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    void paintConfirm(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int d = devs[sel];
        blk::Info inf = blk::info(d);
        p.icon("shield-alert", 40, 24, 24, t.danger);
        p.text(80, 28, "Диск будет стёрт целиком", F.title, t.danger);
        Rect c(24, 96, clientW() - 48, 110);
        p.fillRound(c, RADIUS_S, t.card);
        p.strokeRound(c, RADIUS_S, 2, t.danger);
        p.textIn(Rect(c.x + 20, c.y + 16, c.w - 40, 28), inf.model[0] ? inf.model : "Диск без имени", F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char line[160]; diskLine(d, line, sizeof line);
        p.textIn(Rect(c.x + 20, c.y + 52, c.w - 40, 24), line, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textWrap(Rect(24, 224, clientW() - 48, 90),
                   "Все разделы и файлы на этом диске пропадут, вернуть их будет нельзя. Если там другая система "
                   "(Windows, Linux), она тоже удалится. Флешка, с которой вы загрузились, не изменится.",
                   F.body, t.text, 24);
        p.textIn(Rect(24, 330, clientW() - 140, 36), "Понимаю, что всё на этом диске будет удалено", F.bold, t.text, AL_LEFT | AL_VCENTER);
    }

    void paintRun(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(24, 20, "Ставлю ЫвакОС", F.title, t.text);
        p.text(24, 58, "Не выключайте компьютер и не вынимайте флешку.", F.body, t.textDim);
        u64 total = install::totalBytes(), done = install::doneBytes();
        int pct = total ? (int)(done * 100 / total) : 0;
        if (pct > 100) pct = 100;
        Rect bar(24, 150, clientW() - 48, 16);
        p.fillRound(bar, 8, t.hover);
        p.fillRound(Rect(bar.x, bar.y, imax(16, bar.w * pct / 100), bar.h), 8, t.accent);
        char line[96]; int k = put(line, 0, sizeof line, install::stage());
        if (!strcmp(install::stage(), "Копирую систему")) {
            k = put(line, k, sizeof line, ": "); k = putNum(line, k, sizeof line, done >> 20); k = put(line, k, sizeof line, " из ");
            k = putNum(line, k, sizeof line, total >> 20); put(line, k, sizeof line, " МБ");
        }
        p.text(24, 184, line, F.body, t.text);
    }

    void paintDone(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.icon("circle-check", 40, 24, 24, t.success);
        p.text(80, 28, "ЫвакОС на диске", F.title, t.text);
        p.textWrap(Rect(24, 100, clientW() - 48, 200),
                   "Перезагрузите компьютер и выньте флешку. Если загрузится не ЫвакОС, откройте меню загрузки "
                   "(на Dell это F12, на многих других F8, F11 или Esc) и выберите этот диск. Первый запуск начнётся "
                   "с настройки: имя, пароль, тема.",
                   F.body, t.text, 24);
    }

    void paintFail(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.icon("shield-alert", 40, 24, 24, t.danger);
        p.text(80, 28, "Не получилось", F.title, t.text);
        p.textWrap(Rect(24, 100, clientW() - 48, 120), install::error(), F.body, t.text, 24);
        p.textWrap(Rect(24, 180, clientW() - 48, 80), "Если запись уже началась, на диске сейчас ничего рабочего нет. Можно попробовать ещё раз.", F.small, t.textDim, 20);
    }

    void paintContent(Painter& p) override {
        if (step == S_PICK) paintPick(p);
        else if (step == S_CONFIRM) paintConfirm(p);
        else if (step == S_RUN) paintRun(p);
        else if (step == S_DONE) paintDone(p);
        else paintFail(p);
    }

    // Пока идёт запись, окно не закрывается: иначе кажется, что установка отменилась.
    bool onCloseRequest() override { return step != S_RUN; }
};
}

bool installOffered() {
    return install::runningLive() && profile::appAllowed("install");
}

void installOfferCheck() {
    if (!installOffered() || cfgInt("install.asked", 0)) return;
    int d = install::firstTarget();
    if (d < 0) return;
    setCfgInt("install.asked", 1);
    blk::Info inf = blk::info(d);
    char text[600], sz[24];
    sizeText(inf.sectors, sz, sizeof sz);
    int k = put(text, 0, sizeof text, "ЫвакОС сейчас работает с флешки. На диске ");
    k = put(text, k, sizeof text, inf.model[0] ? inf.model : "без имени");
    k = put(text, k, sizeof text, " (");
    k = put(text, k, sizeof text, sz);
    put(text, k, sizeof text, ") она будет быстрее, а флешка освободится.\n\nПередумаете - на столе есть значок Установить ЫвакОС.");
    messageBox(nullptr, "Поставить на диск?", text, "Выбрать диск|Остаться на флешке", DLG_QUESTION, [](int r) {
        if (r == 0) launch("install");
    });
}

Window* launchInstall(const char*) {
    Installer* w = new Installer();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}

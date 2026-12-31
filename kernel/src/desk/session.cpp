#include "newyear.hpp"
#include "../drivers/layouts.hpp"
#include "safe.hpp"
#include "../update/update.hpp"
#include "../ui/locale.hpp"
// ЫвакОС - экран блокировки/входа и мастер первого запуска.
#include "../profile.hpp"
#include "player.hpp"
#include "../cpu/idle.hpp"
#include "../version.hpp"
#include "applist.hpp"
#include "connect.hpp"
#include "network.hpp"
#include "fileundo.hpp"
#include "scene.hpp"
#include "frost.hpp"
#include "winter_desk.hpp"
#include "../apps/shell.hpp"
#include "../drivers/rtc.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/mouse.hpp"
#include "../drivers/xhci.hpp"
#include "../drivers/usb2.hpp"
#include "../drivers/backlight.hpp"
#include "../audio/audio.hpp"
#include "../mem/pmm.hpp"
#include "../lib/string.h"
#include "fileutil.hpp"
#include "sshd.hpp"
#include "../ui/image.hpp"
#include "../ui/boxblur.hpp"
#include "../ui/glow.hpp"
#include "../ai/service.hpp"
#include "../lib/klog.hpp"
#include "../lib/passhash.hpp"
#include "../net/tls.hpp"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

// Сумма паролей до 2.1. Слабая, поэтому только проверяется: после верного входа заменяется новой.
void oldHash(const char* s, char* out) {
    u64 h = 1469598103934665603ull;
    const char* salt = "ывак-соль";
    for (const char* p = salt; *p; ++p) { h ^= (u8)*p; h *= 1099511628211ull; }
    for (const char* p = s; *p; ++p) { h ^= (u8)*p; h *= 1099511628211ull; }
    for (int r = 0; r < 1000; ++r) { h ^= h >> 29; h *= 1099511628211ull; }
    const char* hx = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) out[i] = hx[(h >> (60 - 4 * i)) & 15];
    out[16] = 0;
}

// Пароль у каждого пользователя свой. Старый ключ "pass" остаётся за тем, кто был
// единственным до выбора пользователей (pass.owner), остальные живут в "pass@логин".
// Кто ни разу не ставил пароль, входит без него, как после мастера первого запуска.
void passKey(char* out, int cap) {
    const char* me = shell::userLogin();
    if (!cfg("pass.owner", "")[0]) setCfg("pass.owner", me);
    if (strcmp(cfg("pass.owner", ""), me) == 0) { scopy(out, "pass", cap); return; }
    scopy(out, "pass@", cap);
    int l = 5;
    for (const char* c = me; *c && l < cap - 1; ++c) out[l++] = *c;
    out[l] = 0;
}
}  // namespace
void sleepEnded();   // ниже, у лёгкого сна

// После смены пользователя: всё, что держится в памяти от прежнего, перечитать.
void userSwitched() {
    ai::service::loadChats();
    applyUserLook();
}

// Первый пользователь: тот, кто был единственным до выбора пользователей.
bool isPrimaryUser() {
    const char* owner = cfg("pass.owner", "");
    return !owner[0] || strcmp(owner, shell::userLogin()) == 0;
}

namespace {
constexpr int FREE_TRIES = 5;
constexpr u64 WAIT_MS = 5000, WAIT_MAX_MS = 60000;
int g_wrong = 0;
u64 g_waitUntil = 0;

void storeSum(const char* sum) { char k[48]; passKey(k, sizeof(k)); setCfg(k, sum); }

// scrypt просит 32 МБ на долю секунды.
template <typename F> bool withWork(F f) {
    u64 n = passhash::workSize();
    u8* w = static_cast<u8*>(allocBytes(n));
    if (!w) { klog::f("пароль: не хватает памяти\n"); return false; }
    bool ok = f(w);
    freeBytes(w);
    return ok;
}
const char* passHash() { char k[48]; passKey(k, sizeof(k)); return cfg(k, ""); }
bool hasPassword() { return passHash()[0] != 0; }

constexpr int LOGIN_FADE_MS = 420;
constexpr u64 GRACE_SETTLE_MS = 600;
// Гашение экрана блокировки: настройка lock.screenOff хранит номер строки списка.
const int SCREEN_OFF_SECONDS[] = { 0, 15, 30, 60, 120, 300, 600 };
constexpr int SCREEN_OFF_DEFAULT = 3;
constexpr u64 BLANK_FADE_MS = 280;
// Сразу после Esc рука ещё на мыши: мелкое движение в это время экран не будит.
constexpr u64 BLANK_SETTLE_MS = 500;

class LockScreen;
LockScreen* g_lockWin = nullptr;    // открытый экран блокировки (RTTI в ядре нет)

void screenPower(bool on) {
    wm::setCursorHidden(!on);
    backlight::power(on);
    gpuMonitorsPower(on);
}

class FullScreen : public Form {
public:
    FullScreen(const char* t) : Form(t, wm::screenW(), wm::screenH(), WF_POPUP | WF_TOPMOST | WF_NOTASKBAR | WF_NOSHADOW) {
        frame = Rect(0, 0, wm::screenW(), wm::screenH());
        radius = 0;
        setTimer(500);
    }
    // Окно накрывает все экраны, а карточки и кнопки живут на основном.
    Rect area() const { return wm::primaryArea(); }
    void paintBackground(Painter& p) {
        const Surface* w = wallpaperSurface();
        if (w && w->px) wm::paintWallpaperIn(p, frame);
        else p.fill(Rect(0, 0, frame.w, frame.h), theme().window);
    }
};

void card(Painter& p, Rect r) {
    const Theme& t = theme();
    p.fillRound(r.offset(10, 10), RADIUS_L, t.hardShadow);
    p.fillRound(r, RADIUS_L, t.window);
    p.strokeRound(r, RADIUS_L, 3, t.ink);
}

class LockScreen : public FullScreen {
public:
    TextField* pass = nullptr;
    Button* enter;
    Label* err;
    Rect cardR;
    int lastMin = -1;
    int lastLayout = -1;
    int shake = 0;

    Scene scene;
    // Фон из настроек (lock.bg): 0 - анимация, 1 - обои рабочего стола, 2 - своя картинка
    // (lock.image). Картинка ужимается под экран один раз, при первом рисовании.
    Surface bgImg;
    int bgTriedK = 0;

    ~LockScreen() override {
        if (g_lockWin == this) g_lockWin = nullptr;
        if (blankState == BLANK_DARK) screenPower(true);
        sleepEnded();
        bgImg.release();
        frost.release();
        stopPerfLog();
    }

    // Гашение: после простоя или по Esc экран быстро уходит в чёрное, потом гаснут
    // подсветка и мониторы. Любое движение, касание или клавиша будят.
    enum { BLANK_LIT, BLANK_FADING, BLANK_DARK };
    int blankState = BLANK_LIT;
    u64 lastInput = wm::nowMs(), fadeFrom = 0;

    bool blanked() const { return blankState != BLANK_LIT; }
    u64 screenOffMs() const {
        int i = iclamp(cfgInt("lock.screenOff", SCREEN_OFF_DEFAULT), 0, (int)(sizeof SCREEN_OFF_SECONDS / sizeof(int)) - 1);
        return (u64)SCREEN_OFF_SECONDS[i] * 1000;
    }
    void startBlank() {
        if (blanked()) return;
        blankState = BLANK_FADING;
        fadeFrom = wm::nowMs();
        setTimer(16);
        invalidate();
    }
    void wake() {
        if (blankState == BLANK_DARK) screenPower(true);
        sleepEnded();
        blankState = BLANK_LIT;
        lastInput = wm::nowMs();
        setTimer(33);
        invalidate();
    }
    // true - событие съедено гашением.
    bool blankInput(bool isMove) {
        if (!blanked()) { lastInput = wm::nowMs(); return false; }
        if (isMove && wm::nowMs() - fadeFrom < BLANK_SETTLE_MS) return true;
        wake();
        return true;
    }
    void blankTick() {
        u64 now = wm::nowMs();
        // Телефон смотрит экран: погашенный он увидел бы чёрным.
        if ((connect::busy() & connect::SCREEN_OUT) || newyearBusy()) { if (blanked()) wake(); lastInput = now; return; }
        if (blankState == BLANK_LIT) {
            u64 off = screenOffMs();
            if (off && now - lastInput >= off) startBlank();
            return;
        }
        if (blankState == BLANK_FADING && now - fadeFrom >= BLANK_FADE_MS) {
            blankState = BLANK_DARK;
            screenPower(false);
            setTimer(500);
        }
        if (blankState == BLANK_FADING) invalidate();
    }
    void paint(Painter& p) override {
        Rect all(0, 0, frame.w, frame.h);
        if (blankState == BLANK_DARK) { p.fill(all, rgb(0x000000)); return; }
        int dx, dy; float veil;
        cardShift(dx, dy, veil);
        Painter::State st = p.save();
        p.translate(dx, dy);
        FullScreen::paint(p);
        p.restore(st);
        if (blankState != BLANK_FADING) return;
        u64 t = wm::nowMs() - fadeFrom;
        u32 a = t >= BLANK_FADE_MS ? 255 : (u32)(t * 255 / BLANK_FADE_MS);
        p.fill(all, rgba(0x000000, a));
    }
    bool onKey(const KeyEvent& e) override {
        if (blanked()) { if (e.down) blankInput(false); return true; }
        lastInput = wm::nowMs();
        if (e.down && e.key == keyboard::K_ESC) { startBlank(); return true; }
        // Alt+стрелки - соседний пользователь: просто стрелки заняты полем пароля.
        if (e.down && nUsers > 1 && (e.mods & keyboard::M_ALT) && (e.key == keyboard::K_LEFT || e.key == keyboard::K_RIGHT)) {
            int cur = currentUser();
            selectUser((cur + (e.key == keyboard::K_RIGHT ? 1 : nUsers - 1)) % nUsers);
            return true;
        }
        return FullScreen::onKey(e);
    }

    bool loadBackground(int k) {
        bgTriedK = k;
        bgImg.release();
        fs::Node* f = fs::resolve(cfg("lock.image", ""), nullptr);
        if (!f || f->isDir) return false;
        int len = 0;
        char* data = readAll(f, &len);
        if (!data) return false;
        Surface src;
        bool ok = decodeImage((const u8*)data, (u64)len, src);
        freeBytes(data);
        if (!ok) return false;
        bgImg.scale = k;
        ok = bgImg.resize(frame.w * k, frame.h * k);
        if (ok) scaleInto(src, bgImg, true);
        else bgImg.release();
        src.release();
        return ok;
    }

    // Обои с размытием: снимаю их один раз в свою картинку и размываю её.
    bool captureWallpaper(int k) {
        bgTriedK = k;
        bgImg.release();
        bgImg.scale = k;
        if (!bgImg.resize(frame.w * k, frame.h * k)) return false;
        Painter wp(bgImg);
        paintBackground(wp);
        return true;
    }

    void blurBackground() {
        if (!bgImg.px) return;
        u32* tmp = static_cast<u32*>(allocBytes((u64)imax(bgImg.w, bgImg.h) * 4));
        if (!tmp) return;
        boxblur::blur(bgImg, 22 * bgImg.scale, tmp);
        freeBytes(tmp);
    }

    // Иней: выбран фоном или пришёл вместе с зимой. Под ним обои или своя картинка.
    Frost frost;
    int frostTriedK = 0;
    bool frostWanted() const { return !wm::lowPower() && (cfgInt("lock.bg", 0) == 3 || (winterNow() && cfgInt("winter.frost", 1))); }
    bool paintFrost(Painter& p) {
        if (!frostWanted()) return false;
        int k = p.pixelScale();
        if (frostTriedK != k) {
            frostTriedK = k;
            bool own = cfgInt("lock.bg", 0) == 2 && loadBackground(k);
            if ((own || captureWallpaper(k)) && !frost.freeze(bgImg)) klog::f("вход: инею не хватило памяти\n");
        }
        if (!frost.ready()) return false;
        p.blit(frost.picture(), 0, 0);
        return true;
    }

    // true - фон нарисован, сцену не нужно.
    bool paintChosenBackground(Painter& p) {
        if (paintFrost(p)) return true;
        int mode = cfgInt("lock.bg", 0);
        if (mode == 3) mode = 1;
        bool blur = cfgInt("lock.blur", 0) != 0;
        int k = p.pixelScale();
        if (mode == 1 && !blur) { paintBackground(p); return true; }
        if (mode != 1 && mode != 2) return false;
        if (bgTriedK != k) {
            bool ok = mode == 1 ? captureWallpaper(k) : loadBackground(k);
            if (ok && blur) blurBackground();
        }
        if (!bgImg.px) return false;           // картинку удалили или не читается: анимация
        p.blit(bgImg, 0, 0);
        return true;
    }

    int lockLayout() const { return iclamp(cfgInt("lock.layout", LOCK_CARDS), 0, LOCK_LAYOUT_COUNT - 1); }

    // Текст прямо на фоне: светлый, с тенью, чтобы читался и на светлой картинке.
    void shadowText(Painter& p, Rect r, const char* s, const Face* f, int align) {
        p.textIn(r.offset(0, 2), s, f, rgba(0x000000, 150), align);
        p.textIn(r, s, f, rgb(0xFFFFFF), align);
    }

    // Стеклянная карточка для раскладок без жёсткой тени.
    void glassCard(Painter& p, Rect r) {
        const Theme& t = theme();
        p.shadow(r, RADIUS_L, 24, rgba(0x000000, 90), 8);
        p.fillRound(r, RADIUS_L, withAlpha(t.window, 215));
        p.strokeRound(r, RADIUS_L, 1.5f, rgba(0xFFFFFF, 90));
    }

    LockScreen() : FullScreen("Вход") {
        g_lockWin = this;
        scene.build(frame.w, frame.h);
        setTimer(33);
        wm::setPerfLog(true);
        // Поле пароля есть всегда, а видно только тем, у кого пароль стоит: при выборе
        // другого пользователя карточка перестраивается (relayout).
        pass = add(new TextField("Пароль"));
        pass->password = true;
        scopy(pass->icon, "lock", 32);
        LockScreen* self = this;
        pass->onEnter = [self]() { self->tryEnter(); };
        enter = add(new Button("Войти", BTN_PRIMARY, "arrow-right"));
        enter->onClick = [self]() { self->tryEnter(); };
        err = add(new Label("", fonts().small, AL_CENTER | AL_VCENTER));
        err->role = 4;
        relayout();

        Button* off = add(new Button("Выключить", BTN_SECONDARY, "power"));
        off->r = Rect(area().right() - 40 - 170, area().bottom() - 40 - 46, 170, 46);
        off->onClick = []() { desk::shutdown(); };
        Button* rb = add(new Button("Перезагрузить", BTN_SECONDARY, "rotate-ccw"));
        rb->r = Rect(off->r.x - 16 - 200, off->r.y, 200, 46);
        rb->onClick = []() { desk::reboot(); };
        // Выйти с экрана блокировки можно только с паролем: иначе прохожий закрыл бы
        // чужие окна вместе с несохранённой работой.
        outBtn = add(new Button("Выйти", BTN_SECONDARY, "log-out"));
        outBtn->r = Rect(rb->r.x - 16 - 150, off->r.y, 150, 46);
        outBtn->onClick = [self]() { self->tryEnter(true); };
        setFocus(pass->visible ? (Widget*)pass : (Widget*)enter);
    }

    void relayout() {
        bool pw = hasPassword();
        int cw = 440, ch = pw ? 400 : 340;
        cardR = Rect(area().x + (area().w - cw) / 2, area().y + (area().h - ch) / 2 + 40, cw, ch);
        if (lockLayout() == LOCK_BIG) cardR.y = area().y + area().h - ch - 110 - (nUsers > 1 ? USER_ROW_H : 0);
        if (lockLayout() == LOCK_SIDE) cardR = Rect(area().x + 20, area().y + (area().h - ch) / 2 + 60, cw, ch);
        int y = cardR.y + 220;
        pass->visible = pw;
        pass->r = Rect(cardR.x + 40, y, cw - 80, 46);
        if (pw) y += 62;
        enter->r = Rect(cardR.x + 40, y, cw - 80, 46);
        err->r = Rect(cardR.x + 20, y + 52, cw - 40, 24);
        layoutUsers();
    }

    // Выбор пользователя, как в SDDM: ряд карточек под входом. Только при загрузке:
    // на заблокированном экране программы уже открыты от имени текущего.
    static constexpr int USER_CHIP_W = 190, USER_CHIP_H = 56, USER_GAP = 14, USER_ROW_H = USER_CHIP_H + 28;
    char users[shell::USERS_MAX][shell::USER_LOGIN_MAX];
    int nUsers = 0;
    Rect userR[shell::USERS_MAX];

    void initUsers() {
        if (outBtn) outBtn->visible = false;   // при загрузке выходить ещё неоткуда
        shell::lockOtherHomes();               // дом мог смонтироваться после loadUser
        nUsers = shell::listUsers(users, shell::USERS_MAX);
        // Порядок по алфавиту, чтобы карточки не прыгали при выборе.
        for (int i = 1; i < nUsers; ++i)
            for (int j = i; j > 0 && strcmp(users[j - 1], users[j]) > 0; --j) {
                char t[shell::USER_LOGIN_MAX]; scopy(t, users[j], sizeof(t));
                scopy(users[j], users[j - 1], sizeof(t)); scopy(users[j - 1], t, sizeof(t));
            }
        relayout();
        invalidate();
    }

    void layoutUsers() {
        if (nUsers < 2) return;
        int perRow = imax(1, imin(nUsers, (area().w - 80) / (USER_CHIP_W + USER_GAP)));
        if (lockLayout() == LOCK_SIDE) perRow = 2;
        int rowW = perRow * USER_CHIP_W + (perRow - 1) * USER_GAP;
        int x0 = cardR.x + (cardR.w - rowW) / 2, y0 = cardR.bottom() + 28;
        for (int i = 0; i < nUsers; ++i)
            userR[i] = Rect(x0 + (i % perRow) * (USER_CHIP_W + USER_GAP), y0 + (i / perRow) * (USER_CHIP_H + USER_GAP),
                            USER_CHIP_W, USER_CHIP_H);
    }

    int currentUser() const {
        for (int i = 0; i < nUsers; ++i) if (strcmp(users[i], shell::userLogin()) == 0) return i;
        return -1;
    }

    void selectUser(int i) {
        if (i < 0 || i >= nUsers || i == currentUser()) return;
        if (!shell::switchUser(users[i])) { err->setText("Папка пользователя не открылась"); return; }
        userSwitched();
        pass->setText("");
        err->setText("");
        relayout();
        setFocus(pass->visible ? (Widget*)pass : (Widget*)enter);
        audio::play(audio::SND_CLICK);
        invalidate();
    }

    void paintUsers(Painter& p) {
        if (nUsers < 2) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        int cur = currentUser();
        for (int i = 0; i < nUsers; ++i) {
            Rect r = userR[i];
            bool on = i == cur;
            if (lockLayout() == LOCK_CARDS) {       // как карточка входа: жёсткая тень и обводка
                p.fillRound(r.offset(6, 6), RADIUS, t.hardShadow);
                p.fillRound(r, RADIUS, on ? t.accent : t.window);
                p.strokeRound(r, RADIUS, 2.5f, t.ink);
            } else {
                p.shadow(r, RADIUS, 14, rgba(0x000000, 70), 4);
                p.fillRound(r, RADIUS, on ? t.accent : withAlpha(t.window, 225));
                if (!on) p.strokeRound(r, RADIUS, 1.5f, rgba(0xFFFFFF, 90));
            }
            int cx = r.x + 30, cy = r.y + r.h / 2;
            p.fillCircle((float)cx, (float)cy, 19.f, on ? withAlpha(t.onAccent, 60) : t.accentSoft);
            // Первая буква логина: в UTF-8 у кириллицы она двухбайтная.
            int n = ((u8)users[i][0] & 0xE0) == 0xC0 ? 2 : 1;
            p.textIn(Rect(cx - 19, cy - 19, 38, 38), users[i], F.bold, on ? t.onAccent : t.text, AL_CENTER | AL_VCENTER, n);
            p.textIn(Rect(r.x + 58, r.y, r.w - 68, r.h), users[i], F.bold, on ? t.onAccent : t.text,
                     AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    // Заблокировалось само по простою: пока не вышла отсрочка, хватает движения мыши.
    u64 graceFrom = 0, graceUntil = 0;
    bool inGrace() const { u64 now = wm::nowMs(); return graceUntil && now >= graceFrom && now < graceUntil; }
    void onMouse(const MouseEvent& e) override {
        if (e.type != MOUSE_LEAVE && blankInput(e.type == MOUSE_MOVE)) return;
        if (inGrace() && (e.type == MOUSE_MOVE || e.type == MOUSE_DOWN)) { leave(); return; }
        if (liftAt) return;
        // По замёрзшему стеклу водят курсором: с нажатой кнопкой след шире.
        if (e.type == MOUSE_MOVE || e.type == MOUSE_DOWN) frost.wipe((float)e.x, (float)e.y, e.type == MOUSE_DOWN || (e.buttons & BTN_LEFT) ? 24.f : 9.f);
        if (e.type == MOUSE_DOWN)
            for (int i = 0; i < nUsers; ++i) if (userR[i].contains(e.x, e.y)) { selectUser(i); return; }
        FullScreen::onMouse(e);
    }

    void stopPerfLog() { wm::setPerfLog(false); }

    void leave() {
        // Вход проявляет рабочий стол: экран блокировки гаснет сам, длительность из настроек.
        fadeMs = cfgInt("anim.login", 1) ? wm::animMs(LOGIN_FADE_MS) : -1;
        if (!fadeMs) fadeMs = -1;
        destroy();
    }

    Button* outBtn = nullptr;

    // Движение карточки: въезжает снизу, на неверном пароле мотает головой, после верного
    // улетает вверх, а иней тает. На слабой машине ничего этого нет.
    static constexpr float ENTER_MS = 620, SHAKE_MS = 460, LIFT_MS = 430;
    u64 cameAt = wm::nowMs(), shookAt = 0, liftAt = 0;
    bool moving() const {
        if (wm::lowPower()) return false;
        u64 now = wm::nowMs();
        return now - cameAt < (u64)ENTER_MS || (shookAt && now - shookAt < (u64)SHAKE_MS) || liftAt;
    }
    void cardShift(int& dx, int& dy, float& veil) const {
        dx = dy = 0; veil = 0;
        if (wm::lowPower()) return;
        u64 now = wm::nowMs();
        float in = fclamp((float)(now - cameAt) / ENTER_MS, 0, 1), left = 1 - in;
        dy = (int)(left * left * left * 90);
        veil = left * left;
        if (shookAt) {
            float s = fclamp((float)(now - shookAt) / SHAKE_MS, 0, 1);
            dx = (int)(sinf_(s * 25) * 20 * (1 - s));
        }
        if (liftAt) { float u = fclamp((float)(now - liftAt) / LIFT_MS, 0, 1); dy -= (int)(u * u * u * (float)(cardR.bottom() + 60)); }
    }
    // Верный пароль: сначала взлёт карточки, потом экран гаснет сам.
    void rise() {
        if (wm::lowPower() || !cfgInt("anim.login", 1)) { leave(); return; }
        if (liftAt) return;
        liftAt = wm::nowMs();
        frost.melt((float)(cardR.x + cardR.w / 2), (float)(cardR.y + cardR.h / 2));
        setTimer(16);
        invalidate();
    }

    void tryEnter(bool thenLogout = false) {
        if (liftAt) return;
        if (inGrace() && !thenLogout) { leave(); return; }
        if (pass->visible) {
            if (!checkPassword(pass->value())) {
                err->setText(passwordWait() ? "Много ошибок подряд, подождите немного" : "Неверный пароль");
                pass->setText("");
                audio::play(audio::SND_ERROR);
                shookAt = wm::nowMs();
                frost.chill();
                setTimer(16);
                return;
            }
        }
        if (thenLogout) {
            leave();
            logoutUser();
            return;
        }
        audio::play(audio::SND_LOGIN);
        rise();
        if (boot && cfgInt("welcome", 0)) launch("welcome");
        if (boot) whatsNewCheck();
        if (boot) installOfferCheck();
        update::start();
    }
    bool boot = false;

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int dx, dy; float veil;
        cardShift(dx, dy, veil);
        p.translate(-dx, -dy);             // сдвигается карточка, а не фон
        bool still = paintChosenBackground(p);
        if (!still) {
            if (scene.dark != themeDark()) scene.build(frame.w, frame.h);
            scene.paint(p);
        }
        int dim = iclamp(cfgInt("lock.dim", 0), 0, 3);
        if (dim) p.fill(Rect(0, 0, frame.w, frame.h), rgba(0x000000, (u32)(dim * 20 * 255 / 100)));
        if (veil > 0) p.fill(Rect(0, 0, frame.w, frame.h), rgba(0x000000, (u32)(veil * 255)));
        p.translate(dx, dy);
        rtc::DateTime d = rtc::local();
        lastMin = d.minute;
        char tm[8] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
        char dt[64]; int k = 0;
        for (const char* c = rtc::weekdayName(d.weekday); *c; ++c) dt[k++] = *c;
        dt[k++] = ','; dt[k++] = ' ';
        if (d.day >= 10) dt[k++] = (char)('0' + d.day / 10);
        dt[k++] = (char)('0' + d.day % 10); dt[k++] = ' ';
        for (const char* c = rtc::monthName(d.month); *c; ++c) dt[k++] = *c;
        dt[k] = 0;
        int lay = lockLayout();
        switch (lay) {
            case LOCK_MINIMAL: {
                Rect a = area();
                shadowText(p, Rect(a.x + 64, a.y + 48, 600, 130), tm, font(120, 800), AL_LEFT | AL_VCENTER);
                shadowText(p, Rect(a.x + 70, a.y + 176, 600, 34), dt, F.title, AL_LEFT | AL_VCENTER);
                glassCard(p, cardR);
                break;
            }
            case LOCK_BIG: {
                Rect big(area().x, area().y + area().h / 9, area().w, 220);
                shadowText(p, big, tm, font(180, 800), AL_CENTER | AL_VCENTER);
                shadowText(p, Rect(big.x, big.bottom(), big.w, 40), dt, F.title, AL_CENTER | AL_VCENTER);
                glassCard(p, cardR);
                break;
            }
            case LOCK_SIDE: {
                Rect side(area().x, area().y, cardR.w + 40, area().h);
                p.fill(side, withAlpha(t.window, 228));
                p.fill(Rect(side.right() - 1, side.y, 1, side.h), rgba(0xFFFFFF, 70));
                p.textIn(Rect(side.x, side.y + 60, side.w, 110), tm, font(96, 800), t.text, AL_CENTER | AL_VCENTER);
                p.textIn(Rect(side.x, side.y + 170, side.w, 30), dt, F.sub, t.textDim, AL_CENTER | AL_VCENTER);
                break;
            }
            default: {
                Rect clk(cardR.x, cardR.y - 190, cardR.w, 150);
                card(p, clk);
                p.textIn(Rect(clk.x, clk.y + 8, clk.w, 96), tm, font(96, 800), t.text, AL_CENTER | AL_VCENTER);
                p.textIn(Rect(clk.x, clk.y + 104, clk.w, 30), dt, F.sub, t.textDim, AL_CENTER | AL_VCENTER);
                card(p, cardR);
            }
        }
        drawUserAvatar(p, cardR.x + cardR.w / 2, cardR.y + 86, 52);
        p.textIn(Rect(cardR.x, cardR.y + 150, cardR.w, 36), userName(), F.title, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(cardR.x, cardR.y + 182, cardR.w, 24), hasPassword() ? "Введите пароль" : "Нажмите Enter", F.small, t.textDim, AL_CENTER | AL_VCENTER);
        paintUsers(p);
        if (nUsers > 1 && lay != LOCK_SIDE) {
            Rect last = userR[nUsers - 1];
            // Подсказка на своей плашке: на светлом фоне белый текст пропадал.
            const char* hint = "Alt+стрелки - другой пользователь";
            int hw = textWidth(F.small, hint) + 28;
            Rect hr(area().x + (area().w - hw) / 2, last.bottom() + 16, hw, 28);
            p.fillRound(hr, 14, withAlpha(t.window, 210));
            p.textIn(hr, hint, F.small, t.textDim, AL_CENTER | AL_VCENTER);
        }

        // Плакат версии в правом нижнем углу: на маленьком экране он налез бы на карточку.
        // Стоит над кнопками питания, бумажный: на красном круге сцены красный терялся.
        constexpr int PLATE_H = 176, ABOVE_BUTTONS = 40 + 46 + 28, RELEASE = 96, INSET = 26;
        // Ширина по номеру: "2.0.5" в прежние 250 не помещался.
        const int PLATE_W = imax(250, textWidth(font(RELEASE, 800), YVAK_VERSION) + INSET * 2 + 12);
        Rect plate(area().right() - 40 - PLATE_W, area().bottom() - ABOVE_BUTTONS - PLATE_H, PLATE_W, PLATE_H);
        if (plate.x > cardR.right() + 40 && plate.y > area().y + area().h / 2) {
            p.fillRound(plate.offset(6, 6), RADIUS, t.hardShadow);
            p.fillRound(plate, RADIUS, t.window);
            p.strokeRound(plate, RADIUS, 3, t.ink);
            drawRelease(p, plate.x + INSET, plate.y + 4, RELEASE, t.accent, t.ink);
            p.textIn(Rect(plate.x + 30, plate.bottom() - 52, plate.w - 40, 36), "ЫвакОС " YVAK_CODENAME, F.sub, t.text, AL_LEFT | AL_VCENTER);
        }

        Rect lr(area().x + 40 + (lay == LOCK_SIDE ? cardR.w + 40 : 0), area().bottom() - 40 - 46, 64, 46);
        p.fillRound(lr.offset(4, 4), RADIUS_S, t.hardShadow);
        p.fillRound(lr, RADIUS_S, t.window);
        p.strokeRound(lr, RADIUS_S, 2, t.ink);
        p.textIn(lr, keyboard::layout().code, F.bold, t.text, AL_CENTER | AL_VCENTER);
        p.text(lr.right() + 16, lr.y + 13, "Win+Пробел - раскладка", F.small, t.textDim);
        lastLayout = keyboard::layoutIndex();
    }
    void onTimer() override {
        if (liftAt && wm::nowMs() - liftAt >= (u64)LIFT_MS) { leave(); return; }
        blankTick();
        if (blanked()) return;
        if (moving()) {
            if (timerMs != 16) setTimer(16);
            frost.tick(nullptr, 0);
            invalidate();
            return;
        }
        if (frost.ready()) {
            Rect dirty[Frost::MAX_DIRTY];
            int n = frost.tick(dirty, Frost::MAX_DIRTY);
            for (int i = 0; i < n; ++i) invalidate(dirty[i]);
            int pace = n ? 16 : 33;
            if (timerMs != pace) setTimer(pace);
        } else if (timerMs != 33) setTimer(33);
        Form::onTimer();
        if (rtc::local().minute != lastMin || keyboard::layoutIndex() != lastLayout) invalidate();
        else if (frost.ready()) return;
        else if (cfgInt("lock.bg", 0) == 0 || (cfgInt("lock.bg", 0) == 2 && !bgImg.px && bgTriedK)) {
            LockScreen* self = this;
            scene.animate([self](Rect r) { self->invalidate(r); });
        }
    }
    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && inGrace()) { leave(); return true; }
        if (e.down && e.key == keyboard::K_ENTER) { tryEnter(); return true; }
        return false;
    }
};

struct Tz { const char* name; int min; };
const Tz TZS[] = {
    { "Калининград (UTC+2)", 120 }, { "Москва, Санкт-Петербург (UTC+3)", 180 }, { "Самара (UTC+4)", 240 },
    { "Екатеринбург (UTC+5)", 300 }, { "Омск (UTC+6)", 360 }, { "Новосибирск, Красноярск (UTC+7)", 420 },
    { "Иркутск (UTC+8)", 480 }, { "Якутск (UTC+9)", 540 }, { "Владивосток (UTC+10)", 600 },
    { "Магадан (UTC+11)", 660 }, { "Камчатка (UTC+12)", 720 }, { "Минск (UTC+3)", 180 }, { "Киев (UTC+2)", 120 },
    { "Лондон (UTC+0)", 0 }, { "Берлин, Париж (UTC+1)", 60 }, { "Часы компьютера уже местные", 0 },
};
constexpr int NTZ = sizeof(TZS) / sizeof(TZS[0]);

class Wizard : public FullScreen {
public:
    enum { S_HELLO, S_HW, S_USER, S_LOOK, S_TZ, S_DONE, S_COUNT };
    int step = 0;
    Rect cardR;
    Button* next;
    Button* language;
    Button* back;
    TextField* name;
    TextField* login;
    TextField* pass1;
    TextField* pass2;
    Label* err;
    Dropdown* tz;
    int dark = 0, accent = 0, wall = 0;
    int tiles[4] = {};           // какие обои на плитках мастера
    Surface thumbs[4];
    Rect themeR[2], accR[ACCENT_COUNT], wallR[4];
    struct Check { const char* name; char detail[64]; int state; };
    Check checks[8];
    int nchecks = 0;
    u64 t0;
    char avs[36][64];
    Rect avR[36];
    int nav = 0, avSel = 0;

    Rect logoR, incR;
    bool wide = false;

    Wizard() : FullScreen("Первый запуск") {
        int cw = 820, ch = 580;
        // Широкий экран: логотип ЫвакОС слева во всю высоту, карточка справа.
        // Узкий (ноутбук 1366x768 и меньше): логотип полосой над карточкой.
        Rect a = area();
        wide = a.w >= 1500 && a.h >= 700;
        if (wide) {
            int gap = a.w * 5 / 100;
            cardR = Rect(a.right() - gap - cw, a.y + (a.h - ch) / 2, cw, ch);
            int lw = cardR.x - a.x - 2 * gap;
            // Знак ЫвакОС после обрезки полей примерно 4.5 : 1.
            int lh = lw * 10 / 45;
            logoR = Rect(a.x + gap, a.y + (a.h - lh) / 2 - 50, lw, lh);
            incR = Rect(a.x + gap, a.bottom() - 110, 150, 80);
        } else {
            int top = a.h >= ch + 200 ? 150 : 90;
            cardR = Rect(a.x + (a.w - cw) / 2, a.y + top + (a.h - top - ch) / 2, cw, ch);
            logoR = Rect(a.x + (a.w - 420) / 2, cardR.y - top + 10, 420, top - 30);
            incR = Rect();
        }
        Wizard* self = this;

        nav = avatarChoices(avs, 36);
        for (int i = 0; i < nav; ++i) if (strcmp(avs[i], "(^_^)") == 0) { avSel = i; break; }
        if (nav > 1 && avs[1][0] && avs[1][0] != '(' && avs[1][0] != '[') avSel = 1;
        language = add(new Button(ui::locale::english ? "Русский" : "English", BTN_SECONDARY));
        language->r = Rect(cardR.x+48, cardR.bottom()-86, 150, 46);
        language->onClick = [self]() {
            ui::locale::english = !ui::locale::english;
            setCfgInt("ui.en", ui::locale::english);
            self->language->setText(ui::locale::english ? "Русский" : "English");
            self->back->setText("Назад");
            self->tz->n = 0;
            for (int i=0; i<NTZ; ++i) self->tz->add(TZS[i].name);
            self->nchecks = 0;
            self->buildChecks();
            self->updateVisibility();
        };
        next = add(new Button("Далее", BTN_PRIMARY, "arrow-right"));
        next->r = Rect(cardR.right() - 40 - 160, cardR.bottom() - 40 - 46, 160, 46);
        back = add(new Button("Назад", BTN_SECONDARY, "arrow-left"));
        back->r = Rect(cardR.right() - 40 - 160 - 16 - 140, cardR.bottom() - 40 - 46, 140, 46);
        next->onClick = [self]() { self->go(1); };
        back->onClick = [self]() { self->go(-1); };
        int fx = cardR.x + 48, fw = 420;
        name = add(new TextField("Например: Филипп"));
        name->r = Rect(fx, cardR.y + 200, fw, 46);
        name->onChange = [self]() { self->invalidate(); };
        login = add(new TextField("латиницей или кириллицей, без пробелов"));
        login->r = Rect(fx, cardR.y + 290, fw, 46);
        pass1 = add(new TextField("Пароль (можно оставить пустым)"));
        pass1->password = true; pass1->r = Rect(fx, cardR.y + 380, (fw - 16) / 2, 46);
        pass2 = add(new TextField("Ещё раз"));
        pass2->password = true; pass2->r = Rect(fx + (fw - 16) / 2 + 16, cardR.y + 380, (fw - 16) / 2, 46);
        err = add(new Label("", fonts().small));
        err->role = 4;
        err->r = Rect(fx, cardR.y + 436, fw, 24);
        tz = add(new Dropdown());
        for (int i = 0; i < NTZ; ++i) tz->add(TZS[i].name);
        tz->selected = 1;
        tz->r = Rect(fx, cardR.y + 210, 460, 46);
        tz->onChange = [self](int i) { rtc::setTzOffset(TZS[i].min); self->invalidate(); };
        rtc::setTzOffset(180);
        buildChecks();
        t0 = wm::nowMs();
        pickTiles();
        for (int i = 0; i < 4; ++i) wallpaperThumb(tiles[i], thumbs[i], 150, 84);
        show();
    }

    ~Wizard() override { for (int i = 0; i < 4; ++i) thumbs[i].release(); }

    void buildChecks() {
        auto add = [&](const char* nm, const char* d, int st) {
            Check& c = checks[nchecks++]; c.name = nm; scopy(c.detail, ui::locale::tr(d), 64); c.state = st;
        };
        const hw::Cpu& cpu = hw::cpu();
        add("Процессор", cpu.brand[0] ? cpu.brand : "x86-64", 1);
        char b[64]; u64 mb = pmm::totalBytes() / (1024 * 1024);
        int k = 0; char tt[24]; int tk = 0; u64 v = mb; do { tt[tk++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (tk) b[k++] = tt[--tk];
        const char* suf = ui::locale::english ? " MiB" : " МиБ"; for (const char* c = suf; *c; ++c) b[k++] = *c; b[k] = 0;
        add("Оперативная память", b, mb >= 512 ? 1 : 2);
        k = 0;
        auto num = [&](int x) { char t2[12]; int q = 0; do { t2[q++] = (char)('0' + x % 10); x /= 10; } while (x); while (q) b[k++] = t2[--q]; };
        num(wm::screenW()); b[k++] = 'x'; num(wm::screenH()); b[k] = 0;
        add("Экран", b, 1);
        if (blk::present()) add("Диск", blk::kind(), fs::mounted() ? 1 : 2);
        else add("Диск", "не найден, файлы не сохранятся", 3);
        add("Клавиатура и мышь", mouse::absolute() ? "PS/2 + абсолютная мышь" : "PS/2 / USB", 1);
        add("Звук", audio::ready() ? audio::deviceName() : "карта не найдена", audio::ready() ? 1 : 2);
        int nu = xhci::devices() + usb2::devices();
        add("USB", nu > 0 ? "устройства найдены" : "устройств нет", nu > 0 ? 1 : 2);
    }

    void updateVisibility() {
        language->visible = step == S_HELLO;
        auto hint = [](TextField* field, const char* s) {
            scopy(field->placeholder, ui::locale::tr(s), sizeof(field->placeholder));
        };
        hint(name, "Например: Филипп");
        hint(login, "латиницей или кириллицей, без пробелов");
        hint(pass1, "Пароль (можно оставить пустым)");
        hint(pass2, "Ещё раз");
        name->visible = login->visible = pass1->visible = pass2->visible = step == S_USER;
        err->visible = step == S_USER;
        tz->visible = step == S_TZ;
        back->visible = step > 0 && step < S_DONE;
        next->setText(step == S_DONE ? "Начать" : step == S_HELLO ? "Поехали" : "Далее");
        if (step == S_USER) setFocus(name);
        else setFocus(next);
        invalidate();
    }

    void go(int d) {
        if (d > 0 && step == S_USER) {
            if (!name->length()) { err->setText("Как вас зовут?"); return; }
            if (strcmp(pass1->value(), pass2->value()) != 0) { err->setText("Пароли не совпадают."); return; }
            err->setText("");
        }
        if (d > 0 && step == S_DONE) { finish(); return; }
        step = iclamp(step + d, 0, S_COUNT - 1);
        if (step == S_HW) t0 = wm::nowMs();
        updateVisibility();
        audio::play(audio::SND_CLICK);
    }

    // Первой идёт то, что уже на экране, дальше разные по настроению. Просто первые по
    // алфавиту брать нельзя: полная сборка так получала обои Aurora.
    void pickTiles() {
        static const char* const WANT[] = { "Брусок", "Москва", "Берёзы" };
        tiles[0] = wallpaperCurrent();
        int n = 1;
        for (const char* w : WANT)
            for (int i = 0; i < wallpaperCount(); ++i)
                if (i != tiles[0] && strcmp(wallpaperName(i), w) == 0) { tiles[n++] = i; break; }
        for (int i = 0; n < 4 && i < wallpaperCount(); ++i) {
            bool used = false;
            for (int k = 0; k < n; ++k) used = used || tiles[k] == i;
            if (!used) tiles[n++] = i;
        }
    }

    void finish() {
        shell::createProfile(name->value(), login->length() ? login->value() : name->value(), avs[avSel]);
        shell::setAvatar(avs[avSel]);
        if (pass1->length()) setPassword(pass1->value());
        setCfgInt("tz", TZS[tz->selected].min);
        rtc::setTzOffset(TZS[tz->selected].min);
        // У сборки со своей темой (Ывак-95, Кружок) вид уже выбран профилем,
        // мастер его не перебивает: иначе НИИ превращался в обычные обои.
        if (!profile::info().theme) {
            applyTheme(dark != 0, accent);
            setWallpaper(tiles[wall]);
        }
        fs::sync();
        audio::play(audio::SND_LOGIN);
        destroy();
        setCfg("seen.version", YVAK_VERSION);   // новой системе "Что нового" не нужно
        // Сначала экскурсия на 30 секунд, она сама откроет "Добро пожаловать".
        launch("tour", "first");
    }

    // Шаги - полоской точек: текущий шаг вытянут в пилюлю с названием, пройденные
    // залиты акцентом. Раньше были квадраты с жёсткой тенью, и мастер выглядел анкетой.
    void paintSteps(Painter& p) {
        const Theme& t = theme();
        static const char* NAMES[] = { "Привет", "Железо", "Профиль", "Вид", "Время", "Готово" };
        int x = cardR.x + 48, y = cardR.y + 38;
        for (int i = 0; i < S_COUNT; ++i) {
            bool cur = i == step, done = i < step;
            if (cur) {
                int w = 28 + textWidth(fonts().bold, NAMES[i]);
                Rect r(x, y, w, 28);
                p.fillRound(r, 14, t.accent);
                p.textIn(r, NAMES[i], fonts().bold, t.onAccent, AL_CENTER | AL_VCENTER);
                x += w + 10;
            } else {
                p.fillCircle(x + 7.0f, y + 14.0f, 7.0f, done ? t.accent : withAlpha(t.text, 40));
                x += 24;
            }
        }
        char cnt[24];
        scopy(cnt, ui::locale::english ? "1 of 6" : "1 из 6", sizeof(cnt));
        cnt[0] = (char)('1' + step);
        cnt[(int)strlen(cnt) - 1] = (char)('0' + S_COUNT);
        p.textIn(Rect(cardR.right() - 48 - 120, y, 120, 28), cnt, fonts().small, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    // Бумага Ывак Inc. как на заставке и большой знак ЫвакОС: первое, что видит человек.
    void paintBrandSide(Painter& p) {
        if (profile::is(profile::AURORA) || profile::is(profile::ZEN)) {
            bool zen = profile::is(profile::ZEN);
            wm::paintWallpaperIn(p, frame);
            Color ink = zen ? rgb(0x1F3B32) : rgb(0xFFFFFF), veil = zen ? 0xFFFEF6 : 0x010A16;
            p.gradientH(Rect(0, 0, frame.w * 2 / 3, frame.h), rgba(veil, zen ? 130 : 150), rgba(veil, 0));
            p.textIn(logoR, zen ? "ЫвакОС Zen" : "ЫвакОС Aurora", font(wide ? 60 : 30, zen ? 500 : 700), ink, AL_CENTER | AL_VCENTER);
            if (wide) p.textIn(Rect(logoR.x, logoR.bottom() - 10, logoR.w, 34), profile::info().motto, fonts().sub, ink, AL_CENTER | AL_VCENTER);
            if (wide) p.textIn(Rect(logoR.x, frame.h - 60, logoR.w, 30), "philipbox, Ывак Inc.", fonts().small, withAlpha(ink, 190), AL_CENTER | AL_VCENTER);
            return;
        }
        p.gradientV(Rect(0, 0, frame.w, frame.h), rgb(0xF7F3EA), rgb(0xE9E1D0));
        int k = p.pixelScale();
        glow(p.surface(), frame.w * 12 / 100 * k, frame.h * 15 / 100 * k, frame.h * 50 / 100 * k, 0xA7322B, 26);
        glow(p.surface(), frame.w * 30 / 100 * k, frame.h * 95 / 100 * k, frame.h * 60 / 100 * k, 0x203C54, 24);
        drawBrand(p, logoR, BRAND_OS);
        if (wide) {
            p.textIn(Rect(logoR.x, logoR.bottom() + 28, logoR.w, 34), "Индустриальная суверенная ОС",
                     font(26, 600), rgb(0x203C54), AL_CENTER | AL_VCENTER);
            p.textIn(Rect(logoR.x, logoR.bottom() + 66, logoR.w, 26), "своё ядро, своя графика, свой звук",
                     font(17, 500), rgb(0x6A6458), AL_CENTER | AL_VCENTER);
            drawBrand(p, incR, BRAND_INC);
        }
    }

    // Карточка мягкая: тень и тонкая рамка вместо "кирпича" с жёсткой тенью.
    void softCard(Painter& p, Rect r) {
        const Theme& t = theme();
        p.shadow(r, 24, 36, rgba(0x1A1408, 70), 14);
        p.fillRound(r, 24, t.window);
        p.strokeRound(r, 24, 1, withAlpha(t.text, 28));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        paintBrandSide(p);
        softCard(p, cardR);
        paintSteps(p);
        int x = cardR.x + 48, y = cardR.y + 100, w = cardR.w - 96;
        switch (step) {
        case S_HELLO:
            p.text(x, y, "Добро пожаловать в ЫвакОС", F.headerBold, t.text);
            p.textWrap(Rect(x, y + 60, w, 120), "Пара минут на настройку, и можно работать.", F.body, t.textDim, 24);
            for (int i = 0; i < 5; ++i) {
                static const char* IC[] = { "app-files", "app-tasks", "app-terminal", "app-calendar", "app-razum" };
                p.icon(IC[i], 64, x + i * 92, y + 190);
            }
            if (presetBadLine()) {
                char b[160];
                scopy(b, ui::locale::tr("Файл ustanovka.txt не принят, ошибка в строке "), sizeof(b));
                int k = (int)strlen(b), v = presetBadLine();
                char t2[12]; int q = 0;
                do { t2[q++] = (char)('0' + v % 10); v /= 10; } while (v);
                while (q) b[k++] = t2[--q];
                b[k] = 0;
                p.textWrap(Rect(x, y + 330, w - 170, 44), b, F.small, t.danger, 20);
            }
            p.textWrap(Rect(x, y + 290, w, 60), "Win открывает Пуск, Alt+Tab переключает окна, Win+стрелки прижимают окно к краю.", F.small, t.textDim, 20);
            break;
        case S_HW: {
            p.text(x, y, "Проверим оборудование", F.headerBold, t.text);
            u64 el = wm::nowMs() - t0;
            int shown = imin(nchecks, (int)(el / 180) + 1);
            for (int i = 0; i < shown; ++i) {
                Rect r(x, y + 60 + i * 48, w, 40);
                Color c = checks[i].state == 1 ? t.success : checks[i].state == 2 ? t.warning : t.danger;
                p.fillCircle(r.x + 10.0f, r.y + 20.0f, 10.0f, withAlpha(c, 60));
                p.fillCircle(r.x + 10.0f, r.y + 20.0f, 6.0f, c);
                p.text(r.x + 36, r.y + 9, checks[i].name, F.bold, t.text);
                p.textIn(Rect(r.x + 260, r.y, r.w - 260, r.h), checks[i].detail, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
            if (shown < nchecks) invalidate();
            break;
        }
        case S_USER:
            p.text(x, y, "Ваш профиль", F.headerBold, t.text);
            p.text(name->r.x, name->r.y - 26, "Имя", F.bold, t.text);
            p.text(login->r.x, login->r.y - 26, "Логин (домашняя папка /home/логин)", F.bold, t.text);
            p.text(pass1->r.x, pass1->r.y - 26, "Пароль для входа", F.bold, t.text);
            p.text(cardR.right() - 270, cardR.y + 100, "Аватарка", F.bold, t.text);
            drawAvatar(p, cardR.right() - 150, cardR.y + 190, 50, avs[avSel], name->length() ? name->value() : "?");
            for (int i = 0; i < nav && i < 36; ++i) {
                Rect r(cardR.right() - 264 + (i % 6) * 38, cardR.y + 262 + (i / 6) * 38, 34, 34);
                avR[i] = r;
                if (i == avSel) p.strokeCircle(r.x + 17.0f, r.y + 17.0f, 19, 3, t.ink);
                drawAvatar(p, r.x + 17, r.y + 17, 15, avs[i], name->length() ? name->value() : "?", false);
            }
            break;
        case S_LOOK: {
            p.text(x, y, "Оформление", F.headerBold, t.text);
            p.text(x, y + 62, "Тема", F.bold, t.text);
            for (int i = 0; i < 2; ++i) {
                Rect r(x + i * 200, y + 92, 184, 96);
                themeR[i] = r;
                bool sel = dark == i;
                if (sel) p.fillRound(r.offset(5, 5), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, i ? rgb(0x1D2433) : rgb(0xFBF7EE));
                p.fill(Rect(r.x + 14, r.y + 16, 90, 12), i ? rgb(0xF3EBDA) : rgb(0x161B26));
                p.fill(Rect(r.x + 14, r.y + 36, 130, 8), i ? rgb(0x6E778B) : rgb(0x8C8F98));
                p.fillRound(Rect(r.x + 14, r.y + 58, 70, 24), 5, accentColor(accent));
                p.strokeRound(Rect(r.x + 14, r.y + 58, 70, 24), 5, 2, i ? rgb(0xE9DFC9) : rgb(0x161B26));
                p.strokeRound(r, RADIUS_S, sel ? 3.0f : 2.0f, t.ink);
                p.text(r.x, r.bottom() + 8, i ? "Тёмная" : "Светлая", sel ? F.bold : F.body, t.text);
            }
            p.text(x + 440, y + 62, "Акцент", F.bold, t.text);
            for (int i = 0; i < ACCENT_COUNT; ++i) {
                Rect r(x + 440 + (i % 4) * 56, y + 92 + (i / 4) * 52, 44, 40);
                accR[i] = r;
                if (i == accent) p.fillRound(r.offset(3, 3), 6, t.hardShadow);
                p.fillRound(r, 6, accentColor(i));
                p.strokeRound(r, 6, 2, t.ink);
                if (i == accent) p.iconCentered("check", 20, r, t.ink);
            }
            p.text(x, y + 230, "Обои", F.bold, t.text);
            for (int i = 0; i < 4; ++i) {
                Rect r(x + i * 176, y + 260, 150, 84);
                wallR[i] = r;
                if (i == wall) p.fillRound(r.offset(5, 5), 6, t.hardShadow);
                p.blitScaledRound(thumbs[i], r, 6);
                p.strokeRound(r, 6, i == wall ? 3.0f : 2.0f, t.ink);
            }
            break;
        }
        case S_TZ: {
            p.text(x, y, "Часовой пояс", F.headerBold, t.text);
            p.textWrap(Rect(x, y + 56, w, 50), "Если время не то, его можно поправить в Настройках.", F.body, t.textDim, 22);
            rtc::DateTime d = rtc::local();
            char tm[8] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
            p.text(x, y + 190, "Сейчас:", F.body, t.textDim);
            p.text(x, y + 214, tm, font(56, 800), t.text);
            break;
        }
        case S_DONE:
            p.text(x, y, "Всё готово", F.headerBold, t.text);
            p.textWrap(Rect(x, y + 60, w, 160), "Готово. Файлы, задачи и заметки сохраняются сами.", F.body, t.textDim, 24);
            drawAvatar(p, x + 70, y + 250, 60, avs[avSel], name->value());
            p.text(x + 150, y + 230, name->value(), F.title, t.text);
            break;
        }
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (step == S_USER) {
            for (int i = 0; i < nav && i < 36; ++i) if (avR[i].contains(e.x, e.y)) { avSel = i; audio::play(audio::SND_CLICK); invalidate(); }
            return;
        }
        if (step != S_LOOK) return;
        for (int i = 0; i < 2; ++i) if (themeR[i].contains(e.x, e.y)) { dark = i; setTheme(dark != 0, accent); wm::damageAll(); invalidate(); }
        for (int i = 0; i < ACCENT_COUNT; ++i) if (accR[i].contains(e.x, e.y)) { accent = i; setTheme(dark != 0, accent); invalidate(); }
        for (int i = 0; i < 4; ++i) if (wallR[i].contains(e.x, e.y)) { wall = i; setWallpaper(tiles[i]); invalidate(); }
    }
    void onTimer() override { Form::onTimer(); if (step == S_HW || step == S_TZ) invalidate(); }
    void onAccept() override { go(1); }
};

Window* g_session = nullptr;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}
}

bool checkPassword(const char* p) {
    if (!hasPassword()) return true;
    if (passwordWait()) return false;
    bool ok;
    if (passhash::valid(passHash())) ok = withWork([&](u8* w) { return passhash::check(p, passHash(), w); });
    else {
        char h[20]; oldHash(p, h);
        ok = strcmp(h, passHash()) == 0;
        if (ok) setPassword(p);
    }
    if (ok) { g_wrong = 0; return true; }
    if (++g_wrong >= FREE_TRIES) {
        int over = g_wrong - FREE_TRIES;
        u64 w = over > 3 ? WAIT_MAX_MS : WAIT_MS << over;
        g_waitUntil = wm::nowMs() + w;
        klog::f("пароль: %d ошибок подряд, жду %llu с\n", g_wrong, w / 1000);
    }
    return false;
}

int passwordWait() {
    u64 t = wm::nowMs();
    return t < g_waitUntil ? (int)((g_waitUntil - t + 999) / 1000) : 0;
}

void setPasswordSum(const char* sum) { if (passhash::valid(sum)) storeSum(sum); }

void setPassword(const char* p) {
    if (!p || !p[0]) { storeSum(""); return; }
    u8 salt[passhash::SALT];
    net::tls::randomBytes(salt, sizeof(salt));
    char sum[passhash::CAP];
    if (withWork([&](u8* w) { return passhash::make(p, salt, w, sum); })) storeSum(sum);
    else notify("Пароль", "Не хватило памяти, пароль остался прежним.", "app-settings", N_ERROR);
}

bool passwordSet() { return hasPassword(); }
void passwordSum(char* out, int cap) { scopy(out, passHash(), cap); }

bool profileAutologin();

void sessionStart() {
    // Доска, Радиоточка, Табло: включил и работает, без экрана входа.
    if (profileAutologin()) return;
    // Текстовый режим спрашивает имя и пароль сам, в своей сетке.
    if (profile::info().shell == profile::SHELL_TEXT) return;
    // Экран входа и мастер при загрузке встают сразу, без проявления: иначе между
    // заставкой и ними на кадр-другой мелькал голый рабочий стол с панелью.
    if (!shell::hasUser()) {
        Wizard* w = new Wizard();
        w->updateVisibility();
        w->fadeMs = -1;
        g_session = w;
        wm::add(w, true);
    } else {
        LockScreen* ls = new LockScreen();
        ls->boot = true;
        ls->initUsers();
        ls->fadeMs = -1;
        g_session = ls;
        wm::add(g_session, true);
    }
}

bool sessionActive() { return alive(g_session); }

// Лёгкий сон: настоящего S3 нет (после него без своего драйвера видеокарты не
// вернуть картинку), поэтому экран блокировки сразу гаснет, звук молчит, плеер на
// паузе, процессор на минимальной частоте. Будит любой ввод, кнопка питания, крышка.
namespace {
bool g_sleeping = false, g_sleepMuted = false, g_sleepPaused = false;
}
void sleepEnded() {
    if (!g_sleeping) return;
    g_sleeping = false;
    idle::setPowerSave(false);
    if (g_sleepMuted) audio::setMuted(false);
    if (g_sleepPaused) player::pause(false);
    klog::f("сон: проснулись\n");
}
void sleepNow() {
    if (g_sleeping) return;
    lock();
    LockScreen* ls = g_lockWin;
    if (!ls) return;
    g_sleeping = true;
    g_sleepMuted = !audio::muted();
    if (g_sleepMuted) audio::setMuted(true);
    g_sleepPaused = player::active() && !player::paused();
    if (g_sleepPaused) player::pause(true);
    idle::setPowerSave(true);
    ls->startBlank();
    klog::f("сон: лёгкий (экран, звук, частота)\n");
}
bool sleeping() { return g_sleeping; }
void sleepWake() {
    if (!g_sleeping) return;
    if (g_lockWin) g_lockWin->wake();
    else sleepEnded();
}

void lock() {
    if (sessionActive()) return;
    wm::closeTransients();
    g_session = new LockScreen();
    wm::add(g_session, true);
}

namespace {
bool closesOnLogout(const Window* w) {
    if (!w || w->dead || w == g_session) return false;
    if (w->flags & (WF_SHELL | WF_DESKTOP | WF_NOTIFY | WF_ABOVEALL)) return false;
    return (w->flags & (WF_DECOR | WF_BELOW)) != 0;
}

void showLoginWithUsers() {
    if (alive(g_session)) g_session->destroy();
    LockScreen* ls = new LockScreen();
    ls->boot = true;
    ls->initUsers();
    g_session = ls;
    wm::add(ls, true);
}
}

// Выйти: закрыть окна пользователя и вернуть экран входа с выбором, как в SDDM.
// Клиент Ывакграма остановить начисто нельзя (у его потока нет пути назад), поэтому
// если он поднят, выход идёт через перезагрузку.
void logoutUser() {
    sessionEnd();
    if (telegramRunning()) {
        messageBox(nullptr, "Выйти",
                   "Ывакграм работает от имени текущего пользователя, остановить его можно только перезагрузкой. "
                   "После неё на экране входа выберете, кем войти.",
                   "Перезагрузить|Отмена", DLG_QUESTION, [](int r) { if (r == 0) reboot(); });
        return;
    }
    wm::closeTransients();
    for (int i = wm::count() - 1; i >= 0; --i) {
        Window* w = wm::at(i);
        if (!closesOnLogout(w)) continue;
        // Окно с несохранённым спросит само; тогда выход откладываем.
        if (!w->onCloseRequest()) {
            notify("Выход отложен", "Одно из окон не закрылось. Сохраните работу и выйдите снова.", "log-out", N_WARN);
            return;
        }
        w->destroy();
    }
    clipboard::set("", 0);                 // чужой буфер обмена новому пользователю ни к чему
    clipHistoryReset();
    undoFilesReset();
    resetAutostart();
    safeCloseAll();
    sshd::userLeft();
    networkLogout();
    fs::sync();
    klog::f("пользователь: %s вышел\n", shell::userLogin());
    showLoginWithUsers();
}

void lockAfterIdle(int graceMs) {
    if (sessionActive()) return;
    lock();
    auto* ls = static_cast<LockScreen*>(g_session);
    // Окно появляется под курсором, и wm шлёт ему движение сразу. Первые полсекунды не
    // считаются, иначе экран снимался бы в момент блокировки.
    if (ls && graceMs > 0) {
        ls->graceFrom = wm::nowMs() + GRACE_SETTLE_MS;
        ls->graceUntil = wm::nowMs() + (u64)graceMs;
    }
}

bool locked() { return sessionActive(); }
}

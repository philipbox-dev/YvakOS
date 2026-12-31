// ЫвакОС - "Что нового": один раз после обновления, при входе (session.cpp сверяет
// seen.version с YVAK_VERSION). Шесть карточек главного и строка цифр. Время загрузки
// меряется на этой машине, остальные цифры - замеры из истории версий (CHANGELOG).
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../version.hpp"

namespace yvak::desk {
namespace {
constexpr int W = 900, H = 640, PAD = 28, GAP = 16;

struct Card { const char* icon; const char* title; const char* text; };
const Card CARDS[] = {
    { "download", "Обновление", "Система обновляется сама, с сайта или из образа на флешке. Качается только изменившееся." },
    { "undo-2", "Шаг назад", "Прошлая версия остаётся на диске. Вернуться можно кнопкой или из меню загрузки." },
    { "usb", "Прошивальщик", "Программа для Windows и Linux: сама скачает сборку, запишет её на диск и проверит." },
    { "terminal", "Программы Linux", "В каталоге LibreOffice, Firefox, Audacity и htop. Если слой уже стоит, нажмите там \"Обновить слой\"." },
    { "wifi", "Больше карт Wi-Fi", "Atheros AR9462, Intel 5100, 5300 и AX201, TP-Link TL-WN821N. Знакомая сеть подключается сама." },
    { "shield", "Падает только программа", "Упавшая игра или программа закрывается одна. Раньше с ней могла упасть вся система." },
};
constexpr int NCARDS = sizeof(CARDS) / sizeof(CARDS[0]);

struct Num { char big[16]; const char* label; };

class WhatsNew : public Form {
public:
    Button* ok;
    Num nums[4];

    WhatsNew() : Form("Что нового", W, H) {
        ok = add(new Button("Понятно", BTN_PRIMARY));
        ok->onClick = [this]() { destroy(); };
        ok->setRect(Rect(clientW() - PAD - 180, clientH() - PAD - 44, 180, 44));
        // Загрузка до стола на этой машине, с одной цифрой после запятой.
        u64 ms = bootReadyMs();
        int k = 0;
        auto put = [&](char* o, const char* s) { s = ui::locale::part(s); while (*s) o[k++] = *s++; o[k] = 0; };
        u64 sec = ms / 1000, tenth = ms % 1000 / 100;
        char d[8]; int q = 0; do { d[q++] = (char)('0' + sec % 10); sec /= 10; } while (sec);
        while (q) nums[0].big[k++] = d[--q];
        nums[0].big[k++] = ','; nums[0].big[k++] = (char)('0' + tenth); nums[0].big[k] = 0;
        put(nums[0].big, " с");
        nums[0].label = "загрузка этого компьютера, вместе с меню режимов";
        k = 0; put(nums[1].big, "16"); nums[1].label = "программ Linux в каталоге";
        k = 0; put(nums[2].big, "11"); nums[2].label = "сборок, у всех один номер";
        k = 0; put(nums[3].big, "2"); nums[3].label = "версии на диске: новая и прошлая";
    }

    bool onKey(const KeyEvent& e) override {
        if (e.key != keyboard::K_ESC) return Form::onKey(e);
        destroy();
        return true;
    }

    void onResize() override {
        Form::onResize();
        ok->setRect(Rect(clientW() - PAD - 180, clientH() - PAD - 44, 180, 44));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int cw = clientW();
        p.text(PAD, PAD - 4, "Что нового в " YVAK_VERSION_FULL, F.title, t.text);
        p.text(PAD, PAD + 36, "Самое заметное с прошлой версии. Полный список - в CHANGELOG.md.", F.body, t.textDim);
        int colW = (cw - 2 * PAD - 2 * GAP) / 3, cardH = 132, y0 = PAD + 80;
        for (int i = 0; i < NCARDS; ++i) {
            Rect c(PAD + (i % 3) * (colW + GAP), y0 + (i / 3) * (cardH + GAP), colW, cardH);
            p.fillRound(c, RADIUS_S, t.card);
            p.strokeRound(c, RADIUS_S, 1.5f, t.ink);
            p.icon(CARDS[i].icon, 22, c.x + 16, c.y + 16, t.accent);
            p.textIn(Rect(c.x + 48, c.y + 14, c.w - 60, 26), CARDS[i].title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textWrap(Rect(c.x + 16, c.y + 50, c.w - 32, c.h - 58), CARDS[i].text, F.small, t.textDim, 19);
        }
        int ny = y0 + 2 * (cardH + GAP) + 10, nw = (cw - 2 * PAD) / 4;
        p.fill(Rect(PAD, ny - 6, cw - 2 * PAD, 2), t.divider);
        for (int i = 0; i < 4; ++i) {
            Rect r(PAD + i * nw, ny + 8, nw - 12, 90);
            p.textIn(Rect(r.x, r.y, r.w, 44), nums[i].big, F.title, t.accent, AL_LEFT | AL_VCENTER);
            p.textWrap(Rect(r.x, r.y + 48, r.w, 40), nums[i].label, F.small, t.textDim, 18);
        }
    }
};
}

Window* launchWhatsNew(const char*) {
    WhatsNew* w = new WhatsNew();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}

// При входе: версия сменилась - показать один раз. Мастер первого запуска ставит
// seen.version сам, чтобы на новой системе окно не появлялось.
void whatsNewCheck() {
    if (!strcmp(cfg("seen.version", ""), YVAK_VERSION)) return;
    setCfg("seen.version", YVAK_VERSION);
    launch("whatsnew");
}
}

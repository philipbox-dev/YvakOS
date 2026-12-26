// ЫвакОС - игры у доски. Мелом по зелёной доске, одним движением:
// идеальный круг, ровная прямая, середина отрезка на глаз. Оценки - board_games.hpp.
// Учитель вызывает к доске, класс смотрит на проценты. Лучшие результаты помнятся.
#include "applist.hpp"
#include "board_games.hpp"
#include "../audio/audio.hpp"
#include "../drivers/keyboard.hpp"

namespace yvak::desk {
namespace {
namespace bg = bgame;

enum Mode { G_CIRCLE, G_LINE, G_MID, G_COUNT };
const char* const MODE_NAME[G_COUNT] = { "Идеальный круг", "Ровная прямая", "Середина на глаз" };
const char* const MODE_HINT[G_COUNT] = {
    "Нарисуйте круг одним движением, не останавливаясь",
    "Проведите прямую через всю доску, без линейки",
    "Коснитесь точно середины отрезка",
};
const char* const BEST_KEY[G_COUNT] = { "bgame.best.circle", "bgame.best.line", "bgame.best.mid" };

constexpr u32 CHALK = 0xF4F1E6, BOARD = 0x23382D, FRAME = 0x7A5232, GOLD = 0xF2D06B;
constexpr int BAR_H = 64, MAX_PTS = 4000;

const char* verdictText(bg::Verdict v) {
    switch (v) {
        case bg::V_SHORT: return "Маловато. Ещё раз, смелее";
        case bg::V_OPEN: return "Круг не замкнулся";
        case bg::V_PARTIAL: return "Это дуга, а нужен полный круг";
        case bg::V_SLOW: return "Остановились посередине. Одним движением!";
        case bg::V_SMALL: return "Слишком маленький, рисуйте крупнее";
        default: return "";
    }
}

const char* praise(int s, int mode) {
    if (s >= 97) return mode == G_CIRCLE ? "Циркуль завидует" : mode == G_LINE ? "Линейка завидует" : "Глаз-алмаз";
    if (s >= 92) return "Отлично!";
    if (s >= 85) return "Очень хорошо";
    if (s >= 70) return "Неплохо";
    if (s >= 50) return "Можно лучше";
    return "Ещё попытка";
}

class BoardGames : public Window {
public:
    BoardGames() : Window("Игры у доски", 1200, 760, WF_NORMAL) {
        setIcon("app-board");
        minW = 800; minH = 520;
        // Доска держит касания у себя. Пока открыты игры, отдаём их окну целиком,
        // а при закрытии возвращаем, если доска ещё жива.
        prevGrab_ = wm::touchGrab();
        if (prevGrab_) wm::setTouchGrab(nullptr);
        for (int i = 0; i < G_COUNT; ++i) best_[i] = cfgInt(BEST_KEY[i], 0);
        newRound();
        setTimer(50);
    }
    ~BoardGames() override {
        for (int i = 0; i < wm::count(); ++i)
            if (wm::at(i) == prevGrab_ && !prevGrab_->dead) { wm::setTouchGrab(prevGrab_); break; }
    }

    Color background() const override { return rgb(BOARD); }

    void paint(Painter& p) override {
        int W = clientW(), H = clientH();
        Rect area(0, BAR_H, W, H - BAR_H);
        p.fill(area, rgb(BOARD));
        for (int y = BAR_H + 60; y < H; y += 60) p.hline(0, y, W, rgba(0xFFFFFF, 8));
        paintBar(p, W);
        switch (mode_) {
            case G_MID: paintMid(p); break;
            default: paintStroke(p); break;
        }
        paintResult(p, area);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_DOWN && e.y < BAR_H) { barClick(e.x); return; }
        float x = (float)e.x, y = (float)e.y;
        if (mode_ == G_MID) {
            if (e.type == MOUSE_DOWN && !done_) {
                tapX_ = x; tapY_ = y;
                score_ = bg::midpoint(ax_, ay_, bx_, by_, x, y);
                finish(bg::V_OK);
            }
            return;
        }
        if (e.type == MOUSE_DOWN && (e.buttons & BTN_LEFT)) {
            n_ = 0; done_ = false; drawing_ = true;
            add(x, y);
            invalidate();
        } else if (e.type == MOUSE_MOVE && drawing_) {
            add(x, y);
            invalidate(Rect((int)x - 40, (int)y - 40, 80, 80));
        } else if (e.type == MOUSE_UP && drawing_) {
            drawing_ = false;
            judge();
        }
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == ' ' || e.key == keyboard::K_ENTER) { newRound(); return true; }
        if (e.key >= '1' && e.key <= '3') { mode_ = e.key - '1'; newRound(); return true; }
        return false;
    }

    void onTimer() override {
        // Пока ведут линию и стоят на месте - честно предупреждаем, что сейчас будет "остановились".
        if (drawing_ && n_ && wm::nowMs() - (u64)pts_[n_ - 1].t > (u64)bg::STOP_MS) invalidate();
    }

private:
    int mode_ = G_CIRCLE;
    bg::Pt pts_[MAX_PTS];
    int n_ = 0;
    bool drawing_ = false, done_ = false;
    int score_ = 0;
    bg::Result res_{};
    bg::Verdict verdict_ = bg::V_OK;
    int best_[G_COUNT] = {};
    bool record_ = false;
    float ax_ = 0, ay_ = 0, bx_ = 0, by_ = 0, tapX_ = 0, tapY_ = 0;
    Window* prevGrab_ = nullptr;
    Rect tabR_[G_COUNT], againR_;
    u32 seed_ = 0x1995u;

    u32 rnd() { seed_ = seed_ * 1103515245u + 12345u + (u32)wm::nowMs(); return (seed_ >> 8) & 0xFFFF; }

    void add(float x, float y) {
        if (n_ >= MAX_PTS) return;
        pts_[n_++] = bg::Pt{ x, y, (long long)wm::nowMs() };
    }

    void newRound() {
        n_ = 0; done_ = false; drawing_ = false; record_ = false; score_ = 0; verdict_ = bg::V_OK;
        if (mode_ == G_MID) {
            int W = clientW(), H = clientH();
            float len = (float)(W / 4 + (int)(rnd() % (u32)(W / 3)));
            float cx = W * 0.5f, cy = BAR_H + (H - BAR_H) * (0.35f + (float)(rnd() % 30) / 100.0f);
            // Отрезок иногда наклонный: по горизонтали на глаз слишком легко.
            float k = ((int)(rnd() % 61) - 30) / 100.0f;
            ax_ = cx - len / 2; bx_ = cx + len / 2; ay_ = cy - k * len / 2; by_ = cy + k * len / 2;
        }
        invalidate();
    }

    void judge() {
        if (mode_ == G_CIRCLE) res_ = bg::circle(pts_, n_);
        else res_ = bg::line(pts_, n_);
        score_ = res_.score;
        finish(res_.v);
    }

    void finish(bg::Verdict v) {
        verdict_ = v;
        done_ = true;
        if (v == bg::V_OK && score_ > best_[mode_]) {
            record_ = best_[mode_] > 0;
            best_[mode_] = score_;
            setCfgInt(BEST_KEY[mode_], score_);
        }
        audio::play(v == bg::V_OK && score_ >= 85 ? audio::SND_LOGIN : audio::SND_CLICK);
        invalidate();
    }

    void barClick(int x) {
        for (int i = 0; i < G_COUNT; ++i) if (x >= tabR_[i].x && x < tabR_[i].right()) { mode_ = i; newRound(); return; }
        if (x >= againR_.x && x < againR_.right()) newRound();
    }

    void paintBar(Painter& p, int W) {
        p.fill(Rect(0, 0, W, BAR_H), rgb(FRAME));
        p.fill(Rect(0, BAR_H - 4, W, 4), rgb(0x5C3D24));
        int x = 16;
        for (int i = 0; i < G_COUNT; ++i) {
            int w = textWidth(fonts().bold, MODE_NAME[i]) + 36;
            tabR_[i] = Rect(x, 12, w, 40);
            bool on = i == mode_;
            p.fillRound(tabR_[i], 20, on ? rgb(CHALK) : rgba(0xFFFFFF, 30));
            p.textIn(tabR_[i], MODE_NAME[i], fonts().bold, on ? rgb(BOARD) : rgb(CHALK), AL_CENTER | AL_VCENTER);
            x += w + 10;
        }
        againR_ = Rect(W - 170, 12, 154, 40);
        p.fillRound(againR_, 20, rgb(GOLD));
        p.textIn(againR_, "Ещё раз (пробел)", fonts().bold, rgb(BOARD), AL_CENTER | AL_VCENTER);
        char b[48]; int k = 0;
        for (const char* s = "Рекорд: "; *s; ++s) b[k++] = *s;
        k += numTo(b + k, best_[mode_]); b[k++] = '%'; b[k] = 0;
        p.textIn(Rect(x + 10, 0, againR_.x - x - 20, BAR_H), b, fonts().bold, rgb(CHALK), AL_RIGHT | AL_VCENTER);
    }

    static int numTo(char* o, int v) { char t[12]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (q) o[k++] = t[--q]; return k; }

    // Цвет участка по тому, насколько он ушёл от идеала: зелёный - точно, красный - мимо.
    Color devColor(float dev) {
        if (!done_ || verdict_ != bg::V_OK) return rgb(CHALK);
        float r = dev / (mode_ == G_CIRCLE ? res_.r * 0.08f : 18.0f);
        if (r > 1) r = 1;
        return mix(rgb(0x7CE38B), rgb(0xFF6B5B), (u32)(r * 255));
    }

    float deviation(const bg::Pt& q) {
        if (mode_ == G_CIRCLE) {
            float dx = q.x - res_.cx, dy = q.y - res_.cy;
            return bg::fabsf_(bg::sqrtf_(dx * dx + dy * dy) - res_.r);
        }
        float dx = pts_[n_ - 1].x - pts_[0].x, dy = pts_[n_ - 1].y - pts_[0].y, len = bg::sqrtf_(dx * dx + dy * dy);
        return len < 1 ? 0 : bg::fabsf_((q.x - pts_[0].x) * dy - (q.y - pts_[0].y) * dx) / len;
    }

    void paintStroke(Painter& p) {
        if (!n_ && !done_) {
            p.textIn(Rect(0, BAR_H, clientW(), clientH() - BAR_H), MODE_HINT[mode_], font(28, SEMIBOLD), rgba(CHALK, 150), AL_CENTER | AL_VCENTER);
            return;
        }
        // Идеал под мелом: пунктир золотом.
        if (done_ && verdict_ == bg::V_OK) {
            if (mode_ == G_CIRCLE) {
                for (int i = 0; i < 72; i += 2) {
                    float a0 = i * 6.2831853f / 72, a1 = (i + 1) * 6.2831853f / 72;
                    p.line(res_.cx + res_.r * cosf_(a0), res_.cy + res_.r * sinf_(a0), res_.cx + res_.r * cosf_(a1), res_.cy + res_.r * sinf_(a1), 3, rgba(GOLD, 200));
                }
                p.fillCircle(res_.cx, res_.cy, 5, rgb(GOLD));
            } else {
                p.line(pts_[0].x, pts_[0].y, pts_[n_ - 1].x, pts_[n_ - 1].y, 3, rgba(GOLD, 200));
            }
        }
        for (int i = 1; i < n_; ++i)
            p.line(pts_[i - 1].x, pts_[i - 1].y, pts_[i].x, pts_[i].y, 7, devColor(deviation(pts_[i])));
        if (drawing_ && n_ && wm::nowMs() - (u64)pts_[n_ - 1].t > (u64)bg::STOP_MS)
            p.textIn(Rect(0, BAR_H + 20, clientW(), 40), "Не останавливайтесь!", font(26, BOLD), rgb(0xFF6B5B), AL_CENTER | AL_VCENTER);
    }

    void paintMid(Painter& p) {
        p.line(ax_, ay_, bx_, by_, 6, rgb(CHALK));
        p.fillCircle(ax_, ay_, 9, rgb(CHALK));
        p.fillCircle(bx_, by_, 9, rgb(CHALK));
        if (!done_) {
            p.textIn(Rect(0, BAR_H + 30, clientW(), 40), MODE_HINT[mode_], font(24, SEMIBOLD), rgba(CHALK, 170), AL_CENTER | AL_VCENTER);
            return;
        }
        float mx = (ax_ + bx_) / 2, my = (ay_ + by_) / 2;
        p.fillCircle(mx, my, 10, rgb(GOLD));
        p.fillCircle(tapX_, tapY_, 10, rgb(0xFF6B5B));
        p.line(mx, my, tapX_, tapY_, 2, rgba(0xFFFFFF, 160));
    }

    void paintResult(Painter& p, Rect area) {
        if (!done_) return;
        Rect card(area.right() - 360, area.y + 24, 336, 190);
        p.fillRound(card, 18, rgba(0x000000, 110));
        if (verdict_ != bg::V_OK) {
            p.textWrap(card.inset(24), verdictText(verdict_), font(24, BOLD), rgb(CHALK), 30);
            return;
        }
        char big[8]; int k = numTo(big, score_); big[k++] = '%'; big[k] = 0;
        p.textIn(Rect(card.x, card.y + 14, card.w, 90), big, font(80, BOLD), score_ >= 85 ? rgb(0x7CE38B) : rgb(CHALK), AL_CENTER | AL_VCENTER);
        p.textIn(Rect(card.x, card.y + 108, card.w, 34), praise(score_, mode_), font(24, SEMIBOLD), rgb(CHALK), AL_CENTER | AL_VCENTER);
        if (record_) p.textIn(Rect(card.x, card.y + 146, card.w, 30), "Новый рекорд!", font(20, BOLD), rgb(GOLD), AL_CENTER | AL_VCENTER);
    }
};
}

Window* launchBoardGames(const char*) {
    BoardGames* g = new BoardGames();
    g->centerOn(nullptr);
    wm::add(g, true);
    wm::toggleMaximize(g);
    return g;
}
}

// ЫвакОС - рисование ленты Телеграма. Положения частей пузыря уже посчитаны в tg_layout.cpp.
#include "player.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/emoji.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
using namespace tg;
u64 tgvNextToken();
namespace {
constexpr int LOCAL_ID = TGV_LOCAL_ID, PAD = TGV_PAD, META_H = TGV_META_H, CHIP_H = TGV_CHIP_H, NAME_H = TGV_NAME_H, REPLY_H = TGV_REPLY_H, FILE_ROW = TGV_FILE_ROW;
constexpr int RADIUS = TGV_RADIUS, DOWN_BTN = TGV_DOWN_BTN, CHECK_X = TGV_CHECK_X, STICKER = TGV_STICKER, AVATAR = 36, MAX_IMG_REQ = 3, NEAR_TOP = 120;
void scopy(char* d, const char* s, int cap) { tgvCopy(d, s, cap); }

void sizeText(u64 b, char* out, int cap) {
    u64 v = b < (1u << 20) ? b >> 10 : b >> 20;
    char t[16];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    int k = 0;
    while (n && k < cap - 8) out[k++] = t[--n];
    scopy(out + k, b < (1u << 20) ? " КБ" : " МБ", cap - k);
}

void dayText(int t, char* out, int cap) {
    static const char* const MONTHS[] = { "января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября", "ноября", "декабря" };
    rtc::DateTime d = tgLocal(t);
    rtc::DateTime now = tgLocal(tgNow());
    tgvNum(d.day, out);
    int n = (int)strlen(out);
    out[n++] = ' ';
    scopy(out + n, MONTHS[(d.month - 1) % 12], cap - n);
    if (d.year != now.year) {
        n = (int)strlen(out);
        out[n++] = ' ';
        tgvNum(d.year, out + n);
    }
}
}

// У фото в ленте нужен настоящий размер, у видео есть только обложка. Обычная наклейка
// это сам webp, а анимированная (TGS, WebM) показывает свою миниатюру.
const FileRef& MessageView::pictureRef(const Msg& m) const {
    if (m.media == M_STICKER) return !strcmp(m.mime, "image/webp") ? m.file : m.thumb;
    return m.media == M_PHOTO && m.file.kind ? m.file : m.thumb;
}

void MessageView::requestImage(Bubble& b) {
    if (b.imgState || imgBusy_ >= MAX_IMG_REQ) return;
    const FileRef& f = pictureRef(*b.m);
    if (!f.kind) { b.imgState = 3; return; }
    b.imgState = 1;
    b.imgToken = tgvNextToken();
    u8* data = nullptr;
    u32 size = 0;
    if (tgCacheRead(f, data, size)) {
        if (!tgDecode(b.imgToken, data, size, imax(b.imgW, 1), imax(b.imgH, 1))) { b.imgToken = 0; b.imgState = 3; }
        return;
    }
    ++imgBusy_;
    download(b.imgToken, f);
}

// Настройка "Загружать картинки": 0 всегда, 1 только в личных, 2 вручную.
bool MessageView::pictureWanted() const {
    int mode = cfgInt("tg.autoPhoto", 0);
    return mode == 0 || (mode == 1 && g_tg.open.kind == P_USER);
}

void MessageView::paintMedia(Painter& p, Bubble& b, Rect box) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Msg& m = *b.m;
    float radius = b.albumN || b.hidden ? 4 : RADIUS;
    if (b.imgState == 2) {
        p.blitScaledRound(b.img, box, radius);
    } else {
        p.fillRound(box, radius, mix(t.window, t.text, 28));
        bool wanted = pictureWanted();
        if (b.imgState == 0 && wanted) requestImage(b);
        p.textIn(box, !wanted && b.imgState == 0 ? "Нажмите, чтобы открыть" : b.imgState == 3 ? "Нет превью" : "Загружается", F.small, t.textDim, AL_CENTER | AL_VCENTER);
    }
    if (m.media == M_VIDEO) {
        p.fillCircle(box.x + box.w / 2.0f, box.y + box.h / 2.0f, 24, withAlpha(rgb(0x000000), 150));
        float cx = box.x + box.w / 2.0f, cy = box.y + box.h / 2.0f;
        if (b.fileState == 1) {
            tgSpinner(p, cx, cy, 16, b.totalKb ? (float)b.doneKb / (float)b.totalKb : 0, rgb(0xFFFFFF), rgb(0xFFFFFF));
            char line[48];
            tgSizePair(b.doneKb, b.totalKb, line, sizeof(line));
            Rect pill(box.x + 8, box.y + 8, 140, 22);
            p.fillRound(pill, 11, withAlpha(rgb(0x000000), 150));
            p.textIn(pill, line, F.small, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
        } else {
            p.iconCentered("play", 24, box, rgb(0xFFFFFF));
        }
    }
}

void MessageView::paintAlbum(Painter& p, Bubble& head, Rect box) {
    int first = (int)(&head - items_);
    for (int k = 0; k < head.albumN; ++k) {
        Bubble& c = items_[first + k];
        paintMedia(p, c, Rect(box.x + c.cellX, box.y + head.imgY + c.cellY, c.imgW, c.imgH));
    }
}

void MessageView::paintMeta(Painter& p, const Msg& m, int right, int y, Color c) {
    const Fonts& F = fonts();
    const Theme& t = theme();
    int x = right;
    if (m.out && !ctx_.channel) {
        x -= 16;
        bool local = m.id >= LOCAL_ID;
        bool read = ctx_.self || m.id <= ctx_.readOutbox;
        p.icon(local ? "clock" : read ? "check-check" : "check", 16, x, y + 1, read && !local ? mix(c, t.accent, 150) : c);
        x -= 4;
    }
    char tm[8];
    tgTime(m.date, tm);
    int tw = textWidth(F.caption, tm);
    x -= tw;
    p.textIn(Rect(x, y, tw, META_H), tm, F.caption, c, AL_LEFT | AL_VCENTER);
    if (m.editDate) {
        tw = textWidth(F.caption, "ред. ");
        x -= tw;
        p.textIn(Rect(x, y, tw, META_H), "ред. ", F.caption, c, AL_LEFT | AL_VCENTER);
    }
    if (m.views) {
        char v[12];
        tgvShortNum(m.views, v);
        tw = textWidth(F.caption, v);
        x -= tw + 6;
        p.textIn(Rect(x, y, tw, META_H), v, F.caption, c, AL_LEFT | AL_VCENTER);
        x -= 16;
        p.icon("eye", 14, x, y + 2, c);
    }
}

void MessageView::paintReply(Painter& p, const Msg& m, Rect r, Color bg) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    ReplyInfo info;
    bool have = replyOf(m.replyTo, info);
    Color accent = have ? tgPeerColor(info.fromId) : t.accent;
    p.fillRound(r, 6, mix(bg, accent, 36));
    p.fillRound(Rect(r.x, r.y, 3, r.h), 1.5f, accent);
    p.textIn(Rect(r.x + 10, r.y + 2, r.w - 16, 18), have ? info.name : "Ответ", F.small, accent, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(r.x + 10, r.y + 20, r.w - 16, 18), have ? info.text : "Сообщение", F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void MessageView::paintFile(Painter& p, Bubble& b, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Msg& m = *b.m;
    Rect ic(r.x, r.y + 6, 44, 44);
    p.fillCircle(ic.x + 22.0f, ic.y + 22.0f, 22, t.accent);
    bool live = isAudio(m) && playing(b);
    if (b.fileState == 1) tgSpinner(p, ic.x + 22.0f, ic.y + 22.0f, 15, b.totalKb ? (float)b.doneKb / (float)b.totalKb : 0, rgb(0xFFFFFF), rgb(0xFFFFFF));
    else
    p.iconCentered(b.fileState == 1 ? "download" : m.media == M_FILE ? "file" : live && !player::paused() ? "pause" : "play", 20, ic, t.onAccent);
    const char* name = m.media == M_VOICE ? "Голосовое сообщение" : m.title[0] ? m.title : m.fileName[0] ? m.fileName : "Файл";
    p.textIn(Rect(r.x + 54, r.y + 6, r.w - 54, 22), name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (live) {
        // Полоса проигрывания прямо в пузыре: по ней же можно перемотать.
        Rect bar(r.x + 54, r.y + 36, r.w - 54 - 96, 4);
        u64 dur = player::durMs(), pos = player::posMs();
        audioBarX_ = bar.x; audioBarW_ = bar.w;
        p.fillRound(bar, 2, withAlpha(t.text, 50));
        if (dur) p.fillRound(Rect(bar.x, bar.y, (int)((u64)bar.w * (pos < dur ? pos : dur) / dur), 4), 2, t.accent);
        char now[16], all[16], text[36];
        tgvClock((int)(pos / 1000), now);
        tgvClock((int)(dur / 1000), all);
        scopy(text, now, sizeof(text));
        scopy(text + strlen(text), " / ", 8);
        scopy(text + strlen(text), all, 16);
        p.textIn(Rect(bar.right() + 10, r.y + 28, 86, 20), text, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        return;
    }
    char line[64];
    if (b.fileState == 1 && b.totalKb) tgSizePair(b.doneKb, b.totalKb, line, sizeof(line));
    else if (b.fileState == 3) scopy(line, "Не скачалось, нажмите ещё раз", sizeof(line));
    else if (m.performer[0]) scopy(line, m.performer, sizeof(line));
    else sizeText(m.file.size, line, sizeof(line));
    p.textIn(Rect(r.x + 54, r.y + 28, r.w - 54, 20), line, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void MessageView::paintBody(Painter& p, Bubble& b, Rect box, Color bg) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Msg& m = *b.m;
    const Msg& tm = textOf(b);
    int cx = box.x + PAD, cw = box.w - PAD * 2;
    Color accent = tgPeerColor(m.from.id);
    if (b.nameY >= 0) p.textIn(Rect(cx, box.y + b.nameY, cw, NAME_H), m.fromName, F.bodySemi, accent, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (b.fwdY >= 0) {
        p.textIn(Rect(cx, box.y + b.fwdY, cw, NAME_H), "Переслано от", F.small, t.accent, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(cx, box.y + b.fwdY + NAME_H, cw, NAME_H), m.fwdName, F.bodyMed, t.accent, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    if (b.replyY >= 0) paintReply(p, m, Rect(cx, box.y + b.replyY, cw, REPLY_H), bg);
    if (b.imgY >= 0 && b.albumN) paintAlbum(p, b, box);
    else if (b.imgY >= 0) paintMedia(p, b, Rect(box.x, box.y + b.imgY, box.w, b.imgH));
    if (b.fileY >= 0 && tgvFileMedia(m.media)) paintFile(p, b, Rect(cx, box.y + b.fileY, cw, FILE_ROW));
    else if (b.fileY >= 0) p.textIn(Rect(cx, box.y + b.fileY, cw, 22), "Это вложение здесь пока не показывается", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (b.textY >= 0) tgTextPaint(p, tm, Rect(cx, box.y + b.textY, cw, 4096), b.spoilerOpen, bg);
    if (tm.nreactions) {
        Chip c[MAX_REACTIONS];
        chips(tm, cw, c);
        for (int i = 0; i < tm.nreactions; ++i) {
            const ReactionCount& rc = tm.reactions[i];
            Rect r = c[i].r.offset(cx, box.y + b.chipsY);
            p.fillRound(r, CHIP_H / 2, mix(bg, rc.mine ? t.accent : t.text, rc.mine ? 90 : 30));
            p.textIn(Rect(r.x + 8, r.y, 20, r.h), rc.emoji, F.small, t.text, AL_LEFT | AL_VCENTER);
            char num[12];
            tgvNum(rc.count, num);
            p.textIn(Rect(r.x + 28, r.y, r.w - 32, r.h), num, rc.mine ? F.bodySemi : F.small, t.text, AL_LEFT | AL_VCENTER);
        }
    }
    if (b.metaOnImage) {
        // Время поверх картинки читается только на своей подложке.
        int w = metaWidth(tm) + 12, y = box.y + b.metaY;
        p.fillRound(Rect(box.right() - w - 6, y - 1, w, META_H + 2), 9, withAlpha(rgb(0x000000), 130));
        paintMeta(p, tm, box.right() - 12, y, rgb(0xFFFFFF));
    } else {
        paintMeta(p, tm, box.right() - PAD, box.y + b.metaY, mix(bg, t.text, 150));
    }
}

void MessageView::paintSticker(Painter& p, Bubble& b, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Rect box(r.x + bubbleX(), r.y, b.imgW, b.imgH);
    if (b.imgState == 0) requestImage(b);
    if (b.imgState == 2) {
        p.blitScaledRound(b.img, box, 0);
    } else {
        // Пока картинка едет или если её нет, показываю эмодзи, который сообщает сервер.
        const char* alt = b.m->title[0] ? b.m->title : "🖼";
        int glyph = 0, side = imin(box.w, box.h) * 4 / 5;
        Rect c(box.x + (box.w - side) / 2, box.y + (box.h - side) / 2, side, side);
        if (emojiMatch(alt, (int)strlen(alt), glyph) && glyph >= 0) emojiDraw(p, glyph, c);
        else p.textIn(box, alt, F.title, t.text, AL_CENTER | AL_VCENTER);
    }
    int w = metaWidth(*b.m) + 14, y = box.bottom() + 2;
    p.fillRound(Rect(box.x, y - 1, w, META_H + 2), 9, mix(t.window, t.text, 24));
    paintMeta(p, *b.m, box.x + w - 7, y, t.textDim);
}

void MessageView::paintBubble(Painter& p, Bubble& b, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Msg& m = *b.m;
    if (b.newDay) {
        char day[32];
        dayText(m.date, day, sizeof(day));
        int w = textWidth(F.small, day) + 24;
        Rect pill(r.x + (r.w - w) / 2, r.y + 6, w, 26);
        p.fillRound(pill, 13, mix(t.window, t.text, 28));
        p.textIn(pill, day, F.small, t.text, AL_CENTER | AL_VCENTER);
    }
    int top = r.y + b.topH, body = b.h - b.topH;
    if (m.service) {
        Rect pill(r.x + (r.w - b.bw) / 2, top, b.bw, 26);
        p.fillRound(pill, 13, mix(t.window, t.text, 28));
        p.textIn(pill, m.text ? m.text : "", F.small, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        return;
    }
    if (b.picked || m.id == flashId_) p.fill(Rect(r.x, top - 1, r.w, body + 2), withAlpha(t.accent, 50));
    if (selected_) {
        Rect c(r.right() - CHECK_X, top + 4, 24, 24);
        p.fillCircle(c.x + 12.0f, c.y + 12.0f, 12, b.picked ? t.accent : mix(t.window, t.text, 40));
        if (b.picked) p.iconCentered("check", 16, c, t.onAccent);
    }
    Rect shifted(r.x, top, r.w, body);
    if (showAvatars() && b.last) {
        Rect a(r.x + 14, top + body - AVATAR, AVATAR, AVATAR);
        if (m.out) tgAvatar(p, g_tg.profile.self, g_tg.profile.photo, g_tg.profile.name, a);
        else tgAvatar(p, m.from, m.fromPhoto, m.fromName, a);
    }
    if (m.media == M_STICKER) {
        paintSticker(p, b, Rect(r.x + 0, top, r.w, body));
        return;
    }
    Rect box(r.x + bubbleX(), shifted.y, b.bw, b.bh);
    Color bg = m.out ? mix(t.card, t.accent, 100) : t.card;
    if (t.shadowWin) p.fillRound(box.offset(3, 3), RADIUS, t.hardShadow);
    p.fillRound(box, RADIUS, bg);
    if (t.borderPx) p.strokeRound(box, RADIUS, 2, t.ink);
    paintBody(p, b, box, bg);
}

void MessageView::paint(Painter& p, Rect r, const ViewContext& ctx) {
    const Theme& t = theme();
    if (!(ctx == ctx_)) remeasure_ = true;
    ctx_ = ctx;
    if (remeasure_ || width_ != r.w) remeasure(r.w);
    viewH_ = r.h;
    int maxS = imax(0, total_ - r.h);
    if (stick_) scroll_ = maxS;
    scroll_ = iclamp(scroll_, 0, maxS);
    nearTop_ = scroll_ < NEAR_TOP;
    Painter::State st = p.save();
    p.clipRect(r);
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        int y = r.y + b.y - scroll_;
        if (b.hidden || y + b.h < r.y || y > r.bottom()) continue;
        paintBubble(p, b, Rect(r.x, y, r.w, b.h));
    }
    if (maxS - scroll_ > r.h / 2) {
        float cx = r.right() - 20.0f - DOWN_BTN / 2, cy = r.bottom() - 16.0f - DOWN_BTN / 2;
        p.fillCircle(cx, cy, DOWN_BTN / 2.0f, t.card);
        p.iconCentered("chevron-down", 24, Rect(r.right() - 20 - DOWN_BTN, r.bottom() - 16 - DOWN_BTN, DOWN_BTN, DOWN_BTN), t.textDim);
    }
    p.restore(st);
}
}

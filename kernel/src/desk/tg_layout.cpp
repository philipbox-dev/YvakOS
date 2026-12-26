// ЫвакОС - замер пузырей. Высоты считаются один раз и пересчитываются только при новых
// сообщениях или смене ширины: история бывает длинной, а перенос текста небыстрый.
// Положения всех частей запоминаются здесь, чтобы отрисовка и нажатия мерили одно и то же.
#include "tg_view_util.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int PAD = TGV_PAD, META_H = TGV_META_H, CHIP_H = TGV_CHIP_H, NAME_H = TGV_NAME_H, REPLY_H = TGV_REPLY_H, FILE_ROW = TGV_FILE_ROW, STICKER = TGV_STICKER;
constexpr int MAX_IMG_W = 440, MAX_IMG_H = 420, MIN_IMG = 160, GAP = 9, SERIES_GAP = 3, DAY_H = 40;
constexpr int MAX_ALBUM = 10, ALBUM_GAP = 2, ALBUM_MIN_ROW = 80, ALBUM_MAX_ROW = 260;
constexpr int MIN_BUBBLE = 90, MAX_BUBBLE = 560, MARGIN_R = 60, SERIES_SECONDS = 300, CHIP_GAP = 4;

void imgSize(const Msg& m, int maxW, int& w, int& h) {
    w = m.w > 0 ? m.w : 320;
    h = m.h > 0 ? m.h : 240;
    int boundW = imin(MAX_IMG_W, maxW);
    // Сначала тянем маленькое до разумной ширины, потом жмём большое в рамку.
    if (w < MIN_IMG) { h = h * MIN_IMG / w; w = MIN_IMG; }
    if (w > boundW) { h = h * boundW / w; w = boundW; }
    if (h > MAX_IMG_H) { w = w * MAX_IMG_H / h; h = MAX_IMG_H; }
    w = imax(w, MIN_IMG);
    h = imax(h, 60);
}

bool sameSender(const Msg& a, const Msg& b) {
    if (a.service || b.service || a.out != b.out) return false;
    if (a.media == M_STICKER || b.media == M_STICKER) return false;
    return (a.out || a.from == b.from) && b.date - a.date < SERIES_SECONDS;
}
}

// Части альбома приходят отдельными сообщениями с общим grouped_id. Рисует их первая,
// остальные прячутся, но остаются в ленте: на них по-прежнему отвечают и их удаляют.
void MessageView::groupAlbums() {
    for (int i = 0; i < n_; ++i) {
        items_[i].hidden = false;
        items_[i].albumN = 0;
        items_[i].textIdx = i;
    }
    for (int i = 0; i < n_;) {
        const Msg& m = *items_[i].m;
        int k = 1;
        if (m.groupId && tgvImageMedia(m.media))
            while (i + k < n_ && k < MAX_ALBUM && items_[i + k].m->groupId == m.groupId && tgvImageMedia(items_[i + k].m->media)) ++k;
        if (k > 1) {
            items_[i].albumN = k;
            bool found = m.text && m.text[0];
            for (int j = 1; j < k; ++j) {
                Bubble& c = items_[i + j];
                c.hidden = true;
                c.albumHead = i;
                if (!found && c.m->text && c.m->text[0]) { items_[i].textIdx = i + j; found = true; }
            }
        }
        i += k;
    }
}

void MessageView::markSeries() {
    const Msg* prev = nullptr;
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.hidden) { b.first = b.last = b.newDay = false; continue; }
        int k = i + 1;
        while (k < n_ && items_[k].hidden) ++k;
        const Msg* next = k < n_ ? items_[k].m : nullptr;
        b.newDay = !prev || tgDayOf(prev->date) != tgDayOf(b.m->date);
        b.first = b.newDay || !sameSender(*prev, *b.m);
        b.last = !next || tgDayOf(next->date) != tgDayOf(b.m->date) || !sameSender(*b.m, *next);
        prev = b.m;
    }
}

// Ряды по две-три картинки: каждый ряд заполняет ширину, а высота выходит из пропорций.
void MessageView::layoutAlbum(int head, int width) {
    Bubble& h = items_[head];
    int n = h.albumN, rows[4], nrows = 0;
    if (n == 2) rows[nrows++] = 2;
    else if (n == 3) { rows[nrows++] = 1; rows[nrows++] = 2; }
    else if (n == 4) { rows[nrows++] = 2; rows[nrows++] = 2; }
    else {
        int left = n;
        if (left % 3 == 1) { rows[nrows++] = 2; rows[nrows++] = 2; left -= 4; }
        else if (left % 3 == 2) { rows[nrows++] = 2; left -= 2; }
        while (left) { rows[nrows++] = 3; left -= 3; }
    }
    int at = head, y = 0;
    for (int r = 0; r < nrows; ++r) {
        int sum = 0;     // сумма пропорций, в тысячных
        for (int k = 0; k < rows[r]; ++k) {
            const Msg& m = *items_[at + k].m;
            sum += imax(1, m.w) * 1000 / imax(1, m.h > 0 ? m.h : imax(1, m.w));
        }
        int free = width - ALBUM_GAP * (rows[r] - 1);
        int rowH = iclamp(free * 1000 / imax(1, sum), ALBUM_MIN_ROW, ALBUM_MAX_ROW);
        int x = 0;
        for (int k = 0; k < rows[r]; ++k) {
            Bubble& c = items_[at + k];
            int ratio = imax(1, c.m->w) * 1000 / imax(1, c.m->h > 0 ? c.m->h : imax(1, c.m->w));
            int w = k + 1 == rows[r] ? width - x : free * ratio / imax(1, sum);
            c.cellX = x;
            c.cellY = y;
            c.imgW = imax(1, w);
            c.imgH = rowH;
            x += w + ALBUM_GAP;
        }
        y += rowH + ALBUM_GAP;
        at += rows[r];
    }
    h.albumH = y - ALBUM_GAP;
}

// Раскладка фишек реакций. Одна на замер, отрисовку и нажатия.
int MessageView::chips(const Msg& m, int maxW, Chip* out) const {
    const Fonts& F = fonts();
    int x = 0, y = 0;
    for (int i = 0; i < m.nreactions; ++i) {
        char num[12];
        tgvNum(m.reactions[i].count, num);
        int w = 34 + textWidth(F.small, num);
        if (x && x + w > maxW) { x = 0; y += CHIP_H + CHIP_GAP; }
        if (out) { out[i].r = Rect(x, y, w, CHIP_H); out[i].index = i; }
        x += w + CHIP_GAP;
    }
    return m.nreactions ? y + CHIP_H : 0;
}

int MessageView::metaWidth(const Msg& m) const {
    const Fonts& F = fonts();
    int w = textWidth(F.caption, "00:00");
    if (m.editDate) w += textWidth(F.caption, "ред. ");
    if (m.views) {
        char v[12];
        tgvShortNum(m.views, v);
        w += textWidth(F.caption, v) + 22;
    }
    if (m.out && !ctx_.channel) w += 20;
    return w;
}

int MessageView::measure(Bubble& b, int width) {
    const Fonts& F = fonts();
    Msg& m = *b.m;
    b.topH = b.newDay ? DAY_H : 0;
    if (m.service) {
        b.bw = imin(width - 40, textWidth(F.small, m.text ? m.text : "") + 24);
        b.bh = 28;
        return b.topH + b.bh;
    }
    if (m.media == M_STICKER) {
        int w = m.w > 0 ? m.w : STICKER, h = m.h > 0 ? m.h : STICKER;
        int side = imax(w, h);
        b.imgW = imax(1, w * STICKER / side);
        b.imgH = imax(1, h * STICKER / side);
        b.bw = b.imgW;
        b.bh = b.imgH + META_H + 4;
        return b.topH + b.bh;
    }
    // Подпись и реакции альбома лежат на одной из его частей, не обязательно на первой.
    const Msg& tm = textOf(b);
    int maxW = imax(MIN_BUBBLE, imin(MAX_BUBBLE, width - bubbleX() - MARGIN_R));
    int w = MIN_BUBBLE, y = 0;
    bool showName = b.first && ctx_.group && !m.out && m.fromName[0];
    bool head = showName || m.fwdName[0] || m.replyTo;
    if (head) y = 6;
    b.nameY = b.fwdY = b.replyY = b.imgY = b.fileY = b.textY = -1;
    b.textH = b.chipsY = 0;
    b.metaOnImage = false;
    if (showName) {
        b.nameY = y;
        y += NAME_H;
        w = imax(w, textWidth(F.bodySemi, m.fromName) + PAD * 2);
    }
    if (m.fwdName[0]) {
        b.fwdY = y;
        y += NAME_H * 2;
        w = imax(w, textWidth(F.small, m.fwdName) + PAD * 2);
    }
    if (m.replyTo) {
        b.replyY = y;
        y += REPLY_H + 4;
        w = imax(w, imin(maxW, 220));
    }
    bool img = tgvImageMedia(m.media);
    bool text = tm.text && tm.text[0];
    int blockW = 0, blockH = 0;
    if (b.albumN) {
        blockW = imin(MAX_IMG_W, maxW);
        layoutAlbum((int)(&b - items_), blockW);
        blockH = b.albumH;
    } else if (img) {
        imgSize(m, maxW, b.imgW, b.imgH);
        blockW = b.imgW;
        blockH = b.imgH;
    }
    if (img) {
        b.imgY = y;
        y += blockH;
        w = imax(w, blockW);
        b.metaOnImage = !text;
    }
    if (tgvFileMedia(m.media)) {
        y += 4;
        b.fileY = y;
        y += FILE_ROW;
        w = imax(w, imin(maxW, 320));
    } else if (m.media == M_OTHER && !text) {   // превью ссылки: текст с адресом уже есть
        y += 6;
        b.fileY = y;
        y += 24;
        w = imax(w, imin(maxW, 280));
    }
    int meta = metaWidth(tm);
    bool metaFits = false;
    if (text) {
        if (!y) y = 7; else y += 4;
        int tw = img ? blockW : imin(imax(w, tgTextMeasure(tm, 1 << 20).longest + PAD * 2 + 2), maxW);
        int cw = tw - PAD * 2;
        TextBox box = tgTextMeasure(tm, cw);
        b.textY = y;
        b.textH = box.h;
        if (box.last + meta + 12 <= cw) {
            metaFits = true;
        } else if (!img && box.last + meta + 12 + PAD * 2 <= maxW && b.textH == tgTextMeasure(tm, cw + meta + 12).h) {
            // Однострочник раздвигаем под время, а не отправляем время на новую строку.
            tw = imin(maxW, box.last + meta + 12 + PAD * 2);
            cw = tw - PAD * 2;
            box = tgTextMeasure(tm, cw);
            b.textH = box.h;
            metaFits = box.last + meta + 12 <= cw;
        }
        w = imax(w, tw);
        y += b.textH;
    }
    b.bw = imin(img ? imax(w, blockW) : imax(w, meta + PAD * 2), maxW);
    if (tm.nreactions) {
        y += 6;
        b.chipsY = y;
        y += chips(tm, b.bw - PAD * 2, nullptr);
    }
    if (metaFits && !tm.nreactions) {
        b.metaY = b.textY + b.textH - META_H;
    } else if (b.metaOnImage && !tm.nreactions) {
        b.metaY = b.imgY + blockH - META_H - 6;
    } else if (!b.metaOnImage) {
        y += 2;
        b.metaY = y;
        y += META_H;
    } else {
        b.metaY = b.imgY + blockH - META_H - 6;
    }
    if (!(b.metaOnImage && !tm.nreactions && y == b.imgY + blockH)) y += 5;
    b.bh = y;
    return b.topH + y;
}

void MessageView::remeasure(int width) {
    int oldTotal = total_, y = GAP;
    groupAlbums();
    markSeries();
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.hidden) {
            // Переход к части альбома ведёт туда же, куда и к первой.
            b.h = 0;
            b.y = items_[b.albumHead].y;
            continue;
        }
        b.h = measure(b, width);
        b.y = y;
        int k = i + 1;
        while (k < n_ && items_[k].hidden) ++k;
        y += b.h + (k < n_ && !items_[k].first ? SERIES_GAP : GAP);
    }
    total_ = y;
    if (!stick_ && addedAbove_) scroll_ += total_ - oldTotal;
    addedAbove_ = 0;
    width_ = width;
    remeasure_ = false;
}
}

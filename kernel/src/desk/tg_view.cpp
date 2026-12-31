// ЫвакОС - лента сообщений Телеграма: что в ней лежит и как на неё нажимают. Замер живёт
// в tg_layout.cpp, рисование в tg_paint.cpp.
#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "../media/player.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../fs/ramfs.hpp"
#include "../ui/image.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int LOCAL_ID = TGV_LOCAL_ID, PAD = TGV_PAD, CHIP_H = TGV_CHIP_H, REPLY_H = TGV_REPLY_H, DOWN_BTN = TGV_DOWN_BTN, NEAR_TOP = 120;
u64 g_token = 1;
void scopy(char* d, const char* s, int cap) { tgvCopy(d, s, cap); }
}

u64 tgvNextToken() { return g_token++; }

void MessageView::freeBubble(Bubble& b) {
    if (b.m) {
        if (b.m->text) freeBytes(b.m->text);
        freeBytes(b.m);
    }
    b.img.release();
    b.m = nullptr;
}

void MessageView::reset(PeerKey chat) {
    for (int i = 0; i < n_; ++i) freeBubble(items_[i]);
    n_ = 0;
    chat_ = chat;
    scroll_ = total_ = 0;
    stick_ = true;
    nearTop_ = false;
    imgBusy_ = selected_ = flashId_ = 0;
    remeasure_ = true;
    dirty_ = true;
    replyNext_ = 0;
    unsaved_ = overlap_ = false;
    for (ReplyInfo& r : replies_) r.id = 0;
}

void MessageView::removeAt(int i) {
    freeBubble(items_[i]);
    memmove((void*)(items_ + i), (void*)(items_ + i + 1), sizeof(Bubble) * (u64)(n_ - i - 1));
    --n_;
    remeasure_ = dirty_ = true;
}

void MessageView::addStored(Msg* m) {
    int id = m->id;
    add(m, MK_HISTORY);
    for (int i = n_ - 1; i >= 0; --i) {
        if (items_[i].m->id != id) continue;
        items_[i].stale = true;
        break;
    }
}

int MessageView::finishRefresh(int pageOldest, int pageCount) {
    bool gap = !overlap_ || !pageCount;
    for (int i = n_ - 1; i >= 0; --i)
        if (items_[i].stale && (gap || items_[i].m->id >= pageOldest)) removeAt(i);
    for (int i = 0; i < n_; ++i) items_[i].stale = false;
    overlap_ = false;
    unsaved_ = true;
    return n_ ? items_[0].m->id : 0;
}

int MessageView::snapshot(Msg** out, int cap) const {
    int k = 0;
    for (int i = 0; i < n_ && k < cap; ++i) out[k++] = items_[i].m;
    return k;
}

void MessageView::insertAt(int at, Msg* m) {
    if (!items_) {
        items_ = (Bubble*)allocBytes(sizeof(Bubble) * TG_MAX_BUBBLES);
        if (!items_) { if (m->text) freeBytes(m->text); freeBytes(m); return; }
    }
    if (n_ >= TG_MAX_BUBBLES) {
        // Лента не должна расти без предела. Если листаем вверх и места нет, новое
        // старое сообщение просто не влезает: выбрасывать нижние нельзя, они на экране.
        if (at == 0) { if (m->text) freeBytes(m->text); freeBytes(m); return; }
        freeBubble(items_[0]);
        memmove((void*)items_, (void*)(items_ + 1), sizeof(Bubble) * (u64)(n_ - 1));
        --n_;
        --at;
    }
    memmove((void*)(items_ + at + 1), (void*)(items_ + at), sizeof(Bubble) * (u64)(n_ - at));
    memset((void*)&items_[at], 0, sizeof(Bubble));
    items_[at].m = m;
    ++n_;
    if (at < n_ - 1) ++addedAbove_;
}

void MessageView::cacheReply(const Msg& m) {
    ReplyInfo* r = nullptr;
    for (ReplyInfo& c : replies_) if (c.id == m.id) r = &c;
    if (!r) {
        r = &replies_[replyNext_];
        replyNext_ = (replyNext_ + 1) % TG_REPLY_CACHE;
    }
    r->id = m.id;
    r->fromId = m.from.id;
    scopy(r->name, m.out ? "Вы" : m.fromName, NAME_LEN);
    msgPreview(m, r->text, PREVIEW_LEN);
}

bool MessageView::cached(int id) const {
    for (const ReplyInfo& c : replies_) if (c.id == id) return true;
    return false;
}

bool MessageView::replyOf(int id, ReplyInfo& out) const {
    if (const Msg* m = find(id)) {
        out.id = id;
        out.fromId = m->from.id;
        const DialogInfo* d = tgInfo(chat_);
        scopy(out.name, m->out ? "Вы" : m->fromName[0] ? m->fromName : d ? d->name : "", NAME_LEN);
        msgPreview(*m, out.text, PREVIEW_LEN);
        return true;
    }
    for (const ReplyInfo& c : replies_) if (c.id == id && c.text[0]) { out = c; return true; }
    return false;
}

MessageView::Bubble* MessageView::bubbleById(int id) const {
    int lo = 0, hi = n_ - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, cur = items_[mid].m->id;
        if (cur == id) return &items_[mid];
        if (cur < id) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}

const Msg* MessageView::find(int id) const {
    Bubble* b = bubbleById(id);
    return b ? b->m : nullptr;
}

int MessageView::lastId() const {
    for (int i = n_ - 1; i >= 0; --i) if (items_[i].m->id < LOCAL_ID) return items_[i].m->id;
    return 0;
}

// Цели ответов из старых страниц в ленте нет. Просим их пачкой один раз, заглушка
// в кэше не даёт спросить то же самое при следующей отрисовке.
void MessageView::requestReplies() {
    constexpr int BATCH = 50;
    int ask[BATCH], k = 0;
    for (int i = 0; i < n_ && k < BATCH; ++i) {
        int id = items_[i].m->replyTo;
        if (!id || find(id) || cached(id)) continue;
        ReplyInfo& r = replies_[replyNext_];
        replyNext_ = (replyNext_ + 1) % TG_REPLY_CACHE;
        r.id = id;
        r.fromId = 0;
        r.name[0] = r.text[0] = 0;
        ask[k++] = id;
    }
    if (k) fetchMessages(chat_, ask, k);
}

void MessageView::add(Msg* m, int kind) {
    if (kind == MK_REPLY_TARGET) {
        cacheReply(*m);
        if (m->text) freeBytes(m->text);
        freeBytes(m);
        dirty_ = true;
        return;
    }
    // Своё только что отправленное уже стоит в ленте: сервер прислал настоящую запись.
    if (m->out && kind == MK_NEW) {
        for (int i = n_ - 1; i >= 0; --i) {
            Msg* o = items_[i].m;
            if (o->id < LOCAL_ID) break;
            if (!o->text || !m->text || strcmp(o->text, m->text)) continue;
            freeBubble(items_[i]);
            memmove((void*)(items_ + i), (void*)(items_ + i + 1), sizeof(Bubble) * (u64)(n_ - i - 1));
            --n_;
            break;
        }
    }
    // По этим двум полям клиент сам обновит протухшую ссылку на файл.
    FileRef* refs[] = { &m->file, &m->thumb };
    for (FileRef* f : refs) {
        if (f->kind != F_PHOTO && f->kind != F_DOC) continue;
        f->peer = chat_;
        f->msg = m->id;
    }
    unsaved_ = true;
    int at = n_;
    while (at > 0 && items_[at - 1].m->id > m->id) --at;
    if (at > 0 && items_[at - 1].m->id == m->id) {
        Msg* old = items_[at - 1].m;
        if (old->text) freeBytes(old->text);
        freeBytes(old);
        items_[at - 1].m = m;
        if (items_[at - 1].stale) { items_[at - 1].stale = false; overlap_ = true; }
    } else if (kind == MK_EDIT) {
        // Правят сообщение, которого в ленте нет: на страницу вперёд его ставить нельзя.
        if (m->text) freeBytes(m->text);
        freeBytes(m);
        return;
    } else {
        bool reply = m->replyTo != 0;
        insertAt(at, m);
        if (reply && kind == MK_NEW) requestReplies();
    }
    remeasure_ = true;
    dirty_ = true;
}

void MessageView::addLocal(const char* text, int replyTo) {
    Msg* m = (Msg*)allocBytes(sizeof(Msg));
    if (!m) return;
    *m = Msg{};
    m->chat = chat_;
    m->id = LOCAL_ID + localSeq_++;
    m->date = tgNow();
    m->out = true;
    m->replyTo = replyTo;
    // Сервер вернёт текст уже без разметки: сверять заглушку надо с таким же.
    m->text = (char*)allocBytes(strlen(text) + 2);
    if (m->text) m->nspans = (u8)parseMarkdown(text, m->text, m->spans, MAX_SPANS);
    stick_ = true;
    add(m, MK_HISTORY);
}

void MessageView::confirmSent(PeerKey chat, int id, int date) {
    if (!(chat == chat_) || !id) return;
    for (int i = 0; i < n_; ++i) {
        Msg* m = items_[i].m;
        if (m->id < LOCAL_ID) continue;
        // Запись могла приехать обновлением раньше ответа: тогда заглушка уже лишняя.
        if (find(id)) {
            freeBubble(items_[i]);
            memmove((void*)(items_ + i), (void*)(items_ + i + 1), sizeof(Bubble) * (u64)(n_ - i - 1));
            --n_;
            remeasure_ = true;
        } else {
            m->id = id;
            if (date) m->date = date;
        }
        dirty_ = true;
        break;
    }
}

void MessageView::scrollBy(int dy) {
    int maxS = imax(0, total_ - viewH_);
    scroll_ = iclamp(scroll_ - dy, 0, maxS);
    stick_ = scroll_ >= maxS;
    nearTop_ = scroll_ < NEAR_TOP;
    flashId_ = 0;
}

bool MessageView::scrollToId(int id) {
    Bubble* b = bubbleById(id);
    if (!b) return false;
    if (remeasure_ && width_) remeasure(width_);
    stick_ = false;
    scroll_ = imax(0, b->y - viewH_ / 3);
    flashId_ = id;
    dirty_ = true;
    return true;
}

MessageView::Bubble* MessageView::albumCell(Bubble& head, int x, int y) const {
    if (!head.albumN || head.imgY < 0 || y < head.imgY || y >= head.imgY + head.albumH) return nullptr;
    int first = (int)(&head - items_);
    for (int k = 0; k < head.albumN && first + k < n_; ++k) {
        Bubble& c = items_[first + k];
        if (Rect(c.cellX, head.imgY + c.cellY, c.imgW, c.imgH).contains(x, y)) return &c;
    }
    return nullptr;
}

int MessageView::messageAt(int x, int y) const {
    int cy = y + scroll_, bx = bubbleX();
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.hidden || cy < b.y + b.topH || cy > b.y + b.h) continue;
        if (b.m->service) return 0;
        // Режим выбора работает по всей строке, как и подсветка.
        if (!selected_ && (x < bx || x > bx + b.bw)) return 0;
        if (Bubble* c = albumCell(b, x - bx, cy - b.y - b.topH)) return c->m->id;
        return b.albumN ? textOf(b).id : b.m->id;
    }
    return 0;
}

void MessageView::startDownload(Bubble& b, const FileRef& f) {
    b.fileState = 1;
    b.fileToken = tgvNextToken();
    b.doneKb = 0;
    b.totalKb = (int)(f.size >> 10);
    download(b.fileToken, f);
}

// Листание в окне просмотра дошло до видео: дальше тот же путь, что и по клику в чате.
void MessageView::openVideo(int msgId) {
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.m->id != msgId || b.m->media != M_VIDEO) continue;
        if (b.fileState != 1) clickMedia(b);
        return;
    }
}

bool MessageView::clickMedia(Bubble& b) {
    Msg& m = *b.m;
    if (!m.media || !m.file.kind || m.media == M_STICKER) return false;
    if (m.media == M_PHOTO) { tgOpenPhoto(m.id); return true; }
    bool audio = isAudio(m);
    if (audio && b.fileState != 1) tgAudioWant(m.id);
    if (audio && playing(b)) { player::pause(!player::paused()); dirty_ = true; return true; }
    if (audio && b.fileState != 1 && findSaved(b)) { playSaved(b); return true; }
    if (b.fileState == 2) {
        fs::Node* f = fs::resolve(b.savedPath, nullptr);
        if (f) { openSaved(f, m.id); return true; }
        b.fileState = 0;
    }
    if (b.fileState == 1) { tgAskCancel(b.fileToken, false); return true; }
    startDownload(b, m.file);
    return true;
}

bool MessageView::isAudio(const Msg& m) { return m.media == M_MUSIC || m.media == M_VOICE; }

bool MessageView::playing(const Bubble& b) const {
    if (b.fileState != 2 || !b.savedPath[0] || !player::active()) return false;
    fs::Node* cur = player::current();
    return cur && cur == fs::resolve(b.savedPath, nullptr);
}

void MessageView::audioName(const Msg& m, char* out, int cap) {
    if (m.media == M_VOICE || !m.fileName[0]) {
        scopy(out, m.media == M_VOICE ? "voice-" : "audio-", cap);
        tgvNum(m.id, out + strlen(out));
        scopy(out + strlen(out), m.media == M_VOICE ? ".ogg" : ".mp3", cap - (int)strlen(out));
        return;
    }
    int k = 0;
    for (int i = 0; m.fileName[i] && k < cap - 1; ++i) {
        char c = m.fileName[i];
        out[k++] = c == '/' || c == '\\' ? '_' : c;
    }
    out[k] = 0;
}

// Уже скачанное не тянем второй раз: файл лежит в Загрузки/yvaktelegram и переживает перезагрузку.
bool MessageView::findSaved(Bubble& b) {
    if (b.fileState == 2 && fs::resolve(b.savedPath, nullptr)) return true;
    fs::Node* dir = tgDownloads();
    if (!dir) return false;
    char name[FILE_NAME_LEN];
    audioName(*b.m, name, sizeof(name));
    fs::Node* f = fs::find(dir, name);
    if (!f || fs::sizeOf(f) != b.m->file.size) return false;
    fs::pathOf(f, b.savedPath, sizeof(b.savedPath));
    b.fileState = 2;
    return true;
}

void MessageView::playSaved(Bubble& b) {
    fs::Node* f = fs::resolve(b.savedPath, nullptr);
    if (f && fs::load(f)) {
        tgPlayerHold();
        if (player::play(f)) { tgPlayerStart(b.m->id); dirty_ = true; return; }
    }
    notify("Ывакграм", "Этот звук не получается проиграть.", "app-telegram", N_WARN);
}

void MessageView::openSaved(fs::Node* f, int msgId) {
    if (media::isVideoName(f->name)) tgOpenVideo(f, msgId);
    else openFile(f);
}

void MessageView::trackOf(const Msg& m, TgTrack& t) {
    t.id = m.id;
    t.file = m.file;
    audioName(m, t.name, sizeof(t.name));
    if (m.performer[0] && m.title[0]) {
        scopy(t.title, m.performer, sizeof(t.title));
        scopy(t.title + strlen(t.title), " - ", 4);
        scopy(t.title + strlen(t.title), m.title, (int)sizeof(t.title) - (int)strlen(t.title));
    } else {
        scopy(t.title, m.media == M_VOICE ? "Голосовое сообщение" : m.title[0] ? m.title : t.name, sizeof(t.title));
    }
}

int MessageView::tracks(TgTrack* out, int cap) {
    int k = 0;
    for (int i = 0; i < n_ && k < cap; ++i) {
        const Msg& m = *items_[i].m;
        if (isAudio(m) && m.file.kind) trackOf(m, out[k++]);
    }
    return k;
}

bool MessageView::seekAudio(Bubble& b, int x) {
    if (!playing(b) || x < audioBarX_ || !audioBarW_ || !player::durMs()) return false;
    player::seekMs(player::durMs() * (u64)iclamp(x - audioBarX_, 0, audioBarW_) / (u64)audioBarW_);
    dirty_ = true;
    return true;
}

bool MessageView::audioTick() {
    for (int i = 0; i < n_; ++i) if (items_[i].fileState == 2 && playing(items_[i])) { dirty_ = true; return true; }
    return false;
}

int MessageView::photos(TgPhotoRef* out, int cap) const {
    int k = 0;
    for (int i = 0; i < n_ && k < cap; ++i) {
        const Msg& m = *items_[i].m;
        if ((m.media != M_PHOTO && m.media != M_VIDEO) || !m.file.kind) continue;
        TgPhotoRef& r = out[k++];
        r.id = m.id; r.date = m.date; r.file = m.file;
        r.video = m.media == M_VIDEO;
        scopy(r.from, m.fromName, sizeof(r.from));
        scopy(r.caption, m.text ? m.text : "", sizeof(r.caption));
    }
    return k;
}

bool MessageView::clickText(Bubble& head, int x, int y) {
    const Msg& tm = textOf(head);
    if (head.textY < 0 || y < head.textY || y >= head.textY + head.textH) return false;
    int i = tgTextSpanAt(tm, head.bw - PAD * 2, x - PAD, y - head.textY);
    if (i < 0) return false;
    const TextSpan& s = tm.spans[i];
    if (s.kind == SP_SPOILER) {
        head.spoilerOpen = true;
        return true;
    }
    if (s.kind == SP_LINK) {
        // Подпись ссылки может говорить одно, а вести в другое: адрес надо показать.
        tgOpenUrl(tm.text + s.url, true);
        return true;
    }
    if (s.kind == SP_ACCENT) {
        // Упоминание @имя ведёт в чат этого человека или канала.
        if (tm.text[s.from] != '@') return false;
        char link[64] = "https://t.me/";
        int k = (int)strlen(link);
        for (int c = s.from + 1; c < s.to && k < (int)sizeof(link) - 1; ++c) link[k++] = tm.text[c];
        link[k] = 0;
        return tgOpenLink(link);
    }
    char url[1024];
    scopy(url, "https://", sizeof(url));
    bool scheme = !strncmp(tm.text + s.from, "http://", 7) || !strncmp(tm.text + s.from, "https://", 8);
    int at = scheme ? 0 : 8, n = imin(s.to - s.from, (int)sizeof(url) - at - 1);
    memcpy(url + at, tm.text + s.from, (u64)n);
    url[at + n] = 0;
    tgOpenUrl(url, false);
    return true;
}

bool MessageView::clickBubble(Bubble& b, int x, int y) {
    const Msg& tm = textOf(b);
    int ry = y - b.topH;
    if (b.chipsY && ry >= b.chipsY) {
        Chip c[MAX_REACTIONS];
        chips(tm, b.bw - PAD * 2, c);
        for (int i = 0; i < tm.nreactions; ++i) {
            if (!c[i].r.contains(x - PAD, ry - b.chipsY)) continue;
            react(chat_, tm.id, tm.reactions[i].mine ? "" : tm.reactions[i].emoji);
            return true;
        }
    }
    if (b.replyY >= 0 && ry >= b.replyY && ry < b.replyY + REPLY_H) return scrollToId(b.m->replyTo);
    if (clickText(b, x, ry)) return true;
    if (b.albumN) {
        Bubble* cell = albumCell(b, x, ry);
        return cell ? clickMedia(*cell) : false;
    }
    if (isAudio(*b.m) && seekAudio(b, x)) return true;
    return clickMedia(b);
}

bool MessageView::click(int x, int y) {
    int maxS = imax(0, total_ - viewH_);
    if (maxS - scroll_ > viewH_ / 2 && Rect(width_ - 20 - DOWN_BTN, viewH_ - 16 - DOWN_BTN, DOWN_BTN, DOWN_BTN).contains(x, y)) {
        stick_ = true;
        return true;
    }
    int id = messageAt(x, y);
    if (!id) return false;
    if (selected_) { select(id); return true; }
    Bubble* b = headOf(bubbleById(id));
    return clickBubble(*b, x - bubbleX(), y + scroll_ - b->y);
}

// Альбом выбирается целиком: половину его ни переслать, ни удалить никто не хочет.
void MessageView::select(int id) {
    Bubble* b = bubbleById(id);
    if (!b || id >= LOCAL_ID) return;
    Bubble* h = headOf(b);
    bool on = !h->picked;
    int first = (int)(h - items_), n = imax(1, h->albumN);
    for (int k = 0; k < n && first + k < n_; ++k) {
        Bubble& c = items_[first + k];
        if (c.picked == on) continue;
        c.picked = on;
        selected_ += on ? 1 : -1;
    }
    dirty_ = true;
}

void MessageView::clearSelection() {
    for (int i = 0; i < n_; ++i) items_[i].picked = false;
    selected_ = 0;
    dirty_ = true;
}

int MessageView::selectedIds(int* out, int cap) const {
    int k = 0;
    for (int i = 0; i < n_ && k < cap; ++i) if (items_[i].picked) out[k++] = items_[i].m->id;
    return k;
}

void MessageView::removeIds(const int* ids, int n) {
    unsaved_ = true;
    for (int k = 0; k < n; ++k) {
        Bubble* b = bubbleById(ids[k]);
        if (!b) continue;
        if (b->picked) --selected_;
        freeBubble(*b);
        int i = (int)(b - items_);
        memmove((void*)(items_ + i), (void*)(items_ + i + 1), sizeof(Bubble) * (u64)(n_ - i - 1));
        --n_;
        remeasure_ = true;
        dirty_ = true;
    }
}

void MessageView::applyReactions(const Msg& fresh) {
    Bubble* b = bubbleById(fresh.id);
    if (!b) return;
    unsaved_ = true;
    b->m->nreactions = fresh.nreactions;
    for (int i = 0; i < fresh.nreactions; ++i) b->m->reactions[i] = fresh.reactions[i];
    remeasure_ = true;
    dirty_ = true;
}

void MessageView::saveAs(int id, const char* path) {
    Bubble* b = bubbleById(id);
    if (!b || !b->m->file.kind || b->fileState == 1) return;
    scopy(b->savePath, path, sizeof(b->savePath));
    startDownload(*b, b->m->file);
    dirty_ = true;
}

void MessageView::copyImage(int id) {
    Bubble* b = bubbleById(id);
    if (!b || b->fileState == 1) return;
    const FileRef& f = pictureRef(*b->m);
    if (!f.kind) return;
    b->fileAction = FA_COPY;
    startDownload(*b, f);
    dirty_ = true;
}

void MessageView::finishCopy(u8* data, u32 size, bool ok) {
    Surface s;
    if (ok && decodeImage(data, size, s)) {
        clipboard::setImage(s);
        notifyQuiet("Ывакграм", "Изображение скопировано.", "app-telegram");
    } else {
        notify("Ывакграм", "Изображение не скопировалось.", "app-telegram", N_WARN);
    }
}

void MessageView::progress(u64 token, int doneKb, int totalKb) {
    for (int i = 0; i < n_; ++i)
        if (items_[i].fileToken == token) { items_[i].doneKb = doneKb; if (totalKb) items_[i].totalKb = totalKb; dirty_ = true; }
}

void MessageView::cancelled(u64 token) {
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.fileToken != token) continue;
        b.fileToken = 0;
        b.fileState = 0;
        b.fileAction = FA_OPEN;
        b.savePath[0] = 0;
        dirty_ = true;
    }
}

bool MessageView::downloading() const {
    for (int i = 0; i < n_; ++i) if (items_[i].fileState == 1) return true;
    return false;
}

void MessageView::saveFile(Bubble& b, u8* data, u32 size) {
    if (b.savePath[0]) {
        // "Сохранить как": путь выбрал человек, открывать файл он не просил.
        fs::Node* f = fs::writePath(b.savePath, (const char*)data, size);
        b.fileState = f ? 2 : 3;
        if (f) scopy(b.savedPath, b.savePath, sizeof(b.savedPath));
        b.savePath[0] = 0;
        return;
    }
    Msg& m = *b.m;
    if (isAudio(m)) {
        fs::Node* adir = tgDownloads();
        char aname[FILE_NAME_LEN], auniq[FILE_NAME_LEN];
        audioName(m, aname, sizeof(aname));
        if (!adir) { b.fileState = 3; return; }
        fs::Node* old = fs::find(adir, aname);
        if (old && fs::sizeOf(old) != size) fs::downloadName(adir, aname, auniq, sizeof(auniq));
        else scopy(auniq, aname, sizeof(auniq));
        if (!writeAll(adir, auniq, (const char*)data, (int)size)) { b.fileState = 3; return; }
        fs::pathOf(fs::find(adir, auniq), b.savedPath, sizeof(b.savedPath));
        b.fileState = 2;
        // Пока качалось, могли включить другой трек: тогда этот просто ложится на диск.
        if (tgAudioWanted(m.id)) playSaved(b);
        else dirty_ = true;
        return;
    }
    fs::Node* dir = userDir("Загрузки");
    char name[FILE_NAME_LEN], uniq[FILE_NAME_LEN];
    if (m.fileName[0]) {
        int k = 0;
        for (int i = 0; m.fileName[i] && k < FILE_NAME_LEN - 1; ++i) {
            // Имя пришло от чужого человека: никаких путей внутри.
            char c = m.fileName[i];
            name[k++] = c == '/' || c == '\\' ? '_' : c;
        }
        name[k] = 0;
    } else {
        scopy(name, m.media == M_PHOTO ? "photo.jpg" : m.media == M_VOICE ? "voice.ogg" : m.media == M_VIDEO ? "video.mp4" : "file", sizeof(name));
    }
    if (!dir) { b.fileState = 3; return; }
    fs::downloadName(dir, name, uniq, sizeof(uniq));
    if (!writeAll(dir, uniq, (const char*)data, (int)size)) { b.fileState = 3; return; }
    fs::Node* f = fs::find(dir, uniq);
    fs::pathOf(f, b.savedPath, sizeof(b.savedPath));
    b.fileState = 2;
    if (f) openSaved(f, m.id);
}

bool MessageView::imageReady(u64 token, Surface& img, bool ok) {
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.imgToken != token) continue;
        b.imgToken = 0;
        b.imgState = ok ? 2 : 3;
        if (ok) b.img = img;
        dirty_ = true;
        return ok;
    }
    return false;
}

bool MessageView::fileDone(u64 token, u8* data, u32 size, bool ok) {
    for (int i = 0; i < n_; ++i) {
        Bubble& b = items_[i];
        if (b.imgToken == token) {
            if (imgBusy_ > 0) --imgBusy_;
            // Держать в памяти оригинал незачем: в ленте он только в размере показа.
            if (ok && data) {
                tgCacheWrite(pictureRef(*b.m), data, size);
                if (tgDecode(token, data, size, imax(b.imgW, 1), imax(b.imgH, 1))) return true;
            } else if (data) {
                freeBytes(data);
            }
            b.imgToken = 0;
            b.imgState = 3;
            dirty_ = true;
            return true;
        }
        if (b.fileToken == token) {
            b.fileToken = 0;
            if (b.fileAction == FA_COPY) {
                b.fileAction = FA_OPEN;
                b.fileState = 0;
                finishCopy(data, size, ok);
            } else if (ok) {
                saveFile(b, data, size);
            } else {
                b.fileState = 3;
            }
            if (data) freeBytes(data);
            dirty_ = true;
            return true;
        }
    }
    return false;
}
}

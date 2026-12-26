// ЫвакОС - лента сообщений Телеграма: пузыри, ответы, реакции, картинки, файлы.
#pragma once
#include "desk.hpp"
#include "../tg/client.hpp"

namespace yvak::desk {
constexpr int TG_MAX_BUBBLES = 600, TG_REPLY_CACHE = 128;

struct ViewContext {
    bool group = false, channel = false, self = false;
    int readOutbox = 0;
    bool operator==(const ViewContext& o) const { return group == o.group && channel == o.channel && self == o.self; }
};

// Размеры текста с разметкой: высота, ширина последней и самой длинной строки.
struct TextBox { int h, last, longest; };
TextBox tgTextMeasure(const tg::Msg& m, int width);
void tgTextPaint(Painter& p, const tg::Msg& m, Rect box, bool spoilerOpen, Color bg);
int tgTextSpanAt(const tg::Msg& m, int width, int x, int y);

struct TgTrack {
    int id;
    tg::FileRef file;
    char title[96];
    char name[tg::FILE_NAME_LEN];
};

class MessageView {
public:
    void reset(tg::PeerKey chat);
    void add(tg::Msg* m, int kind);
    // Лента с диска. Такие сообщения считаются устаревшими, пока их не подтвердит сервер.
    void addStored(tg::Msg* m);
    // Сверка с первой страницей от сервера: что исчезло, удалили, пока нас не было.
    // Если страница не сошлась с диском, между ними дыра, и старое приходится убрать.
    // Возвращает самый старый id в ленте, с него докачиваем вверх.
    int finishRefresh(int pageOldest, int pageCount);
    int snapshot(tg::Msg** out, int cap) const;
    bool unsaved() const { return unsaved_; }
    void markSaved() { unsaved_ = false; }
    void addLocal(const char* text, int replyTo);
    void confirmSent(tg::PeerKey chat, int id, int date);
    bool fileDone(u64 token, u8* data, u32 size, bool ok);
    bool imageReady(u64 token, Surface& img, bool ok);
    int  photos(struct TgPhotoRef* out, int cap) const;
    void openVideo(int msgId);
    bool audioTick();
    void progress(u64 token, int doneKb, int totalKb);
    void cancelled(u64 token);
    bool downloading() const;
    int  tracks(struct TgTrack* out, int cap);
    // Один трек из сообщения: так же его называет и лента, и профиль, файл в загрузках общий.
    static void trackOf(const tg::Msg& m, TgTrack& t);
    static bool isAudio(const tg::Msg& m);
    void paint(Painter& p, Rect r, const ViewContext& ctx);
    void scrollBy(int dy);
    bool atTop() const { return nearTop_; }
    bool click(int x, int y);
    bool takeDirty() { bool d = dirty_; dirty_ = false; return d; }
    void relayout() { remeasure_ = true; dirty_ = true; }

    int messageAt(int x, int y) const;
    const tg::Msg* find(int id) const;
    int lastId() const;
    bool scrollToId(int id);
    void removeIds(const int* ids, int n);
    void applyReactions(const tg::Msg& fresh);
    void requestReplies();
    void saveAs(int id, const char* path);
    void copyImage(int id);

    bool selecting() const { return selected_ > 0; }
    int selectedCount() const { return selected_; }
    void select(int id);
    void clearSelection();
    int selectedIds(int* out, int cap) const;
private:
    bool unsaved_ = false, overlap_ = false;
    void removeAt(int i);
    struct Bubble {
        tg::Msg* m;
        Surface img;
        u8 imgState;     // 0 не просили, 1 качается, 2 есть, 3 не вышло
        u8 fileState;    // 0 не трогали, 1 качается, 2 скачан, 3 не вышло
        u8 fileAction;   // что сделать со скачанным
        bool first, last, newDay, picked, metaOnImage, spoilerOpen, hidden, stale;
        int albumN, albumHead, albumH, cellX, cellY;   // hidden: часть альбома, рисует первый
        int textIdx;     // чью подпись и реакции показывает пузырь: у альбома она на одной из частей
        int doneKb, totalKb;
        u64 imgToken, fileToken;
        int h, y, topH, bw, bh;
        int nameY, fwdY, replyY, imgY, imgW, imgH, fileY, textY, textH, chipsY, metaY;
        char savedPath[200], savePath[200];
    };
    struct ReplyInfo {
        int id;
        i64 fromId;
        char name[tg::NAME_LEN], text[tg::PREVIEW_LEN];
    };
    struct Chip { Rect r; int index; };

    void remeasure(int width);
    int  measure(Bubble& b, int width);
    void markSeries();
    void groupAlbums();
    void layoutAlbum(int head, int width);
    Bubble* albumCell(Bubble& head, int x, int y) const;
    // Индексы считает замер: после удаления и до перерисовки они могут указывать мимо.
    Bubble* headOf(Bubble* b) const { return b->hidden && b->albumHead < n_ ? &items_[b->albumHead] : b; }
    const tg::Msg& textOf(const Bubble& b) const { return *(b.textIdx < n_ ? items_[b.textIdx].m : b.m); }
    int  bubbleX() const { return ctx_.channel ? 20 : 60; }
    bool showAvatars() const { return !ctx_.channel; }
    int  chips(const tg::Msg& m, int maxW, Chip* out) const;
    int  metaWidth(const tg::Msg& m) const;
    void paintBubble(Painter& p, Bubble& b, Rect r);
    void paintBody(Painter& p, Bubble& b, Rect box, Color bg);
    void paintReply(Painter& p, const tg::Msg& m, Rect r, Color accent);
    void paintFile(Painter& p, Bubble& b, Rect r);
    void paintMeta(Painter& p, const tg::Msg& m, int right, int y, Color c);
    void paintMedia(Painter& p, Bubble& b, Rect box);
    void paintSticker(Painter& p, Bubble& b, Rect r);
    void paintAlbum(Painter& p, Bubble& head, Rect box);
    void requestImage(Bubble& b);
    bool playing(const Bubble& b) const;
    static void audioName(const tg::Msg& m, char* out, int cap);
    bool findSaved(Bubble& b);
    void playSaved(Bubble& b);
    void openSaved(fs::Node* f, int msgId);
    bool pictureWanted() const;
    bool seekAudio(Bubble& b, int x);
    int audioBarX_ = 0, audioBarW_ = 0;
    void freeBubble(Bubble& b);
    void saveFile(Bubble& b, u8* data, u32 size);
    void finishCopy(u8* data, u32 size, bool ok);
    const tg::FileRef& pictureRef(const tg::Msg& m) const;
    void insertAt(int at, tg::Msg* m);
    void cacheReply(const tg::Msg& m);
    bool replyOf(int id, ReplyInfo& out) const;
    bool cached(int id) const;
    bool clickBubble(Bubble& b, int x, int y);
    bool clickMedia(Bubble& b);
    bool clickText(Bubble& head, int x, int y);
    void startDownload(Bubble& b, const tg::FileRef& f);
    Bubble* bubbleById(int id) const;
    Bubble* items_ = nullptr;
    int n_ = 0, width_ = 0, total_ = 0, scroll_ = 0, viewH_ = 0;
    bool stick_ = true, nearTop_ = false, dirty_ = false;
    tg::PeerKey chat_;
    ViewContext ctx_;
    int localSeq_ = 0, imgBusy_ = 0, addedAbove_ = 0, selected_ = 0, flashId_ = 0;
    bool remeasure_ = true;
    ReplyInfo replies_[TG_REPLY_CACHE];
    int replyNext_ = 0;
};

bool telegramFocused();
void telegramStateChanged();
void repaintTelegram();
}

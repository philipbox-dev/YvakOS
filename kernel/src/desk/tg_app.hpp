// ЫвакОС - общее состояние Телеграма для окна, списка чатов, ленты и меню.
#pragma once
#include "desk.hpp"
#include "tg_view.hpp"
#include "../drivers/rtc.hpp"
#include "../tg/client.hpp"

namespace yvak::desk {
constexpr int TG_MAX_DIALOGS = 2000;

struct TgDialog { tg::DialogInfo d; };

struct TgApp {
    bool started = false, listDirty = true;
    int auth = tg::AS_NEED_KEYS;
    char status[160] = "";
    TgDialog* list = nullptr;
    int n = 0;
    tg::FolderSet* folders = nullptr;
    tg::Profile profile{};
    bool haveProfile = false;
    int scopeMute[4] = { 0, 0, 0, 0 };        // как настроено в облаке: до какого времени тишина
    bool scopePreview[4] = { true, true, true, true };
    MessageView view;
    tg::PeerKey open;
    bool historyBusy = false, historyEnd = false;
    bool refreshing = false;       // лента встала с диска, ждём сверки с сервером
    int oldest = 0;
    int pinId = 0;
    char pinText[160] = "";
    int hiddenPin = 0;                        // закреп, закрытый крестиком в этом чате
    bool dialogsLoaded = false;
    int reloadAt = 0;
    tg::DialogInfo guest;                     // открыт по ссылке, в списке чатов его нет
    int seekId = 0, seekPages = 0;            // сообщение, до которого ещё листаем историю
};
extern TgApp g_tg;

TgDialog* tgFind(tg::PeerKey p);
const tg::DialogInfo* tgInfo(tg::PeerKey p);
bool tgMuted(const tg::DialogInfo& d);
void tgOpenChat(tg::PeerKey p);
void tgRepaint();
void tgSendFile(tg::PeerKey to, const char* path);
void tgSendSurface(tg::PeerKey to, const Surface& s);
void tgOpenUrl(const char* url, bool ask);
bool tgOpenLink(const char* url);          // t.me и tg:// внутри клиента, false - ссылка не наша
void tgOpenLinked(const tg::DialogInfo& d, int msgId);
void tgAskInvite(const char* title, int people, bool request, const char* hash);
void tgEnsureClient();
void tgSetQuit(bool q);
Window* tgWindow();

// Аватары общие для списка чатов и ленты.
void tgAvatar(Painter& p, tg::PeerKey who, const tg::FileRef& photo, const char* name, Rect r);
bool tgAvatarDone(tg::Event* e);
bool tgAvatarReady(u64 token, Surface& img, bool ok);

// Разбор картинок и кеш вне потока интерфейса (tg_media.cpp). data переходит очереди.
// w и h равны нулю, если нужен исходный размер.
bool tgDecode(u64 token, u8* data, u32 size, int w, int h);
bool tgCacheRead(const tg::FileRef& f, u8*& data, u32& size);
void tgCacheWrite(const tg::FileRef& f, const u8* data, u32 size);
// Лента на диске (tg_history.cpp). data переходит очереди записи.
bool tgQueueHistory(const char* name, u8* data, u32 size);
fs::Node* tgHistoryDir(bool create);
void tgHistorySave();
void tgHistoryAutosave();
bool tgHistoryLoad(tg::PeerKey p);
// При выходе из аккаунта чужая переписка на флешке не остаётся.
void tgCacheWipe();
u64  tgCacheBytes();
// Отметка о прочтении уходит только если человек её не отключил.
void tgMarkRead(tg::PeerKey p, int maxId);
void tgSendEncoded(tg::PeerKey to, u8* data, u32 size, bool jpeg, const char* caption, u64 token);
void tgSendCopy(tg::PeerKey to, const Surface& s, const char* caption, u64 token, bool asFile);

// Окно подтверждения, полоска идущих отправок и отмена (tg_upload.cpp).
void tgSendDialogFile(tg::PeerKey to, const char* path);
void tgSendDialogSurface(tg::PeerKey to, const Surface& s);
bool tgSendDialogReady(u64 token, Surface& img, bool ok);
u64  tgUploadBegin(tg::PeerKey to, const char* name, int totalKb);
void tgUploadSized(u64 token, int totalKb);
void tgUploadGone(u64 token);
void tgUploadProgress(u64 token, int doneKb, int totalKb);
bool tgUploadsBusy();
int  tgUploadRows(tg::PeerKey to);
int  tgUploadsH(tg::PeerKey to);
void tgUploadPaint(Painter& p, Rect area, tg::PeerKey to);
bool tgUploadClick(int x, int y, Rect area, tg::PeerKey to);
void tgAskCancel(u64 token, bool uploading);

// Спиннер: окружность крутится всегда, а дуга растёт с готовностью, внутри крест.
void tgSpinner(Painter& p, float cx, float cy, float r, float done, Color ring, Color cross);
void tgSizePair(int doneKb, int totalKb, char* out, int cap);

void tgOpenVideo(fs::Node* f, int msgId);

// Верхняя полоса проигрывателя (tg_playbar.cpp).
constexpr int TG_PLAYER_H = 46;
void tgPlayerStart(int msgId);
void tgPlayerHold();                 // перед player::play: музыку вернём, когда звук из чата доиграет
// Свой список, не из открытого чата: профиль, общие медиа. Трек cur сразу играет.
void tgPlayerStartList(const TgTrack* list, int n, int cur);
bool tgPlayerVisible();
// Сообщение, чей трек сейчас в проигрывателе Телеграма, 0 если ничего. loading: ещё качается.
int tgPlayerMsgId(bool* loading = nullptr);
// Какой трек пользователь просил сыграть последним. Докачавшийся трек включается сам,
// только если это всё ещё он: иначе он перебил бы то, что уже выбрали после.
void tgAudioWant(int msgId);
bool tgAudioWanted(int msgId);
bool tgPlayerFile(u64 token, u8* data, u32 size, bool ok);
void tgPlayerTick();

// Голосовые (tg_voice.cpp): запись с микрофона в Opus и отправка.
bool tgVoiceStart(tg::PeerKey to);
bool tgVoiceActive();
void tgVoicePump();
void tgVoiceSend();
void tgVoiceCancel();
u32  tgVoiceMs();
int  tgVoiceLevel();
const char* tgVoiceError();
void tgPlayerPaint(Painter& p, Rect r);
void tgPlayerMouse(const MouseEvent& e, Rect r, Point screen);
void tgMediaPump();
fs::Node* tgDownloads();

// Просмотр фото и видео в одном окне (tg_photo.cpp).
struct TgPhotoRef {
    int id, date;
    bool video;
    tg::FileRef file;
    char from[tg::NAME_LEN];
    char caption[200];
};
void tgOpenPhoto(int msgId);
void tgOpenPhotoList(const TgPhotoRef* refs, int n, int cur);

// Боковая панель профиля по щелчку на шапку чата (tg_profile.cpp).
void tgProfileOpen(Window* owner, tg::PeerKey p);
bool tgProfileEvent(tg::Event* e);
bool tgProfileFile(u64 token, u8* data, u32 size, bool ok);
bool tgProfileImageReady(u64 token, Surface& img, bool ok);
bool tgPhotoFile(u64 token, u8* data, u32 size, bool ok);
bool tgPhotoReady(u64 token, Surface& s, bool ok);
void tgPhotoProgress(u64 token, int done, int total);
Color tgPeerColor(i64 id);
void tgStatusLine(const tg::DialogInfo& d, char* out, int cap);

// Даты сервера считаются от 1970 года, часы ядра от 2000, а пояс задан в настройках.
rtc::DateTime tgLocal(int t);
int tgDayOf(int t);
void tgDateShort(int t, char* out, int cap);
void tgTime(int t, char* out);
int tgNow();                              // время сервера, часы машины могут врать
bool tgNameMatches(const char* name, const char* query);
void tgPlural(int n, const char* one, const char* few, const char* many, char* out, int cap);

// Боковая колонка: разделы и список чатов.
class ChatList {
public:
    static constexpr int RAIL_W = 76, LIST_W = 340, TOP_H = 60;
    int width() const;
    void paint(Painter& p, Rect r, const char* query);
    // Вернёт чат, если на него нажали. openDrawer взводится нажатием на меню.
    tg::PeerKey mouse(const MouseEvent& e, Rect r, const char* query, bool& redraw, bool& openDrawer);
    void wheel(int dy, Rect r, const char* query);
    void reset() { folder_ = -1; archive_ = false; scroll_ = 0; g_tg.listDirty = true; }
    tg::PeerKey at(int y, Rect r);
    bool inArchive() const { return archive_; }
private:
    void rebuild(const char* query);
    void paintRail(Painter& p, Rect r);
    void paintRow(Painter& p, const TgDialog& d, Rect r, bool sel, bool hov);
    void paintArchive(Painter& p, Rect r, bool hov);
    int railAt(int y) const;
    int unreadIn(int folder) const;
    bool archiveRow() const { return !archive_ && folder_ < 0 && hasArchive_ && !searching_; }
    int folder_ = -1, scroll_ = 0, hover_ = -1, railHover_ = -2;
    bool archive_ = false, hasArchive_ = false, searching_ = false;
    int shown_[TG_MAX_DIALOGS];
    int nshown_ = 0;
    char lastQuery_[64] = "";
    int railUnread_[tg::MAX_FOLDERS + 1];
    int builtFolder_ = -2;
};

// Всплывающие окна.
void tgMessageMenu(Window* owner, int x, int y, const tg::Msg* m, bool canPin, bool canEdit, bool canDelete, const char* selectedText);
void tgChatMenu(Window* owner, int x, int y, tg::PeerKey p);
void tgForwardPicker(Window* owner, tg::PeerKey from, const int* ids, int n);
void tgEmojiPanel(Window* owner, int right, int bottom, Fn<void(const char*)> pick);
void tgDrawer(Window* owner);
void tgSettings(Window* owner);
void tgSettingsChanged();
void tgMenuReadDate(u64 token, int date);
void tgDeleteAsk(Window* owner, tg::PeerKey p, const int* ids, int n, bool everyoneChoice);

// Что делает меню сообщения. Окно отвечает за всё, что касается поля ввода.
enum TgAction { TA_REPLY, TA_EDIT, TA_PIN, TA_UNPIN, TA_COPY, TA_SAVE, TA_FORWARD, TA_DELETE, TA_SELECT, TA_COPY_IMAGE };
void tgMessageAction(int action, int msgId);
}

// ЫвакОС - клиент Telegram. Сеть живёт в своём потоке, интерфейс с ней общается
// только двумя очередями: команды туда, события обратно. Общих изменяемых данных
// нет, поэтому окно может закрываться и открываться как угодно.
#pragma once
#include "mtproto.hpp"

namespace yvak::tg {
constexpr int NAME_LEN = 80, FILE_NAME_LEN = 96, MIME_LEN = 48, PREVIEW_LEN = 96, HASH_LEN = 40;
constexpr int REF_LEN = 128, MAX_DC = 6;

enum PeerKind : u8 { P_NONE, P_USER, P_CHAT, P_CHANNEL };
struct PeerKey {
    u8 kind = P_NONE;
    i64 id = 0;
    bool operator==(const PeerKey& o) const { return kind == o.kind && id == o.id; }
};

enum FileKind : u8 { F_NONE, F_PHOTO, F_DOC, F_AVATAR };
struct FileRef {
    u8  kind = F_NONE;
    u8  nref = 0;
    char thumb[4] = {};
    int dc = 0;
    i64 id = 0, access = 0;
    u64 size = 0;
    u8  ref[REF_LEN] = {};
    // У фото профиля это владелец, у вложений чат. По чату и msg клиент обновит протухшую ссылку.
    PeerKey peer;
    int msg = 0;
};

constexpr int MAX_REACTIONS = 8, EMOTICON_LEN = 28;
struct ReactionCount {
    char emoji[EMOTICON_LEN];
    int count;
    bool mine;
};

// Разметка текста. Смещения в байтах, url это смещение адреса от начала того же
// куска Msg::text: адреса лежат за нулём текста и живут и умирают вместе с ним.
constexpr int MAX_SPANS = 48;
enum SpanKind : u8 { SP_BOLD, SP_ITALIC, SP_UNDERLINE, SP_STRIKE, SP_SPOILER, SP_CODE, SP_PRE, SP_QUOTE, SP_LINK, SP_URL, SP_ACCENT };
struct TextSpan {
    int from, to;
    u8 kind;
    int url;
};

enum MediaKind : u8 { M_NONE, M_PHOTO, M_FILE, M_MUSIC, M_VOICE, M_VIDEO, M_STICKER, M_OTHER };
struct Msg {
    PeerKey chat, from;
    int id = 0, date = 0;
    bool out = false, service = false;
    char fromName[NAME_LEN] = {};
    char* text = nullptr;          // своя память, освобождает получатель
    u8 media = M_NONE;
    FileRef file, thumb;
    int w = 0, h = 0, seconds = 0;
    char fileName[FILE_NAME_LEN] = {}, mime[MIME_LEN] = {}, title[FILE_NAME_LEN] = {}, performer[NAME_LEN] = {};
    int replyTo = 0, views = 0, editDate = 0;
    bool pinned = false, post = false, mentioned = false;
    char fwdName[NAME_LEN] = {}, postAuthor[NAME_LEN] = {};
    FileRef fromPhoto;
    u8 nreactions = 0;
    ReactionCount reactions[MAX_REACTIONS] = {};
    i64 groupId = 0;               // альбом: у всех его частей одно и то же значение
    u8 nspans = 0;
    TextSpan spans[MAX_SPANS] = {};
};

constexpr int MUTE_UNSET = -1;

struct DialogInfo {
    PeerKey peer;
    char name[NAME_LEN] = {};
    char preview[PREVIEW_LEN] = {};
    FileRef photo;
    int unread = 0, date = 0, topId = 0;
    bool pinned = false, group = false, channel = false, readOnly = false, out = false;
    bool contact = false, bot = false, self = false, verified = false, previewMedia = false;
    int folder = 0;            // 0 основной список, 1 архив
    int order = 0;             // порядок выдачи сервера: у закреплённых он и есть порядок
    int readOutbox = 0;        // до какого нашего сообщения собеседник прочитал
    int muteUntil = MUTE_UNSET;
    int members = 0;
    u8 status = 0;
    int statusDate = 0;
    char previewFrom[NAME_LEN] = {};
};

// Папки из облака. Состав считается на месте: сервер отдаёт правила, а не список чатов.
constexpr int MAX_FOLDERS = 32, FOLDER_PINS = 100, FOLDER_PEERS = 200;
struct Folder {
    int id;
    char title[64];
    bool contacts, nonContacts, groups, broadcasts, bots, excludeMuted, excludeRead, excludeArchived;
    int npin, ninc, nexc;
    PeerKey pin[FOLDER_PINS], inc[FOLDER_PEERS], exc[FOLDER_PEERS];
};
struct FolderSet {
    int n;
    int allPos;                // на каком месте стоит "Все чаты"
    Folder items[MAX_FOLDERS];
};

struct Profile {
    PeerKey self;
    char name[NAME_LEN], phone[32], username[48];
    FileRef photo;
};

enum NotifyScope { NS_PEER, NS_USERS, NS_CHATS, NS_BROADCASTS };
enum UserStatus : u8 { US_NONE, US_ONLINE, US_OFFLINE, US_RECENTLY, US_WEEK, US_MONTH };

// Вид сообщения в EV_MESSAGE.
// MK_MISSED приходит после запуска и обрыва связи: список чатов уже свежий, счётчики
// менять нельзя, но человек этого сообщения ещё не видел.
enum MsgKind { MK_HISTORY, MK_NEW, MK_EDIT, MK_REPLY_TARGET, MK_MISSED, MK_SEARCH };

enum AuthState { AS_NEED_KEYS, AS_CONNECTING, AS_NEED_PHONE, AS_NEED_CODE, AS_NEED_PASSWORD, AS_NEED_NAME, AS_READY };

enum EvType { EV_STATE, EV_ERROR, EV_DIALOG, EV_DIALOGS_DONE, EV_MESSAGE, EV_HISTORY_DONE, EV_READ, EV_FILE, EV_PROGRESS, EV_SAVE, EV_NET, EV_SENT,
              EV_READ_OUT, EV_DELETED, EV_REACTIONS, EV_FOLDERS, EV_NOTIFY, EV_STATUS, EV_PINNED, EV_PIN_CHANGED, EV_READ_DATE, EV_PROFILE,
              EV_UPDATES_STATE, EV_CATCHUP_DONE, EV_UPLOAD, EV_PEER_INFO, EV_MEDIA_COUNTS, EV_SEARCH_DONE, EV_COMMON,
              EV_OPEN_PEER, EV_INVITE };
// EV_UPLOAD: a и b это сделано и всего в КБ, size одно из этих значений, в text ошибка.
enum UploadState : u32 { UP_RUNNING, UP_DONE, UP_FAILED, UP_CANCELLED };
struct Event {
    int type = 0;
    int a = 0, b = 0;              // смысл зависит от типа
    u64 token = 0;
    char text[160] = {};
    PeerKey peer;
    DialogInfo* dialog = nullptr;
    Msg* msg = nullptr;
    u8* data = nullptr;
    u32 size = 0;
};
void freeEvent(Event* e);

// Интерфейсная сторона: все функции ставят команду в очередь и сразу возвращаются.
void start(const u8* blob, u32 size);
// С какого места догонять пропущенное. Вызывать до start.
void setResumeState(int pts, int qts, int date);
void setKeys(int apiId, const char* apiHash);
void sendPhone(const char* phone);
void sendCode(const char* code);
void sendPassword(const char* pass);
void sendName(const char* first, const char* last);
void logout();
void loadDialogs(bool more);
void loadHistory(PeerKey p, int offsetId);
void sendText(PeerKey p, const char* text, int replyTo);
void markRead(PeerKey p, int maxId);
void download(u64 token, const FileRef& f);
void editText(PeerKey p, int id, const char* text);
void deleteMessages(PeerKey p, const int* ids, int n, bool forAll);
void forwardMessages(PeerKey from, const int* ids, int n, PeerKey to);
void pinMessage(PeerKey p, int id, bool unpin);
void react(PeerKey p, int id, const char* emoji);    // пусто - снять свою реакцию
void askReadDate(u64 token, PeerKey p, int id);
void fetchMessages(PeerKey p, const int* ids, int n);
void loadPinned(PeerKey p);
void setMute(PeerKey p, bool mute);
void setScopeNotify(int scope, bool enabled, bool previews);
void setDialogPin(PeerKey p, bool pinned);
// Короткая подпись сообщения для списка чатов и уведомлений.
void msgPreview(const Msg& m, char* out, int cap);
void upload(PeerKey p, const char* name, const char* mime, u8* data, u32 size, bool asPhoto, const char* caption, u64 token = 0);
// Голосовое сообщение: data - файл Ogg Opus (память уходит клиенту), wave - 100 уровней 0..31.
void uploadVoice(PeerKey p, u8* data, u32 size, int durationSec, const u8* wave100, u64 token = 0);
// Обрывает скачивание или отправку с этим номером. Сервер об этом не узнает, просто
// перестаём спрашивать.
void cancelTransfer(u64 token);
// Разметка в поле ввода: **жирный**, __курсив__, ~~зачёркнутый~~, ||скрытый||, `код`,
// ```блок```, [текст](адрес). out не короче strlen(in) + 2, в нём чистый текст и адреса.
int parseMarkdown(const char* in, char* out, TextSpan* spans, int maxSpans);
// Обратно, для правки своего сообщения: иначе сохранение стёрло бы выделение.
int markdownOf(const char* text, const TextSpan* spans, int n, char* out, int cap);
Event* nextEvent();
int serverNow();

// Профиль собеседника и общие медиа, как в боковой панели Telegram Desktop.
enum MediaFilter { MF_PHOTOS, MF_VIDEOS, MF_FILES, MF_MUSIC, MF_LINKS, MF_VOICE, MF_GIFS, MF_COUNT };
constexpr int ABOUT_LEN = 280;
struct PeerInfo {
    PeerKey peer;
    char phone[32], username[48], about[ABOUT_LEN];
    int bdDay, bdMonth, bdYear;     // год 0, если человек его скрыл
    int common, members;
    bool blocked;
};
struct CommonChat { PeerKey peer; char name[NAME_LEN]; };
constexpr int MAX_COMMON = 64;
// EV_PEER_INFO: data это PeerInfo.
void loadPeerInfo(PeerKey p);
// EV_MEDIA_COUNTS: data это int[MF_COUNT], -1 там, где сервер не ответил.
void loadMediaCounts(PeerKey p);
// Сообщения приходят как EV_MESSAGE с a = MK_SEARCH и тем же token, потом EV_SEARCH_DONE:
// a всего найдено, b сколько пришло в этот раз.
void searchMedia(u64 token, PeerKey p, int filter, int offsetId);
// EV_COMMON: data это CommonChat[size].
void loadCommonChats(PeerKey user);

// Ссылки t.me. Ответ EV_OPEN_PEER: dialog это чат (его может не быть в списке), a номер
// сообщения или 0. На приглашение в чужой чат сперва EV_INVITE: text название, a сколько
// людей, b = 1 если вход по заявке, data хэш с нулём на конце.
void resolveName(const char* username, int msgId);
void openInvite(const char* hash);
void joinInvite(const char* hash);

// Связь с сервером для строки состояния: 0 нет, 1 соединяемся, 2 есть.
enum NetState { NET_DOWN, NET_CONNECTING, NET_READY };
int netState();

// Сама работа. Под ядром крутится в потоке, под тестом вызывается руками.
void workerStep();
void workerInit(const u8* blob, u32 size);
}

// ЫвакОС - общее для двух половин клиента: client.cpp отвечает за соединения, вход и
// файлы, client_chat.cpp за всё, что происходит в чатах.
#pragma once
#include "client.hpp"
#include "client_internal.hpp"
#include "io.hpp"
#include "../lib/string.h"

namespace yvak::tg {
constexpr u32 LAYER = 232;
constexpr int QUEUE = 1024, MAX_PEERS = 8192, MAX_REQ = 96, MAX_TRANSFER = 4;
constexpr int POLL_MS = 15, RECONNECT_MS = 3000;
constexpr int DIALOG_PAGE = 100, HISTORY_PAGE = 50;
// Кусок поменьше, чтобы полоса прогресса двигалась, а отмена срабатывала сразу.
constexpr int PART = 128 * 1024;
constexpr int UP_CANCELLED_N = 8;
constexpr u64 UPLOAD_SILENCE_MS = 60000;
// Скачиваем кусками поменьше и несколько сразу: один запрос за раз на канале с
// задержкой упирался в круг до сервера и обратно на каждый кусок.
constexpr int DL_PART = 256 * 1024, DL_WINDOW = 4;
constexpr u64 LINK_CONNECT_MS = 8000;
constexpr u32 BIG_FILE = 10u << 20, MAX_FILE = 192u << 20;
constexpr int MAX_CHAN_QUEUE = 64;
constexpr int PHONE_LEN = 32, CODE_LEN = 16, PASS_LEN = 128;
constexpr u32 BLOB_MAGIC = 0x31425459;

class Spin {
public:
    void lock() { while (__atomic_test_and_set(&f_, __ATOMIC_ACQUIRE)) io::yield(); }
    void unlock() { __atomic_clear(&f_, __ATOMIC_RELEASE); }
private:
    volatile bool f_ = false;
};

enum CmdType { CM_CANCEL, CM_KEYS, CM_PHONE, CM_CODE, CM_PASSWORD, CM_NAME, CM_LOGOUT, CM_DOWNLOAD, CM_UPLOAD,
               CM_DIALOGS, CM_HISTORY, CM_TEXT, CM_READ, CM_EDIT, CM_DELETE, CM_FORWARD, CM_PIN, CM_REACT, CM_READ_DATE,
               CM_FETCH, CM_PINNED, CM_MUTE, CM_SCOPE, CM_DIALOG_PIN, CM_PEER_INFO, CM_COUNTERS, CM_SEARCH, CM_COMMON,
               CM_RESOLVE, CM_INVITE, CM_JOIN };
struct Cmd {
    int type;
    int a;
    bool flag;
    PeerKey peer, peer2;
    char s1[PASS_LEN], s2[PASS_LEN];
    char* text;
    u8* data;
    u32 size;
    u64 token;
    FileRef file;
};

template <class T>
struct Ring {
    T* items[QUEUE];
    int head = 0, tail = 0;
    Spin lock;
    bool push(T* v) {
        lock.lock();
        int n = (tail + 1) % QUEUE;
        bool ok = n != head;
        if (ok) { items[tail] = v; tail = n; }
        lock.unlock();
        return ok;
    }
    T* pop() {
        lock.lock();
        T* v = nullptr;
        if (head != tail) { v = items[head]; head = (head + 1) % QUEUE; }
        lock.unlock();
        return v;
    }
};

struct Peer {
    PeerKey key;
    i64 access;
    char name[NAME_LEN];
    i64 photoId;
    int photoDc;
    bool group, channel, readOnly, contact, bot, verified;
    u8 status;
    int statusDate, members;
    int pts;                   // у канала свой счётчик обновлений
};

enum ReqType { R_NONE, R_REFRESH, R_CONFIG, R_SENDCODE, R_SIGNIN, R_SIGNUP, R_GETPW, R_CHECKPW, R_STATE, R_DIALOGS, R_HISTORY, R_SEND, R_READ, R_FILE, R_PART, R_MEDIA, R_EXPORT, R_IMPORT, R_LOGOUT, R_FILTERS, R_SELF, R_NOTIFY_GET, R_UPDATES, R_FETCH, R_PINNED, R_READDATE, R_IGNORE, R_DIFF, R_CHANDIFF, R_FULL_USER, R_FULL_CHAT, R_COUNTERS, R_SEARCH, R_COMMON, R_RESOLVE, R_INVITE, R_JOIN };
struct Req { u64 id; int link; int type; PeerKey peer; int a; u64 token; };

struct Link {
    Conn conn;
    Session sess;
    AuthKey key{};
    bool haveKey = false, ready = false, authed = false, importing = false;
    int delta = 0;
    u64 retryAt = 0;
    int fails = 0;       // неудачи подряд: от них пауза до следующей попытки и выбор адреса
    int pendSock = -1;   // соединение с чужим дата-центром ещё устанавливается
    u64 pendAt = 0;
    netlog::Trace pendTrace;   // журнал этой попытки, пока сокет не принят
};

struct Transfer {
    bool used;
    u64 token;
    FileRef f;
    u8* buf;
    u64 got, cap;
    int link;
    bool waitingLink;
    u64 next, done;      // следующее смещение и сколько байт уже пришло
    int inflight;
    bool eof;
    bool refreshing, refreshed;     // ссылка на файл протухла, спросили свежую
    int staleErrors;                // ответы на куски, ушедшие ещё со старой ссылкой
};

struct Upload {
    bool used;
    PeerKey peer;
    char name[FILE_NAME_LEN], mime[MIME_LEN];
    char* caption;
    u8* data;
    u32 size, sent;
    int part, total;
    i64 fileId;
    bool photo;
    bool voice;          // голосовое: атрибут audio с флагом voice
    int duration;        // секунды, для голосового
    u8 wave[64];         // волна: 100 значений по 5 бит
    int waveLen;
    u64 token;
    u64 lastAt;
};

struct State {
    bool inited = false;
    int apiId = 0;
    char apiHash[HASH_LEN] = {};
    int mainDc = 2;
    u32 ips[MAX_DC + 1] = {};
    Link links[MAX_DC + 1];
    Req reqs[MAX_REQ]{};
    Peer* peers = nullptr;
    Transfer xfer[MAX_TRANSFER]{};
    Upload up{};
    u64 upCancelled[UP_CANCELLED_N] = {};
    u32 upCancelNext = 0;
    int auth = AS_NEED_KEYS;
    char phone[PHONE_LEN] = {}, phoneHash[64] = {};
    int dialogsDate = 0, dialogsId = 0, dialogsFolder = 0, dialogsSeq = 0;
    PeerKey dialogsPeer;
    bool dialogsBusy = false, dialogsEnd = false, dialogsPending = false, reloadDialogs = false;
    u64 dialogsAt = 0;
    char selfPhone[32] = {}, selfUsername[48] = {};
    i64 selfId = 0;
    u8 pwBlob[PASS_LEN] = {};
    // Догон пропущенного. pts общий на личные чаты и обычные группы, date и qts нужны
    // серверу в запросе. pts == 0 значит, что отправной точки ещё нет.
    int pts = 0, qts = 0, updDate = 0;
    bool diffBusy = false, diffBoot = false, catchUpPending = false, applyingDiff = false, stateChanged = false;
    u64 diffAt = 0, lastDiffAt = 0, stateSaveAt = 0;
    i64 chanQueue[MAX_CHAN_QUEUE] = {};
    int chanHead = 0, chanCount = 0;
    bool chanBusy = false;
};

extern Ring<Cmd> g_cmds;
extern Ring<Event> g_events;
extern State* g;

void scopy(char* d, const char* s, int cap);
char* dupText(const char* s);
Cmd* newCmd(int type);
void pushCmd(Cmd* c);
void pushEvent(Event* e);
void emitUpload(u64 token, u32 state, int doneKb, int totalKb, const char* err);
Event* newEvent(int type);
void emitText(int type, const char* s, int a = 0);
Peer* findPeer(PeerKey k, bool create);
void putInputPeer(Out& o, PeerKey k);
u64 call(int link, const Out& q, int type, PeerKey peer = {}, int a = 0, u64 token = 0);
void emitMsg(Msg* m, int kind);

// entities.cpp
void readEntities(Msg& m, const Vec* v);
void putEntities(Out& o, const char* text, const TextSpan* spans, int n);

// client_updates.cpp
void noteUpdatePts(const Obj* u);
void noteUpdateDate(int date);
void enqueueChannel(i64 id);
int  newMessageKind();
void onDialogsRead();
void resetUpdates();
void updatesTick();
void updatesFailed(const Req& r, int code);
void updatesLost(const Req& r);
void onUpdatesState(const Obj* o);
bool updatesResult(const Req& r, const Obj* o);

// client_cmd.cpp
void putIds(Out& o, const int* ids, int n);
void putChannel(Out& o, PeerKey k);
void putScope(Out& o, int scope, PeerKey k);

// client_chat.cpp
void addPeers(const Obj* o);
void addUser(const Obj* u);
void addChat(const Obj* c);
void fillDialog(DialogInfo& info);        // имя, вид и фото чата из известных собеседников
PeerKey peerOf(const Obj* p);
Msg* buildMsg(const Obj* o);
void emitDialogs(const Obj* o);
void requestDialogs();
void restartDialogs();
void handleUpdates(const Obj* o);
void handleUpdate(const Obj* u);
void avatarOf(PeerKey k, FileRef& out);
void textCmd(int type, const char* a, const char* b);
bool handleChatCmd(Cmd* c);
bool chatResult(const Req& r, const Obj* o);
void startSession();

// client_info.cpp
bool handleInfoCmd(Cmd* c);
bool infoResult(const Req& r, const Obj* o);
void onFloodDialogs(int seconds);

// client_links.cpp
bool handleLinkCmd(Cmd* c);
bool linkResult(const Req& r, const Obj* o);
}

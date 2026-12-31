// ЫвакОС - Bluetooth: хост поверх HCI. Обычный Bluetooth и LE, сопряжение, клавиатуры и мыши.
//
// Модуль чистый: байты приходят и уходят через Io, время даёт вызывающий. Один поток, без
// блокировок. На хосте его гоняет tests/test_bt.cpp против чужого стека (tests/test_bt.py).
#pragma once
#include "../../types.h"

namespace yvak::net::bt {
constexpr int MAX_FOUND = 32, MAX_BONDS = 16, MAX_LINKS = 6, MAX_CHANNELS = 16, NAME = 64;
constexpr int MAX_PDU = 1704, OUR_MTU = 1024, NET_MTU = 1691, HID_DESC = 2048, MAX_REPORTS = 16;

enum Kind : u8 { CLASSIC, LE_PUBLIC, LE_RANDOM };
struct Addr {
    u8 b[6] = {};
    u8 kind = CLASSIC;
    bool le() const { return kind != CLASSIC; }
};
bool same(const Addr& a, const Addr& b);
constexpr u32 NOBODY = 0xFFFFFFFF;

enum class What : u8 { OTHER, KEYBOARD, MOUSE, GAMEPAD, AUDIO, PHONE, COMPUTER };

struct Found {
    Addr a;
    char name[NAME] = {};
    u32 cls = 0;                 // класс устройства, у LE - вид (appearance)
    bool hid = false, asked = false;
    i8 rssi = 0;
    u8 repeat = 1;
    u16 clock = 0;
    u64 seen = 0;
    What what() const;
};

// Знакомое устройство: то, что лежит в настройках.
struct Bond {
    bool used = false;
    Addr a;                      // постоянный адрес
    char name[NAME] = {};
    u32 cls = 0;
    u8 key[16] = {};             // ключ связи (обычный) или LTK
    u8 keyType = 0;
    u8 rand[8] = {}, irk[16] = {};
    u16 ediv = 0;
    bool hasIrk = false;
    // Ниже то, чего не было в первой записи файла: новые поля только в конец.
    bool net = false;            // подключать интернет телефона сам
    bool sms = false;            // показывать сообщения телефона
    u32 owner = NOBODY;          // кто сопрягал: сообщения телефона видит только он
    What what() const;
};

enum class Ask : u8 { NONE, CONFIRM, SHOW, ENTER };
struct Question { Ask kind = Ask::NONE; Addr a; u32 digits = 0; };

struct Io {
    void* ctx = nullptr;
    bool (*command)(void*, const u8*, int) = nullptr;
    bool (*acl)(void*, const u8*, int) = nullptr;
    void (*random)(u8*, int) = nullptr;
    void (*log)(const char*) = nullptr;
};

struct Events {
    virtual void changed() {}                                    // список, состояние или вопрос
    virtual void bondsChanged() {}
    virtual void hidOpen(int, const u8*, int) {}                 // связь, описание отчётов
    virtual void hidReport(int, const u8*, int) {}
    virtual void hidClosed(int) {}
};

// Всё, что живёт в каналах обычного Bluetooth, кроме ввода: музыка, сообщения, интернет.
// cid - наш номер канала. Каналы открываются только на шифрованной связи, исключение - SDP.
struct Upper {
    virtual bool accepts(int, u16) { return false; }              // связь, psm: пускать ли
    virtual void up(int) {}                                       // связь зашифрована, можно открывать
    virtual void down(int) {}
    virtual void opened(int, u16, u16, bool, u16) {}              // связь, cid, psm, открыли мы, сколько берёт за раз
    virtual void data(int, u16, const u8*, int) {}
    virtual void closed(int, u16, u16) {}                         // связь, cid, psm. Сюда же отказ
};

enum class Step : u8 { DOWN, CONNECTING, SECURING, ASKING, OPENING, READY };

struct Channel {
    bool used = false, ours = false, sentOk = false, gotOk = false, held = false, upper = false;
    u16 psm = 0, local = 0, remote = 0, mtu = 672;
    u8 id = 0;
    bool open() const { return used && sentOk && gotOk; }
};

struct Smp {
    u8 step = 0;
    bool sc = false, needEnter = false, accepted = false, gotConfirm = false;
    u8 method = 0;                                               // 0 без проверки, 1 сравнение, 2 показать, 3 ввести
    u8 preq[7] = {}, pres[7] = {};
    u8 tk[16] = {}, mine[16] = {}, theirs[16] = {}, confirm[16] = {};
    u8 secret[32] = {}, x[32] = {}, y[32] = {}, px[32] = {}, py[32] = {}, dh[32] = {};
    u8 mac[16] = {}, ltk[16] = {};
    u8 round = 0, waitKeys = 0;
    u32 passkey = 0;
};

struct Report { u16 value = 0, end = 0, cccd = 0, ref = 0; u8 id = 0, type = 0, props = 0; };
struct Gatt {
    u8 step = 0;
    u16 mtu = 23, from = 0, hidFrom = 0, hidTo = 0, map = 0;
    int at = 0, n = 0;
    Report r[MAX_REPORTS];
};

struct Link {
    bool used = false, incoming = false, encrypted = false, byUser = false, fresh = false, asked = false, peerNoIo = false, hidUp = false;
    Step step = Step::DOWN;
    u16 handle = 0xFFFF;
    Addr a;                      // адрес, с которым соединились
    int bond = -1;
    u64 since = 0;
    int inFlight = 0;
    u8 sig = 0;
    u16 nextCid = 0x40;
    u8 rx[MAX_PDU];
    int have = 0, need = 0;
    Channel ch[MAX_CHANNELS];
    Smp smp;
    Gatt gatt;
    u8 desc[HID_DESC];
    int descLen = 0;
    u8 cont[17] = {};            // продолжение ответа SDP
    char name[NAME] = {};
    u32 cls = 0;
};

class Host {
public:
    void begin(const Io& io, Events* ev, const char* name, u64 now);
    void stop();                                                  // адаптер вынули
    void event(const u8* p, int n, u64 now);
    void acl(const u8* p, int n, u64 now);
    void tick(u64 now);

    bool ready() const { return ready_; }
    const u8* address() const { return me_; }
    bool le() const { return leOk_; }

    void search(bool on);
    bool searching() const { return search_; }
    int foundCount() const { return nFound_; }
    const Found& found(int i) const { return found_[i]; }

    void loadBond(const Bond& b);
    const Bond& bond(int i) const { return bonds_[i]; }          // used == false - пусто
    void connect(const Addr& a);                                  // незнакомое ещё и сопрягается
    void disconnect(const Addr& a);
    void forget(const Addr& a);
    Step step(const Addr& a) const;

    // --- для Upper ---
    void setUpper(Upper* u) { up_ = u; }
    u16  openChannel(int link, u16 psm);                          // cid или 0
    bool sendTo(int link, u16 cid, const u8* p, int n);
    void closeChannel(int link, u16 cid);
    int  room() const { return OUTS - oCount_; }                  // свободных мест в очереди
    const Link& link(int i) const { return links_[i]; }
    void setBondNet(int bond, bool on);
    void setBondSms(int bond, bool on);
    void setOwner(u32 uid) { owner_ = uid; }                      // кому достанется новое устройство

    const Question& question() const { return ask_; }
    void answer(bool yes, u32 digits = 0);
    const char* lastError() const { return error_; }

private:
    struct Cmd { u16 len = 0; u8 d[258]; };
    struct Out { u16 handle = 0; u16 len = 0, sent = 0; u8 d[MAX_PDU]; };
    static constexpr int CMDS = 32, OUTS = 48;

    // hci.cpp
    void cmd(u16 op, const u8* p = nullptr, int n = 0);
    void pump();
    void commandDone(u16 op, const u8* p, int n);
    void commandFailed(u16 op, u8 status);
    void onInquiry(u8 code, const u8* p, int n);
    void onAdvert(const u8* p, int n);
    void onConnected(const u8* p, int n, bool le);
    void onDisconnected(u16 handle, u8 reason);
    void onLeMeta(const u8* p, int n);
    void onSecurity(u8 code, const u8* p, int n);
    void onEncrypted(Link& l, bool on);
    void dial(const Addr& a, bool byUser);
    void scanLe(bool on, bool active);
    void background();
    Found* note(const Addr& a);
    int  bondOf(const Addr& a) const;
    int  keepBond(Link& l, const Addr& a);
    Link* linkBy(u16 handle);
    Link* linkBy(const Addr& a);
    const Link* linkBy(const Addr& a) const;
    Link* newLink(const Addr& a);
    void hangUp(Link& l, u8 reason = 0x13);
    void drop(Link& l);
    void fail(Link& l, const char* why);
    void setAsk(Ask k, const Addr& a, u32 digits);
    void say(const char* text);
    int  index(const Link& l) const { return (int)(&l - links_); }

    // l2cap.cpp
    bool send(Link& l, u16 cid, const u8* p, int n);
    void onPdu(Link& l, u16 cid, const u8* p, int n);
    void onSignal(Link& l, const u8* p, int n);
    void onLeSignal(Link& l, const u8* p, int n);
    void signal(Link& l, u8 code, u8 id, const u8* p, int n);
    Channel* open(Link& l, u16 psm);
    Channel* channel(Link& l, u16 local);
    Channel* byPsm(Link& l, u16 psm, bool ours);
    void accept(Link& l, Channel& c);
    void configure(Link& l, Channel& c);
    void channelOpen(Link& l, Channel& c);
    void channelData(Link& l, Channel& c, const u8* p, int n);
    void releaseHeld(Link& l);
    void gone(Link& l, Channel& c);
    void redial();
    void later(int bond, bool lost);

    // hid.cpp
    void startProfiles(Link& l);
    void askHidDescriptor(Link& l, Channel& c);
    void onSdp(Link& l, Channel& c, const u8* p, int n);
    void onSdpRequest(Link& l, Channel& c, const u8* p, int n);
    void hidReady(Link& l);

    // smp.cpp
    void smpStart(Link& l);
    void onSmp(Link& l, const u8* p, int n);
    void smpAnswer(Link& l, bool yes, u32 digits);
    void smpFail(Link& l, u8 reason, const char* why);
    void smpMethod(Link& l);
    void smpConfirm(Link& l);
    void smpDhCheck(Link& l);
    void smpDone(Link& l);
    void leEncrypt(Link& l, const u8 key[16], const u8 rand[8], u16 ediv);

    // gatt.cpp
    void gattStart(Link& l);
    void onAtt(Link& l, const u8* p, int n);
    void gattNext(Link& l);
    void gattError(Link& l);

    Io io_;
    Events* ev_ = nullptr;
    Upper* up_ = nullptr;
    u32 owner_ = NOBODY;
    u64 redialAt_[MAX_BONDS] = {};                                // когда звать знакомого самим, 0 - не звать
    u8 tries_[MAX_BONDS] = {};
    char name_[NAME] = {};
    bool on_ = false, ready_ = false, leOk_ = false, ssp_ = false;
    u8 me_[6] = {};
    u64 now_ = 0;

    Cmd cmds_[CMDS];
    int cHead_ = 0, cCount_ = 0, cCredit_ = 1;
    u16 cWait_ = 0;
    u64 cSince_ = 0;
    Out outs_[OUTS];
    int oHead_ = 0, oCount_ = 0;
    int aclLen_ = 0, aclFree_ = 0, leLen_ = 0, leFree_ = 0;
    bool leShared_ = true;

    bool search_ = false, inquiry_ = false, scanning_ = false, scanActive_ = false, dialing_ = false;
    bool scanWanted_ = false, scanWantedActive_ = false;
    u64 searchEnd_ = 0;
    Found found_[MAX_FOUND];
    int nFound_ = 0;
    Bond bonds_[MAX_BONDS];
    Link links_[MAX_LINKS];
    Question ask_;
    char error_[192] = {};
};
}

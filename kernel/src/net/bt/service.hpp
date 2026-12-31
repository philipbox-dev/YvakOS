// ЫвакОС - Bluetooth в системе: свой поток, очереди к USB, знакомые устройства в /etc/bluetooth.conf.
#pragma once
#include "host.hpp"
#include "messages.hpp"
#include "music.hpp"

namespace yvak::net::bt::service {
// --- для настроек и команд ---
struct Item {
    Addr a;
    char name[NAME] = {};
    What what = What::OTHER;
    Step step = Step::DOWN;
    bool known = false, input = false;      // input - умеет клавиатуру или мышь
    i8 rssi = 0;
    // Только для подключённых: что устройство умеет и что из этого включено.
    bool canNet = false, canSms = false, net = false, sms = false, netUp = false;
    bool mine = false;                      // сопрягал тот, кто сейчас вошёл: сообщения видит только он
    Messages::State box = Messages::State::OFF;
};
constexpr int MAX_ITEMS = MAX_BONDS + MAX_FOUND;
struct View {
    bool present = false, on = true, ready = false, searching = false;
    char state[160] = {}, error[192] = {};
    Question ask;
    char askName[NAME] = {};
    int n = 0;
    Item item[MAX_ITEMS];                   // сначала знакомые, потом найденные
};
void view(View& v);
yvak::u32 version();                        // растёт с каждым изменением
bool present();
bool connected();                           // есть хоть одно устройство на связи
bool usable();                              // адаптер есть и включён

// Кто сейчас за компьютером. Новые устройства записываются на него, чужие сообщения не показываются.
void setUser(const char* login);            // пустая строка - никто не вошёл
void setNet(const Addr& a, bool on);        // интернет телефона, запоминается
void setSms(const Addr& a, bool on);        // сообщения телефона, запоминается
struct Inbox {
    bool any = false, sending = false;      // any - телефон с сообщениями на связи
    Messages::State state = Messages::State::OFF;
    char name[NAME] = {};
    int n = 0, sent = 0;
    yvak::u32 version = 0, fresh = 0;
    Sms sms[Messages::KEEP];
};
void inbox(Inbox& b);
void openSms(const char* handle);
bool sendSms(const char* number, const char* text);

void setOn(bool on);
void search(bool on);
void connect(const Addr& a);
void disconnect(const Addr& a);
void forget(const Addr& a);
void answer(bool yes, yvak::u32 digits = 0);

// Музыка по Bluetooth: телефон играет через компьютер или компьютер в наушники.
struct Media {
    bool up = false, receive = false;       // receive - звук идёт с устройства к нам
    bool playing = false, controls = false; // controls - устройство слушается кнопок
    char name[NAME] = {}, title[128] = {}, artist[128] = {};
};
void media(Media& m);
bool press(u8 key);                         // avrcp::Key, нажать на устройстве
void setOurs(const char* title, bool playing);   // что играет у нас: видно на наушниках

const char* whatName(What w);
const char* whatIcon(What w);
const char* stepName(Step s, bool known);

// --- для драйверов USB: зовёт поток своего контроллера ---
enum class Packet : u8 { COMMAND = 1, ACL = 2, EVENT = 4, FIRMWARE = 5 };   // FIRMWARE - команда через объёмную точку
struct Adapter { yvak::u16 vid = 0, pid = 0, rev = 0; const char* bus = ""; };
bool plug(const Adapter& a);                // false - один адаптер уже работает
void unplug();
void received(Packet kind, const u8* p, int n);
bool loading();                             // грузится прошивка: по объёмной точке идут события
bool waiting();                             // есть что отправить
int  take(Packet& kind, u8* out, int cap);  // следующий пакет, 0 - нет
}

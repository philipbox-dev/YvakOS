// ЫвакОС - Bluetooth: справочник служб (SDP). Рассказываем о своих и спрашиваем чужие.
#pragma once
#include "../../types.h"

namespace yvak::net::bt::sdp {
constexpr int MNS_CHANNEL = 4;                              // сюда телефон стучится с новыми сообщениями
constexpr int MAX_REQUEST = 64, MAX_ANSWER = 900, MAX_BOXES = 4;

struct Services {
    struct Box { u8 channel = 0, id = 0, types = 0; };      // types: 1 почта, 2 и 4 СМС, 8 ММС
    Box box[MAX_BOXES];                                     // сообщения (MAP)
    int boxes = 0;
    u8 contacts = 0;                                        // канал телефонной книги (PBAP)
    bool source = false, sink = false;                      // отдаёт музыку, принимает музыку
    bool target = false;                                    // слушается кнопок плеера
    bool net = false;                                       // раздаёт интернет
};

// Ответ на чужой запрос. mtu - сколько влезет в один пакет. 0 - отвечать нечем.
int answer(const u8* req, int n, u8* out, int mtu);

class Query {
public:
    int  start(u8* out);                                    // длина запроса
    // Разбирает ответ. Больше нуля - следующий запрос лежит в out, 0 - всё, services() готов.
    int  feed(const u8* p, int n, u8* out);
    const Services& services() const { return s_; }
private:
    int request(u8* out);
    void parse();
    Services s_;
    u8 d_[8192];
    int have_ = 0;
    u8 cont_[17] = {};
    u8 tid_ = 0;
};
}

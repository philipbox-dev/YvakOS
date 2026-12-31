// ЫвакОС - разговор с принтером: поиск по сети, что умеет, отправка работы. Блокирует
// поток, поэтому зовут только из фоновых работ (bgjob.hpp).
#pragma once
#include "../doc/pdf.hpp"
#include "../types.h"

namespace yvak::desk::printer {
struct Address { char name[96]; char url[128]; };          // url: адрес:порт/путь
struct Caps {
    bool ok = false, pwg = false, duplex = false, color = false, sgray = false, black = false, a4 = false, letter = false;
    int dpi = 0, toner = -1;
    char back[16] = "normal";                              // как ждёт оборот листа
    char name[96] = "", trouble[96] = "";                  // trouble - что мешает печатать, по-русски
    char error[96] = "";
};
struct Order { int copies = 1; bool duplex = false, color = false; const int* pages = nullptr; int count = 0; const char* name = ""; };
struct Progress { volatile bool stop = false; volatile bool hurry = false; volatile int page = 0; volatile int job = 0; volatile bool sent = false; char note[96] = ""; };

bool parseAddress(const char* s, Address& a);              // "192.168.1.5", "ipp://host:631/ipp/print"
int  discover(Address* out, int cap, int ms);
bool caps(const Address& a, Caps& c);
// Пустая строка - напечатано, иначе причина.
const char* send(const Address& a, const Caps& c, doc::pdf::Document& d, const Order& o, Progress& p);
}

// ЫвакОС - очередь событий сенсорного экрана и абсолютных указателей. Драйвер USB кладёт,
// оконный менеджер забирает и сам решает, что есть касание, долгое нажатие или перенос.
#pragma once
#include "../types.h"

namespace yvak::touch {
struct Event {
    bool pointer = false;   // абсолютный указатель с настоящими кнопками, без жестов
    bool down = false;      // палец на экране (у указателя - левая кнопка)
    yvak::u8 buttons = 0;   // у указателя: биты левой, правой, средней
    yvak::i8 wheel = 0;
    yvak::u16 x = 0, y = 0; // 0..65535 по экрану
};

void push(const Event& e);
bool poll(Event& out);
bool present();           // было ли хоть одно сенсорное устройство
void setPresent();
yvak::u32 count();        // событий с запуска, для отладки
yvak::u32 downs();        // сколько раз палец (или кнопка указателя) опустился
// Калибровка: сначала обмен осей, потом отражения. Рамки на панелях бывают поставлены
// зеркально или повёрнуто относительно матрицы.
void setTransform(bool swapXY, bool invX, bool invY);
// Точная калибровка по четырём точкам (после обмена осей): сырые значения, которые
// дали касания на 10% и 90% ширины и высоты экрана. on = false - без поправки.
void setCalibration(bool on, yvak::u16 x10, yvak::u16 x90, yvak::u16 y10, yvak::u16 y90);
void apply(yvak::u16& x, yvak::u16& y);
// Без калибровки, только обмен осей: для самого калибровщика.
void applySwapOnly(yvak::u16& x, yvak::u16& y);

// Все касания по отдельности, для рисования несколькими пальцами или стилусами.
// Координаты сырые (0..65535 устройства), калибровку применяет читатель (apply).
struct Contact {
    yvak::u8 dev = 0;       // какая рамка
    yvak::u8 id = 0;        // номер касания внутри рамки
    bool down = false;      // false - касание закончилось
    yvak::u16 x = 0, y = 0;
};
void pushContact(const Contact& c);
bool pollContact(Contact& out);
// Пока никто не попросил поток, он не копится (wantContacts включает его насовсем).
void wantContacts();
bool contactsWanted();
// То же для жестов оконного менеджера, своя очередь.
void wantGestureContacts();
bool pollGestureContact(Contact& out);
}

// ЫвакОС - Ывак Connect: телефон управляет компьютером, видит экран, шлёт файлы, звук и картинку.
// Протокол в net/link_proto.hpp, описание в docs/connect.md.
//
// Порт открыт, только если Connect включён и есть хоть один привязанный телефон либо открыто
// окно привязки. До проверки ключа ни одна команда не разбирается.
#pragma once
#include "desk.hpp"

namespace yvak::desk::connect {
constexpr int MAX_PHONES = 12;
// Что сейчас идёт между телефоном и компьютером, биты.
enum Busy : u8 { SCREEN_OUT = 1, SOUND_OUT = 2, SCREEN_IN = 4, SOUND_IN = 8, CAM_OUT = 16, MIC_OUT = 32 };
struct Phone { char name[64]; u8 id[16]; u32 seen; bool online; u8 busy; };

void tick();                            // поток интерфейса, каждый проход
bool enabled();
void setEnabled(bool on);
bool listening();                       // порт открыт
u32  version();                         // меняется, когда есть что перерисовать

int  phones(Phone* out, int max);
void forget(int i);

// Привязка: одноразовый ключ живёт, пока открыто окно. out - ссылка для QR.
bool pairStart(char* out, int cap);
void pairStop();
bool pairing();


bool anyOnline();
bool watching(bool cam);                // телефон смотрит камеру (true) или слушает микрофон (false)
u8   busy();                            // по всем телефонам сразу
const char* busyText(u8 bit);           // одним предложением, для человека
const char* busyIcon(u8 bit);
bool sendFile(const char* path);        // телефон сам заберёт файл

// Картинка с телефона. false - нового кадра нет.
bool phoneScreen(Surface& out, u32& seq, char* name, int cap);
bool phoneScreenOn();
void phoneScreenClose();
}

// ЫвакОС - старые русские кодировки: Windows-1251, KOI8-R и DOS 866 в UTF-8. Нужно
// Блокноту, чтобы открывать тексты из Windows и с дискет без кракозябр. Обратно не
// перекодирую: сохраняется всё в UTF-8.

#pragma once
#include "../types.h"

namespace yvak::codepage {
enum Encoding { UTF8, CP1251, KOI8R, CP866, ENCODING_COUNT };

const char* name(Encoding e);
bool isUtf8(const u8* s, int n);
// Какая кодировка вероятнее: UTF-8, если текст ей подходит, иначе по частоте букв.
Encoding guess(const u8* s, int n);
// Сколько байт займёт текст в UTF-8.
int utf8Size(const u8* s, int n, Encoding e);
// Перекодирует в out (без нуля в конце); символ, который не влез целиком, отбрасывается.
int toUtf8(const u8* s, int n, Encoding e, char* out, int cap);
}

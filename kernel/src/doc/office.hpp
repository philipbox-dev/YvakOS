// ЫвакОС - чтение чужих документов: Word, Excel, PowerPoint (старые и новые), OpenDocument,
// RTF, EPUB, FB2, CSV, Markdown. На выходе текст с оформлением для окна (YKTX).
#pragma once
#include "rich.hpp"

namespace yvak::doc {
struct Result {
    const char* kind = "";      // что это было: "Word 97-2003"
    const char* error = nullptr;
    int  cols = 0;              // ширина самой широкой таблицы в буквах
    bool cutShort = false;      // документ показан не целиком
};
// Открывается ли файл с таким именем как документ.
bool knownName(const char* name);
// YKTX в новом буфере из кучи (освобождать heap::kfree) или nullptr, причина в r.error.
u8* convert(const u8* d, u64 n, const char* name, u64& outLen, Result& r);

// Обратно: YKTX в docx. Буфер из кучи.
u8* toDocx(const u8* yktx, u64 n, u64& outLen);
}

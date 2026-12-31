// ЫвакОС - сохранение документа в PDF, лист A4. Общее для "Текста" и "Редактора".
#pragma once
#include "desk.hpp"
#include "../ui/richtext.hpp"

namespace yvak::desk {
// Собрать документ в памяти, освобождать freeBytes. nullptr - пусто или нет памяти.
u8* richToPdf(RichEdit& ed, const char* title, u64& len);
u8* plainToPdf(const char* text, int n, const char* title, u64& len);
// Спросить имя и записать. source - путь исходного файла (может быть пустым), name - имя без пути.
void savePdfDialog(Window* owner, RichEdit& ed, const char* source, const char* name);
// То же для простого текста: моноширинный шрифт, перенос по ширине листа.
void savePlainPdfDialog(Window* owner, const char* text, int len, const char* source, const char* name);
}

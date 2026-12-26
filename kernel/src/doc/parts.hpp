// ЫвакОС - внутреннее для разбора документов: кто какой формат читает.
#pragma once
#include "office.hpp"

namespace yvak::doc {
constexpr int SHEET_WIDTH = 150;
struct Ctx { Rich& o; Result& r; };

bool readZip(Ctx& c, const u8* d, u64 n);
bool readFlatOdf(Ctx& c, const Text& t);           // .fodt: тот же OpenDocument одним файлом
bool readDoc(Ctx& c, const u8* d, u64 n);
bool readXls(Ctx& c, const u8* d, u64 n);
bool readPpt(Ctx& c, const u8* d, u64 n);
bool readRtf(Ctx& c, const u8* d, u64 n);
bool readFb2(Ctx& c, const char* s, u64 n);
bool readCsv(Ctx& c, const char* s, u64 n, bool tabs);
void readMarkdown(Ctx& c, const char* s, u64 n);
void readHtml(Ctx& c, const char* s, u64 n);

// Однобайтные кодировки: 1251, 1252, 866, 20866.
u32  byteToCp(int codepage, u8 b);
// Привести текст к UTF-8 по BOM, по записи encoding= и, если надо, угадав cp1251.
void toUtf8(const u8* d, u64 n, Text& out);

// Число ячейки по формату Excel: номер встроенного формата или строка своего.
void formatCell(double v, int id, const char* custom, bool base1904, Text& out);
double parseDouble(const char* s);

inline void drawTable(Ctx& c, Table& t) { int w = t.render(c.o); if (w > c.r.cols) c.r.cols = w; }
}

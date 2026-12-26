// ЫвакОС - сжатый корень Linux (tools/packroot.py, файл linux/root.ylx на разделе EFI)
// как том только для чтения. Данные берутся из файла другого тома (раздел EFI), поток
// разбит на куски по 128 КБ, недавние распакованные куски держатся в памяти.
#pragma once
#include "vol.hpp"

namespace yvak::packvol {
// backing и файл в нём (loc, size из vol::Entry). Том backing дальше принадлежит
// возвращённому. nullptr - не YLX1 или не хватило памяти.
vol::Volume* open(vol::Volume* backing, yvak::u64 loc, yvak::u64 size);
}

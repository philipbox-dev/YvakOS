// ЫвакОС - сжатые ресурсы в образе ядра (tools/packasset.py): "YZ1\0", размер u64, deflate.
#pragma once
#include "../types.h"

namespace yvak::ui {
// Отдаёт распакованные данные и их размер. Несжатый блок отдаётся как есть, сжатый
// распаковывается в кучу один раз за запуск. nullptr - не хватило памяти или блок битый.
const u8* unpackAsset(const u8* start, const u8* end, u64& size);
}

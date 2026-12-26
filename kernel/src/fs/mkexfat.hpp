// ЫвакОС - создание пустой файловой системы exFAT (раздел данных при установке).
// Без зависимостей от ядра: пишет через переданную функцию, поэтому проверяется на
// хосте настоящим fsck.exfat (tests/test_mkexfat.cpp).
#pragma once
#include "../types.h"

namespace yvak::mkexfat {
// Записать count секторов по 512 байт с номера lba (внутри раздела). false - ошибка.
using WriteFn = bool (*)(void* ctx, yvak::u64 lba, const void* buf, yvak::u32 count);

struct Params {
    yvak::u64 sectors = 0;          // размер раздела в секторах по 512
    yvak::u64 partitionOffset = 0;  // первый сектор раздела на диске (для поля в загрузочном секторе)
    const char* label = "YVAKDATA"; // до 11 букв, ASCII
    yvak::u32 serial = 0x59564B21;
};

// Размер кластера по размеру раздела, как у Windows: до 256 МБ - 4 КБ, до 32 ГБ - 32 КБ, дальше 128 КБ.
yvak::u32 clusterSectors(yvak::u64 sectors);
bool format(const Params& p, WriteFn write, void* ctx);
}

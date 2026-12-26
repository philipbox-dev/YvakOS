// ЫвакОС - распаковка ресурсов ядра.
//
// Шрифт интерфейса, значки и Unifont лежали в ядре как есть: 43 МБ из 64. Всё это при
// каждом старте читала с флешки прошивка UEFI, а она по USB читает медленно. В deflate
// они весят 7 МБ, а распаковка у нас идёт около 570 МБ/с, это меньше десятой секунды.
#include "packed.hpp"
#include "core.hpp"
#include "image.hpp"

namespace yvak::ui {
const u8* unpackAsset(const u8* start, const u8* end, u64& size) {
    u64 n = (u64)(end - start);
    if (n < 12 || start[0] != 'Y' || start[1] != 'Z' || start[2] != '1' || start[3] != 0) {
        size = n;
        return start;
    }
    u64 raw = 0;
    for (int i = 0; i < 8; ++i) raw |= (u64)start[4 + i] << (8 * i);
    auto* out = static_cast<u8*>(allocBytes(raw));
    if (!out) return nullptr;
    u64 written = 0;
    if (!inflateRaw(start + 12, n - 12, out, raw, written) || written != raw) {
        freeBytes(out);
        return nullptr;
    }
    size = raw;
    return out;
}
}

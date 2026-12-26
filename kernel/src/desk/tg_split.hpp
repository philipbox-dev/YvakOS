// ЫвакОС - длинное сообщение Телеграма режется на части. Отдельно ради теста без ядра.
#pragma once

namespace yvak::desk {
// Сколько байт текста уходит в очередную часть. Предел в единицах UTF-16, как считает
// сервер: символ за пределами BMP стоит две. Режем по строке или пробелу, если такое место
// есть во второй половине части, иначе слово пришлось бы рвать почти на каждом куске.
inline unsigned splitChunk(const char* s, unsigned maxUnits) {
    unsigned at = 0, units = 0, lastLine = 0, lastSpace = 0;
    while (s[at]) {
        unsigned char c = (unsigned char)s[at];
        unsigned bytes = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        unsigned cost = bytes == 4 ? 2 : 1;
        if (units + cost > maxUnits) break;
        for (unsigned k = 1; k < bytes; ++k) if (!s[at + k]) return at + k;
        units += cost;
        at += bytes;
        if (units * 2 >= maxUnits) {
            if (c == '\n') lastLine = at;
            else if (c == ' ') lastSpace = at;
        }
    }
    if (!s[at]) return at;
    return lastLine ? lastLine : lastSpace ? lastSpace : at;
}
}

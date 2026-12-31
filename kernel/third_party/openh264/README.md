# openh264

Декодер H.264 от Cisco, https://github.com/cisco/openh264, версия 2.6.0.
Лицензия BSD, файл `LICENSE`. Код чужой и не правился.

Взяты `codec/api`, `codec/common`, `codec/decoder` и для записи экрана
`codec/encoder`, `codec/processing` (без ARM, MIPS и LoongArch). Из сборки исключены `WelsThreadLib.cpp` и
`crt_util_safe_x.cpp` - вместо них `../openh264_compat/yvak_wels.cpp`:
в ядре нет потоков и файлов, декодер и кодировщик работают в один поток.
Ассемблер собирается nasm, AVX2 выключен: ядро сохраняет состояние
сопроцессора через `fxsave`, регистров ymm в нём нет.

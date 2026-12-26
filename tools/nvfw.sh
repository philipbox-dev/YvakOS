#!/bin/sh
# Прошивки NVIDIA GSP 570.144 из linux-firmware хоста в папку $1 (для раздела EFI).
# Раскладка: <чип>/booter_load, booter_unload, bootloader; gsp-570.144.bin общий для
# Ampere и Ada (в linux-firmware у Ada это ссылка на ga102). Лицензия кладётся рядом.
# Нет linux-firmware - тихо ничего не кладём: система работает, второй монитор нет.
set -e
OUT=$1
SRC=${NVFW_SRC:-/usr/lib/firmware/nvidia}
VER=570.144
CHIPS="ga102 ga103 ga104 ga106 ga107 ad102 ad103 ad104 ad106 ad107"
[ -d "$SRC/ga102/gsp" ] || { echo "nvfw: нет $SRC, прошивки NVIDIA не кладу"; exit 0; }
unpack() { # файл.bin[.zst|.xz] -> $2
    if [ -f "$1.zst" ]; then zstd -q -d -f "$1.zst" -o "$2"
    elif [ -f "$1.xz" ]; then xz -d -c "$1.xz" > "$2"
    elif [ -f "$1" ]; then cp -fL "$1" "$2"
    else return 1; fi
}
rm -rf "$OUT"; mkdir -p "$OUT"
unpack "$SRC/ga102/gsp/gsp-$VER.bin" "$OUT/gsp-$VER.bin"
for c in $CHIPS; do
    mkdir -p "$OUT/$c"
    for f in booter_load booter_unload bootloader; do
        unpack "$SRC/$c/gsp/$f-$VER.bin" "$OUT/$c/$f-$VER.bin" || true
    done
done
for l in /usr/share/licenses/linux-firmware-nvidia/LICENCE.nvidia "$SRC/../LICENCE.nvidia"; do
    [ -f "$l" ] && { cp -f "$l" "$OUT/LICENCE.nvidia"; break; }
done
echo "nvfw: $(du -sh "$OUT" | cut -f1) в $OUT"

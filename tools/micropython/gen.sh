#!/bin/sh
# Пересобрать пакет MicroPython для ядра: kernel/third_party/micropython.
# Берёт исходники нужной версии с GitHub, генерирует таблицы строк (qstr) под
# нашу конфигурацию и кладёт только то, что компилируется в ядро.
set -e
VER=v1.29.0
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
git clone -q --depth 1 --branch $VER https://github.com/micropython/micropython.git "$WORK/mp"
# Свои правки поверх MicroPython (кириллица в upper/lower и т.п.).
for p in "$HERE"/patches/*.patch; do patch -s -d "$WORK/mp" -p1 < "$p"; done
mkdir -p "$WORK/yv/port"
cp "$HERE/mpconfigport.h" "$WORK/yv/"
cp "$HERE"/port/*.h "$WORK/yv/port/"
EXT="extmod/modjson.c extmod/modre.c extmod/modrandom.c extmod/modtime.c extmod/modheapq.c extmod/modbinascii.c"
cat > "$WORK/yv/Makefile" <<MK
MICROPYTHON_TOP = ../mp
PACKAGE_DIR = out
SRC_QSTR += $EXT $HERE/modyvak.c $HERE/port/yvak_port.c
include \$(MICROPYTHON_TOP)/ports/embed/embed.mk
MK
make -C "$WORK/yv" -s
# Свои патчи делают дерево "грязным": в sys.version это не нужно.
sed -i 's/-dirty//g' "$WORK/yv/out/genhdr/mpversion.h"
OUT="$ROOT/kernel/third_party/micropython"
rm -rf "$OUT"
mkdir -p "$OUT/extmod" "$OUT/shared/timeutils" "$OUT/shared/readline" "$OUT/lib/re1.5"
cp -r "$WORK/yv/out/py" "$WORK/yv/out/genhdr" "$WORK/yv/out/port" "$WORK/yv/out/shared" "$OUT/"
for f in $EXT; do cp "$WORK/mp/$f" "$OUT/extmod/"; done
cp "$WORK/mp/extmod/modtime.h" "$OUT/extmod/"
cp "$WORK/mp/extmod/modplatform.h" "$WORK/mp/extmod/misc.h" "$OUT/extmod/" 2>/dev/null || true
cp "$WORK/mp/shared/timeutils/timeutils.c" "$WORK/mp/shared/timeutils/timeutils.h" "$OUT/shared/timeutils/"
cp "$WORK/mp/shared/readline/readline.h" "$OUT/shared/readline/"
cp "$WORK/mp/lib/re1.5/"*.c "$WORK/mp/lib/re1.5/"*.h "$OUT/lib/re1.5/"
cp "$HERE/mpconfigport.h" "$OUT/"
cp "$HERE"/port/*.h "$HERE"/port/*.c "$HERE/modyvak.c" "$OUT/port/"
rm -f "$OUT/port/embed_util.c" "$OUT/port/mphalport.c"
cp "$WORK/mp/LICENSE" "$OUT/LICENSE"
echo "$VER" > "$OUT/VERSION"
echo "MicroPython $VER -> $OUT"

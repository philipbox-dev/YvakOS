#!/bin/sh
# Сборка yx11 для корня Debian (как linux/ywpe/build.sh: заголовки и библиотеки из
# сборочного корня, не из системы).
#   SYSROOT=~/.cache/yvakos-lx/apps-build sh linux/yx11/build.sh build/yx11
set -e
SR=${SYSROOT:?укажите SYSROOT}
OUT=${1:-yx11}
DIR=$(dirname "$0")
ML=usr/lib/x86_64-linux-gnu
gcc -O2 -Wall --sysroot="$SR" -B"$SR/$ML" -L"$SR/$ML" -Wl,-rpath-link,"$SR/$ML" \
    -I"$DIR/../../kernel/src/lx" -isystem "$SR/usr/include/x86_64-linux-gnu" \
    -o "$OUT" "$DIR/yx11.c" -lX11 -lXdamage -lXfixes -lXtst -lXext
echo "собрано: $OUT"

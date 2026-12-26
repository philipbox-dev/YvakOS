#!/bin/sh
# Сборка yplay для корня Debian: FFmpeg (libavformat, libavcodec, libswscale, libswresample)
# из сборочного корня tools/webkitroot.py.
#   SYSROOT=~/.cache/yvakos-lx/webkit-sysroot sh linux/yplay/build.sh build/yplay
set -e
SR=${SYSROOT:?укажите SYSROOT}
OUT=${1:-yplay}
DIR=$(dirname "$0")
ML=usr/lib/x86_64-linux-gnu
gcc -O2 -Wall -Wextra --sysroot="$SR" -B"$SR/$ML" -L"$SR/$ML" -Wl,-rpath-link,"$SR/$ML" \
    -I"$DIR/../../kernel/src/lx" -isystem "$SR/usr/include/x86_64-linux-gnu" \
    -o "$OUT" "$DIR/yplay.c" \
    -lavformat -lavcodec -lswscale -lswresample -lavutil
echo "собрано: $OUT"

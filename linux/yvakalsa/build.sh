#!/bin/sh
# Сборка модуля ALSA "yvak" для корня Debian (как linux/yvaksink/build.sh).
#   SYSROOT=~/.cache/yvakos-lx/apps-build sh linux/yvakalsa/build.sh libasound_module_pcm_yvak.so
set -e
SR=${SYSROOT:?укажите SYSROOT}
OUT=${1:-libasound_module_pcm_yvak.so}
DIR=$(dirname "$0")
ML=usr/lib/x86_64-linux-gnu
gcc -O2 -Wall -shared -fPIC -DPIC --sysroot="$SR" -B"$SR/$ML" -L"$SR/$ML" -Wl,-rpath-link,"$SR/$ML" \
    -I"$DIR/../../kernel/src/lx" -isystem "$SR/usr/include/x86_64-linux-gnu" \
    -o "$OUT" "$DIR/pcm_yvak.c" -lasound
echo "собрано: $OUT"

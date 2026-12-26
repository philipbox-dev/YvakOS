#!/bin/sh
# Модуль GStreamer yvaksink для корня Debian (кладётся в usr/lib/x86_64-linux-gnu/gstreamer-1.0).
#   SYSROOT=build/debsysroot sh linux/yvaksink/build.sh build/libgstyvaksink.so
set -e
SR=${SYSROOT:?укажите SYSROOT}
OUT=${1:-libgstyvaksink.so}
DIR=$(dirname "$0")
ML=usr/lib/x86_64-linux-gnu
gcc -O2 -Wall -shared -fPIC --sysroot="$SR" -B"$SR/$ML" -L"$SR/$ML" -Wl,-rpath-link,"$SR/$ML" \
    -I"$DIR/../../kernel/src/lx" -isystem "$SR/usr/include/x86_64-linux-gnu" \
    -I"$SR/usr/include/gstreamer-1.0" -I"$SR/usr/include/glib-2.0" -I"$SR/$ML/glib-2.0/include" \
    -DPACKAGE='"yvaksink"' \
    -o "$OUT" "$DIR/yvaksink.c" \
    -lgstaudio-1.0 -lgstbase-1.0 -lgstreamer-1.0 -lgobject-2.0 -lglib-2.0
echo "собрано: $OUT"

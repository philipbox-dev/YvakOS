#!/bin/sh
# Сборка ywpe для корня Debian: gcc этой машины, но заголовки и библиотеки из сборочного
# корня (tools/debroot.py с пакетами -dev), чтобы не зацепить свежий glibc системы.
#   SYSROOT=build/debsysroot sh linux/ywpe/build.sh build/ywpe
set -e
SR=${SYSROOT:?укажите SYSROOT}
OUT=${1:-ywpe}
DIR=$(dirname "$0")
ML=usr/lib/x86_64-linux-gnu
gcc -O2 -Wall --sysroot="$SR" -B"$SR/$ML" -L"$SR/$ML" -Wl,-rpath-link,"$SR/$ML" \
    -I"$DIR/../../kernel/src/lx" -isystem "$SR/usr/include/x86_64-linux-gnu" \
    -I"$SR/usr/include/wpe-webkit-2.0" -I"$SR/usr/include/wpe-1.0" -I"$SR/usr/include/wpe-fdo-1.0" \
    -I"$SR/usr/include/glib-2.0" -I"$SR/$ML/glib-2.0/include" -I"$SR/usr/include/libsoup-3.0" \
    -o "$OUT" "$DIR/ywpe.c" \
    -lWPEWebKit-2.0 -lWPEBackend-fdo-1.0 -lwpe-1.0 -lwayland-server -lgobject-2.0 -lglib-2.0 -lgio-2.0
echo "собрано: $OUT"

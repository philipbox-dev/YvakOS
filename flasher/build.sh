#!/bin/bash
# Прошивальщик под Windows и Linux одной командой: build.sh [win|linux]. Нужен zig 0.17 (ZIG=путь).
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-zig}; OUT=../build/flasher; mkdir -p $OUT/inc
B=../kernel/third_party/bearssl
# Проверка подписи и scrypt: те же файлы BearSSL, что в тестах (SIGN_SRCS в Makefile).
CRYPTO=$(make -s -C .. print-sign-srcs)
crypto() { rm -rf $OUT/$1; mkdir -p $OUT/$1; for f in $CRYPTO; do $ZIG cc -target $1 -O2 -w -I$B/src -I$B/inc -c $B/src/$f -o $OUT/$1/$(basename $f .c).o & done; wait; }
SRC="main.cpp cli.cpp core.cpp setup.cpp canvas.cpp ui.cpp net_common.cpp disk_common.cpp ../kernel/src/fs/mkexfat.cpp ../kernel/src/update/list.cpp"
FLAGS="-std=c++20 -O2 -s -Wall -Wextra -Wno-c23-extensions -I. -I../kernel/src -I$B/inc"
if [ "$1" != linux ]; then
    $ZIG rc /:auto-includes gnu flasher.rc $OUT/flasher.res
    crypto x86_64-windows-gnu
    $ZIG c++ -target x86_64-windows-gnu $FLAGS -DUNICODE -municode -Wl,--subsystem,windows -o $OUT/yvak-flasher.exe $SRC disk_win.cpp net_win.cpp os_win.cpp $OUT/x86_64-windows-gnu/*.o $OUT/flasher.res \
        -lwinhttp -lgdi32 -luser32 -lshell32 -lcomdlg32 -lole32 -ladvapi32
fi
if [ "$1" != win ]; then
    # Заголовки X11 и curl свои, а libc старая: собранное здесь пойдёт и на Debian 8.
    ln -sfn /usr/include/X11 $OUT/inc/X11; ln -sfn /usr/include/curl $OUT/inc/curl
    crypto x86_64-linux-gnu.2.17
    $ZIG c++ -target x86_64-linux-gnu.2.17 $FLAGS -I$OUT/inc -o $OUT/yvak-flasher $SRC disk_linux.cpp net_linux.cpp os_linux.cpp $OUT/x86_64-linux-gnu.2.17/*.o -ldl -lpthread
fi
ls -la $OUT/yvak-flasher*

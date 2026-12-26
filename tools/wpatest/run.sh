#!/bin/bash
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
K=$ROOT/kernel; B=$K/third_party/bearssl
OUT=$ROOT/build/wpatest; mkdir -p "$OUT"
clang++ -std=c++20 -O1 -w -I$K/src -I$B/inc -c "$ROOT/tools/wpatest/t.cpp" -o "$OUT/t.o"
clang++ -std=c++20 -O1 -w -I$K/src -I$K/third_party/bearssl_compat -I$B/inc -c $K/src/net/wpa.cpp -o "$OUT/wpa.o"
for f in $(find $B/src -name "*.c"); do clang -O1 -w -I$B/inc -I$B/src -c $f -o "$OUT/bs_$(basename $f .c).o"; done
clang++ "$OUT"/t.o "$OUT"/wpa.o "$OUT"/bs_*.o -o "$OUT/t"
cd "$OUT" && python3 "$ROOT/tools/wpatest/ap.py"

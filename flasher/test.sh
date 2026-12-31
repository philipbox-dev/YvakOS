#!/bin/bash
# Прошивальщик на файле вместо диска, проверка чужими программами. test.sh ОБРАЗ.iso [папка]
set -e
ISO=$(realpath "$1"); T=$(realpath -m "${2:-$(mktemp -d)}"); mkdir -p "$T"; D=$T/disk.img
cd "$(dirname "$0")"
printf '#include "cli.hpp"\n#include "lang.hpp"\nbool g_english=false;\nint main(int c,char**v){int r=runCli({v+1,v+c});return r<0?2:r;}\n' > "$T/main.cpp"
B=../kernel/third_party/bearssl; mkdir -p "$T/o"
for f in $(make -s -C .. print-sign-srcs); do gcc -O2 -w -I$B/src -I$B/inc -c $B/src/$f -o "$T/o/$(basename $f .c).o" & done; wait
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I. -I../kernel/src -I$B/inc -o "$T/fl" "$T/main.cpp" "$T"/o/*.o cli.cpp core.cpp setup.cpp disk_common.cpp disk_linux.cpp \
    ../kernel/src/fs/mkexfat.cpp ../kernel/src/update/list.cpp -lpthread
part() { dd if="$D" of="$T/p$1" bs=1M iflag=skip_bytes,count_bytes skip=$(($2 * 512)) count=$(($3 * 512)) conv=sparse status=none; }
range() { sgdisk -i "$1" "$D" | awk '/^First sector/{f=$3} /^Last sector/{print f, $3-f+1}'; }
check() {
    sgdisk -v "$D" | grep -q "No problems found"
    part 1 $(range 1); fsck.fat -n "$T/p1" > "$T/fat.txt" || { cat "$T/fat.txt"; exit 1; }
    part 3 $(range 3); fsck.exfat -n "$T/p3" > "$T/exfat.txt" || { cat "$T/exfat.txt"; exit 1; }
    mdir -/ -b -i "$T/p1" :: | grep -v '/$' | sort > "$T/names"
    mtype -i "$T/p1" ::/os/files.txt | awk '$1=="file"{print "::/"$5, $2}' | while read -r f sum; do
        [ "$(mtype -i "$T/p1" "$f" | sha256sum | cut -c1-64)" = "$sum" ] || { echo "не тот файл: $f"; exit 1; }
    done
}
rm -f "$D"; truncate -s 6G "$D"
"$T/fl" write "$ISO" "$D" | tail -1 | grep -qx ok; check
echo "начисто: ok, файлов $(wc -l < "$T/names")"
# Обновление не трогает данные: метка в разделе "Данные" должна пережить.
read -r F N <<< "$(range 3)"
printf 'мои файлы' | dd of="$D" bs=1 seek=$(((F + N - 8) * 512)) conv=notrunc status=none
"$T/fl" update "$ISO" "$D" | tail -1 | grep -qx ok; check
[ "$(dd if="$D" bs=1 skip=$(((F + N - 8) * 512)) count=17 status=none)" = "мои файлы" ]
echo "обновление: ok, данные на месте"
# Возможности для администратора: настройки и слой Linux ложатся сразу, открытый пароль не ложится.
printf 'YVAK-SETUP 1\nname=Кабинет 12\nlogin=uchitel\npassword=OtkrytyjParol\nwifi=School\nwifikey=12345678\noff=connect,share\ntz=180\n' > "$T/setup.txt"
head -c 30000001 /dev/urandom > "$T/tail"; { printf 'YLX1'; cat "$T/tail"; } > "$T/root.ylx"
python3 -I -c 'import sys,zipfile; z=zipfile.ZipFile(sys.argv[2],"w"); z.write(sys.argv[1],"root.ylx")' "$T/root.ylx" "$T/linux.zip"
seeds() {
    mkdir -p "$T/out"; python3 -I - "$T/p3" "$T/out" <<'PY'
import struct, sys
f = open(sys.argv[1], "rb"); b = f.read(512)
heap, root, spc = struct.unpack_from("<I", b, 88)[0], struct.unpack_from("<I", b, 96)[0], 1 << b[109]
at = lambda c: (heap + (c - 2) * spc) * 512
def walk(c, path):
    f.seek(at(c)); d = f.read(4096); i = 0
    while i < len(d) and d[i]:
        if d[i] == 0x85:
            n = d[i + 1]; s = d[i + 32:i + 64]; name = b"".join(d[i + 32 * k + 2:i + 32 * k + 32] for k in range(2, n + 1)).decode("utf-16le")[:s[3]]
            size, first = struct.unpack_from("<Q", s, 24)[0], struct.unpack_from("<I", s, 20)[0]
            if d[i + 4] & 16: walk(first, path + name + "_")
            else: f.seek(at(first)); open(sys.argv[2] + "/" + path + name, "wb").write(f.read(size))
            i += 32 * n
        i += 32
walk(root, "")
PY
}
for linux in "$T/root.ylx" "$T/linux.zip"; do
    "$T/fl" write "$ISO" "$D" --setup "$T/setup.txt" --linux "$linux" --linux-version 7 | tail -1 | grep -qx ok; check; seeds
    cmp "$T/out/linux_root.ylx" "$T/root.ylx"; [ "$(cat "$T/out/linux_root.version")" = 7 ]
    grep -q '^pass=s1\$15\$' "$T/out/ustanovka.txt"; if head -c 100M "$T/p3" | grep -aq OtkrytyjParol; then echo "пароль на диске открыто"; exit 1; fi
done
rm -f "$T/in"; mkfifo "$T/in"; exec 9<> "$T/in"; { cat "$T/setup.txt"; echo .; } >&9      # закрытый ввод значит "стоп"
"$T/fl" write "$ISO" "$D" piped ru --setup - < "$T/in" | tail -1 | grep -qx ok
"$T/fl" update "$ISO" "$D" | tail -1 | grep -qx ok; part 3 $(range 3); seeds; grep -q '^login=uchitel' "$T/out/ustanovka.txt"
echo "возможности: ok"
# Чего делать нельзя.
printf 'YVAK-SETUP 1\nof=connect\n' > "$T/bad.txt"; "$T/fl" write "$ISO" "$D" --setup "$T/bad.txt" | grep "^e "
"$T/fl" write "$ISO" "$D" --linux "$ISO" | grep "^e "
"$T/fl" write "$ISO" "$D" --setpu x > /dev/null && exit 1
# Подпись: подменённое число в списке файлов.
python3 -I - "$ISO" "$T/evil.iso" <<'PY'
import struct, sys
b = bytearray(open(sys.argv[1], "rb").read()); at, n = struct.unpack_from("<QQ", b, len(b) - 2048 + 8)
i = b.index(b"\nbuild ", at) + 7; b[i] = 0x31 if b[i] != 0x31 else 0x32
open(sys.argv[2], "wb").write(b)
PY
"$T/fl" write "$T/evil.iso" "$D" | grep "^e "
truncate -s 1G "$T/small"; "$T/fl" write "$ISO" "$T/small" | grep -q "^e "
"$T/fl" update "$ISO" "$T/small" | grep -q "^e "
cp --reflink=auto "$ISO" "$T/bad.iso"; printf 'xxxx' | dd of="$T/bad.iso" bs=1 seek=20000000 conv=notrunc status=none
"$T/fl" write "$T/bad.iso" "$D" | grep "^e "
truncate -s 5G "$T/other"; "$T/fl" update "$ISO" "$T/other" | grep "^e "
echo "отказы: ok"

#!/bin/bash
# Прошивальщик на файле вместо диска, проверка чужими программами. test.sh ОБРАЗ.iso [папка]
set -e
ISO=$(realpath "$1"); T=$(realpath -m "${2:-$(mktemp -d)}"); mkdir -p "$T"; D=$T/disk.img
cd "$(dirname "$0")"
printf '#include "cli.hpp"\n#include "lang.hpp"\nbool g_english=false;\nint main(int c,char**v){int r=runCli({v+1,v+c});return r<0?2:r;}\n' > "$T/main.cpp"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I. -I../kernel/src -o "$T/fl" "$T/main.cpp" cli.cpp core.cpp disk_common.cpp disk_linux.cpp \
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
# Чего делать нельзя.
truncate -s 1G "$T/small"; "$T/fl" write "$ISO" "$T/small" | grep -q "^e "
"$T/fl" update "$ISO" "$T/small" | grep -q "^e "
cp --reflink=auto "$ISO" "$T/bad.iso"; printf 'xxxx' | dd of="$T/bad.iso" bs=1 seek=20000000 conv=notrunc status=none
"$T/fl" write "$T/bad.iso" "$D" | grep "^e "
truncate -s 5G "$T/other"; "$T/fl" update "$ISO" "$T/other" | grep "^e "
echo "отказы: ok"

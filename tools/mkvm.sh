#!/bin/sh
# ЫвакОС - диски для виртуальных машин: VirtualBox (.vdi) и VMware (.vmdk).
# Берёт образ флешки (make usb), растягивает до VM_SIZE, ставит загрузчик BIOS
# (Limine) и раздел "Данные" exFAT на остаток, как flash_write.py на настоящей флешке.
# Грузится и через BIOS, и через EFI. Нужны sgdisk, limine, mkfs.exfat, qemu-img.
set -eu
USB=${1:-build/yvakos-usb.img}
OUT=${2:-build/vm}
VM_SIZE=${VM_SIZE:-16G}
DATA_FIRST=2457600            # сразу за YVAK, выровнено по 1 МБ (как у Ыустановки)
for t in sgdisk limine mkfs.exfat qemu-img; do
    command -v $t >/dev/null || { echo "mkvm: нет $t"; exit 1; }
done
mkdir -p "$OUT"
RAW="$OUT/yvakos-vm.raw"
cp --sparse=always "$USB" "$RAW"
truncate -s "$VM_SIZE" "$RAW"
sgdisk -e "$RAW" >/dev/null
# Раздел BIOS boot обычно уже есть в образе (Makefile), иначе заводим в щели перед EFI.
sgdisk -i 4 "$RAW" | grep -q "First sector" || sgdisk -a 1 -n 4:34:2047 -t 4:ef02 -c 4:BIOS "$RAW" >/dev/null
limine bios-install "$RAW" >/dev/null 2>&1
sgdisk -n 3:$DATA_FIRST:0 -t 3:0700 -c 3:Данные "$RAW" >/dev/null
LAST=$(sgdisk -i 3 "$RAW" | awk '/Last sector/{print $3}')
DATA="$OUT/data.part"
rm -f "$DATA"
truncate -s $(( (LAST - DATA_FIRST + 1) * 512 )) "$DATA"
mkfs.exfat -L YVAKDATA "$DATA" >/dev/null
dd if="$DATA" of="$RAW" bs=1M seek=$((DATA_FIRST * 512)) oflag=seek_bytes conv=notrunc,sparse status=none
rm -f "$DATA"
qemu-img convert -O vdi "$RAW" "$OUT/yvakos.vdi"
qemu-img convert -O vmdk -o subformat=monolithicSparse "$RAW" "$OUT/yvakos.vmdk"
rm -f "$RAW"
echo "Диски для виртуальных машин: $OUT/yvakos.vdi (VirtualBox), $OUT/yvakos.vmdk (VMware)"

#!/bin/bash
set -e

DISK_IMG="${DISK_IMG:-krexo_disk.img}"
DISK_LAYOUT="${DISK_LAYOUT:-mbr}"
PARTITION_START=2048
STAGE2_BIN=src/boot/bios/stage2.bin

case "$DISK_LAYOUT" in
    mbr)
        STAGE1_BIN=src/boot/bios/stage1.bin
        STAGE2_START=1
        PARTITION_SECTORS=129024
        ;;
    gpt)
        STAGE1_BIN=src/boot/bios/stage1-gpt.bin
        STAGE2_START=34
        # Leave the end of the disk clear for the backup GPT.
        PARTITION_SECTORS=128990
        ;;
    *)
        echo "Unknown disk layout: $DISK_LAYOUT (expected mbr or gpt)" >&2
        exit 1
        ;;
esac

if [ ! -f "$STAGE1_BIN" ] || [ ! -f "$STAGE2_BIN" ]; then
    echo "Run make bios_boot before creating the disk image." >&2
    exit 1
fi
if [ "$(wc -c < "$STAGE2_BIN")" -gt 65536 ]; then
    echo "BIOS stage 2 exceeds its 64 KiB load area." >&2
    exit 1
fi

# Create a fresh 64 MiB image on each run.
truncate -s 0 "$DISK_IMG"
truncate -s 64M "$DISK_IMG"

if [ "$DISK_LAYOUT" = gpt ]; then
    sfdisk --quiet --wipe never "$DISK_IMG" <<TABLE
label: gpt
first-lba: 34
unit: sectors

start=$STAGE2_START, size=$((PARTITION_START - STAGE2_START)), type=21686148-6449-6e6f-744e-656564454649, name="Krexo BIOS"
start=$PARTITION_START, size=$PARTITION_SECTORS, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="EFI System"
TABLE
else
    sfdisk --quiet --wipe never "$DISK_IMG" <<TABLE
label: dos
unit: sectors

start=$PARTITION_START, size=$PARTITION_SECTORS, type=c, bootable
TABLE
fi

# Pass an explicit size, so formatting cannot reach GPT's backup metadata.
FAT_IMAGE="$DISK_IMG@@$((PARTITION_START * 512))"
mformat -i "$FAT_IMAGE" -F -T "$PARTITION_SECTORS" -H "$PARTITION_START" ::

# Preserve the disk signature and partition table in sector zero.
dd if="$STAGE1_BIN" of="$DISK_IMG" bs=440 count=1 conv=notrunc status=none
dd if="$STAGE2_BIN" of="$DISK_IMG" bs=512 seek="$STAGE2_START" conv=notrunc status=none

mmd -i "$FAT_IMAGE" ::/EFI ::/EFI/BOOT
mcopy -o -i "$FAT_IMAGE" krexo.conf ::/krexo.conf
if [ -f kernel.elf ]; then
    mcopy -o -i "$FAT_IMAGE" kernel.elf ::/kernel.elf
fi

for asset in a.png background.bmp; do
    if [ -f "$asset" ]; then
        mcopy -o -i "$FAT_IMAGE" "$asset" "::/$asset"
    elif [ -f "assets/$asset" ]; then
        mcopy -o -i "$FAT_IMAGE" "assets/$asset" "::/$asset"
    fi
done

if [ -f boot.efi ]; then
    mcopy -o -i "$FAT_IMAGE" boot.efi ::/EFI/BOOT/BOOTX64.EFI
fi

echo "Created $DISK_LAYOUT image $DISK_IMG"

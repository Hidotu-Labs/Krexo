AS = nasm
CC_BIOS = x86_64-elf-gcc
LD_BIOS = x86_64-elf-ld
CC_UEFI = clang
LD_UEFI = lld-link

EDK2_INC = -Ilib/edk2/MdePkg/Include -Ilib/edk2/MdePkg/Include/X64

CFLAGS_COMMON = -MMD -MP -ffreestanding -fno-stack-protector -fno-stack-check -O2 -Iinclude

CFLAGS_BIOS = $(CFLAGS_COMMON) -m32 -march=i386 -fno-pic
LDFLAGS_BIOS = -m elf_i386 -T src/boot/bios/link.ld

CFLAGS_UEFI = -target x86_64-unknown-windows -fshort-wchar -mno-red-zone -mno-stack-arg-probe $(CFLAGS_COMMON) $(EDK2_INC)
LDFLAGS_UEFI = -subsystem:efi_application -entry:efi_main

# Search for OVMF in common locations
OVMF_PATHS = /usr/share/edk2/OVMF.fd \
             /usr/share/edk2-ovmf/x64/OVMF.fd \
             /usr/share/OVMF/OVMF_CODE.fd \
             /usr/share/ovmf/OVMF.fd

OVMF_PATH = $(firstword $(wildcard $(OVMF_PATHS)))
UEFI_DISK_INTERFACE ?= virtio
DISK_LAYOUT ?= mbr

# Check if EDK2 headers exist
EDK2_HEADER = lib/edk2/MdePkg/Include/Uefi.h

all: bios_boot uefi_boot kernel.elf

.PHONY: check_edk2
check_edk2:
	@if [ ! -f "$(EDK2_HEADER)" ]; then \
		git submodule update --init --depth 1 -- lib/edk2 || exit 1; \
		test -f "$(EDK2_HEADER)" || { echo "Missing $(EDK2_HEADER) after EDK2 setup" >&2; exit 1; }; \
	fi

# UEFI build targets
UEFI_OBJS = src/boot/uefi/main.o src/boot/uefi/debug.o src/boot/uefi/mmap.o src/boot/uefi/gop.o src/boot/uefi/disk.o \
           src/common/lib/printf_uefi.o src/common/lib/fb_uefi.o src/common/lib/font_data_uefi.o \
           src/common/lib/config_uefi.o src/common/lib/menu_uefi.o \
           src/common/lib/elf_uefi.o src/common/lib/requests_uefi.o src/common/lib/bmp_uefi.o src/common/lib/png_uefi.o \
           src/common/lib/image_uefi.o src/common/lib/acpi_uefi.o src/common/lib/smp_uefi.o

src/boot/common/trampoline.bin: src/boot/common/trampoline.s
	nasm -f bin $< -o $@

include/common/trampoline_data.h: src/boot/common/trampoline.bin
	xxd -i $< > $@

src/boot/uefi/%.o: src/boot/uefi/%.c | check_edk2 include/common/trampoline_data.h
	$(CC_UEFI) $(CFLAGS_UEFI) -c $< -o $@

src/common/lib/%_uefi.o: src/common/lib/%.c | check_edk2
	$(CC_UEFI) $(CFLAGS_UEFI) -c $< -o $@

src/common/fs/%_uefi.o: src/common/fs/%.c | check_edk2
	$(CC_UEFI) $(CFLAGS_UEFI) -c $< -o $@

uefi_boot: $(UEFI_OBJS)
	$(LD_UEFI) $(LDFLAGS_UEFI) $^ -out:boot.efi

# BIOS build targets
BIOS_OBJS = src/boot/bios/entry.o src/boot/bios/stage2.o src/boot/bios/long_mode.o src/boot/bios/mmap.o \
           src/boot/bios/vbe.o src/boot/bios/disk.o src/boot/bios/disk_thunk.o src/common/lib/fb_bios.o src/common/lib/font_data_bios.o \
           src/common/fs/fat32_bios.o src/common/lib/printf_bios.o src/common/lib/config_bios.o \
           src/common/lib/menu_bios.o src/common/lib/elf_bios.o src/common/lib/requests_bios.o src/common/lib/bmp_bios.o \
           src/common/lib/png_bios.o src/common/lib/image_bios.o src/common/lib/acpi_bios.o \
           src/common/lib/smp_bios.o

src/boot/bios/%.o: src/boot/bios/%.c | include/common/trampoline_data.h
	$(CC_BIOS) $(CFLAGS_BIOS) -c $< -o $@

src/common/lib/smp_bios.o src/common/lib/smp_uefi.o: include/common/trampoline_data.h

src/boot/bios/%.o: src/boot/bios/%.s
	$(AS) -f elf32 $< -o $@

src/boot/bios/stage1.bin: src/boot/bios/stage1.s
	$(AS) -f bin $< -o $@

src/boot/bios/stage1-gpt.bin: src/boot/bios/stage1.s
	$(AS) -DSTAGE2_LBA=34 -f bin $< -o $@

src/common/lib/%_bios.o: src/common/lib/%.c
	$(CC_BIOS) $(CFLAGS_BIOS) -c $< -o $@

src/common/fs/%_bios.o: src/common/fs/%.c
	$(CC_BIOS) $(CFLAGS_BIOS) -c $< -o $@

src/boot/bios/stage2.bin: $(BIOS_OBJS)
	$(LD_BIOS) $(LDFLAGS_BIOS) $^ -o $@

bios_boot: src/boot/bios/stage1.bin src/boot/bios/stage1-gpt.bin src/boot/bios/stage2.bin
	@test "$$(wc -c < src/boot/bios/stage2.bin)" -le 65536
	cat src/boot/bios/stage1.bin src/boot/bios/stage2.bin > boot.bin
	truncate -s 131072 boot.bin

# Kernel Build
CC_KERNEL = x86_64-elf-gcc
LD_KERNEL = x86_64-elf-ld
CFLAGS_KERNEL = -MMD -MP -ffreestanding -O2 -mcmodel=large -mno-red-zone -Iinclude -fno-stack-protector -fno-stack-check
LDFLAGS_KERNEL = -T kernel/linker.ld -nostdlib

kernel/main.o: kernel/main.c include/common/requests.h
	$(CC_KERNEL) $(CFLAGS_KERNEL) -c $< -o $@

kernel/font_data.o: src/common/lib/font_data.c include/common/font.h
	$(CC_KERNEL) $(CFLAGS_KERNEL) -c $< -o $@

kernel.elf: kernel/main.o kernel/font_data.o kernel/linker.ld
	$(LD_KERNEL) $(LDFLAGS_KERNEL) $(filter %.o,$^) -o $@

# Running targets
run_bios: bios_boot kernel.elf
	DISK_LAYOUT="$(DISK_LAYOUT)" bash scripts/mkdisk.sh
	qemu-system-x86_64 -drive format=raw,file=krexo_disk.img -debugcon stdio

run_uefi: uefi_boot bios_boot kernel.elf
	DISK_LAYOUT="$(DISK_LAYOUT)" bash scripts/mkdisk.sh
	mkdir -p build/uefi/EFI/BOOT
	cp boot.efi build/uefi/EFI/BOOT/BOOTX64.EFI
	@if [ -z "$(OVMF_PATH)" ] || [ ! -f "$(OVMF_PATH)" ]; then \
		echo "Error: OVMF firmware not found. Please install edk2-ovmf or specify OVMF_PATH."; \
		exit 1; \
	fi
	qemu-system-x86_64 -bios "$(OVMF_PATH)" -drive if=$(UEFI_DISK_INTERFACE),format=raw,file=krexo_disk.img -debugcon stdio

clean:
	find src kernel \( -name "*.o" -o -name "*.d" \) -delete
	rm -f src/boot/bios/*.bin boot.bin boot.efi krexo_disk.img kernel.elf
	rm -rf build/

.PHONY: benchmark
benchmark:
	$(MAKE) -C benchmark run

.PHONY: test-boot
test-boot: all build/boot-test.elf
	python3 scripts/test-boot.py "$(OVMF_PATH)"

kernel/boot-test.o: kernel/boot-test.c
	$(CC_KERNEL) $(CFLAGS_KERNEL) -c $< -o $@

build/boot-test.elf: kernel/boot-test.o kernel/linker.ld
	mkdir -p build
	$(LD_KERNEL) $(LDFLAGS_KERNEL) --defsym=KREXO_KERNEL_BASE=0x3000000 $< -o $@

-include $(UEFI_OBJS:.o=.d) $(BIOS_OBJS:.o=.d) kernel/main.d kernel/font_data.d kernel/boot-test.d

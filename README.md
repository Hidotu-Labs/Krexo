# Krexo v1.2.3

Krexo is a high-performance x86_64 bootloader for BIOS and UEFI. It uses a request-based protocol to pass system information to the kernel, allowing for a decoupled architecture where the kernel defines its requirements via ELF sections just like limine lol.

## Major Changes in v1.2.x
- **Added DTB and 4-level paging support**: With this the kernel can automatically enable paging and dtb with only a request!
- **SMP Support**: Finished SMP Support

## Features

- **Dual-Mode Boot**: Supports legacy BIOS (VBE) and modern UEFI (GOP) with high-resolution graphics.
- **Interactive Menu**: Fully configurable boot menu with automatic countdown and custom themes.
- **Protocol Support**:
  - **Native Krexo**: A request-based interface declarations via ELF sections.
- **Boot volume**: BIOS reads FAT32 through its firmware boot drive. UEFI opens the volume that loaded Krexo. The disk image supports MBR and GPT.
- **Memory Safety**: No-flicker UI using partial redraws (dirty stripes).

## Roadmap

Currently We are targetting:

- **Multiboot2 Support**: Implementation of the Multiboot2 protocol for broader kernel interoperability.
- **Linux-Boot**: Direct support for loading Linux kernels (bzImage) and initrd.
- **Limine-Protocol**: Direct support for Limine protocol requests (Framebuffer, Memory Map, HHDM, etc.).
- **Advanced Filesystems**: Adding read support for EXT4 and ISO9660.
- **Security**: UEFI Secure Boot support and signature verification.

## Directory Structure

- `src/bios/`: 16-bit Stage 1 and 32-bit Stage 2 loaders.
- `src/uefi/`: 64-bit EFI application.
- `src/common/`: Shared logic for filesystems, protocols, and rendering.
- `include/`: Common headers for bootloader and kernel.
- `kernel/`: Sample kernel built as `kernel.elf`.

## Build

### Dependencies
- Toolchain: `nasm`, `x86_64-elf-gcc`, `clang`, `lld-link`
- Emulation: `qemu-system-x86_64`, `OVMF`

The first UEFI build (including plain `make`) uses Git to fetch the pinned EDK2 submodule into `lib/edk2` if its headers are missing. Subsequent builds reuse the local headers.

### Execution

**BIOS**:
```bash
make clean && make run_bios
```

**UEFI**:
```bash
make clean && make run_uefi
```

The UEFI QEMU target uses VirtIO for faster disk reads. For an OVMF build
without VirtIO block support, use `make run_uefi UEFI_DISK_INTERFACE=ide`.

## Disk images

The run targets default to MBR. Use `make run_bios DISK_LAYOUT=gpt` or
`make run_uefi DISK_LAYOUT=gpt` to try GPT. The GPT image has a BIOS boot
partition for stage 2 and a FAT32 EFI System Partition for the kernel, config,
and UEFI application. The generated images and the BIOS loader use 512-byte
logical sectors.

## Boot recovery

If a selected kernel fails to load or its Krexo requests cannot be fulfilled,
the menu shows the entry, kernel path, and reason. The countdown pauses so you
can choose another entry, such as `Krexo Rescue`, or press Enter to retry.

If VBE or GOP graphics are unavailable, Krexo uses BIOS VGA text mode or the
UEFI text console. Arrow keys, Enter, and command-line editing work in both
menus.

## Boot tests

Run `make test-boot` to boot a temporary disk image headlessly under both SeaBIOS
and OVMF. The test kernel checks framebuffer and memory-map handoff, kernel page
reservations, BSS zeroing, command-line delivery, HHDM access, and startup of a
second CPU before reporting `BOOT_OK`. Both firmware paths also test recovery from
a truncated ELF, a missing file, and an unsupported protocol revision, then
select and boot Rescue in the graphical and text menus. A two-disk test boots
the GPT VirtIO image on both firmware paths with each disk order.

The target uses Python 3, QEMU, OVMF, mtools, and sfdisk. Set
`OVMF_PATH=/path/to/OVMF.fd` if your firmware image is elsewhere.

## Performance

Run `make benchmark` to measure boot menu rendering and check the output against the stock theme. See [benchmark results and scoring](benchmark/README.md).

## Kernel Specification

The native loader accepts static x86-64 ELF executables with identity-linked
load segments in available memory below 4 GiB. The sample kernel links at
2 MiB to leave the former 16 MiB address available to firmware. For another
fixed address, set `KREXO_KERNEL_BASE` with the linker's `--defsym` option.

The kernel specifies requirements using structures in the `.krexo_requests` ELF section (Native) or via Limine tags.

```c
#include <common/requests.h>

__attribute__((section(".krexo_requests")))
volatile krexo_fb_request_t fb_request = {
    .header = { 
        .magic = { KREXO_REQUEST_MAGIC_0, KREXO_REQUEST_MAGIC_1 },
        .id = KREXO_FB_REQUEST_ID, 
        .response = 0 
    }
};
```

On handover, the `response` pointer will contain the address of the fulfilled hardware information.


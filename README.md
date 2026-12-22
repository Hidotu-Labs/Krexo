# Krexo v1.2.3

Krexo is an x86-64 bootloader for legacy BIOS and UEFI. Kernels use the native
Krexo request protocol to receive system information at boot.

## Features

- Boots from MBR and GPT images. BIOS reads FAT32 through the firmware boot
  drive, and UEFI opens the volume that loaded Krexo.
- Validates ELF images and reserves their load segments before copying them
  into memory.
- Provides a themed boot menu with a countdown, editable kernel arguments, and
  a text fallback when VBE or GOP graphics are unavailable.
- Reports load errors and returns to the menu so another entry can be selected.
- Passes framebuffer, memory map, command line, ACPI RSDP, DTB, paging mode,
  and CPU topology information through native requests. Supports four-level
  paging, a higher-half direct map (HHDM), and secondary CPU startup.

## Build and run

The build uses GNU Make, Git, NASM, the `x86_64-elf` GCC and binutils toolchain,
Clang, LLD, and `xxd`. The first UEFI build fetches the pinned
[EDK2 submodule](.gitmodules) if its headers are missing.

```sh
make -j
```

This builds `boot.bin`, `boot.efi`, and the sample `kernel.elf`. To boot in QEMU,
install `qemu-system-x86_64`, OVMF for UEFI, mtools, and `sfdisk`.

| Firmware | MBR | GPT |
| --- | --- | --- |
| BIOS | `make run_bios` | `make run_bios DISK_LAYOUT=gpt` |
| UEFI | `make run_uefi` | `make run_uefi DISK_LAYOUT=gpt` |

Set `OVMF_PATH=/path/to/OVMF.fd` if the Makefile does not find your firmware
image. The UEFI run target uses VirtIO by default. Set `UEFI_DISK_INTERFACE=ide`
for an OVMF build without VirtIO block support.

### Create a standalone disk image

```sh
make
mkdir -p build
DISK_LAYOUT=gpt DISK_IMG=build/krexo-gpt.img bash scripts/mkdisk.sh
```

The GPT image contains a BIOS boot partition for stage 2 and a FAT32 EFI
System Partition for `BOOTX64.EFI`, `krexo.conf`, and the kernel. Generated
images and the BIOS loader use 512-byte logical sectors.

## Configure the menu

Edit [`krexo.conf`](krexo.conf) before building the disk image. Each entry starts
with `:` followed by its display name. `KERNEL_PATH` points to the kernel on the
boot volume, and `CMDLINE` supplies its arguments. `TIMEOUT` sets the automatic
boot delay in seconds. Set it to `0` to wait for a selection.

```ini
TIMEOUT=5

:Krexo Standard
    KERNEL_PATH=kernel.elf
    CMDLINE=verbose debug=1

:Krexo Rescue
    KERNEL_PATH=kernel.elf
    CMDLINE=rescue_mode
```

Use the arrow keys to select an entry, **Enter** to boot, and **E** to edit its
arguments for the current boot. If a kernel fails to load or its native requests
cannot be fulfilled, Krexo shows the failed entry, kernel path, and reason. The
countdown pauses so you can choose another entry or press **Enter** to retry.

## Native kernel protocol

Krexo loads static x86-64 ELF executables whose load segments have matching
physical and virtual addresses in available memory below 4 GiB. The sample
kernel links at 2 MiB. Use the linker's `--defsym=KREXO_KERNEL_BASE=...` option
with [the sample linker script](kernel/linker.ld) to set another fixed address.

Place native request structures in the `.krexo_requests` ELF section and keep
that section in a loadable segment. See the
[sample kernel](kernel/main.c) for the request markers and
[`requests.h`](include/common/requests.h) for the request and response types.

```c
#include <common/requests.h>

__attribute__((used, section(".krexo_requests")))
volatile krexo_fb_request_t fb_request = {
    .header = {
        .magic = { KREXO_REQUEST_MAGIC_0, KREXO_REQUEST_MAGIC_1 },
        .id = KREXO_FB_REQUEST_ID,
        .response = 0,
    },
};
```

Krexo enters the kernel in 64-bit mode and passes a pointer to
[`krexo_boot_info_t`](include/common/boot_info.h) using the System V AMD64
calling convention. At handoff, Krexo fills `fb_request.header.response` with the address of the
framebuffer response. In text mode the response has a zero framebuffer address
and zero dimensions.

## Tests and benchmarks

- `make test-boot` uses Python 3 to run headless SeaBIOS and OVMF tests. It covers
  kernel handoff, ELF rejection, graphical and text menu recovery, and GPT
  boot with two disks connected in either order.
- `make benchmark` measures the shared menu renderer and verifies its framebuffer
  output. See the [benchmark methodology and results](benchmark/README.md).

## Source layout

| Path | Contents |
| --- | --- |
| [`src/boot/bios/`](src/boot/bios) | 16-bit stage 1, 32-bit stage 2, and firmware disk reads |
| [`src/boot/uefi/`](src/boot/uefi) | 64-bit EFI application |
| [`src/common/`](src/common) | ELF loading, FAT32, native requests, and menu rendering |
| [`include/common/`](include/common) | Shared headers and kernel handoff structures |
| [`kernel/`](kernel) | Sample and boot-test kernels |
| [`scripts/`](scripts) | Disk image builder and QEMU tests |

## Roadmap

- Native boot modules and initrd handoff
- UEFI chainloading
- Multiboot2, Linux `bzImage`, and Limine protocol support
- ext4 and ISO9660 support
- UEFI Secure Boot integration

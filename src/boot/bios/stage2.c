#include <common/boot_info.h>
#include <common/disk.h>
#include <common/elf.h>
#include <common/fb.h>
#include <common/fs/fat32.h>
#include <common/kprint.h>
#include <common/mmap.h>
#include <stddef.h>
#include <stdint.h>

#include <common/config.h>
#include <common/menu.h>
#include <common/request_handler.h>

extern int bios_disk_init(krexo_disk_t *disk, uint8_t drive_id);
extern void switch_to_long_mode(uint32_t pml4_addr, uint32_t entry_point,
                                uint32_t boot_info_ptr);

static uint8_t inb(uint16_t port) {
  uint8_t ret;
  __asm__ __volatile__("inb %1, %0" : "=a"(ret) : "Nd"(port));
  return ret;
}

static void bios_delay_ms(int ms) {
  // Use PIT Channel 2 (PC Speaker timer) for reliable delay
  // 1.193182 MHz fixed frequency
  uint8_t val = inb(0x61);
  val &= 0xFD; // Speaker off, but timer running
  for (int i = 0; i < ms; i++) {
    // Init PIT Channel 2, Mode 0 (interrupt on terminal count)
    // Set count to ~1ms (1193 ticks)
    __asm__ volatile("outb %%al, $0x43" : : "a"((uint8_t)0xB0));
    __asm__ volatile("outb %%al, $0x42" : : "a"((uint8_t)(1193 & 0xFF)));
    __asm__ volatile("outb %%al, $0x42" : : "a"((uint8_t)(1193 >> 8)));

    // Wait for bit 5 of port 0x61 to go high
    while (!(inb(0x61) & 0x20))
      ;
  }
}

#include <common/keys.h>

static int bios_get_key(void) {
  if (!(inb(0x64) & 1))
    return KREXO_KEY_NONE;

  uint8_t scan = inb(0x60);

  if (scan == 0x48)
    return KREXO_KEY_UP;
  if (scan == 0x50)
    return KREXO_KEY_DOWN;
  if (scan == 0x1C)
    return KREXO_KEY_ENTER;
  if (scan == 0x01)
    return KREXO_KEY_ESC;
  if (scan == 0x0E)
    return KREXO_KEY_BACKSPACE;

  // Simple scan code to ASCII mapping (Partial)
  static const char scancode_map[] = {
      0,   27,  '1',  '2',  '3',  '4', '5', '6',  '7', '8', '9', '0',
      '-', '=', '\b', '\t', 'q',  'w', 'e', 'r',  't', 'y', 'u', 'i',
      'o', 'p', '[',  ']',  '\n', 0,   'a', 's',  'd', 'f', 'g', 'h',
      'j', 'k', 'l',  ';',  '\'', '`', 0,   '\\', 'z', 'x', 'c', 'v',
      'b', 'n', 'm',  ',',  '.',  '/', 0,   '*',  0,   ' '};

  if (scan < sizeof(scancode_map) && scancode_map[scan] != 0) {
    return (int)scancode_map[scan];
  }

  return KREXO_KEY_NONE;
}

static void *k_memcpy(void *dest, const void *src, uint32_t n) {
  uint8_t *d = (uint8_t *)dest;
  const uint8_t *s = (const uint8_t *)src;
  while (n--)
    *d++ = *s++;
  return dest;
}

static void *k_memset(void *s, int c, uint32_t n) {
  uint8_t *p = (uint8_t *)s;
  while (n--)
    *p++ = (uint8_t)c;
  return s;
}

#define TEXT_COLUMNS 80
#define TEXT_ROWS 25

static volatile uint16_t *const text_video = (void *)0xb8000;
static unsigned int text_cell;
static int text_enabled;

static void bios_text_clear(void) {
  text_enabled = 1;
  text_cell = 0;
  for (unsigned int i = 0; i < TEXT_COLUMNS * TEXT_ROWS; i++)
    text_video[i] = 0x0720;
}

void debug_putc(char c) {
  __asm__ volatile("outb %0, $0xE9" : : "a"((uint8_t)c));
  if (!text_enabled)
    return;
  if (c == '\n') {
    text_cell += TEXT_COLUMNS - text_cell % TEXT_COLUMNS;
  } else {
    text_video[text_cell++] = 0x0700 | (uint8_t)c;
  }
  if (text_cell >= TEXT_COLUMNS * TEXT_ROWS) {
    for (unsigned int i = 0; i < TEXT_COLUMNS * (TEXT_ROWS - 1); i++)
      text_video[i] = text_video[i + TEXT_COLUMNS];
    text_cell = TEXT_COLUMNS * (TEXT_ROWS - 1);
    for (unsigned int i = text_cell; i < TEXT_COLUMNS * TEXT_ROWS; i++)
      text_video[i] = 0x0720;
  }
}

void debug_print(const char *s) {
  while (*s)
    debug_putc(*s++);
}

#define PML4_ADDR 0x70000
#define PDPT_ADDR 0x71000
#define PD_BASE 0x72000

void setup_long_mode_paging() {
  uint64_t *pml4 = (uint64_t *)PML4_ADDR;
  uint64_t *pdpt = (uint64_t *)PDPT_ADDR;

  k_memset((void *)PML4_ADDR, 0, 0x1000 * 6);

  // Identity map: PML4[0] -> PDPT -> 4GB via 2MB pages
  pml4[0] = (uint32_t)(uintptr_t)pdpt | 0x03;
  for (uint32_t i = 0; i < 4; i++) {
    uint64_t *pd = (uint64_t *)(PD_BASE + (i * 0x1000));
    pdpt[i] = (uint32_t)(uintptr_t)pd | 0x03;
    for (uint32_t j = 0; j < 512; j++) {
      pd[j] = ((uint64_t)(i * 512 + j) * 0x200000) | 0x83;
    }
  }

  // HHDM: PML4[256] -> same PDPT (maps 0xffff800000000000 to phys 0x0)
  // PML4 index for 0xffff800000000000 = (0xffff800000000000 >> 39) & 0x1FF =
  // 256
  pml4[256] = (uint32_t)(uintptr_t)pdpt | 0x03;
}

// Only use ranges covered by conventional E820 memory. Treat overlapping
// reserved descriptors as authoritative.
static krexo_mmap_entry_t *usable_range(krexo_mmap_t *mmap, uint64_t base,
                                       uint64_t length) {
  if (base >= 0x100000000ULL || length > 0x100000000ULL - base)
    return NULL;

  krexo_mmap_entry_t *usable = NULL;
  for (size_t i = 0; i < mmap->count; i++) {
    krexo_mmap_entry_t *region = &mmap->entries[i];
    uint64_t end = region->base + region->length;
    if (end <= base || region->base >= base + length)
      continue;
    if (region->type != KREXO_MEM_CONVENTIONAL)
      return NULL;
    if (region->base <= base && end >= base + length)
      usable = region;
  }
  return usable;
}

static int reserve_kernel_pages(void *context, uint64_t base, uint64_t length,
                                int reserve) {
  // The BIOS reservations are applied to a working copy of E820, which the
  // caller discards on failure.
  if (!reserve)
    return 0;
  krexo_mmap_t *mmap = context;
  krexo_mmap_entry_t *region = usable_range(mmap, base, length);
  if (!region)
    return -1;

  uint64_t end = base + length;
  uint64_t region_end = region->base + region->length;
  size_t before = base > region->base;
  size_t after = end < region_end;
  if (mmap->capacity - mmap->count < before + after)
    return -1;

  size_t index = region - mmap->entries;
  for (size_t i = mmap->count; i > index + 1; i--)
    mmap->entries[i - 1 + before + after] = mmap->entries[i - 1];
  mmap->count += before + after;

  krexo_mmap_entry_t original = *region;
  if (before)
    region++->length = base - original.base;
  *region = original;
  region->base = base;
  region->length = length;
  region->type = KREXO_MEM_RESERVED;
  if (after) {
    region[1] = original;
    region[1].base = end;
    region[1].length = region_end - end;
  }
  return 0;
}

static const char *bios_boot_entry(const krexo_boot_entry_t *entry,
                                   krexo_fb_t *fb, krexo_mmap_t *mmap,
                                   void *temp_buffer) {
  uint32_t cluster, size;
  uint64_t staging = (uintptr_t)temp_buffer;
  if (fat32_find_file(entry->kernel_path, &cluster, &size) != 0)
    return "Kernel file not found";
  if (!size)
    return "Kernel file is empty";
  if (!usable_range(mmap, staging, size))
    return "Not enough memory to stage the kernel";
  if (fat32_read_file(cluster, temp_buffer, size) != 0)
    return "Cannot read the kernel file";

  static krexo_mmap_entry_t boot_entries[128];
  krexo_mmap_t boot_map = *mmap;
  boot_map.entries = boot_entries;
  boot_map.capacity = sizeof(boot_entries) / sizeof(*boot_entries);
  for (size_t i = 0; i < mmap->count; i++)
    boot_entries[i] = mmap->entries[i];

  void *dtb_ptr = NULL;
  uint32_t dtb_cluster, dtb_size;
  const uint64_t dtb_base = 0x4000000;
  if (fat32_find_file("dtb.bin", &dtb_cluster, &dtb_size) == 0 &&
      dtb_size && staging + size <= dtb_base &&
      usable_range(mmap, dtb_base, dtb_size)) {
    if (fat32_read_file(dtb_cluster, (void *)(uintptr_t)dtb_base, dtb_size) == 0 &&
        reserve_kernel_pages(&boot_map, dtb_base, dtb_size, 1) == 0)
      dtb_ptr = (void *)(uintptr_t)dtb_base;
  }

  krexo_elf_image_t image;
  const char *error = krexo_elf_load(temp_buffer, size, reserve_kernel_pages,
                                     &boot_map, &image);
  if (error)
    return error;

  krexo_boot_info_t *boot_info = (krexo_boot_info_t *)0x1000;
  boot_info->magic = KREXO_BOOT_MAGIC;
  k_memcpy(&boot_info->fb, fb, sizeof(*fb));
  boot_info->mmap_base = (uintptr_t)boot_map.entries;
  boot_info->mmap_entries = boot_map.count;

  error = requests_handle(&image, fb, &boot_map, entry->cmdline, PML4_ADDR,
                          dtb_ptr);
  if (error)
    return error;
  kprintf("[BOOT] Jumping to %s\n", entry->name);
  switch_to_long_mode(PML4_ADDR, (uint32_t)image.entry, (uint32_t)boot_info);
  __builtin_unreachable();
}

static void bios_reboot(void) {
  // Try the keyboard controller, then triple fault if the reset did not take.
  for (unsigned int attempt = 0; attempt < 100000; attempt++) {
    if (!(inb(0x64) & 2)) {
      __asm__ volatile("outb %0, $0x64" : : "a"((uint8_t)0xFE));
      break;
    }
  }
  __asm__ volatile("lidt %0; int $3" : : "m"((uint16_t[3]){0, 0, 0}));
  for (;;) __asm__ volatile("cli; hlt");
}

void stage2_main(uint32_t boot_drive) {
  setup_long_mode_paging();

  krexo_fb_t fb = {0};
  int has_fb = krexo_fb_init(&fb) == 0;
  if (!has_fb)
    bios_text_clear();

  const char *fatal_error = "Memory map unavailable";
  krexo_mmap_t mmap = {0};
  if (krexo_mmap_init(&mmap) != 0)
    goto halt;

  krexo_disk_t disk;
  fatal_error = "Boot disk unavailable";
  if (bios_disk_init(&disk, (uint8_t)boot_drive) != 0 || fat32_init(&disk) != 0)
    goto halt;

  krexo_config_t config;
  k_memset(&config, 0, sizeof(config));
  uint32_t conf_cluster, conf_size;
  char *conf_buf = (void *)0x3000000;
  if (fat32_find_file("krexo.conf", &conf_cluster, &conf_size) == 0 &&
      conf_size < 4096 && usable_range(&mmap, (uintptr_t)conf_buf, conf_size + 1) &&
      fat32_read_file(conf_cluster, conf_buf, conf_size) == 0) {
    conf_buf[conf_size] = 0;
    config_parse(conf_buf, &config);
  }
  if (!config.count) {
    config_parse("", &config);
    config.count = 1;
    k_memcpy(config.entries[0].name, "BIOS Default", 13);
    k_memcpy(config.entries[0].kernel_path, "kernel.elf", 11);
  }

  krexo_menu_view_t menu = {
      .fb = has_fb ? &fb : NULL,
      .clear_text = bios_text_clear,
  };
  uint32_t bg_cluster, bg_size;
  if (has_fb && config.background_image_path[0] &&
      fat32_find_file(config.background_image_path, &bg_cluster, &bg_size) == 0 &&
      bg_size && usable_range(&mmap, 0x3800000, bg_size) &&
      fat32_read_file(bg_cluster, (void *)0x3800000, bg_size) == 0)
    menu.background = (void *)0x3800000;

  // The menu can reuse the staging buffer between boot attempts.
  void *temp_buffer = (void *)0x2000000;
  if (has_fb && fb.size <= 0x1000000 && usable_range(&mmap, (uintptr_t)temp_buffer, fb.size))
    menu.back_buffer = temp_buffer;

  int selected = 0;
  const char *error = NULL;
  for (;;) {
    selected = menu_select(&menu, &config, bios_get_key, bios_delay_ms, selected, error);
    if (selected == -2)
      bios_reboot();
    const krexo_boot_entry_t *entry = &config.entries[selected];
    error = bios_boot_entry(entry, &fb, &mmap, temp_buffer);
    kprintf("[BOOT] Boot failed: %s (%s): %s\n", entry->name, entry->kernel_path, error);
  }

halt:
  kprintf("[BOOT] %s\n", fatal_error);
  if (has_fb) {
    krexo_fb_fill_rect(&fb, 0, 0, fb.width, fb.height, 0x1a1a1a);
    krexo_fb_draw_string(&fb, 16, 16, fatal_error, 0xff0000);
  }
  for (;;) __asm__ volatile("cli; hlt");
}

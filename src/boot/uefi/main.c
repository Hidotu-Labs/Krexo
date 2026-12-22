#include <Uefi.h>
#include <Guid/Acpi.h>
#include <common/acpi.h>
#include <common/boot_info.h>
#include <common/config.h>
#include <common/elf.h>
#include <common/fb.h>
#include <common/kprint.h>
#include <common/menu.h>
#include <common/mmap.h>
#include <common/request_handler.h>

EFI_STATUS uefi_disk_init(EFI_HANDLE image_handle);
void uefi_init_debug(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable);
EFI_STATUS uefi_read_file(const char *filename, UINTN limit, void **buffer,
                          UINTN *size);

static EFI_SYSTEM_TABLE *gST;

static void uefi_delay_ms(int ms) { gST->BootServices->Stall(ms * 1000); }

#include <common/keys.h>

static int uefi_menu_get_key(void) {
  if (!gST->ConIn)
    return KREXO_KEY_NONE;
  EFI_INPUT_KEY key;
  EFI_STATUS status = gST->ConIn->ReadKeyStroke(gST->ConIn, &key);
  if (status == EFI_SUCCESS) {
    if (key.ScanCode == 0x01)
      return KREXO_KEY_UP;
    if (key.ScanCode == 0x02)
      return KREXO_KEY_DOWN;
    if (key.ScanCode == 0x03)
      return KREXO_KEY_DOWN; // Sometimes Right is Down in some shells
    if (key.ScanCode == 0x17)
      return KREXO_KEY_ESC;

    if (key.UnicodeChar == L'\r' || key.UnicodeChar == L'\n')
      return KREXO_KEY_ENTER;
    if (key.UnicodeChar == L'\b')
      return KREXO_KEY_BACKSPACE;

    if (key.UnicodeChar >= 32 && key.UnicodeChar <= 126) {
      return (int)key.UnicodeChar;
    }
  }
  return KREXO_KEY_NONE;
}

static void k_memcpy(void *dest, const void *src, uint64_t n) {
  uint8_t *d = (uint8_t *)dest;
  const uint8_t *s = (const uint8_t *)src;
  while (n--)
    *d++ = *s++;
}

static void k_memset(void *s, int c, uint64_t n) {
  uint8_t *p = (uint8_t *)s;
  while (n--)
    *p++ = (uint8_t)c;
}

#define KERNEL_PAGING_PAGES 6

// Keep firmware identity mappings for the loader, stack and GOP, but give
// the kernel its own root and a direct map independent of low-page guards.
static EFI_STATUS prepare_paging(EFI_BOOT_SERVICES *bs, EFI_PHYSICAL_ADDRESS *root) {
  UINT64 cr3, cr4;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
  if (cr4 & (1ULL << 12)) return EFI_UNSUPPORTED; // LA57

  // The AP trampoline loads CR3 in 32-bit protected mode.
  *root = 0xffffffff;
  EFI_STATUS status = bs->AllocatePages(AllocateMaxAddress, EfiLoaderData, KERNEL_PAGING_PAGES, root);
  if (EFI_ERROR(status)) return status;

  UINT64 *pml4 = (UINT64 *)*root;
  UINT64 *pdpt = pml4 + 512;
  k_memcpy(pml4, (const void *)(cr3 & 0x000ffffffffff000ULL), EFI_PAGE_SIZE);
  k_memset(pdpt, 0, EFI_PAGE_SIZE);
  pml4[(KREXO_HHDM_OFFSET >> 39) & 511] = (UINT64)pdpt | 3;

  // Match BIOS coverage: four GiB in writable 2 MiB pages.
  for (UINTN i = 0; i < 4; i++) {
    UINT64 *pd = pdpt + (i + 1) * 512;
    pdpt[i] = (UINT64)pd | 3;
    for (UINTN j = 0; j < 512; j++)
      pd[j] = ((i * 512 + j) << 21) | 0x83;
  }
  return EFI_SUCCESS;
}

static EFI_STATUS exit_boot_services(EFI_BOOT_SERVICES *bs, EFI_HANDLE image) {
  UINTN size = 0, key, stride;
  UINT32 version;
  EFI_MEMORY_DESCRIPTOR *map;
  EFI_STATUS status = bs->GetMemoryMap(&size, NULL, &key, &stride, &version);
  if (status != EFI_BUFFER_TOO_SMALL) return status;

  UINTN capacity = size + 8 * stride;
  status = bs->AllocatePool(EfiBootServicesData, capacity, (void **)&map);
  if (EFI_ERROR(status)) return status;

  // Firmware can invalidate the key during the first exit attempt.
  for (int attempt = 0; attempt < 2; attempt++) {
    size = capacity;
    status = bs->GetMemoryMap(&size, map, &key, &stride, &version);
    if (EFI_ERROR(status)) return status;
    status = bs->ExitBootServices(image, key);
    if (status != EFI_INVALID_PARAMETER) break;
  }
  return status;
}

static int guid_matches(const EFI_GUID *a, const EFI_GUID *b) {
  const uint8_t *first = (const void *)a;
  const uint8_t *second = (const void *)b;
  for (size_t i = 0; i < sizeof(*a); i++) {
    if (first[i] != second[i])
      return 0;
  }
  return 1;
}

static int reserve_kernel_pages(void *context, uint64_t base, uint64_t length,
                                int reserve) {
  EFI_BOOT_SERVICES *bs = context;
  EFI_PHYSICAL_ADDRESS address = base;
  UINTN pages = length / EFI_PAGE_SIZE;
  EFI_STATUS status;
  if (reserve)
    status = bs->AllocatePages(AllocateAddress, EfiLoaderCode, pages, &address);
  else
    status = bs->FreePages(address, pages);
  if (EFI_ERROR(status)) {
    kprintf("[BOOT] Cannot %s ELF pages at 0x%x (status 0x%x)\n",
            reserve ? "reserve" : "release", (uint32_t)base, (uint32_t)status);
    return -1;
  }
  return 0;
}

static void uefi_text_clear(void) {
  if (gST->ConOut)
    gST->ConOut->ClearScreen(gST->ConOut);
}

static void uefi_open_setup(void) {
  UINT64 indications = 1; // EFI_OS_INDICATIONS_BOOT_TO_FW_UI
  EFI_GUID global_guid = {0x8be4df61, 0x93ca, 0x11d2,
                         {0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c}};
  gST->RuntimeServices->SetVariable(L"OsIndications", &global_guid,
      EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
      EFI_VARIABLE_RUNTIME_ACCESS, sizeof(indications), &indications);
  gST->RuntimeServices->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
}

static const char *uefi_boot_entry(EFI_HANDLE image_handle, krexo_fb_t *fb,
                                   const krexo_boot_entry_t *entry, void *background) {
  EFI_BOOT_SERVICES *bs = gST->BootServices;
  void *kernel_file;
  UINTN file_size;
  EFI_STATUS status = uefi_read_file(entry->kernel_path, MAX_UINTN - 1,
                                     &kernel_file, &file_size);
  if (status == EFI_NOT_FOUND)
    return "Kernel file not found";
  if (status == EFI_OUT_OF_RESOURCES)
    return "Not enough memory to stage the kernel";
  if (EFI_ERROR(status))
    return "Cannot read the kernel file";

  krexo_elf_image_t image;
  const char *error = krexo_elf_load(kernel_file, file_size, reserve_kernel_pages,
                                     bs, &image);
  if (error) {
    bs->FreePool(kernel_file);
    return error;
  }

  EFI_PHYSICAL_ADDRESS root;
  status = prepare_paging(bs, &root);
  if (EFI_ERROR(status)) {
    error = "Cannot prepare kernel page tables";
    goto release_kernel;
  }

  // Include the kernel and its new page tables in the handoff map.
  krexo_mmap_t mmap;
  if (krexo_mmap_init(&mmap) != 0) {
    bs->FreePages(root, KERNEL_PAGING_PAGES);
    error = "Cannot prepare the kernel memory map";
    goto release_kernel;
  }

  static krexo_boot_info_t boot_info;
  boot_info.magic = KREXO_BOOT_MAGIC;
  k_memcpy(&boot_info.fb, fb, sizeof(*fb));
  boot_info.mmap_base = (uintptr_t)mmap.entries;
  boot_info.mmap_entries = mmap.count;

  const EFI_GUID dtb_guid = {0xb1b621d9,
                            0xfc05,
                            0x450a,
                            {0x8d, 0x82, 0x89, 0x07, 0x34, 0xca, 0x8f, 0x71}};
  const EFI_GUID acpi_guid = EFI_ACPI_20_TABLE_GUID;
  const EFI_GUID acpi_legacy_guid = ACPI_10_TABLE_GUID;
  void *dtb_ptr = NULL;
  void *rsdp = NULL;
  void *rsdp_legacy = NULL;
  for (UINTN i = 0; i < gST->NumberOfTableEntries; i++) {
    EFI_CONFIGURATION_TABLE *table = &gST->ConfigurationTable[i];
    if (guid_matches(&table->VendorGuid, &dtb_guid))
      dtb_ptr = table->VendorTable;
    else if (guid_matches(&table->VendorGuid, &acpi_guid))
      rsdp = table->VendorTable;
    else if (guid_matches(&table->VendorGuid, &acpi_legacy_guid))
      rsdp_legacy = table->VendorTable;
  }
  acpi_init(rsdp ? rsdp : rsdp_legacy);

  error = requests_handle(&image, fb, &mmap, entry->cmdline, (uint32_t)root, dtb_ptr);
  if (error) {
    bs->FreePages(root, KERNEL_PAGING_PAGES);
    goto release_kernel;
  }

  bs->FreePool(kernel_file);
  if (background)
    bs->FreePool(background);

  status = exit_boot_services(bs, image_handle);
  if (EFI_ERROR(status)) {
    // An attempted exit can leave firmware services partially shut down.
    for (;;) __asm__ volatile("cli; hlt");
  }
  __asm__ volatile("cli; mov %0, %%cr3" : : "r"(root) : "memory");

  void(__attribute__((sysv_abi)) *kernel_entry)(krexo_boot_info_t *) =
      (void(__attribute__((sysv_abi)) *)(krexo_boot_info_t *))image.entry;
  kernel_entry(&boot_info);
  for (;;) __asm__ volatile("cli; hlt");

release_kernel:
  krexo_elf_release(&image, reserve_kernel_pages, bs);
  bs->FreePool(kernel_file);
  return error;
}

EFI_STATUS
EFIAPI
efi_main(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable) {
  gST = SystemTable;
  uefi_init_debug(ImageHandle, SystemTable);

  kprintf("\n[UEFI] BOOT START\n");

  // Initialize Graphics
  krexo_fb_t fb = {0};
  int has_fb = (krexo_fb_init(&fb) == 0);

  // Initialize Disk
  EFI_STATUS status = uefi_disk_init(ImageHandle);
  if (EFI_ERROR(status)) {
    kprintf("[UEFI] Cannot open the boot volume (status 0x%x)\n", (uint32_t)status);
    if (has_fb) {
      krexo_fb_fill_rect(&fb, 0, 0, fb.width, fb.height, 0x1a1a1a);
      krexo_fb_draw_string(&fb, 100, 160, "Disk Driver: FAILED", 0xFF0000);
    }
    return status;
  }

  EFI_BOOT_SERVICES *bs = SystemTable->BootServices;
  krexo_config_t config;
  k_memset(&config, 0, sizeof(config));
  UINTN file_size;
  void *config_buffer;
  if (!EFI_ERROR(uefi_read_file("krexo.conf", 4096, &config_buffer, &file_size))) {
    config_parse(config_buffer, &config);
    bs->FreePool(config_buffer);
  }
  if (!config.count) {
    config_parse("", &config);
    config.count = 1;
    k_memcpy(config.entries[0].name, "Default Kernel", 15);
    k_memcpy(config.entries[0].kernel_path, "kernel.elf", 11);
  }

  void *bg_buffer = NULL;
  if (has_fb && config.background_image_path[0] &&
      EFI_ERROR(uefi_read_file(config.background_image_path, 32 * 1024 * 1024,
                               &bg_buffer, &file_size)))
    bg_buffer = NULL;

  const krexo_menu_view_t menu = {
      .fb = has_fb ? &fb : NULL,
      .background = bg_buffer,
      .clear_text = uefi_text_clear,
  };
  int selected = 0;
  const char *error = NULL;
  for (;;) {
    int choice = menu_select(&menu, &config, uefi_menu_get_key, uefi_delay_ms,
                             selected, error);
    if (choice == -2) {
      uefi_open_setup();
      continue;
    }
    selected = choice;
    const krexo_boot_entry_t *entry = &config.entries[selected];
    error = uefi_boot_entry(ImageHandle, &fb, entry, bg_buffer);
    kprintf("[BOOT] Boot failed: %s (%s): %s\n", entry->name, entry->kernel_path, error);
  }
}

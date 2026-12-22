#include <common/acpi.h>
#include <common/fb.h>
#include <common/kprint.h>
#include <common/request_handler.h>
#include <common/smp.h>
#include <stddef.h>

// Handoff responses must outlive the firmware and be accessible to the kernel.
static _Alignas(8) uint8_t responses[16 * 1024];
static size_t response_offset;
static const char response_error[] = "Request response storage exhausted";

static void *allocate_response(size_t size) {
  response_offset = (response_offset + 7) & ~(size_t)7;
  if (size > sizeof(responses) - response_offset)
    return NULL;
  uint8_t *ptr = responses + response_offset;
  response_offset += size;
  for (size_t i = 0; i < size; i++)
    ptr[i] = 0;
  return ptr;
}

// Forward declaration for SMP discovery
static uint32_t smp_discover_cpus(krexo_smp_info_t **out_cpus,
                                  uint32_t *bsp_id);

static const char *handle_request(uint64_t *ptr, size_t size,
                           const krexo_elf_image_t *image, krexo_fb_t *fb,
                           krexo_mmap_t *mmap, const char *cmdline,
                           krexo_smp_response_t **smp, void *dtb_ptr) {
  uint64_t id_0 = ptr[2];
  uint64_t id_1 = ptr[3];
  ptr[4] = 0;

  // Framebuffer Request
  uint64_t fb_id[] = KREXO_FB_REQUEST_ID;
  if (id_0 == fb_id[0] && id_1 == fb_id[1]) {
    krexo_fb_response_t *resp =
        allocate_response(sizeof(krexo_fb_response_t));
    if (!resp)
      return response_error;
    resp->address = fb->base;
    resp->width = fb->width;
    resp->height = fb->height;
    resp->pitch = fb->pitch;
    resp->bpp = fb->bpp;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Framebuffer request fulfilled: %dx%d\n", fb->width,
            fb->height);
  }

  // Memory Map Request
  uint64_t mmap_id[] = KREXO_MMAP_REQUEST_ID;
  if (id_0 == mmap_id[0] && id_1 == mmap_id[1]) {
    krexo_mmap_response_t *resp =
        allocate_response(sizeof(krexo_mmap_response_t));
    if (!resp)
      return response_error;
    resp->entry_count = mmap->count;
    resp->entries = mmap->entries;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Memory map request fulfilled: %d entries\n",
            (int)mmap->count);
  }

  // Kernel File Request
  uint64_t kfile_id[] = KREXO_KERNEL_FILE_REQUEST_ID;
  if (id_0 == kfile_id[0] && id_1 == kfile_id[1]) {
    krexo_kernel_file_response_t *resp =
        allocate_response(sizeof(krexo_kernel_file_response_t));
    if (!resp)
      return response_error;
    size_t cmd_len = 0;
    while (cmdline[cmd_len])
      cmd_len++;
    char *cmd_buf = allocate_response(cmd_len + 1);
    if (!cmd_buf)
      return response_error;
    for (size_t j = 0; j < cmd_len; j++)
      cmd_buf[j] = cmdline[j];
    cmd_buf[cmd_len] = 0;
    resp->cmdline = (uint64_t)(uintptr_t)cmd_buf;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Kernel file/cmdline request fulfilled: '%s'\n",
            cmdline);
  }

  // HHDM Request
  uint64_t hhdm_id[] = KREXO_HHDM_REQUEST_ID;
  if (id_0 == hhdm_id[0] && id_1 == hhdm_id[1]) {
    krexo_hhdm_response_t *resp =
        allocate_response(sizeof(krexo_hhdm_response_t));
    if (!resp)
      return response_error;
    resp->offset = KREXO_HHDM_OFFSET;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] HHDM request fulfilled: offset=0x%x%x\n",
            (uint32_t)(KREXO_HHDM_OFFSET >> 32),
            (uint32_t)KREXO_HHDM_OFFSET);
  }

  // SMP Request
  uint64_t smp_id[] = KREXO_SMP_REQUEST_ID;
  if (id_0 == smp_id[0] && id_1 == smp_id[1]) {
    krexo_smp_response_t *resp =
        allocate_response(sizeof(krexo_smp_response_t));
    if (!resp)
      return response_error;
    krexo_smp_info_t *cpus = NULL;
    uint32_t bsp_id = 0;
    uint32_t cpu_count = smp_discover_cpus(&cpus, &bsp_id);
    if (cpu_count == UINT32_MAX)
      return response_error;

    resp->cpu_count = cpu_count;
    resp->bsp_lapic_id = bsp_id;
    resp->cpus = cpus;

    *smp = resp;

    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] SMP request fulfilled: %d CPUs found (BSP ID: %d)\n",
            (int)cpu_count, (int)bsp_id);
  }

  // Paging Mode Request
  uint64_t paging_id[] = KREXO_PAGING_MODE_REQUEST_ID;
  if (id_0 == paging_id[0] && id_1 == paging_id[1]) {
    krexo_paging_mode_response_t *resp =
        allocate_response(sizeof(krexo_paging_mode_response_t));
    if (!resp)
      return response_error;
    // Current bootloader only supports 4-level paging
    resp->mode = KREXO_PAGING_MODE_X86_64_4LVL;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Paging mode request fulfilled: 4-level x86_64\n");
  }

  // RSDP Request
  uint64_t rsdp_id[] = KREXO_RSDP_REQUEST_ID;
  if (id_0 == rsdp_id[0] && id_1 == rsdp_id[1]) {
    krexo_rsdp_response_t *resp =
        allocate_response(sizeof(krexo_rsdp_response_t));
    if (!resp)
      return response_error;
    acpi_find_table("APIC"); // ensure scan
    extern void *g_rsdp_ptr;
    resp->address = (uint64_t)(uintptr_t)g_rsdp_ptr;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] RSDP request fulfilled: 0x%x%x\n",
            (uint32_t)(resp->address >> 32), (uint32_t)resp->address);
  }

  // Executable Address Request
  uint64_t exec_id[] = KREXO_EXECUTABLE_ADDRESS_REQUEST_ID;
  if (id_0 == exec_id[0] && id_1 == exec_id[1]) {
    krexo_executable_address_response_t *resp =
        allocate_response(sizeof(krexo_executable_address_response_t));
    if (!resp)
      return response_error;
    resp->physical_base = image->base;
    resp->virtual_base = image->base;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Executable address request fulfilled\n");
  }

  // DTB Request
  uint64_t dtb_id[] = KREXO_DTB_REQUEST_ID;
  if (id_0 == dtb_id[0] && id_1 == dtb_id[1]) {
    krexo_dtb_response_t *resp =
        allocate_response(sizeof(krexo_dtb_response_t));
    if (!resp)
      return response_error;
    resp->address = (uint64_t)(uintptr_t)dtb_ptr;
    ptr[4] = (uint64_t)(uintptr_t)resp;

    if (dtb_ptr) {
      kprintf("[BOOT] DTB request fulfilled: 0x%x\n", (uint32_t)(uintptr_t)dtb_ptr);
    } else {
      kprintf("[BOOT] DTB request fulfilled: NULL\n");
    }
  }

  // Base Revision Request
  uint64_t rev_id[] = KREXO_BASE_REVISION_REQUEST_ID;
  if (id_0 == rev_id[0] && id_1 == rev_id[1]) {
    if (size < sizeof(krexo_base_revision_request_t))
      return "Truncated base revision request";
    if (ptr[5] > 0)
      return "Unsupported Krexo protocol revision";

    krexo_base_revision_response_t *resp =
        allocate_response(sizeof(krexo_base_revision_response_t));
    if (!resp)
      return response_error;
    resp->revision = 0;
    ptr[4] = (uint64_t)(uintptr_t)resp;
    kprintf("[BOOT] Base revision request fulfilled: 0\n");
  }

  if (!ptr[4]) {
    kprintf("[BOOT] Unfulfilled request (ID: 0x%x...)\n", (uint32_t)id_0);
    return "Unsupported kernel request";
  }
  return NULL;
}

// Scan only file-backed PT_LOAD bytes. This also supports kernels built
// without section headers or with the older, unmarked request layout.
static uint64_t find_marker(const krexo_elf_image_t *image,
                           const uint64_t marker[2], uint64_t minimum) {
  for (size_t i = 0; i < image->segment_count; i++) {
    const Elf64_Phdr *segment = &image->segments[i];
    if (segment->type != PT_LOAD)
      continue;

    uint64_t start = segment->paddr > minimum ? segment->paddr : minimum;
    uint64_t end = segment->paddr + segment->filesz;
    for (uint64_t address = (start + 7) & ~7ULL;
         address + 16 <= end; address += 8) {
      const uint64_t *words = (const void *)(uintptr_t)address;
      if (words[0] == marker[0] && words[1] == marker[1])
        return address;
    }
  }
  return 0;
}

const char *requests_handle(const krexo_elf_image_t *image, krexo_fb_t *fb,
                     krexo_mmap_t *mmap, const char *cmdline, uint32_t pml4,
                     void *dtb_ptr) {
  const uint64_t start_marker[] = KREXO_REQUESTS_START_MARKER;
  const uint64_t end_marker[] = KREXO_REQUESTS_END_MARKER;
  uint64_t start = find_marker(image, start_marker, 0);
  uint64_t end = start ? find_marker(image, end_marker, start + 16) : 0;
  if (end) {
    start += 16;
    kprintf("[BOOT] Request markers found\n");
  } else {
    start = 0;
    end = UINT64_MAX;
    kprintf("[BOOT] Request markers absent, scanning loaded segments\n");
  }

  response_offset = 0;
  krexo_smp_response_t *smp = NULL;
  for (size_t i = 0; i < image->segment_count; i++) {
    const Elf64_Phdr *segment = &image->segments[i];
    if (segment->type != PT_LOAD)
      continue;
    uint64_t from = segment->paddr > start ? segment->paddr : start;
    uint64_t to = segment->paddr + segment->filesz;
    if (to > end)
      to = end;
    for (uint64_t address = (from + 7) & ~7ULL;
         address + sizeof(krexo_request_header_t) <= to; address += 8) {
      uint64_t *words = (void *)(uintptr_t)address;
      if (words[0] == KREXO_REQUEST_MAGIC_0 && words[1] == KREXO_REQUEST_MAGIC_1) {
        const char *error = handle_request(words, (size_t)(to - address), image,
                                           fb, mmap, cmdline, &smp, dtb_ptr);
        if (error)
          return error;
      }
    }
  }
  // Delay AP startup until the kernel can no longer fail request validation.
  if (smp && smp->cpu_count > 1)
    smp_wakeup_aps(smp->cpus, (uint32_t)smp->cpu_count, smp->bsp_lapic_id, pml4);
  return NULL;
}

// Implementation of SMP discovery using ACPI MADT
static uint32_t smp_discover_cpus(krexo_smp_info_t **out_cpus,
                                  uint32_t *bsp_id) {
  acpi_madt_t *madt = (acpi_madt_t *)acpi_find_table("APIC");
  if (!madt) {
    kprintf("[BOOT] Error: MADT table not found!\n");
    return 0;
  }

  // First pass: count CPUs
  uint32_t count = 0;
  uintptr_t ptr = (uintptr_t)madt + sizeof(acpi_madt_t);
  uintptr_t end = (uintptr_t)madt + madt->header.length;

  while (ptr < end) {
    acpi_madt_entry_t *entry = (acpi_madt_entry_t *)ptr;
    if (entry->type == 0) { // Processor Local APIC
      acpi_madt_lapic_t *lapic = (acpi_madt_lapic_t *)entry;
      if (lapic->flags & 1) { // Enabled
        count++;
      }
    }
    ptr += entry->length;
  }

  if (count == 0)
    return 0;

  if (count > sizeof(responses) / sizeof(krexo_smp_info_t))
    return UINT32_MAX;
  krexo_smp_info_t *cpus = allocate_response(sizeof(krexo_smp_info_t) * count);
  if (!cpus)
    return UINT32_MAX;

  // Second pass: fill info
  uint32_t current = 0;
  ptr = (uintptr_t)madt + sizeof(acpi_madt_t);
  while (ptr < end && current < count) {
    acpi_madt_entry_t *entry = (acpi_madt_entry_t *)ptr;
    if (entry->type == 0) {
      acpi_madt_lapic_t *lapic = (acpi_madt_lapic_t *)entry;
      if (lapic->flags & 1) {
        cpus[current].processor_id = lapic->processor_id;
        cpus[current].lapic_id = lapic->lapic_id;
        cpus[current].goto_address = 0;
        cpus[current].extra_argument = 0;
        current++;
      }
    }
    ptr += entry->length;
  }

  // Get current Local APIC ID (simplification)
  uint32_t ebx;
  __asm__ volatile("cpuid" : "=b"(ebx) : "a"(1) : "ecx", "edx");
  uint32_t bsp_lapic = (ebx >> 24) & 0xFF;

  *out_cpus = cpus;
  *bsp_id = bsp_lapic;
  return count;
}

#include <common/boot_info.h>
#include <common/requests.h>
#include <common/smp.h>

#define REQUEST_SECTION __attribute__((used, section(".krexo_requests")))
#define REQUEST_HEADER(request_id) { .magic = { KREXO_REQUEST_MAGIC_0, KREXO_REQUEST_MAGIC_1 }, .id = request_id }

__attribute__((used, section(".krexo_requests_start")))
static const uint64_t start_marker[] = KREXO_REQUESTS_START_MARKER;

static volatile krexo_fb_request_t fb_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_FB_REQUEST_ID)
};
static volatile krexo_mmap_request_t mmap_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_MMAP_REQUEST_ID)
};
static volatile krexo_hhdm_request_t hhdm_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_HHDM_REQUEST_ID)
};
static volatile krexo_smp_request_t smp_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_SMP_REQUEST_ID)
};
static volatile krexo_executable_address_request_t executable_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_EXECUTABLE_ADDRESS_REQUEST_ID)
};
static volatile krexo_kernel_file_request_t file_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_KERNEL_FILE_REQUEST_ID)
};

static volatile krexo_base_revision_request_t base_revision_request REQUEST_SECTION = {
    .header = REQUEST_HEADER(KREXO_BASE_REVISION_REQUEST_ID)
};

__attribute__((used, section(".krexo_requests_end")))
static const uint64_t end_marker[] = KREXO_REQUESTS_END_MARKER;

extern char KREXO_KERNEL_BASE[];
static volatile uint8_t bss_probe[4096];

static void print(const char *s) {
    while (*s)
        __asm__ volatile("outb %0, $0xe9" : : "a"((uint8_t)*s++));
}

static void require(int condition, const char *test) {
    if (!condition) {
        print("BOOT_FAIL ");
        print(test);
        print("\n");
        for (;;) __asm__ volatile("cli; hlt");
    }
}

static void require_reserved(const krexo_mmap_response_t *map, uintptr_t addr) {
    for (size_t i = 0; i < map->entry_count; i++) {
        const krexo_mmap_entry_t *region = &map->entries[i];
        if (addr >= region->base && addr - region->base < region->length) {
            require(region->type == KREXO_MEM_RESERVED, "kernel page type");
            return;
        }
    }
    require(0, "kernel page missing from memory map");
}

void kernel_main(const krexo_boot_info_t *boot_info) {
    require(boot_info->magic == KREXO_BOOT_MAGIC, "boot info magic");

    const krexo_mmap_response_t *map = (const void *)mmap_request.header.response;
    require(map && map->entry_count && map->entries, "memory map response");
    require(map->entry_count == boot_info->mmap_entries &&
            (uintptr_t)map->entries == boot_info->mmap_base, "memory map handoff");
    require_reserved(map, (uintptr_t)kernel_main);
    require_reserved(map, (uintptr_t)&bss_probe[sizeof(bss_probe) - 1]);

    const krexo_executable_address_response_t *executable =
        (const void *)executable_request.header.response;
    require(executable && executable->physical_base == (uintptr_t)KREXO_KERNEL_BASE &&
            executable->virtual_base == (uintptr_t)KREXO_KERNEL_BASE,
            "executable address response");

    for (size_t i = 0; i < sizeof(bss_probe); i++)
        require(bss_probe[i] == 0, "BSS initialization");
    const krexo_hhdm_response_t *hhdm = (const void *)hhdm_request.header.response;
    require(hhdm && hhdm->offset == KREXO_HHDM_OFFSET, "HHDM response");
    bss_probe[0] = 0x5a;
    const volatile uint8_t *alias = (const void *)(hhdm->offset + (uintptr_t)bss_probe);
    require(alias[0] == 0x5a, "HHDM read");

    const krexo_kernel_file_response_t *file = (const void *)file_request.header.response;
    require(file && file->cmdline, "command line response");
    const char *cmdline = (const void *)file->cmdline;
    const char expected[] = "boot-test";
    for (size_t i = 0; i < sizeof(expected) - 1; i++)
        require(cmdline[i] == expected[i], "command line value");
    int text_mode = cmdline[sizeof(expected) - 1] == '-';
    if (text_mode) {
        const char suffix[] = "-text";
        for (size_t i = 0; i < sizeof(suffix); i++)
            require(cmdline[sizeof(expected) - 1 + i] == suffix[i], "text mode command line");
    } else {
        require(cmdline[sizeof(expected) - 1] == 0, "command line terminator");
    }

    const krexo_fb_response_t *fb = (const void *)fb_request.header.response;
    require(fb && fb->address == boot_info->fb.base, "framebuffer handoff");
    if (text_mode)
        require(!fb->address && !fb->width && !fb->height && !boot_info->fb.size,
                "text mode framebuffer");
    else
        require(fb->address && fb->width && fb->height && boot_info->fb.size,
                "framebuffer response");

    const krexo_smp_response_t *smp = (const void *)smp_request.header.response;
    require(smp && smp->cpu_count == 2 && smp->cpus, "SMP response");
    require(smp->cpus[0].lapic_id != smp->cpus[1].lapic_id &&
            (smp->cpus[0].lapic_id == smp->bsp_lapic_id ||
             smp->cpus[1].lapic_id == smp->bsp_lapic_id), "SMP topology");
    const volatile uint32_t *started =
        (const void *)(hhdm->offset + SMP_TRAMPOLINE_STARTED);
    for (uint32_t spin = 0; *started == 0 && spin < 1000000; spin++)
        __asm__ volatile("pause");
    require(*started == 1, "application processor startup");

    print("BOOT_OK\n");
    for (;;) __asm__ volatile("cli; hlt");
}

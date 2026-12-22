#include <common/disk.h>

#define SECTOR_SIZE 512
#define EDD_MAX_SECTORS 127
#define EDD_BUFFER_ADDRESS 0x30000

extern int bios_edd_read(uint32_t drive, uint64_t lba, uint32_t sectors);

static int read_sectors(uint8_t drive, uint64_t lba, uint32_t count, void *buffer) {
    if (count && lba > UINT64_MAX - (count - 1))
        return -1;

    uint8_t *out = buffer;
    while (count) {
        uint32_t sectors = count > EDD_MAX_SECTORS ? EDD_MAX_SECTORS : count;
        if (bios_edd_read(drive, lba, sectors) != 0)
            return -1;

        const uint8_t *source = (const void *)EDD_BUFFER_ADDRESS;
        size_t words = sectors * (SECTOR_SIZE / sizeof(uint32_t));
        asm volatile ("rep movsl" : "+S"(source), "+D"(out), "+c"(words) : : "memory");
        lba += sectors;
        count -= sectors;
    }
    return 0;
}

int bios_disk_init(krexo_disk_t *disk, uint8_t drive_id) {
    disk->drive_id = drive_id;
    disk->read_sectors = read_sectors;
    return 0;
}

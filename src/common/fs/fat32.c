#include <common/fs/fat32.h>
#include <common/disk.h>
#include <stdint.h>

static krexo_disk_t *g_disk = NULL;
static uint64_t g_partition_lba;
static uint32_t last_cluster;
static uint32_t cached_sec;
static uint32_t cache_buf[128];

typedef struct {
    uint8_t  boot_jmp[3];
    uint8_t  oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  fat_count;
    uint16_t root_entries;
    uint16_t total_sectors_16;
    uint8_t  media_type;
    uint16_t fat_sectors_16;
    uint16_t sectors_per_track;
    uint16_t head_count;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint32_t sectors_per_fat;
    uint16_t flags;
    uint16_t version;
    uint32_t root_cluster;
    uint16_t info_cluster;
    uint16_t backup_boot_sector;
    uint8_t  reserved[12];
    uint8_t  drive_num;
    uint8_t  reserved1;
    uint8_t  boot_sig;
    uint32_t volume_id;
    uint8_t  volume_label[11];
    uint8_t  fs_type[8];
} __attribute__((packed)) fat32_vbr_t;

static fat32_vbr_t g_vbr;
typedef struct {
    uint8_t boot_flag;
    uint8_t first_chs[3];
    uint8_t type;
    uint8_t last_chs[3];
    uint32_t lba;
    uint32_t sectors;
} __attribute__((packed)) mbr_partition_t;

typedef struct {
    uint8_t signature[8];
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc;
    uint32_t reserved;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    uint8_t disk_guid[16];
    uint64_t entries_lba;
    uint32_t entry_count;
    uint32_t entry_size;
    uint32_t entries_crc;
} __attribute__((packed)) gpt_header_t;

typedef struct {
    uint8_t type[16];
    uint8_t id[16];
    uint64_t first_lba;
    uint64_t last_lba;
} __attribute__((packed)) gpt_entry_t;

static int read_volume(krexo_disk_t *disk, uint64_t lba, uint64_t sectors,
                       const uint8_t *boot_sector) {
    uint8_t buf[512];
    if (!boot_sector) {
        if (disk->read_sectors(disk->drive_id, lba, 1, buf) != 0)
            return -1;
        boot_sector = buf;
    }

    const fat32_vbr_t *vbr = (const void *)boot_sector;
    uint32_t size = vbr->total_sectors_32;
    uint64_t metadata = (uint64_t)vbr->fat_count * vbr->sectors_per_fat +
                        vbr->reserved_sectors;
    uint8_t cluster_size = vbr->sectors_per_cluster;
    if (boot_sector[510] != 0x55 || boot_sector[511] != 0xaa ||
        vbr->bytes_per_sector != 512 || !cluster_size ||
        (cluster_size & (cluster_size - 1)) ||
        !vbr->reserved_sectors || !vbr->fat_count || !vbr->sectors_per_fat ||
        vbr->root_entries || vbr->fat_sectors_16 || metadata >= size ||
        size > sectors || lba > UINT64_MAX - (size - 1) ||
        vbr->root_cluster < 2)
        return -1;

    uint32_t data_clusters = (size - (uint32_t)metadata) / cluster_size;
    if (data_clusters > 0x0fffffee || vbr->root_cluster - 2 >= data_clusters ||
        (uint64_t)vbr->sectors_per_fat * 128 < (uint64_t)data_clusters + 2)
        return -1;

    last_cluster = data_clusters + 1;
    g_vbr = *vbr;
    g_partition_lba = lba;
    return 0;
}

static int matches(const uint8_t *first, const uint8_t *second, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (first[i] != second[i])
            return 0;
    }
    return 1;
}

static uint32_t gpt_crc32(uint32_t crc, const uint8_t *data, size_t size) {
    while (size--) {
        crc ^= *data++;
        for (unsigned int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
    }
    return crc;
}

static int open_gpt_volume(krexo_disk_t *disk, uint8_t buf[512]) {
    if (disk->read_sectors(disk->drive_id, 1, 1, buf) != 0)
        return -1;
    const gpt_header_t header = *(const gpt_header_t *)buf;
    if (!matches(header.signature, (const uint8_t *)"EFI PART", 8) ||
        header.revision != 0x10000 || header.header_size < sizeof(header) || header.header_size > 512 ||
        header.current_lba != 1 || header.first_usable_lba > header.last_usable_lba ||
        header.last_usable_lba >= header.backup_lba || header.entries_lba < 2 ||
        header.entries_lba >= header.first_usable_lba || !header.entry_count ||
        header.entry_size < 128 || (header.entry_size & (header.entry_size - 1)))
        return -1;

    uint64_t table_bytes = (uint64_t)header.entry_count * header.entry_size;
    uint64_t table_sectors = (table_bytes + 511) >> 9;
    if (table_sectors > header.first_usable_lba - header.entries_lba)
        return -1;

    gpt_header_t *raw_header = (void *)buf;
    raw_header->header_crc = 0;
    if (~gpt_crc32(UINT32_MAX, buf, header.header_size) != header.header_crc)
        return -1;

    uint32_t entries_crc = UINT32_MAX;
    uint64_t remaining = table_bytes;
    for (uint64_t sector = 0; sector < table_sectors; sector++) {
        if (disk->read_sectors(disk->drive_id, header.entries_lba + sector, 1, buf) != 0)
            return -1;
        size_t bytes = remaining < 512 ? (size_t)remaining : 512;
        entries_crc = gpt_crc32(entries_crc, buf, bytes);
        remaining -= bytes;
    }
    if (~entries_crc != header.entries_crc)
        return -1;

    // EFI System Partition type GUID, in the GPT on-disk byte order.
    const uint8_t esp_type[] = {
        0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
        0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b,
    };
    uint64_t cached_lba = 1;
    for (uint32_t i = 0; i < header.entry_count; i++) {
        uint64_t offset = (uint64_t)i * header.entry_size;
        uint64_t lba = header.entries_lba + (offset >> 9);
        if (lba != cached_lba) {
            if (disk->read_sectors(disk->drive_id, lba, 1, buf) != 0)
                return -1;
            cached_lba = lba;
        }

        // Power-of-two entry sizes of at least 128 keep this prefix in one sector.
        const gpt_entry_t *entry = (const void *)(buf + (offset & 511));
        if (matches(entry->type, esp_type, sizeof(esp_type)) &&
            entry->first_lba >= header.first_usable_lba &&
            entry->last_lba <= header.last_usable_lba &&
            entry->first_lba <= entry->last_lba &&
            read_volume(disk, entry->first_lba, entry->last_lba - entry->first_lba + 1,
                        NULL) == 0)
            return 0;
    }
    return -1;
}

int fat32_init(krexo_disk_t *disk) {
    uint8_t buf[512];
    g_disk = disk;
    cached_sec = UINT32_MAX;
    if (disk->read_sectors(disk->drive_id, 0, 1, buf) != 0)
        return -1;
    if (matches(buf + 82, (const uint8_t *)"FAT", 3) &&
        read_volume(disk, 0, UINT64_MAX, buf) == 0)
        return 0;
    if (buf[510] != 0x55 || buf[511] != 0xaa)
        return -1;
    for (int i = 0; i < 4; i++) {
        const mbr_partition_t *partition = (const void *)(buf + 446 + i * 16);
        if (partition->type == 0xee)
            return open_gpt_volume(disk, buf);
        if ((partition->type == 0x0c || partition->type == 0x0b) && partition->lba &&
            read_volume(disk, partition->lba, partition->sectors, NULL) == 0)
            return 0;
    }
    return -1;
}

static uint64_t get_cluster_lba(uint32_t cluster) {
    uint64_t fat_lba = g_partition_lba + g_vbr.reserved_sectors;
    uint64_t data_lba = fat_lba + (uint64_t)g_vbr.fat_count * g_vbr.sectors_per_fat;
    return data_lba + (uint64_t)(cluster - 2) * g_vbr.sectors_per_cluster;
}

static uint32_t get_next_cluster(uint32_t cluster) {
    if (cluster < 2 || cluster > last_cluster)
        return UINT32_MAX;
    uint64_t fat_lba = g_partition_lba + g_vbr.reserved_sectors;
    uint32_t ent_per_sec = 512 / 4;
    uint32_t sec = cluster / ent_per_sec;
    uint32_t off = cluster % ent_per_sec;
    

    if (cached_sec != sec) {
        if (g_disk->read_sectors(g_disk->drive_id, fat_lba + sec, 1, cache_buf) != 0) return 0xFFFFFFFF;
        cached_sec = sec;
    }
    return cache_buf[off] & 0x0FFFFFFF;
}

#ifndef NULL
#define NULL ((void*)0)
#endif

int fat32_find_file(const char* filename, uint32_t* out_cluster, uint32_t* out_size) {
    uint8_t buf[512];
    uint32_t cluster = g_vbr.root_cluster;

    // Convert filename to 8.3 format for comparison
    char tag[11];
    for (int i = 0; i < 11; i++) tag[i] = ' ';
    
    int dot = -1;
    for (int i = 0; filename[i]; i++) if (filename[i] == '.') { dot = i; break; }
    
    // Name part
    int nlen = (dot == -1) ? 0 : dot;
    if (dot == -1) { while(filename[nlen]) nlen++; }
    if (nlen > 8) nlen = 8;
    for (int i = 0; i < nlen; i++) {
        char c = filename[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        tag[i] = c;
    }
    
    // Ext part
    if (dot != -1) {
        for (int i = 0; i < 3 && filename[dot+1+i]; i++) {
            char c = filename[dot+1+i];
            if (c >= 'a' && c <= 'z') c -= 32;
            tag[8+i] = c;
        }
    }

    for (uint32_t visited = 0; cluster >= 2 && cluster <= last_cluster &&
         visited < last_cluster - 1; visited++) {
        uint64_t lba = get_cluster_lba(cluster);
        for (int s = 0; s < g_vbr.sectors_per_cluster; s++) {
            if (g_disk->read_sectors(g_disk->drive_id, lba + s, 1, buf) != 0) return -1;
            fat32_dir_entry_t* entries = (fat32_dir_entry_t*)buf;
            for (int i = 0; i < 512 / sizeof(fat32_dir_entry_t); i++) {
                if (entries[i].name[0] == 0x00) continue; // End of directory
                if (entries[i].name[0] == 0xE5 || entries[i].attr == 0x0F) continue; // Deleted or LFN
                
                int match = 1;
                // Match name portion (up to 8 chars), stopping at tilde or space
                for (int j = 0; j < 8; j++) {
                    if (tag[j] == ' ' || entries[i].name[j] == '~') break;
                    if (entries[i].name[j] != (uint8_t)tag[j]) { match = 0; break; }
                }
                
                // If name matched so far, verify extension
                if (match) {
                    for (int j = 0; j < 3; j++) {
                        if (tag[8+j] != ' ' && entries[i].name[8+j] != (uint8_t)tag[8+j]) { 
                            match = 0; break; 
                        }
                    }
                }

                if (match) {
                    *out_cluster = ((uint32_t)entries[i].cluster_high << 16) | entries[i].cluster_low;
                    *out_size = entries[i].size;
                    return 0;
                }
            }
        }
        cluster = get_next_cluster(cluster);
    }
    return -1;
}

int fat32_read_file(uint32_t cluster, void* buffer, uint32_t size) {
    uint8_t* out = (uint8_t*)buffer;
    if (!g_vbr.sectors_per_cluster)
        return -1;
    uint32_t remaining = size;
    uint8_t sector_buf[512];

    while (remaining > 0 && cluster >= 2 && cluster <= last_cluster) {
        uint32_t start_cluster = cluster;
        uint32_t cluster_count = 1;
        uint32_t next = get_next_cluster(cluster);
        
        // Find how many contiguous clusters we have (limit to 128 sectors total to be safe)
        while (next == cluster + 1 && next <= last_cluster &&
               remaining > cluster_count * g_vbr.sectors_per_cluster * 512 &&
               (cluster_count + 1) * g_vbr.sectors_per_cluster <= 128) {
            cluster_count++;
            cluster = next;
            next = get_next_cluster(cluster);
        }

        uint64_t lba = get_cluster_lba(start_cluster);
        uint32_t total_sectors = cluster_count * g_vbr.sectors_per_cluster;
        
        uint32_t full_sectors = remaining / 512;
        if (full_sectors > total_sectors)
            full_sectors = total_sectors;
        if (full_sectors) {
            if (g_disk->read_sectors(g_disk->drive_id, lba, full_sectors, out) != 0)
                return -1;
            out += full_sectors * 512;
            remaining -= full_sectors * 512;
        }
        if (full_sectors < total_sectors && remaining) {
            if (g_disk->read_sectors(g_disk->drive_id, lba + full_sectors, 1, sector_buf) != 0)
                return -1;
            for (uint32_t i = 0; i < remaining; i++)
                out[i] = sector_buf[i];
            remaining = 0;
        }
        cluster = next;
    }
    return remaining == 0 ? 0 : -1;
}

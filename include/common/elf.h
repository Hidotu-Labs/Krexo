#pragma once
#include <stddef.h>
#include <stdint.h>

#define ELF_MAGIC 0x464C457F

typedef struct {
    uint8_t  ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} Elf64_Ehdr;

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} Elf64_Phdr;

#define PT_LOAD 1
#define PT_INTERP 3

typedef struct {
    const Elf64_Phdr *segments;
    size_t segment_count;
    uint64_t base;
    uint64_t entry;
} krexo_elf_image_t;

// A zero result means the page range was entirely reserved or released.
typedef int (*krexo_elf_reserve_t)(void *context, uint64_t base,
                                   uint64_t length, int reserve);

const char *krexo_elf_load(const void *file, size_t file_size,
                           krexo_elf_reserve_t reserve, void *context,
                           krexo_elf_image_t *image);

void krexo_elf_release(const krexo_elf_image_t *image,
                       krexo_elf_reserve_t reserve, void *context);

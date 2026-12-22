#include <common/elf.h>

#define ELF_PAGE_SIZE 4096ULL
#define ELF_LOAD_MIN 0x100000ULL
#define ELF_LOAD_LIMIT 0x100000000ULL
#define ELF_EXECUTABLE 1

static uint64_t page_start(uint64_t address) {
  return address & ~(ELF_PAGE_SIZE - 1);
}

static uint64_t page_end(uint64_t address) {
  return page_start(address + ELF_PAGE_SIZE - 1);
}

// PT_LOAD entries are ordered by address. Merge segments that share pages so
// firmware can reserve each page once, including pages shared by text and data.
static int next_region(const krexo_elf_image_t *image, size_t *index,
                       uint64_t *base, uint64_t *end) {
  int found = 0;
  for (; *index < image->segment_count; ++*index) {
    const Elf64_Phdr *segment = &image->segments[*index];
    if (segment->type != PT_LOAD || !segment->memsz)
      continue;

    uint64_t start = page_start(segment->paddr);
    if (found && start > *end)
      break;
    if (!found)
      *base = start;
    *end = page_end(segment->paddr + segment->memsz);
    found = 1;
  }
  return found;
}

const char *krexo_elf_load(const void *file, size_t file_size,
                           krexo_elf_reserve_t reserve, void *context,
                           krexo_elf_image_t *image) {
  const Elf64_Ehdr *header = file;
  if (file_size < sizeof(*header))
    return "truncated ELF header";
  if (header->ident[0] != 0x7f || header->ident[1] != 'E' ||
      header->ident[2] != 'L' || header->ident[3] != 'F' ||
      header->ident[4] != 2 || header->ident[5] != 1 ||
      header->ident[6] != 1 || header->version != 1 ||
      header->type != 2 || header->machine != 62 ||
      header->ehsize != sizeof(*header))
    return "expected a little-endian x86-64 ELF executable";

  if (header->phentsize != sizeof(Elf64_Phdr) || !header->phnum ||
      header->phoff < sizeof(*header) || header->phoff % 8 ||
      header->phoff > file_size ||
      header->phnum * sizeof(Elf64_Phdr) > file_size - header->phoff)
    return "invalid ELF program header table";

  image->segments = (const void *)((const uint8_t *)file + (size_t)header->phoff);
  image->segment_count = header->phnum;
  image->entry = header->entry;
  image->base = ELF_LOAD_LIMIT;
  uint64_t previous_end = 0;
  int entry_found = 0;
  uint64_t file_start = (uintptr_t)file;
  uint64_t file_end = file_start + file_size;

  for (size_t i = 0; i < image->segment_count; i++) {
    const Elf64_Phdr *segment = &image->segments[i];
    if (segment->type == PT_INTERP)
      return "ELF interpreters are unsupported";
    if (segment->type != PT_LOAD)
      continue;
    if (segment->filesz > segment->memsz || segment->offset > file_size ||
        segment->filesz > file_size - segment->offset)
      return "invalid ELF segment file range";
    uint64_t alignment = segment->align;
    if (alignment > 1 && ((alignment & (alignment - 1)) ||
                         ((segment->vaddr ^ segment->offset) & (alignment - 1))))
      return "invalid ELF segment alignment";
    if (!segment->memsz)
      continue;
    if (segment->vaddr != segment->paddr || segment->paddr < ELF_LOAD_MIN ||
        segment->paddr >= ELF_LOAD_LIMIT ||
        segment->memsz > ELF_LOAD_LIMIT - segment->paddr)
      return "ELF segment must be identity-linked below 4 GiB";

    uint64_t end = segment->paddr + segment->memsz;
    if (segment->paddr < previous_end)
      return "ELF segment ranges overlap or are out of order";
    if (page_start(segment->paddr) < file_end && page_end(end) > file_start)
      return "ELF load pages overlap the staged file";
    if ((segment->flags & ELF_EXECUTABLE) && image->entry >= segment->paddr &&
        image->entry - segment->paddr < segment->filesz)
      entry_found = 1;

    if (image->base == ELF_LOAD_LIMIT)
      image->base = segment->paddr;
    previous_end = end;
  }
  if (!entry_found)
    return "ELF entry is outside executable file contents";

  size_t index = 0;
  uint64_t base, end;
  while (next_region(image, &index, &base, &end)) {
    if (reserve(context, base, end - base, 1) != 0) {
      uint64_t failed_base = base;
      index = 0;
      while (next_region(image, &index, &base, &end) && base < failed_base)
        reserve(context, base, end - base, 0);
      return "ELF load pages are unavailable";
    }
  }

  for (size_t i = 0; i < image->segment_count; i++) {
    const Elf64_Phdr *segment = &image->segments[i];
    if (segment->type != PT_LOAD || !segment->memsz)
      continue;
    uint8_t *dest = (void *)(uintptr_t)segment->paddr;
    const uint8_t *src = (const uint8_t *)file + (size_t)segment->offset;
    for (size_t byte = 0; byte < segment->filesz; byte++)
      dest[byte] = src[byte];
    for (size_t byte = (size_t)segment->filesz; byte < segment->memsz; byte++)
      dest[byte] = 0;
  }
  return NULL;
}

void krexo_elf_release(const krexo_elf_image_t *image,
                       krexo_elf_reserve_t reserve, void *context) {
  size_t index = 0;
  uint64_t base, end;
  while (next_region(image, &index, &base, &end))
    reserve(context, base, end - base, 0);
}

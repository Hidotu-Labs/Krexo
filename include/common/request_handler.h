#ifndef KREXO_REQUEST_HANDLER_H
#define KREXO_REQUEST_HANDLER_H

#include <common/elf.h>
#include <common/fb.h>
#include <common/mmap.h>
#include <common/requests.h>
#include <stddef.h>

const char *requests_handle(const krexo_elf_image_t *image, krexo_fb_t *fb,
                     krexo_mmap_t *mmap, const char *cmdline, uint32_t pml4,
                     void *dtb_ptr);

#endif

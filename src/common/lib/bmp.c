#include <common/fb.h>
#include <stdint.h>

#pragma pack(push, 1)
typedef struct {
  uint16_t type;
  uint32_t size;
  uint16_t reserved1;
  uint16_t reserved2;
  uint32_t offset;
} __attribute__((packed)) bmp_file_header_t;

typedef struct {
  uint32_t header_size;
  uint32_t width;
  uint32_t height;
  uint16_t planes;
  uint16_t bpp;
  uint32_t compression;
  uint32_t image_size;
  int32_t x_ppm;
  int32_t y_ppm;
  uint32_t colors_used;
  uint32_t important_colors;
} __attribute__((packed)) bmp_info_header_t;
#pragma pack(pop)

int krexo_bmp_supported(const uint8_t *data) {
  if (!data || data[0] != 'B' || data[1] != 'M') return 0;
  const bmp_info_header_t *info = (const void *)(data + sizeof(bmp_file_header_t));
  return (info->bpp == 24 || info->bpp == 32) &&
         info->width && info->width <= (INT32_MAX - 3) / 4 &&
         info->height && info->height != 0x80000000u;
}

void krexo_fb_draw_bmp_rect(krexo_fb_t *fb, uint8_t *data, uint32_t x_start, uint32_t y_start, uint32_t w, uint32_t h) {
  bmp_file_header_t *file_header = (bmp_file_header_t *)data;
  bmp_info_header_t *info_header = (bmp_info_header_t *)(data + sizeof(bmp_file_header_t));

  if (!krexo_bmp_supported(data) || x_start >= fb->width || y_start >= fb->height) return;
  if (w > fb->width - x_start) w = fb->width - x_start;
  if (h > fb->height - y_start) h = fb->height - y_start;

  int bmp_w = (int)info_header->width;
  int bmp_h = (int)info_header->height;
  int is_top_down = (bmp_h < 0);
  if (bmp_h < 0) bmp_h = -bmp_h;

  uint8_t *pixels = data + file_header->offset;
  int bpp = (int)info_header->bpp / 8;
  int row_size = (bmp_w * bpp + 3) & ~3;

  // Reuse source byte offsets across rows. Bound stack use even on wide displays.
  uint32_t offsets[1024];
  for (uint32_t left = x_start; left < x_start + w; ) {
    uint32_t count = x_start + w - left;
    if (count > 1024) count = 1024;
    for (uint32_t i = 0; i < count; i++)
      offsets[i] = ((uintptr_t)(left + i) * bmp_w / fb->width) * bpp;

    for (uint32_t y = y_start; y < y_start + h; y++) {
      uint32_t src_y = (uintptr_t)y * bmp_h / fb->height;
      if (!is_top_down) src_y = bmp_h - 1 - src_y;
      const uint8_t *row = pixels + (uintptr_t)src_y * row_size;
      if (fb->bpp == 32) {
        uint32_t *dst = (uint32_t *)((uintptr_t)fb->base + y * fb->pitch) + left;
        int swap = fb->format == KREXO_FB_FORMAT_RGBX_8888;
        for (uint32_t i = 0; i < count; i++) {
          const uint8_t *p = row + offsets[i];
          dst[i] = (p[swap ? 0 : 2] << 16) | (p[1] << 8) | p[swap ? 2 : 0];
        }
      } else {
        for (uint32_t i = 0; i < count; i++) {
          const uint8_t *p = row + offsets[i];
          krexo_fb_put_pixel(fb, left + i, y, (p[2] << 16) | (p[1] << 8) | p[0]);
        }
      }
    }
    left += count;
  }
}

void krexo_fb_draw_bmp(krexo_fb_t *fb, uint8_t *data) {
  krexo_fb_draw_bmp_rect(fb, data, 0, 0, fb->width, fb->height);
}

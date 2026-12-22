#include <common/fb.h>
#include <common/font.h>
#include <common/kprint.h>
#include <stdint.h>

uint32_t krexo_fb_get_pixel(krexo_fb_t *fb, uint32_t x, uint32_t y) {
  if (x >= fb->width || y >= fb->height)
    return 0;
  if (fb->bpp == 32) {
    uint32_t color = *(uint32_t *)((uint8_t *)fb->base + y * fb->pitch + x * 4);
    
    // If hardware is BGR, the 32-bit value in memory is 0xXXRRGGBB (Little Endian)
    // No, wait. 
    // If Byte 0=B, 1=G, 2=R, then as a 32-bit uint it is 0xXXRRGGBB.
    // If Byte 0=R, 1=G, 2=B, then as a 32-bit uint it is 0xXXBBGGRR.
    
    if (fb->format == KREXO_FB_FORMAT_RGBX_8888) {
      // Swap R and B to get 0xRRGGBB constant format
      uint8_t r = color & 0xFF;
      uint8_t b = (color >> 16) & 0xFF;
      color = (color & 0xFF00FF00) | (r << 16) | b;
    }
    return color & 0xFFFFFF;
  }
  return 0;
}

static inline uint32_t native_color(const krexo_fb_t *fb, uint32_t color) {
  if (fb->format == KREXO_FB_FORMAT_RGBX_8888)
    return (color & 0xFF00FF00) | ((color & 0xFF) << 16) | ((color >> 16) & 0xFF);
  return color;
}

void krexo_fb_put_pixel(krexo_fb_t *fb, uint32_t x, uint32_t y,
                        uint32_t color) {
  if (x >= fb->width || y >= fb->height)
    return;

  if (fb->bpp == 32) {
    uint32_t *pixel = (uint32_t *)((uint8_t *)fb->base + y * fb->pitch + x * 4);

    *pixel = native_color(fb, color);
  } else if (fb->bpp == 24) {
    uint8_t *pixel = (uint8_t *)fb->base + y * fb->pitch + x * 3;
    if (fb->format == KREXO_FB_FORMAT_BGRX_8888) {
      pixel[0] = color & 0xFF;         // B
      pixel[1] = (color >> 8) & 0xFF;  // G
      pixel[2] = (color >> 16) & 0xFF; // R
    } else {
      pixel[0] = (color >> 16) & 0xFF; // R
      pixel[1] = (color >> 8) & 0xFF;  // G
      pixel[2] = color & 0xFF;         // B
    }
  }
}

void krexo_fb_fill_rect(krexo_fb_t *fb, uint32_t x, uint32_t y, uint32_t w,
                        uint32_t h, uint32_t color) {
  if (x >= fb->width || y >= fb->height) return;
  if (w > fb->width - x) w = fb->width - x;
  if (h > fb->height - y) h = fb->height - y;
  uint32_t value = native_color(fb, color);
  for (uint32_t row = y; row < y + h; row++) {
    if (fb->bpp == 32) {
      uint32_t *dst = (uint32_t *)((uintptr_t)fb->base + row * fb->pitch) + x;
      for (uint32_t i = 0; i < w; i++) dst[i] = value;
    } else {
      for (uint32_t i = 0; i < w; i++) krexo_fb_put_pixel(fb, x + i, row, color);
    }
  }
}

void krexo_fb_draw_rect_outline(krexo_fb_t *fb, uint32_t x, uint32_t y,
                                uint32_t w, uint32_t h, uint32_t color) {
  for (uint32_t col = x; col < x + w; col++) {
    krexo_fb_put_pixel(fb, col, y, color);
    krexo_fb_put_pixel(fb, col, y + h - 1, color);
  }
  for (uint32_t row = y; row < y + h; row++) {
    krexo_fb_put_pixel(fb, x, row, color);
    krexo_fb_put_pixel(fb, x + w - 1, row, color);
  }
}

void krexo_fb_draw_gradient(krexo_fb_t *fb, uint32_t color_top,
                            uint32_t color_bottom) {
  for (uint32_t y = 0; y < fb->height; y++) {
    uint8_t r1 = (color_top >> 16) & 0xFF;
    uint8_t g1 = (color_top >> 8) & 0xFF;
    uint8_t b1 = color_top & 0xFF;

    uint8_t r2 = (color_bottom >> 16) & 0xFF;
    uint8_t g2 = (color_bottom >> 8) & 0xFF;
    uint8_t b2 = color_bottom & 0xFF;

    uint8_t r = r1 + (int)(r2 - r1) * (int)y / (int)fb->height;
    uint8_t g = g1 + (int)(g2 - g1) * (int)y / (int)fb->height;
    uint8_t b = b1 + (int)(b2 - b1) * (int)y / (int)fb->height;

    uint32_t color = (r << 16) | (g << 8) | b;

    krexo_fb_fill_rect(fb, 0, y, fb->width, 1, color);
  }
}

void krexo_fb_draw_char(krexo_fb_t *fb, uint32_t x, uint32_t y, char c,
                        uint32_t color) {
  if ((unsigned char)c >= 128)
    return;

  for (int row = 0; row < 16; row++) {
    uint8_t row_data = krexo_font8x16[(uint8_t)c][row];
    for (int col = 0; col < 8; col++) {
      if (row_data & (0x80 >> col)) {
        krexo_fb_put_pixel(fb, x + col, y + row, color);
      }
    }
  }
}

void krexo_fb_draw_string(krexo_fb_t *fb, uint32_t x, uint32_t y,
                          const char *str, uint32_t color) {
  while (*str) {
    krexo_fb_draw_char(fb, x, y, *str, color);
    x += 8;
    str++;
  }
}

void krexo_fb_draw_noise_bg_rect(krexo_fb_t *fb, uint32_t x_start, uint32_t y_start, uint32_t w, uint32_t h, uint32_t base_color) {
  uint8_t r_base = (base_color >> 16) & 0xFF;
  uint8_t g_base = (base_color >> 8) & 0xFF;
  uint8_t b_base = base_color & 0xFF;

  if (fb->bpp != 32) {
    // Fallback for non-32bit
    for (uint32_t y = y_start; y < y_start + h && y < fb->height; y++) {
      for (uint32_t x = x_start; x < x_start + w && x < fb->width; x++) {
        uint32_t hash = (x * 1597463007U) ^ (y * 2731467445U);
        uint8_t noise = (hash >> 13) & 0x7;
        uint32_t color = ((r_base > noise ? r_base - noise : 0) << 16) |
                         ((g_base > noise ? g_base - noise : 0) << 8)  |
                         (b_base > noise ? b_base - noise : 0);
        krexo_fb_put_pixel(fb, x, y, color);
      }
    }
    return;
  }

  for (uint32_t y = y_start; y < y_start + h && y < fb->height; y++) {
    uint32_t *pixel_ptr = (uint32_t *)((uint8_t *)fb->base + y * fb->pitch + x_start * 4);
    uint32_t y_grad_r = (r_base * (fb->height - y)) / fb->height;
    uint32_t y_grad_g = (g_base * (fb->height - y)) / fb->height;
    uint32_t y_grad_b = (b_base * (fb->height - y)) / fb->height;

    for (uint32_t x = x_start; x < x_start + w && x < fb->width; x++) {
      uint32_t hash = (x * 1597463007U) ^ (y * 2731467445U);
      uint8_t noise = (hash >> 13) & 0x7;
      
      uint32_t r = (y_grad_r > noise) ? y_grad_r - noise : 0;
      uint32_t g = (y_grad_g > noise) ? y_grad_g - noise : 0;
      uint32_t b = (y_grad_b > noise) ? y_grad_b - noise : 0;

      if (fb->format == KREXO_FB_FORMAT_RGBX_8888) {
        *pixel_ptr++ = (r << 16) | (g << 8) | b;
      } else {
        *pixel_ptr++ = (b << 16) | (g << 8) | r;
      }
    }
  }
}

void krexo_fb_draw_noise_bg(krexo_fb_t *fb, uint32_t base_color) {
  krexo_fb_draw_noise_bg_rect(fb, 0, 0, fb->width, fb->height, base_color);
}

void krexo_fb_draw_rect_transparent(krexo_fb_t *fb, uint32_t x, uint32_t y,
                                    uint32_t w, uint32_t h, uint32_t color,
                                    uint8_t opacity) {
  if (fb->bpp != 32) {
    // get_pixel returns black in other modes.
    uint32_t r = ((color >> 16) & 255) * opacity >> 8;
    uint32_t g = ((color >> 8) & 255) * opacity >> 8;
    uint32_t b = (color & 255) * opacity >> 8;
    krexo_fb_fill_rect(fb, x, y, w, h, (r << 16) | (g << 8) | b);
    return;
  }
  if (x >= fb->width || y >= fb->height) return;
  if (w > fb->width - x) w = fb->width - x;
  if (h > fb->height - y) h = fb->height - y;

  // Blend red and blue together. Each weighted sum fits in its 16-bit lane.
  color = native_color(fb, color);
  const uint32_t rb = (color & 0xFF00FF) * opacity;
  const uint32_t g = (color & 0x00FF00) * opacity;
  const uint32_t inv = 255 - opacity;
  for (uint32_t row = y; row < y + h; row++) {
    uint32_t *dst = (uint32_t *)((uintptr_t)fb->base + row * fb->pitch) + x;
    for (uint32_t i = 0; i < w; i++) {
      uint32_t bg = dst[i];
      uint32_t mixed_rb = (rb + (bg & 0xFF00FF) * inv) >> 8;
      uint32_t mixed_g = (g + (bg & 0x00FF00) * inv) >> 8;
      dst[i] = (mixed_rb & 0xFF00FF) | (mixed_g & 0x00FF00);
    }
  }
}

void krexo_fb_print_info(krexo_fb_t *fb) {
  kprintf("Framebuffer Info:\n");
  kprintf("  Base: %p\n", fb->base);
  kprintf("  Size: %u bytes\n", (uint32_t)fb->size);
  kprintf("  Resolution: %ux%u\n", fb->width, fb->height);
  kprintf("  Pitch: %u bytes\n", fb->pitch);
  kprintf("  BPP: %u\n", fb->bpp);

  const char *fmt_str;
  switch (fb->format) {
  case KREXO_FB_FORMAT_RGBX_8888:
    fmt_str = "RGBX8888";
    break;
  case KREXO_FB_FORMAT_BGRX_8888:
    fmt_str = "BGRX8888";
    break;
  default:
    fmt_str = "Unknown";
    break;
  }
  kprintf("  Format: %s\n", fmt_str);
}

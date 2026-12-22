#include <common/menu.h>
#include <common/fb.h>
#include <common/keys.h>
#include <common/kprint.h>
#include <stddef.h>
#include <stdint.h>

static void menu_draw_string_centered(krexo_fb_t *fb, int x_start, int width, int y,
                                      const char *str, uint32_t color) {
  int len = 0;
  while (str[len])
    len++;
  int x = x_start + (width - (len * 8)) / 2;
  krexo_fb_draw_string(fb, x, y, str, color);
}

static void menu_draw_centered(krexo_fb_t *fb, int y, const char *str,
                               uint32_t color) {
  menu_draw_string_centered(fb, 0, fb->width, y, str, color);
}

static void menu_repair_rect(krexo_fb_t *fb, krexo_config_t *config, uint8_t *bg_data, int x, int y, int w, int h, int box_x, int box_y, int box_w, int box_h, uint8_t opacity) {
  if (!krexo_bmp_supported(bg_data))
    krexo_fb_fill_rect(fb, x, y, w, h, config->background_color);

  if (bg_data) {
    krexo_fb_draw_image_rect(fb, bg_data, x, y, w, h);
  }

  int overlap_x = (x > box_x) ? x : box_x;
  int overlap_y = (y > box_y) ? y : box_y;
  int overlap_x2 = (x + w < box_x + box_w) ? x + w : box_x + box_w;
  int overlap_y2 = (y + h < box_y + box_h) ? y + h : box_y + box_h;

  if (overlap_x2 > overlap_x && overlap_y2 > overlap_y) {
    krexo_fb_draw_rect_transparent(fb, overlap_x, overlap_y, overlap_x2 - overlap_x, overlap_y2 - overlap_y, config->ui_menu_bg, opacity);
    if (overlap_y < box_y + 35) {
       int title_y2 = (overlap_y2 < box_y + 35) ? overlap_y2 : box_y + 35;
       krexo_fb_fill_rect(fb, overlap_x, overlap_y, overlap_x2 - overlap_x, title_y2 - overlap_y, config->ui_menu_bg);
    }
  }
}

// Publish completed rows only, so a scanout cannot catch the background
// restoration or blending passes between two selection states.
static void present_rect(krexo_fb_t *screen, krexo_fb_t *frame,
                         uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  if (x >= frame->width || y >= frame->height) return;
  if (w > frame->width - x) w = frame->width - x;
  if (h > frame->height - y) h = frame->height - y;
  uint32_t bytes = frame->bpp / 8;
  for (uint32_t row = y; row < y + h; row++) {
    uintptr_t offset = row * frame->pitch + x * bytes;
    uintptr_t dst = (uintptr_t)screen->base + offset;
    uintptr_t src = (uintptr_t)frame->base + offset;
    uintptr_t count = w * bytes;
    if (count % 4 == 0) {
      count /= 4;
      __asm__ volatile("rep movsl" : "+D"(dst), "+S"(src), "+c"(count) : : "memory");
    } else {
      __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(count) : : "memory");
    }
  }
}

static void render_menu(krexo_fb_t *fb, krexo_config_t *config, int selected,
                        int timeout, uint8_t *bg_data, int force_redraw,
                        krexo_fb_t *screen) {
  static uint32_t last_bg = 0xFFFFFFFF;
  static uint8_t *last_bg_data = NULL;
  static int last_selected = -1;
  static int last_timeout = -1;

  int box_w = (fb->width > 600) ? 500 : (fb->width * 4 / 5);
  int box_h = (config->count * 45) + 100;
  int box_x = (fb->width - box_w) / 2;
  int box_y = (fb->height - box_h) / 2 - 40;

  int full = force_redraw || config->background_color != last_bg || bg_data != last_bg_data;
  int previous = last_selected;
  int timeout_changed = timeout != last_timeout;
  if (full) {
    // A scaled BMP overwrites the whole screen.
    if (!krexo_bmp_supported(bg_data))
      krexo_fb_fill_rect(fb, 0, 0, fb->width, fb->height, config->background_color);

    if (bg_data) {
      krexo_fb_draw_image(fb, bg_data);
    }
    last_bg = config->background_color;
    last_bg_data = bg_data;

    krexo_fb_draw_rect_transparent(fb, box_x, box_y, box_w, box_h, config->ui_menu_bg, 190);
    krexo_fb_draw_rect_outline(fb, box_x, box_y, box_w, box_h, config->ui_menu_border);
    krexo_fb_fill_rect(fb, box_x, box_y, box_w, 35, config->ui_menu_bg);
    krexo_fb_draw_rect_outline(fb, box_x, box_y, box_w, 35, config->ui_menu_border);
    krexo_fb_draw_string(fb, box_x + 20, box_y + 10, "KREXO BOOT MANAGER", config->ui_menu_title);
    menu_draw_centered(fb, fb->height - 60, "Navigation: UP/DOWN / ENTER / E (Edit) / S (Setup)", config->ui_menu_help);

    last_selected = -1; 
    last_timeout = -1;
  }

  int entry_y_start = box_y + 60;
  if (selected != last_selected) {
    if (last_selected >= 0 && last_selected < config->count) {
      int y_box = entry_y_start + (last_selected * 45) - 8;
      int y_text = y_box + (32 - 16) / 2;
      menu_repair_rect(fb, config, bg_data, box_x + 10, y_box, box_w - 20, 32, box_x, box_y, box_w, box_h, 190);
      krexo_fb_draw_string(fb, box_x + 30, y_text, config->entries[last_selected].name, config->ui_menu_text);
    }
    if (selected >= 0 && selected < config->count) {
      int y_box = entry_y_start + (selected * 45) - 8;
      int y_text = y_box + (32 - 16) / 2;
      menu_repair_rect(fb, config, bg_data, box_x + 10, y_box, box_w - 20, 32, box_x, box_y, box_w, box_h, 190);
      krexo_fb_draw_rect_transparent(fb, box_x + 10, y_box, box_w - 20, 32, config->ui_menu_sel_bg, 150);
      krexo_fb_draw_rect_outline(fb, box_x + 10, y_box, box_w - 20, 32, config->ui_menu_title);
      krexo_fb_draw_string(fb, box_x + 30, y_text, config->entries[selected].name, config->ui_menu_text_sel);
    }
    if (last_selected == -1) {
      for (int i = 0; i < config->count; i++) {
        if (i == selected) continue;
        int y_box = entry_y_start + (i * 45) - 8;
        int y_text = y_box + (32 - 16) / 2;
        krexo_fb_draw_string(fb, box_x + 30, y_text, config->entries[i].name, config->ui_menu_text);
      }
    }
    last_selected = selected;
  }

  if (timeout != last_timeout) {
    menu_repair_rect(fb, config, bg_data, box_x + 20, box_y + box_h - 30, box_w - 40, 20, box_x, box_y, box_w, box_h, 190);
    if (timeout > 0) {
      char tbuf[64];
      ksprintf(tbuf, "Automatic boot in %ds", timeout);
      krexo_fb_draw_string(fb, box_x + 20, box_y + box_h - 30, tbuf, config->ui_menu_accent);
    }
    last_timeout = timeout;
  }

  if (!screen) return;
  if (full) {
    present_rect(screen, fb, 0, 0, fb->width, fb->height);
    return;
  }
  if (selected != previous) {
    for (int i = 0; i < config->count; i++) {
      if (i == previous || i == selected)
        present_rect(screen, fb, box_x + 10, entry_y_start + i * 45 - 8, box_w - 20, 32);
    }
  }
  if (timeout_changed)
    present_rect(screen, fb, box_x + 20, box_y + box_h - 30, box_w - 40, 20);
}

void menu_draw(krexo_fb_t *fb, krexo_config_t *config, int selected,
               int timeout, uint8_t *bg_data, int force_redraw) {
  render_menu(fb, config, selected, timeout, bg_data, force_redraw, NULL);
}

static void draw_error_line(krexo_fb_t *fb, uint32_t *y, const char *text,
                            uint32_t foreground, uint32_t background) {
  char line[128];
  if (fb->width <= 32)
    return;
  size_t columns = (fb->width - 32) / 8;
  if (columns >= sizeof(line))
    columns = sizeof(line) - 1;
  do {
    size_t len = 0;
    while (len < columns && *text)
      line[len++] = *text++;
    line[len] = 0;
    krexo_fb_fill_rect(fb, 0, *y, fb->width, 18, background);
    krexo_fb_draw_string(fb, 16, *y + 1, line, foreground);
    *y += 18;
  } while (*text && *y < fb->height);
}

static void draw_boot_error(krexo_fb_t *fb, const krexo_config_t *config,
                            const krexo_boot_entry_t *entry, const char *error) {
  uint32_t y = 0;
  char title[80], path[144];
  ksprintf(title, "Boot failed: %s", entry->name);
  ksprintf(path, "Kernel: %s", entry->kernel_path);
  draw_error_line(fb, &y, title, config->ui_menu_title, config->ui_menu_bg);
  draw_error_line(fb, &y, path, config->ui_menu_text, config->ui_menu_bg);
  draw_error_line(fb, &y, error, config->ui_menu_text, config->ui_menu_bg);
}

static void draw_text_menu(const krexo_menu_view_t *view,
                           const krexo_config_t *config, int selected,
                           int timeout, const char *error) {
  view->clear_text();
  kprintf("KREXO BOOT MANAGER (text mode)\n\n");
  if (error) {
    const krexo_boot_entry_t *entry = &config->entries[selected];
    kprintf("Boot failed: %s\nKernel: %s\n%s\n\n", entry->name,
            entry->kernel_path, error);
  }
  for (int i = 0; i < config->count; i++)
    kprintf("%c %s\n", i == selected ? '>' : ' ', config->entries[i].name);
  kprintf("\nUP/DOWN: select  ENTER: boot  E: edit  S: setup\n");
  if (timeout > 0)
    kprintf("Automatic boot in %ds\n", timeout);
}

static void menu_edit_entry(const krexo_menu_view_t *view, krexo_config_t *config,
                            int entry_idx, int (*get_key)(void), void (*delay_ms)(int)) {
  krexo_fb_t *fb = view->fb;
  krexo_boot_entry_t *entry = &config->entries[entry_idx];
  char buffer[256];
  int pos = 0;
  while (pos < 255 && entry->cmdline[pos]) {
    buffer[pos] = entry->cmdline[pos];
    pos++;
  }
  buffer[pos] = 0;

  int last_pos = -1;

  int y = fb ? (int)fb->height - 180 : 0;
  int box_x = fb ? fb->width / 8 : 0;
  int box_y = y - 10;
  int box_w = fb ? fb->width * 6 / 8 : 0;
  int box_h = 100;

  while (1) {
    if (pos != last_pos) {
      if (!fb) {
        view->clear_text();
        kprintf("Edit command line: %s\n\n> %s_\n\n"
                "ENTER: save  ESC: discard\n", entry->name, buffer);
      } else {
        if (last_pos == -1) {
          // Initial Full Draw of the editor box
          krexo_fb_draw_rect_transparent(fb, box_x, box_y, box_w, box_h, config->ui_menu_bg, 220);
          krexo_fb_draw_rect_outline(fb, box_x, box_y, box_w, box_h, config->ui_menu_help);
          krexo_fb_draw_string(fb, box_x + 20, y + 3, "EDIT COMMAND LINE:", config->ui_menu_text_sel);
          krexo_fb_draw_string(fb, box_x + 20, y + 61, "[ENTER] Save Changes    [ESC] Discard", config->ui_menu_help);
        } else {
          // Partial Update: Repair only the edit line area
          menu_repair_rect(fb, config, view->background, box_x + 20, y + 32, box_w - 40, 20, box_x, box_y, box_w, box_h, 220);
        }

        char display[300];
        ksprintf(display, "> %s ", buffer);
        int dlen = 0;
        while (display[dlen]) dlen++;
        display[dlen] = '_';
        display[dlen + 1] = 0;

        krexo_fb_draw_string(fb, box_x + 20, y + 32, display, config->ui_menu_text);
      }
      last_pos = pos;
    }

    int key = get_key();
    if (key != KREXO_KEY_NONE) {
      if (key == KREXO_KEY_ENTER) {
        int i = 0;
        for (; buffer[i] && i < 255; i++)
          entry->cmdline[i] = buffer[i];
        entry->cmdline[i] = 0;
        break;
      } else if (key == KREXO_KEY_ESC) {
        break;
      } else if (key == KREXO_KEY_BACKSPACE || key == '\b') {
        if (pos > 0) {
          buffer[--pos] = 0;
        }
      } else if (key >= 32 && key <= 126 && pos < 255) {
        buffer[pos++] = (char)key;
        buffer[pos] = 0;
      }
    }
    delay_ms(10);
  }
}

int menu_select(const krexo_menu_view_t *view, krexo_config_t *config,
                int (*get_key)(void), void (*delay_ms)(int), int selected,
                const char *error) {
  krexo_fb_t *fb = view->fb;
  krexo_fb_t frame;
  if (fb) {
    frame = *fb;
    if (view->back_buffer)
      frame.base = (uintptr_t)view->back_buffer;
  }
  int timeout_ms = config->timeout * 1000;
  int cancel_timeout = error || config->timeout == 0;

  int last_selected = -1;
  int last_display_sec = -1;

  while (1) {
    int display_sec = cancel_timeout ? 0 : (timeout_ms + 999) / 1000;
    if (selected != last_selected || display_sec != last_display_sec) {
      if (fb) {
        render_menu(&frame, config, selected, display_sec, view->background,
                    last_selected < 0, view->back_buffer ? fb : NULL);
        if (error)
          draw_boot_error(fb, config, &config->entries[selected], error);
      } else {
        draw_text_menu(view, config, selected, display_sec, error);
      }
      last_selected = selected;
      last_display_sec = display_sec;
    }

    int key = get_key();
    if (key != KREXO_KEY_NONE) {
      cancel_timeout = 1;
      if (key == KREXO_KEY_ENTER)
        return selected;
      if (key == KREXO_KEY_SETUP)
        return -2;
      if (error && (key == KREXO_KEY_UP || key == KREXO_KEY_DOWN ||
                    key == KREXO_KEY_EDIT || key == KREXO_KEY_ESC)) {
        error = NULL;
        last_selected = -1;
      }
      if (key == KREXO_KEY_UP) {
        selected = (selected > 0) ? selected - 1 : config->count - 1;
      } else if (key == KREXO_KEY_DOWN) {
        selected = (selected < config->count - 1) ? selected + 1 : 0;
      } else if (key == KREXO_KEY_EDIT) {
        menu_edit_entry(view, config, selected, get_key, delay_ms);
        last_selected = -1;
      }
      continue;
    }

    delay_ms(10);
    if (!cancel_timeout) {
      timeout_ms -= 10;
      if (timeout_ms <= 0)
        return selected;
    }
  }
}

int menu_loop(krexo_fb_t *fb, krexo_config_t *config, int (*get_key)(void),
              void (*delay_ms)(int), uint8_t *bg_data, void *back_buffer) {
  const krexo_menu_view_t view = {
      .fb = fb, .background = bg_data, .back_buffer = back_buffer,
  };
  return menu_select(&view, config, get_key, delay_ms, 0, NULL);
}

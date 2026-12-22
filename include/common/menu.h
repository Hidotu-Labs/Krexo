#ifndef KREXO_MENU_H
#define KREXO_MENU_H

#include <common/config.h>
#include <common/fb.h>

// Draws the boot menu
void menu_draw(krexo_fb_t* fb, krexo_config_t* config, int selected, int timeout, uint8_t *bg_data, int force_redraw);

typedef struct {
    krexo_fb_t *fb;  // NULL selects the firmware text console.
    uint8_t *background;
    void *back_buffer;
    void (*clear_text)(void);
} krexo_menu_view_t;

// After an error, highlight the failed entry and wait for manual selection.
int menu_select(const krexo_menu_view_t *view, krexo_config_t *config,
                int (*get_key)(void), void (*delay_ms)(int), int selected,
                const char *error);

// Runs the graphical menu. back_buffer may be NULL or point to fb->size bytes.
int menu_loop(krexo_fb_t* fb, krexo_config_t* config, int (*get_key)(void), void (*delay_ms)(int), uint8_t *bg_data, void *back_buffer);

#endif // KREXO_MENU_H

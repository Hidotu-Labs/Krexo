#include <common/menu.h>
#include <common/keys.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

void debug_putc(char c) { (void)c; }

static uint8_t *load(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file || fseek(file, 0, SEEK_END)) {
        perror(path);
        exit(1);
    }
    long size = ftell(file);
    rewind(file);
    uint8_t *data = calloc(size + 1, 1);
    if (size <= 0 || !data || fread(data, 1, size, file) != (size_t)size)
        exit(1);
    fclose(file);
    return data;
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

enum workload { BACKGROUND, SELECT, COUNTDOWN, SOLID };

static double measure(krexo_fb_t *fb, krexo_config_t *config, uint8_t *bmp,
                      enum workload task, const char *name, uint32_t expected) {
    double samples[11];
    int full = task == BACKGROUND || task == SOLID;
    int batch = full ? 5 : 100;
    uint8_t *image = task == SOLID ? NULL : bmp;
    menu_draw(fb, config, 0, 5, image, 1);
    for (int i = 0; i < 11; i++) {
        double start = now_ms();
        for (int j = 0; j < batch; j++) {
            int selected = task == SELECT ? (j + 1) % 2 : 0;
            int seconds = task == COUNTDOWN ? 4 + j % 2 : 5;
            menu_draw(fb, config, selected, seconds, image, full);
        }
        samples[i] = (now_ms() - start) / batch;
    }
    qsort(samples, 11, sizeof(double), compare);
    if (!full) menu_draw(fb, config, task == SELECT, task == COUNTDOWN ? 4 : 5, image, 0);
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < fb->size; i++)
        hash = (hash ^ ((uint8_t *)fb->base)[i]) * 16777619u;
    printf("%-14s %9.4f ms   %08x\n", name, samples[5], hash);
    if (hash != expected) {
        fprintf(stderr, "Expected %08x for %s with stock assets and krexo.conf\n", expected, name);
        exit(1);
    }
    return samples[5];
}

// Compare every published selection to a forced redraw, including the first
// Up press which wraps to the last entry and cancels the countdown.
static int moves;
static int arrow_key(void) {
    if (moves == 0) return KREXO_KEY_ENTER;
    moves--;
    return KREXO_KEY_UP;
}

static void no_delay(int ms) { (void)ms; }

static void check_navigation(krexo_fb_t *fb, krexo_config_t *config, uint8_t *bmp) {
    void *back = malloc(fb->size);
    if (!back) exit(1);
    krexo_fb_t reference = *fb;
    reference.base = (uintptr_t)back;
    for (int n = 1; n <= config->count + 1; n++) {
        moves = n;
        int selected = menu_loop(fb, config, arrow_key, no_delay, bmp, back);
        int expected = (config->count - n % config->count) % config->count;
        menu_draw(&reference, config, expected, 0, bmp, 1);
        if (selected != expected || memcmp((void *)fb->base, back, fb->size)) {
            fprintf(stderr, "Buffered menu mismatch after %d Up presses\n", n);
            exit(1);
        }
    }
    free(back);
    printf("Buffered Up-arrow navigation matches full redraws (%u bpp)\n", fb->bpp);
}

int main(void) {
    uint8_t *bmp = load("assets/background.bmp");
    uint8_t *text = load("krexo.conf");
    krexo_config_t config = {0};
    config_parse((char *)text, &config);
    if (config.count < 2) return 1;
    krexo_fb_t fb = {.width = 1024, .height = 768, .pitch = 1024 * 4,
                     .bpp = 32, .format = KREXO_FB_FORMAT_BGRX_8888,
                     .size = 1024 * 768 * 4};
    fb.base = (uintptr_t)calloc(1, fb.size);
    if (!fb.base) return 1;
    double full = measure(&fb, &config, bmp, BACKGROUND, "BMP menu", 0xbb12c739);
    double select = measure(&fb, &config, bmp, SELECT, "Selection", 0x7fb708d1);
    double tick = measure(&fb, &config, bmp, COUNTDOWN, "Countdown", 0x0f9c2303);
    measure(&fb, &config, bmp, SOLID, "Solid menu", 0x841f3c7a);
    check_navigation(&fb, &config, bmp);
    // SeaBIOS VBE mode 0x11b uses 24-bit BGR at 1280x1024.
    free((void *)fb.base);
    fb.width = 1280;
    fb.height = 1024;
    fb.bpp = 24;
    fb.pitch = fb.width * 3;
    fb.size = fb.pitch * fb.height;
    fb.base = (uintptr_t)calloc(1, fb.size);
    if (!fb.base) return 1;
    check_navigation(&fb, &config, bmp);
    double session = full + 2 * select + 4 * tick;
    printf("Menu session %.4f ms   Score %.1f\n", session, 100 * 3.6840 / session);
    free((void *)fb.base);
    free(text);
    free(bmp);
    return 0;
}

/* LVGL: retained objects and a software renderer; the output is the repainted
 * pixels. LVGL has no virtual list, so the rows in view reuse one set of objects. */
#include "bench.h"
#include "lvgl.h"

enum { SLOTS = 27 };

static uint32_t pixels[WIN_W * WIN_H];
static lv_display_t *display;
static lv_obj_t *slots[SLOTS];
static int shown[SLOTS];
static long painted;

static uint32_t tick(void) { return (uint32_t)(now_ns() / 1e6); }

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *data) {
    (void)data;
    painted += lv_area_get_size(area);
    lv_display_flush_ready(d);
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, const char *s) {
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_text_color(o, lv_color_make(225, 230, 240), 0);
    lv_label_set_text(o, s);
    return o;
}

static lv_color_t row_color(int i) { return lv_color_make(feed_red(i), feed_green(i), feed_blue(i)); }

/* Puts every row in view on its slot; only slots that take a new row change their text. */
static void place(void) {
    for (int i = feed_first(); i < feed_end(); i++) {
        lv_obj_t *slot = slots[i % SLOTS];
        lv_obj_set_y(slot, GAP + i * STEP - (int)feed.scroll);
        if (shown[i % SLOTS] == i) continue;
        shown[i % SLOTS] = i;
        lv_obj_set_style_bg_color(slot, row_color(i), 0);
        lv_label_set_text(lv_obj_get_child(slot, 0), feed_text(i));
    }
}

static void first(void) {
    lv_init();
    lv_tick_set_cb(tick);
    display = lv_display_create(WIN_W, WIN_H);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(display, pixels, NULL, sizeof pixels, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush);
    lv_color_t surface = lv_color_make(30, 34, 48);
    lv_obj_t *root = box(lv_screen_active(), 0, 0, WIN_W, WIN_H, lv_color_make(13, 15, 23));
    label(box(root, 0, 0, WIN_W, HEAD_H, surface), 8, 12, "Ovel workspace");
    lv_obj_t *run = box(box(root, 0, HEAD_H, SIDE_W, FEED_H, surface), 8, 8, 60, 20, lv_color_make(59, 130, 246));
    label(run, 16, 2, "Run");
    lv_obj_t *list = box(root, SIDE_W, HEAD_H, WIN_W - SIDE_W, FEED_H, lv_color_make(13, 15, 23));
    for (int i = 0; i < SLOTS; i++) {
        slots[i] = box(list, GAP, -STEP, WIN_W - SIDE_W - 2 * GAP, ROW_H, surface);
        label(slots[i], 4, 1, "");
        shown[i] = -1;
    }
    place();
    lv_refr_now(display);
}

static void frame(enum kind kind, int i) {
    painted = 0;
    feed_change(kind, i);
    if (kind == COLOR) lv_obj_set_style_bg_color(slots[HOT % SLOTS], row_color(HOT), 0);
    if (kind == TEXT || kind == GROW) lv_label_set_text(lv_obj_get_child(slots[STREAM_ROW % SLOTS], 0), feed_text(STREAM_ROW));
    if (kind == APPEND || kind == SCROLL) place();
    lv_refr_now(display);
}

static long check(void) {
    for (int i = feed_first(); i < feed_end(); i++) {
        int top = HEAD_H + GAP + i * STEP - (int)feed.scroll;
        if (i == STREAM_ROW || top - 2 < HEAD_H || top + 2 >= WIN_H) continue;
        const uint32_t *gap = &pixels[(top - 2) * WIN_W + SIDE_W + 300], *row = gap + 4 * WIN_W;
        require((*gap & 0xffffff) == 0x0d0f17, "the gap above every row is in its place");
        require((*row & 0xffffff) == (feed_red(i) << 16 | feed_green(i) << 8 | feed_blue(i)), "every row is in its place");
    }
    const char *dir = getenv("PPM_DIR");
    if (dir) {
        char path[512];
        snprintf(path, sizeof path, "%s/lvgl.ppm", dir);
        FILE *file = fopen(path, "wb");
        require(file, path);
        fprintf(file, "P6 %d %d 255\n", WIN_W, WIN_H);
        for (int i = 0; i < WIN_W * WIN_H; i++) fwrite((unsigned char[]){pixels[i] >> 16, pixels[i] >> 8, pixels[i]}, 1, 3, file);
        fclose(file);
    }
    return painted;
}

int main(void) { run("LVGL 9.6, software", "px", first, frame, check); }

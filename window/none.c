// No window yet on this system: `open` says so, and a program that only
// sometimes wants a window still builds and runs.

#include <stddef.h>
#include <stdint.h>

int32_t ovel_window_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, uint32_t clear, int32_t flags) {
    (void)title; (void)title_len; (void)w; (void)h; (void)clear; (void)flags;
    return -3;
}
void ovel_window_info(int32_t *w, int32_t *h, int32_t *scale, int32_t *dark) { *w = *h = *dark = 0; *scale = 1000; }
int32_t ovel_window_wait(int32_t mode, int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    (void)mode; (void)out; (void)out_len; (void)text; (void)text_len;
    return 0;
}
void ovel_window_present(const uint32_t *px, size_t len, int32_t w, int32_t h, const int32_t *rects, size_t rects_len) {
    (void)px; (void)len; (void)w; (void)h; (void)rects; (void)rects_len;
}
void ovel_window_title(const uint8_t *s, size_t len) { (void)s; (void)len; }
void ovel_window_cursor(int32_t shape) { (void)shape; }
void ovel_window_min_size(int32_t w, int32_t h) { (void)w; (void)h; }
int32_t ovel_window_copy(const uint8_t *s, size_t len) { (void)s; (void)len; return 0; }
int32_t ovel_window_paste(void) { return -1; }
void ovel_window_paste_into(uint8_t *out, size_t len) { (void)out; (void)len; }
void ovel_window_wake(void) {}
void ovel_window_close(void) {}
int32_t ovel_window_read(uint32_t *out, size_t len, int32_t w, int32_t h) { (void)out; (void)len; (void)w; (void)h; return 0; }
void ovel_window_fake(int32_t kind, int32_t a, int32_t b, int32_t c) { (void)kind; (void)a; (void)b; (void)c; }

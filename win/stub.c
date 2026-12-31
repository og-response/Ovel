// Off Windows there is no Direct3D 11: every call says so. WinHost.open
// then gives .None, and the rest of the workspace builds and runs as usual.
#include <stddef.h>
#include <stdint.h>

int32_t ovel_win_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, int32_t flags) {
    (void)title; (void)title_len; (void)w; (void)h; (void)flags;
    return -1;
}
int32_t ovel_win_adapter(uint8_t *name, size_t len, int32_t *software) { (void)name; (void)len; *software = 0; return -1; }
int32_t ovel_win_dpi(void) { return 96; }
void ovel_win_size(int32_t *w, int32_t *h) { *w = 0; *h = 0; }
int32_t ovel_win_wait(int32_t mode, int32_t *out, size_t out_len) { (void)mode; (void)out; (void)out_len; return 0; }
int32_t ovel_win_reserve(uint32_t n) { (void)n; return -1; }
void ovel_win_upload(uint32_t at, const uint32_t *data, size_t len) { (void)at; (void)data; (void)len; }
int32_t ovel_win_views(const int32_t *v, size_t len) { (void)v; (void)len; return -1; }
int32_t ovel_win_atlas(const uint8_t *px, size_t len, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t rw, uint32_t rh) {
    (void)px; (void)len; (void)w; (void)h; (void)x; (void)y; (void)rw; (void)rh;
    return -1;
}
int32_t ovel_win_image(uint32_t slot, const uint32_t *px, size_t len, uint32_t w, uint32_t h) {
    (void)slot; (void)px; (void)len; (void)w; (void)h;
    return -1;
}
int32_t ovel_win_draw(const int32_t *prog, size_t prog_len, const int32_t *rects, size_t rects_len, uint32_t clear, int32_t full) {
    (void)prog; (void)prog_len; (void)rects; (void)rects_len; (void)clear; (void)full;
    return 1;
}
int32_t ovel_win_read(uint32_t *out, size_t len) { (void)out; (void)len; return -1; }
void ovel_win_stats(uint64_t *out, size_t len) { for (size_t i = 0; i < len; i++) out[i] = 0; }
uint64_t ovel_win_cycles(void) { return 0; }
int64_t ovel_win_next_blank(int64_t now, int64_t blank, int64_t period) { (void)blank; return now + period; }
void ovel_win_close(void) {}
int32_t ovel_win_recover(void) { return -1; }

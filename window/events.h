// What each system's C file shares: the events it hands to `host.blood`, and
// the queue they wait in. A file that uses the queue from two threads locks
// around these functions itself.

#ifndef OVEL_WINDOW_EVENTS_H
#define OVEL_WINDOW_EVENTS_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Event kinds, six i32 each: kind, a, b, c, d, e. Positions are pixels.
enum {
    EV_CLOSE = 1,
    EV_RESIZE = 2,  // width, height
    EV_MOVE = 3,    // x, y
    EV_DOWN = 4,    // x, y, button (0 left, 1 right, 2 middle), mods, time (ms, 32 bits)
    EV_UP = 5,      // x, y, button, mods
    EV_WHEEL = 6,   // x, y, dx, dy (120ths of a line, right and down), mods
    EV_KEY = 7,     // key, mods, 1 down or 0 up, 1 when held down and repeating
    EV_CHAR = 8,    // Unicode code point
    EV_IME = 9,     // where the text starts in the text buffer, its bytes
    EV_SCALE = 10,  // the screen's scale in 1/1000
    EV_LEAVE = 11,
    EV_EXPOSE = 12, // the window lost its pixels: present the whole frame again
    EV_FOCUS = 13,  // 1 got it, 0 lost it
    EV_THEME = 14,  // 1 dark, 0 light
    EV_WAKE = 15,
    EV_SCROLL = 16, // x, y, dx, dy (1/1000 of a pixel, right and down), mods
    EV_LOST = 17,   // the pointer went away with a button down, and no EV_UP comes
    // Text an input method has not finished: where it starts in the text
    // buffer, its bytes, and the bytes of it from and to which it selects.
    EV_MARKED = 18,
    EV_FILE = 19,   // where the path starts in the text buffer, its bytes
    EV_SAVE = 20,   // a path to save to, as EV_FILE
    EV_MAXIMIZED = 21,  // 1 maximized, 0 not any more
};

enum { WAIT_EVENT = 0, WAIT_TICK = 1, WAIT_POLL = 2 };
enum { OPEN_HIDDEN = 1, OPEN_INACTIVE = 2, OPEN_FRAMELESS = 4 };
// What an area of a frameless window is.
enum { PART_DRAG = 0, PART_CLIENT = 1, PART_MINIMIZE = 2, PART_MAXIMIZE = 3, PART_CLOSE = 4 };
enum { COMMAND_MINIMIZE = 1, COMMAND_TOGGLE_MAXIMIZE = 2, COMMAND_RESTORE = 3 };

#define EVENT_INTS 6
// The app's text buffer is at least this long.
#define TEXT_ROOM 4096
// The longest path an EV_FILE holds: what `host.blood` has room for.
#define PATH_BYTES 4096
#define MOD_SHIFT_BIT 1
#define MOD_CTRL_BIT 2
#define MOD_ALT_BIT 4
#define MOD_META_BIT 8

// Key codes of `ovel.input` above the Unicode range.
enum {
    KEY_LEFT = 0x110000, KEY_RIGHT, KEY_UP, KEY_DOWN, KEY_HOME, KEY_END, KEY_DELETE,
    KEY_INSERT, KEY_PAGE_UP, KEY_PAGE_DOWN,
    KEY_F1 = 0x110010,
};

typedef struct {
    int32_t *ev;      // queued events, EVENT_INTS each
    int n, cap;
    uint8_t *text;    // UTF-8 of the queued EV_IME, EV_MARKED, EV_FILE and EV_SAVE events, back to back
    int text_len, text_cap;
} Queue;

static Queue Q;

static int grow(void **p, int *cap, int need, size_t size) {
    if (*p && need <= *cap) return 1;
    int next = *cap ? *cap : 64;
    while (next < need) next *= 2;
    void *q = realloc(*p, (size_t)next * size);
    if (!q) return 0;
    *p = q;
    *cap = next;
    return 1;
}

// Add an event. A move, a resize, an expose or unfinished text right after
// one of its kind replaces it: only the last counts.
static void queue_push(int32_t kind, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e) {
    int32_t *last = Q.n ? Q.ev + (Q.n - 1) * EVENT_INTS : NULL;
    int32_t *v;
    // A resize presents the whole frame anyway. Dropping the expose keeps the
    // resizes of a drag next to each other, so that they merge.
    if (kind == EV_EXPOSE && last && last[0] == EV_RESIZE) return;
    if (last && last[0] == kind && (kind == EV_MOVE || kind == EV_RESIZE || kind == EV_EXPOSE || kind == EV_WAKE || kind == EV_MARKED)) {
        v = last;
    } else {
        if (!grow((void **)&Q.ev, &Q.cap, Q.n + 1, EVENT_INTS * sizeof(int32_t))) return;
        v = Q.ev + Q.n++ * EVENT_INTS;
    }
    v[0] = kind; v[1] = a; v[2] = b; v[3] = c; v[4] = d; v[5] = e;
}

// Add the UTF-8 text an input method finished, in pieces that fit any text
// buffer of `queue_take`, cut between characters.
static void queue_commit(const uint8_t *s, int n) {
    while (n > 0) {
        int take = n > 768 ? 768 : n;
        while (take < n && take > 1 && (s[take] & 0xC0) == 0x80) take--;
        if (!grow((void **)&Q.text, &Q.text_cap, Q.text_len + take, 1)) return;
        memcpy(Q.text + Q.text_len, s, (size_t)take);
        queue_push(EV_IME, Q.text_len, take, 0, 0, 0);
        Q.text_len += take;
        s += take;
        n -= take;
    }
}

// Add the `n` bytes of UTF-8 that an input method has not finished, which
// replace what it had before; 0 for none any more. It selects `lo` to `hi`.
static void queue_marked(const uint8_t *s, int n, int lo, int hi) {
    if (n > TEXT_ROOM) {
        n = TEXT_ROOM;
        while (n && (s[n] & 0xC0) == 0x80) n--;
    }
    if (!grow((void **)&Q.text, &Q.text_cap, Q.text_len + n, 1)) return;
    if (n) memcpy(Q.text + Q.text_len, s, (size_t)n);
    queue_push(EV_MARKED, Q.text_len, n, lo < n ? lo : n, hi < n ? hi : n, 0);
    Q.text_len += n;
}

// Add an event of `kind` with a path. A path too long for an event is left out.
static void queue_path(int32_t kind, const uint8_t *s, int n) {
    if (n <= 0 || n > PATH_BYTES || !grow((void **)&Q.text, &Q.text_cap, Q.text_len + n, 1)) return;
    memcpy(Q.text + Q.text_len, s, (size_t)n);
    queue_push(kind, Q.text_len, n, 0, 0, 0);
    Q.text_len += n;
}

// Add a file the user chose, and a path the user chose to save to.
static void queue_file(const uint8_t *s, int n) {
    queue_path(EV_FILE, s, n);
}

static void queue_save(const uint8_t *s, int n) {
    queue_path(EV_SAVE, s, n);
}

// Move queued events into `out` and their text into `text`; the i32s written.
static int32_t queue_take(int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    int room = (int)(out_len / EVENT_INTS), n = 0, used = 0;
    while (n < Q.n && n < room) {
        int32_t *e = Q.ev + n * EVENT_INTS;
        if (e[0] == EV_IME || e[0] == EV_MARKED || e[0] == EV_FILE || e[0] == EV_SAVE) {
            if ((size_t)(used + e[2]) > text_len) break;
            memcpy(text + used, Q.text + e[1], (size_t)e[2]);
            e[1] = used;
            used += e[2];
        }
        memcpy(out + n * EVENT_INTS, e, EVENT_INTS * sizeof(int32_t));
        n++;
    }
    Q.n -= n;
    if (Q.n) memmove(Q.ev, Q.ev + n * EVENT_INTS, (size_t)Q.n * EVENT_INTS * sizeof(int32_t));
    else Q.text_len = 0;
    return n * EVENT_INTS;
}

static void queue_free(void) {
    free(Q.ev);
    free(Q.text);
    memset(&Q, 0, sizeof Q);
}

#endif

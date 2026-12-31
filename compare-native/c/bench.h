/* The scene of compare/main.blood for the C and C++ libraries, and the same
 * frame kinds and table rows as scene/src/lib.rs. */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { ROWS = 1000, FRAMES = 200, WIN_W = 800, WIN_H = 600, HEAD_H = 40, SIDE_W = 240, ROW_H = 18, GAP = 4, STEP = 22, FEED_H = 560, HOT = 10, STREAM_ROW = 11, FONT_PX = 13 };
enum kind { COLOR, TEXT, GROW, APPEND, SCROLL, KINDS };

struct feed {
    char texts[ROWS + FRAMES][48];
    char grown[96];
    int rows, tick, stream, grow;
    float scroll;
};

static struct feed feed;

static const char *feed_text(int i) {
    if (i != STREAM_ROW) return feed.texts[i];
    if (feed.grow > 0) return feed.grown;
    return feed.stream % 2 ? "Streaming answer, token B" : "Streaming answer, token A";
}

static unsigned feed_red(int i) { return i == HOT ? 40 + feed.tick % 200 : 30; }
static unsigned feed_green(int i) { return i == HOT ? 80 : 34; }
static unsigned feed_blue(int i) { return i == HOT ? 200 : 48; }

static void feed_change(enum kind kind, int i) {
    switch (kind) {
    case COLOR: feed.tick++; break;
    case TEXT: feed.stream++; break;
    case GROW:
        feed.grow = 4 + (i % 22) * 4;
        snprintf(feed.grown, sizeof feed.grown, "%.*s", feed.grow,
                 "Streaming answer arrives token by token, and the row keeps growing until it fills its line");
        break;
    case APPEND: feed.rows++; break;
    default: feed.scroll += 2; break;
    }
}

static int feed_first(void) { return feed.scroll > GAP ? (int)((feed.scroll - GAP) / STEP) : 0; }

static int feed_end(void) {
    int end = (int)ceilf((feed.scroll + FEED_H) / STEP);
    return end < feed.rows ? end : feed.rows;
}

static void require(bool ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "check failed: %s\n", what);
    exit(1);
}

static double now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}

static int by_value(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void row(const char *frame, const char *name, double *ns, int n, long written, const char *unit) {
    qsort(ns, n, sizeof *ns, by_value);
    printf("| %s | %s | %.2f | %.2f | - | %ld %s |\n", frame, name, ns[n / 2] / 1000, ns[n * 95 / 100] / 1000, written, unit);
}

/* `first` builds the window and draws it; `frame` applies one change and draws;
 * `check` returns what the last frame put out and stops when it does not show the state. */
static void run(const char *name, const char *unit, void (*first)(void), void (*frame)(enum kind, int), long (*check)(void)) {
    static const char *kinds[KINDS] = {"color", "text", "grow", "append", "scroll"};
    double ns[FRAMES];
    feed.rows = ROWS;
    double t = now_ns();
    for (int i = 0; i < ROWS + FRAMES; i++) snprintf(feed.texts[i], sizeof feed.texts[i], "Message %d: retained glass UI", i);
    first();
    ns[0] = now_ns() - t;
    row("cold", name, ns, 1, check(), unit);
    for (int k = 0; k < KINDS; k++) {
        for (int i = 0; i < FRAMES; i++) {
            t = now_ns();
            frame((enum kind)k, i);
            ns[i] = now_ns() - t;
        }
        row(kinds[k], name, ns, FRAMES, check(), unit);
    }
}

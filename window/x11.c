// Ovel's window on Linux: one X11 window, its events and its pixels. It
// also runs on a Wayland desktop, through XWayland.
//
// X11 has no loop of its own while the user drags an edge, so all of this
// runs on the app's thread: `wait` sleeps on the connection to the server,
// and turns what arrives into the queue's events. The dialog that asks for a
// file is another program, whose answer `wait` watches for. Only `wake` may come from
// another thread; it writes to `wake_fd`, which `wait` watches too.

#define _GNU_SOURCE

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "events.h"

// The server does not say when the screen refreshes; most do 60 times a second.
#define TICK_NS 16666667LL
// How long a press waits for text the input method is finishing, and how long
// after that such text still counts as late.
#define COMMIT_NS 100000000LL
#define LATE_NS 1000000000LL
// How long another program may take to hand over the clipboard.
#define PASTE_NS 1000000000LL
// Characters an input method may leave unfinished; they always fit TEXT_ROOM.
#define MARK_MAX (TEXT_ROOM / 4)
// Set on a character that the input method selects.
#define PICKED 0x80000000u
// Keys on their way to the input method that `key_back` can tell apart.
#define ASKED 32

enum {
    A_PROTOCOLS, A_DELETE, A_NAME, A_UTF8, A_USER_TIME, A_CLIPBOARD, A_TARGETS, A_PLAIN, A_INCR, A_PASTE,
    A_RESOURCES, A_MANAGER, A_SETTINGS, A_VARIANT, A_COUNT,
};
static const char *const ATOMS[A_COUNT] = {
    "WM_PROTOCOLS", "WM_DELETE_WINDOW", "_NET_WM_NAME", "UTF8_STRING", "_NET_WM_USER_TIME", "CLIPBOARD", "TARGETS",
    "text/plain;charset=utf-8", "INCR", "OVEL_PASTE", "RESOURCE_MANAGER", "MANAGER", "_XSETTINGS_SETTINGS",
    "_GTK_THEME_VARIANT",
};

// A key the input method has not answered for.
typedef struct {
    int code, down;
    int ends;                  // it may remove the unfinished text: all of it, or one character
    int drawn;                 // `H.drawn` when its turn came
} Asked;

enum { ENDS_ALL = 1, ENDS_ONE = 2 };

typedef struct {
    Display *d;
    Window root, win;
    XVisualInfo visual;
    Colormap colors;
    GC gc;
    Atom atom[A_COUNT];
    XErrorHandler was;
    int flags;
    int w, h, scale, dark;     // `scale` in 1/1000
    int min_w, min_h;          // at 100%, 0 for none
    int shown, minimized;
    int64_t tick;
    // A hidden window has no pixels of its own, so it draws here.
    Pixmap pix;
    int pix_w, pix_h;
    uint32_t *image;           // a rect on its way to the server, 0x00RRGGBB
    int image_cap;
    // Input.
    XIM im;
    XIC ic;
    int method;                // a real input method, not the built-in dead keys
    int draws;                 // it leaves its unfinished text to the app, which is this:
    uint32_t mark[MARK_MAX];
    int mark_len, mark_at;     // its characters, and the method's caret in it
    int marking;               // the app shows some of it
    int drawn;                 // how often the method said what the text is
    int hides;                 // this method may not say that no text is left
    Asked asked[ASKED];        // so the keys it has, oldest first
    int asked_n;
    int64_t late;              // until then, what it finishes is of text that ended without it
    int no_text;               // no text field has the focus, so the method is off
    int focused;
    uint8_t down[32];          // a bit for each key held down
    int buttons, last_x, last_y;
    Time time;                 // of the last event from the user
    Cursor cursor;
    // The desktop's settings: the selection that names their window, and it.
    Atom settings;
    Window settings_win;
    char *clip;                // our text on the clipboard, while it is ours
    int clip_len;
    uint8_t *paste;            // the clipboard's text between its two calls
    int paste_len;
    // The program that asks for a file, 0 for none, and what it wrote so far.
    pid_t asking;
    int answer_fd, answer_len;
    uint8_t answer[PATH_BYTES + 1];
    // What it asks, to ask once more: see `answer_save`.
    int saving;
    char ask_title[256];
    char ask_kinds[512];       // "pdf;png"
} Host;

static Host H;
// Guards these two, so `wake` is safe at any time.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int open_now, wake_fd = -1;

static int64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

// Sleep until the server sends something, the dialog answers, `wake` is called or `ns` pass; negative is no limit.
static void sleep_for(int64_t ns) {
    struct pollfd f[3] = {{ConnectionNumber(H.d), POLLIN, 0}, {wake_fd, POLLIN, 0}, {H.asking ? H.answer_fd : -1, POLLIN, 0}};
    struct timespec t = {ns / 1000000000LL, ns % 1000000000LL};
    ppoll(f, 3, ns < 0 ? NULL : &t, NULL);
}

// Another program's window may go away while we talk to it. By default Xlib
// ends the program then.
static int ignore_error(Display *d, XErrorEvent *e) {
    (void)d;
    (void)e;
    return 0;
}

// A whole property of `win`, to free with `XFree`, and its length in bytes. NULL for none.
static uint8_t *property(Window win, Atom name, Atom *type, int *len, Bool take) {
    int format = 0;
    unsigned long n = 0, left = 0;
    unsigned char *data = NULL;
    *len = 0;
    *type = None;
    if (XGetWindowProperty(H.d, win, name, 0, 0x1FFFFFFF, take, AnyPropertyType, type, &format, &n, &left, &data) != Success) return NULL;
    if (data && format == 8 && n < 0x40000000) *len = (int)n;
    return data;
}

// ---------------------------------------------------------------- settings

static uint32_t get32(const uint8_t *p, int big) {
    return big ? (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : (uint32_t)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0];
}

static int contains_dark(const uint8_t *s, int n) {
    for (int i = 0; i + 4 <= n; i++) if (strncasecmp((const char *)s + i, "dark", 4) == 0) return 1;
    return 0;
}

// The desktop's settings as its settings daemon publishes them: a list of
// typed, named values. Takes the text size, in 1/1024 dots per inch, and
// whether the theme's name says it is dark.
static void parse_settings(const uint8_t *p, int len, int *dpi1024, int *dark) {
    if (len < 12) return;
    int big = p[0] != 0, at = 12;
    uint32_t count = get32(p + 8, big);
    while (count-- && len - at >= 4) {
        int type = p[at], name_len = big ? p[at + 2] << 8 | p[at + 3] : p[at + 3] << 8 | p[at + 2];
        const char *name = (const char *)p + at + 4;
        int value = at + 4 + ((name_len + 3) & ~3) + 4;
        if (value > len - 4) return;
        uint32_t v = get32(p + value, big);
        at = value + 4;
        if (type == 0 && name_len == 7 && memcmp(name, "Xft/DPI", 7) == 0) *dpi1024 = (int)v;
        if (type == 1) {
            if (v > (uint32_t)(len - at)) return;
            if (name_len == 13 && memcmp(name, "Net/ThemeName", 13) == 0) *dark = contains_dark(p + at, (int)v);
            at += (int)((v + 3) & ~3u);
        } else if (type == 2) {
            at += 4;
        }
    }
}

// The scale the desktop asks for, in 1/1000, and whether its theme is dark.
static void desktop(int *scale, int *dark) {
    int dpi1024 = 0, len;
    Atom type;
    *dark = 0;
    Window daemon = XGetSelectionOwner(H.d, H.settings);
    if (daemon != H.settings_win) {
        H.settings_win = daemon;
        if (daemon) XSelectInput(H.d, daemon, PropertyChangeMask | StructureNotifyMask);
    }
    uint8_t *p = daemon ? property(daemon, H.atom[A_SETTINGS], &type, &len, False) : NULL;
    if (p) {
        parse_settings(p, len, &dpi1024, dark);
        XFree(p);
    }
    if (dpi1024 <= 0) {
        // Without a daemon, the X resources say it: "Xft.dpi: 192".
        p = property(H.root, H.atom[A_RESOURCES], &type, &len, False);
        const char *line = p ? strstr((const char *)p, "Xft.dpi:") : NULL;
        double dpi = line && (line == (const char *)p || line[-1] == '\n') ? strtod(line + 8, NULL) : 0;
        if (dpi > 0 && dpi < 10000) dpi1024 = (int)(dpi * 1024);
        if (p) XFree(p);
    }
    int s = dpi1024 > 0 ? (int)((int64_t)dpi1024 * 1000 / (96 * 1024)) : 1000;
    *scale = s < 500 ? 500 : s > 5000 ? 5000 : s;
}

static void send_min_size(void) {
    XSizeHints h = {0};
    if (H.min_w > 0 || H.min_h > 0) {
        h.flags = PMinSize;
        h.min_width = H.min_w > 0 ? H.min_w * H.scale / 1000 : 1;
        h.min_height = H.min_h > 0 ? H.min_h * H.scale / 1000 : 1;
    }
    XSetWMNormalHints(H.d, H.win, &h);
}

// The scale goes first: the sizes that follow are in the new scale's pixels.
// The one the window has now goes with it, since the window manager may
// refuse the new one, and then no other size comes.
static void change_scale(int scale) {
    if (scale == H.scale) return;
    int w = (int)((int64_t)H.w * scale / H.scale), h = (int)((int64_t)H.h * scale / H.scale);
    H.scale = scale;
    queue_push(EV_SCALE, scale, 0, 0, 0, 0);
    queue_push(EV_RESIZE, H.w, H.h, 0, 0, 0);
    send_min_size();
    XResizeWindow(H.d, H.win, (unsigned)(w > 0 ? w : 1), (unsigned)(h > 0 ? h : 1));
}

static void settings_changed(void) {
    int scale, dark;
    desktop(&scale, &dark);
    change_scale(scale);
    if (dark != H.dark) {
        H.dark = dark;
        queue_push(EV_THEME, dark, 0, 0, 0, 0);
    }
}

// ---------------------------------------------------------------- keyboard

static int32_t mods_of(unsigned state) {
    // AltGr is another modifier here, so what it types is no shortcut.
    return (state & ShiftMask ? MOD_SHIFT_BIT : 0) | (state & ControlMask ? MOD_CTRL_BIT : 0) | (state & Mod1Mask ? MOD_ALT_BIT : 0) | (state & Mod4Mask ? MOD_META_BIT : 0);
}

// The key code of a key, or 0 for one Ovel has no code for.
static int32_t key_of(unsigned code, unsigned state) {
    int group = XkbGroupForCoreState(state);
    KeySym k = XkbKeycodeToKeysym(H.d, (KeyCode)code, group, 0);
    // The number pad has its digits above the arrows, for Num Lock.
    if (IsKeypadKey(k) && state & Mod2Mask) {
        KeySym up = XkbKeycodeToKeysym(H.d, (KeyCode)code, group, 1);
        if (up != NoSymbol) k = up;
    }
    if (k >= XK_F1 && k <= XK_F12) return KEY_F1 + (int32_t)(k - XK_F1);
    switch (k) {
    case XK_BackSpace: return 8;
    case XK_Tab: case XK_ISO_Left_Tab: return 9;
    case XK_Return: case XK_KP_Enter: return 13;
    case XK_Escape: return 27;
    case XK_Left: case XK_KP_Left: return KEY_LEFT;
    case XK_Right: case XK_KP_Right: return KEY_RIGHT;
    case XK_Up: case XK_KP_Up: return KEY_UP;
    case XK_Down: case XK_KP_Down: return KEY_DOWN;
    case XK_Home: case XK_KP_Home: return KEY_HOME;
    case XK_End: case XK_KP_End: return KEY_END;
    case XK_Delete: case XK_KP_Delete: return KEY_DELETE;
    case XK_Insert: case XK_KP_Insert: return KEY_INSERT;
    case XK_Page_Up: case XK_KP_Page_Up: return KEY_PAGE_UP;
    case XK_Page_Down: case XK_KP_Page_Down: return KEY_PAGE_DOWN;
    }
    // The other number pad keys are ASCII, moved up.
    if (k >= XK_KP_Multiply && k <= XK_KP_Equal) return (int32_t)(k - 0xFF80);
    // Function, lock and modifier keys, and dead keys.
    if (k >= 0xFD00 && k <= 0xFFFF) return 0;
    // A layout without Latin letters, such as Russian: take the key from
    // another of the user's layouts, else from its place on the keyboard.
    for (int g = 0; k > 126 && g < 4; g++) {
        KeySym other = XkbKeycodeToKeysym(H.d, (KeyCode)code, g, 0);
        if (other > 32 && other <= 126) k = other;
    }
    if (k > 126) {
        static const char rows[] = "qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
        if (code >= 24 && code - 24 < sizeof rows - 1 && rows[code - 24]) k = (KeySym)rows[code - 24];
    }
    if (k >= 'A' && k <= 'Z') k += 32;
    return k >= 32 && k <= 0xFF && k != 127 ? (int32_t)k : 0;
}

// Queue typed text, or text an input method finished. Control codes are keys, not text.
static void type_text(const uint8_t *s, int n, int commit) {
    if (commit) {
        // It takes the place of the unfinished text.
        queue_commit(s, n);
        H.marking = 0;
        return;
    }
    for (int i = 0; i < n;) {
        int more = s[i] >= 0xF0 ? 3 : s[i] >= 0xE0 ? 2 : s[i] >= 0xC0 ? 1 : 0;
        int32_t c = more == 3 ? s[i] & 7 : more == 2 ? s[i] & 15 : more ? s[i] & 31 : s[i];
        if (i + more >= n) return;
        for (int k = 1; k <= more; k++) c = c << 6 | (s[i + k] & 63);
        i += more + 1;
        if (c >= 32 && (c < 127 || c >= 160)) queue_push(EV_CHAR, c, 0, 0, 0, 0);
    }
}

static void key_event(XKeyEvent *e) {
    unsigned code = e->keycode & 255;
    int32_t key = code ? key_of(code, e->state) : 0;
    H.time = e->time;
    if (e->type == KeyRelease) {
        H.down[code / 8] &= (uint8_t)~(1 << code % 8);
        if (key) queue_push(EV_KEY, key, mods_of(e->state), 0, 0, 0);
        return;
    }
    // Key code 0 brings only text: from an input method, or from dead keys.
    if (code) {
        int held = H.down[code / 8] >> code % 8 & 1;
        H.down[code / 8] |= (uint8_t)(1 << code % 8);
        if (key) queue_push(EV_KEY, key, mods_of(e->state), 1, held, 0);
        if (e->state & (ControlMask | Mod1Mask | Mod4Mask)) return;
    }
    char small[128], *s = small;
    KeySym sym;
    Status got = XLookupNone;
    if (H.ic) {
        int n = Xutf8LookupString(H.ic, e, s, sizeof small, &sym, &got);
        if (got == XBufferOverflow && (s = malloc((size_t)n))) n = Xutf8LookupString(H.ic, e, s, n, &sym, &got);
        // What a method finishes after its text field is gone, or after the app
        // has the text already, has no place to go.
        int lost = !code && (H.no_text || (H.late && now_ns() < H.late));
        if (s && !lost && (got == XLookupChars || got == XLookupBoth)) type_text((uint8_t *)s, n, !code && H.method);
        if (s != small) free(s);
        return;
    }
    // No input method at all: Latin-1 is what Xlib knows by itself.
    int n = XLookupString(e, small, sizeof small, &sym, NULL);
    for (int i = 0; i < n; i++) {
        uint8_t c = (uint8_t)small[i], two[2] = {(uint8_t)(0xC0 | c >> 6), (uint8_t)(0x80 | (c & 63))};
        type_text(c < 128 ? &c : two, c < 128 ? 1 : 2, 0);
    }
}

// ---------------------------------------------------------------- unfinished text

// Write the unfinished text to `s` as UTF-8, and which bytes of it are
// selected to `from` and `to`; its bytes.
static int marked_text(uint8_t s[MARK_MAX * 4], int *from, int *to) {
    int n = 0, lo = -1, hi = -1, at = 0;
    for (int i = 0; i < H.mark_len; i++) {
        uint32_t c = H.mark[i] & ~PICKED;
        int start = n, more = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        if (i == H.mark_at) at = n;
        s[n++] = (uint8_t)(more ? (0xF00 >> (more + 1) & 0xFF) | c >> 6 * more : c);
        while (more--) s[n++] = (uint8_t)(0x80 | (c >> 6 * more & 63));
        if (!(H.mark[i] & PICKED)) continue;
        // Only the first part that it selects.
        if (lo < 0) lo = hi = start;
        if (hi == start) hi = n;
    }
    if (H.mark_at >= H.mark_len) at = n;
    // The part it converts now, or else its caret.
    *from = lo < 0 ? at : lo;
    *to = lo < 0 ? at : hi;
    return n;
}

// Queue the text the input method has not finished.
static void send_marked(void) {
    static uint8_t s[MARK_MAX * 4];
    int lo, hi;
    if (!H.mark_len && !H.marking) return;
    int n = marked_text(s, &lo, &hi);
    H.marking = n > 0;
    queue_marked(s, n, lo, hi);
}

static void drop_marked(void) {
    H.mark_len = H.mark_at = 0;
    send_marked();
}

// The input method asks how long its text may get: -1 for any length.
static Bool mark_start(XIC ic, XPointer a, XPointer b) {
    (void)ic;
    (void)a;
    (void)b;
    H.drawn++;
    drop_marked();
    return -1;
}

static Bool mark_done(XIC ic, XPointer a, XPointer b) {
    (void)ic;
    (void)a;
    (void)b;
    H.drawn++;
    drop_marked();
    return 0;
}

static int within(int v, int most) {
    return v < 0 ? 0 : v > most ? most : v;
}

// The input method puts text in the place of `chg_length` characters of what it had.
static Bool mark_draw(XIC ic, XPointer a, XPointer b) {
    (void)ic;
    (void)a;
    XIMPreeditDrawCallbackStruct *c = (XIMPreeditDrawCallbackStruct *)(void *)b;
    if (!c) return 0;
    H.drawn++;
    XIMText *t = c->text;
    int from = within(c->chg_first, H.mark_len), tail = from + within(c->chg_length, H.mark_len - from);
    int n = t ? t->length : 0;
    // Without a string it only marks anew what is there.
    int fresh = !t || t->string.multi_byte;
    static uint32_t s[MARK_MAX];
    const char *p = t && !t->encoding_is_wchar ? t->string.multi_byte : NULL;
    mbstate_t state = {0};
    if (n > MARK_MAX - from) n = MARK_MAX - from;
    for (int i = 0; i < n; i++) {
        wchar_t w = 0;
        if (!fresh) {
            if (from + i >= H.mark_len) { n = i; break; }
            w = (wchar_t)(H.mark[from + i] & ~PICKED);
        } else if (t->encoding_is_wchar) {
            w = t->string.wide_char[i];
        } else {
            size_t k = mbrtowc(&w, p, MB_LEN_MAX, &state);
            if (k == 0 || k > MB_LEN_MAX) { n = i; break; }
            p += k;
        }
        s[i] = (uint32_t)w | (t->feedback && t->feedback[i] & (XIMReverse | XIMHighlight) ? PICKED : 0);
    }
    if (!fresh) tail = from + n;
    int rest = within(H.mark_len - tail, MARK_MAX - from - n);
    memmove(H.mark + from + n, H.mark + tail, (size_t)rest * sizeof *s);
    memcpy(H.mark + from, s, (size_t)n * sizeof *s);
    H.mark_len = from + n + rest;
    H.mark_at = within(c->caret, H.mark_len);
    send_marked();
    return 0;
}

static Bool mark_caret(XIC ic, XPointer a, XPointer b) {
    (void)ic;
    (void)a;
    XIMPreeditCaretCallbackStruct *c = (XIMPreeditCaretCallbackStruct *)(void *)b;
    if (!c) return 0;
    int to = H.mark_at;
    if (c->direction == XIMAbsolutePosition) to = c->position;
    else if (c->direction == XIMForwardChar) to++;
    else if (c->direction == XIMBackwardChar) to--;
    else if (c->direction == XIMLineStart) to = 0;
    else if (c->direction == XIMLineEnd) to = H.mark_len;
    to = within(to, H.mark_len);
    c->position = to;
    if (to == H.mark_at) return 0;
    H.mark_at = to;
    send_marked();
    return 0;
}

// The input method got a key. Note it, and whether it may remove the text.
static void key_sent(XKeyEvent *e, int drawn) {
    if (!H.hides) return;
    int32_t k = key_of(e->keycode, e->state);
    int ctrl = (e->state & ControlMask) != 0, down = e->type == KeyPress;
    int all = k == 27 || (ctrl && k == 'z'), one = k == 8 || k == KEY_DELETE || (ctrl && k == 'h');
    if (H.asked_n == ASKED) memmove(H.asked, H.asked + 1, (size_t)--H.asked_n * sizeof *H.asked);
    H.asked[H.asked_n++] = (Asked){(int)e->keycode, down, !down ? 0 : all ? ENDS_ALL : one ? ENDS_ONE : 0, drawn};
}

// Whether one of the oldest `n` keys, all of which the input method used, left
// nothing of the text: it may, and nothing new was drawn since its turn.
static int ended(int n) {
    for (int i = 0; i < n; i++) {
        Asked *a = H.asked + i;
        if (a->drawn == H.drawn && (a->ends == ENDS_ALL || (a->ends == ENDS_ONE && H.mark_len <= 1))) return 1;
    }
    return 0;
}

// The input method gave a key back, so it is done with those it got before,
// and used the ones it did not give back.
static void key_back(XKeyEvent *e) {
    int i = 0;
    while (i < H.asked_n && (H.asked[i].code != (int)e->keycode || H.asked[i].down != (e->type == KeyPress))) i++;
    if (i == H.asked_n) return;
    if (ended(i)) drop_marked();
    H.asked_n -= i + 1;
    memmove(H.asked, H.asked + i + 1, (size_t)H.asked_n * sizeof *H.asked);
    // What it drew until now was not for the keys that are left.
    for (int k = 0; k < H.asked_n; k++) H.asked[k].drawn = H.drawn;
}

static void handle(XEvent *e);

static Bool from_method(Display *d, XEvent *e, XPointer a) {
    (void)d;
    (void)a;
    return e->type == ClientMessage ? e->xclient.window != H.win : e->type == KeyPress && !e->xkey.keycode;
}

// Some input methods finish their text only after they answered the reset. Take
// it before the event that ended it, so it lands where it was typed. 0 when
// none came.
static int wait_commit(void) {
    int64_t end = now_ns() + COMMIT_NS;
    for (;;) {
        XEvent e;
        while (XCheckIfEvent(H.d, &e, from_method, NULL)) {
            int text = e.type == KeyPress;
            if (!XFilterEvent(&e, None)) handle(&e);
            if (text) return 1;
        }
        int64_t left = end - now_ns();
        if (left <= 0) return 0;
        struct pollfd f = {ConnectionNumber(H.d), POLLIN, 0};
        poll(&f, 1, (int)(left / 1000000) + 1);
    }
}

// End the unfinished text: keep what the input method gives for it, or else
// the text as it is; or drop it.
static void end_marked(int keep) {
    if (!H.marking) return;
    static uint8_t was[MARK_MAX * 4];
    int lo, hi, n = ended(H.asked_n) ? 0 : marked_text(was, &lo, &hi);
    char *s = H.ic ? Xutf8ResetIC(H.ic) : NULL;
    if (s && *s) {
        if (keep) type_text((uint8_t *)s, (int)strlen(s), 1);
    } else if (!H.ic || !H.method || !wait_commit()) {
        if (keep) type_text(was, n, 1);
        H.late = now_ns() + LATE_NS;
    }
    if (s) XFree(s);
    drop_marked();
}

static void open_method(int own);

// The input method's program ended: go on with the built-in one.
static void method_gone(XIM im, XPointer a, XPointer b) {
    (void)im;
    (void)a;
    (void)b;
    H.im = NULL;
    H.ic = NULL;
    H.asked_n = 0;
    drop_marked();
    open_method(0);
}

// An input context in which the app draws the unfinished text, if the method can do that.
static XIC open_drawn(void) {
    XIMStyles *can = NULL;
    int found = 0;
    if (XGetIMValues(H.im, XNQueryInputStyle, &can, NULL) || !can) return NULL;
    for (int i = 0; i < can->count_styles; i++) found |= can->supported_styles[i] == (XIMPreeditCallbacks | XIMStatusNothing);
    XFree(can);
    if (!found) return NULL;
    XICCallback start = {NULL, mark_start}, done = {NULL, mark_done}, draw = {NULL, mark_draw}, caret = {NULL, mark_caret};
    XVaNestedList l = XVaCreateNestedList(0, XNPreeditStartCallback, &start, XNPreeditDoneCallback, &done, XNPreeditDrawCallback, &draw, XNPreeditCaretCallback, &caret, NULL);
    if (!l) return NULL;
    XIC ic = XCreateIC(H.im, XNInputStyle, XIMPreeditCallbacks | XIMStatusNothing, XNClientWindow, H.win, XNFocusWindow, H.win, XNPreeditAttributes, l, NULL);
    XFree(l);
    return ic;
}

// Connect to the user's input method if `own` and there is one, else to Xlib's dead keys.
static void open_method(int own) {
    const char *name = XSetLocaleModifiers(own ? "" : "@im=none");
    H.method = own && name && strstr(name, "@im=") && !strstr(name, "@im=none") && !strstr(name, "@im=local");
    H.hides = H.method && strstr(name, "@im=ibus");
    H.im = XOpenIM(H.d, NULL, NULL, NULL);
    H.ic = H.im && H.method ? open_drawn() : NULL;
    H.draws = H.ic != NULL;
    if (H.im && !H.ic) H.ic = XCreateIC(H.im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, H.win, XNFocusWindow, H.win, NULL);
    if (H.im && !H.ic) {
        XCloseIM(H.im);
        H.im = NULL;
    }
    if (!H.im) {
        if (own) open_method(0);
        return;
    }
    XIMCallback gone = {NULL, (XIMProc)method_gone};
    XSetIMValues(H.im, XNDestroyCallback, &gone, NULL);
    long mask = 0;
    XGetICValues(H.ic, XNFilterEvents, &mask, NULL);
    XWindowAttributes a;
    if (mask && XGetWindowAttributes(H.d, H.win, &a)) XSelectInput(H.d, H.win, a.your_event_mask | mask);
}

// ---------------------------------------------------------------- clipboard

// Another program asks for the text we copied.
static void give_clip(XSelectionRequestEvent *r) {
    XEvent e = {0};
    e.xselection.type = SelectionNotify;
    e.xselection.requestor = r->requestor;
    e.xselection.selection = r->selection;
    e.xselection.target = r->target;
    e.xselection.time = r->time;
    // An old program names no property and means the target.
    Atom to = r->property ? r->property : r->target;
    long most = XExtendedMaxRequestSize(H.d);
    if (!most) most = XMaxRequestSize(H.d);
    if (H.clip && r->selection == H.atom[A_CLIPBOARD]) {
        if (r->target == H.atom[A_TARGETS]) {
            Atom can[3] = {H.atom[A_TARGETS], H.atom[A_UTF8], H.atom[A_PLAIN]};
            XChangeProperty(H.d, r->requestor, to, XA_ATOM, 32, PropModeReplace, (uint8_t *)can, 3);
            e.xselection.property = to;
        } else if ((r->target == H.atom[A_UTF8] || r->target == H.atom[A_PLAIN]) && H.clip_len < most * 4 - 64) {
            XChangeProperty(H.d, r->requestor, to, r->target, 8, PropModeReplace, (uint8_t *)H.clip, H.clip_len);
            e.xselection.property = to;
        }
    }
    XSendEvent(H.d, r->requestor, False, NoEventMask, &e);
}

// UTF-8 to the clipboard. X11 keeps the text here, so it is gone when the window closes.
int32_t ovel_window_copy(const uint8_t *s, size_t len) {
    if (!H.win || len > 0x20000000) return 0;
    char *text = malloc(len + 1);
    if (!text) return 0;
    if (len) memcpy(text, s, len);
    XSetSelectionOwner(H.d, H.atom[A_CLIPBOARD], H.win, H.time);
    if (XGetSelectionOwner(H.d, H.atom[A_CLIPBOARD]) != H.win) {
        free(text);
        return 0;
    }
    free(H.clip);
    H.clip = text;
    H.clip_len = (int)len;
    return 1;
}

// Add a piece of pasted text, with plain line ends.
static int paste_add(const uint8_t *s, int n, int *cap) {
    if (n > 0x3FFFFFF0 - H.paste_len || !grow((void **)&H.paste, cap, H.paste_len + n + 1, 1)) return 0;
    for (int i = 0; i < n; i++) {
        // The pair may be split between two pieces.
        if (s[i] == '\n' && H.paste_len && H.paste[H.paste_len - 1] == '\r') H.paste_len--;
        H.paste[H.paste_len++] = s[i];
    }
    return 1;
}

static Bool is_paste_piece(Display *d, XEvent *e, XPointer unused) {
    (void)d;
    (void)unused;
    return e->type == PropertyNotify && e->xproperty.window == H.win && e->xproperty.atom == H.atom[A_PASTE] && e->xproperty.state == PropertyNewValue;
}

// Fetch the clipboard's text: its bytes, which `paste_into` then copies, or
// -1 for no text. Events that come meanwhile stay for the next `wait`.
int32_t ovel_window_paste(void) {
    if (!H.win) return -1;
    int cap = 0;
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
    Window owner = XGetSelectionOwner(H.d, H.atom[A_CLIPBOARD]);
    if (!owner) return -1;
    if (owner == H.win) return H.clip && paste_add((uint8_t *)H.clip, H.clip_len, &cap) ? H.paste_len : -1;
    XDeleteProperty(H.d, H.win, H.atom[A_PASTE]);
    XConvertSelection(H.d, H.atom[A_CLIPBOARD], H.atom[A_UTF8], H.atom[A_PASTE], H.win, H.time);
    XEvent e;
    int64_t end = now_ns() + PASTE_NS;
    while (!XCheckTypedWindowEvent(H.d, H.win, SelectionNotify, &e)) {
        if (now_ns() >= end) return -1;
        sleep_for(end - now_ns() > 20000000 ? 20000000 : end - now_ns());
    }
    if (!e.xselection.property) return -1;
    // Deleting the property asks for the next piece, so forget the notices of this one.
    XSync(H.d, False);
    while (XCheckIfEvent(H.d, &e, is_paste_piece, NULL)) {}
    Atom type;
    int len;
    uint8_t *p = property(H.win, H.atom[A_PASTE], &type, &len, True);
    if (type != H.atom[A_INCR]) {
        int ok = p && type != None && paste_add(p, len, &cap);
        if (p) XFree(p);
        return ok ? H.paste_len : -1;
    }
    // A long text comes in pieces, and an empty one ends it.
    if (p) XFree(p);
    for (;;) {
        end = now_ns() + PASTE_NS;
        while (!XCheckIfEvent(H.d, &e, is_paste_piece, NULL)) {
            if (now_ns() >= end) return -1;
            sleep_for(20000000);
        }
        p = property(H.win, H.atom[A_PASTE], &type, &len, True);
        int ok = p && paste_add(p, len, &cap);
        if (p) XFree(p);
        if (!ok) return -1;
        if (len == 0) return H.paste_len;
    }
}

void ovel_window_paste_into(uint8_t *out, size_t len) {
    if (H.paste && H.paste_len && len >= (size_t)H.paste_len) memcpy(out, H.paste, (size_t)H.paste_len);
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
}

// ---------------------------------------------------------------- events

// The window went away under a drag. The user did not let go.
static void lose_pointer(void) {
    if (H.buttons) queue_push(EV_LOST, 0, 0, 0, 0, 0);
    H.buttons = 0;
}

static void button_event(XButtonEvent *e) {
    H.time = e->time;
    // Buttons 4 to 7 are the wheel: up, down, left, right. A notch is three lines.
    if (e->button >= 4 && e->button <= 7) {
        static const int32_t dx[4] = {0, 0, -360, 360}, dy[4] = {-360, 360, 0, 0};
        if (e->type == ButtonPress) queue_push(EV_WHEEL, e->x, e->y, dx[e->button - 4], dy[e->button - 4], mods_of(e->state));
        return;
    }
    if (e->button < 1 || e->button > 3) return;
    int b = e->button == 1 ? 0 : e->button == 3 ? 1 : 2;
    H.last_x = e->x;
    H.last_y = e->y;
    if (e->type == ButtonPress) {
        // The press may move the caret, and the text belongs where it was.
        end_marked(1);
        H.buttons |= 1 << b;
        queue_push(EV_DOWN, e->x, e->y, b, mods_of(e->state), (int32_t)(uint32_t)e->time);
    } else if (H.buttons & (1 << b)) {
        H.buttons &= ~(1 << b);
        queue_push(EV_UP, e->x, e->y, b, mods_of(e->state), 0);
    }
}

static void handle(XEvent *e) {
    if (e->type == MappingNotify) {
        XRefreshKeyboardMapping(&e->xmapping);
        return;
    }
    // The desktop's settings, and the program that publishes them.
    if (e->xany.window != H.win) {
        int text = e->type == PropertyNotify && ((e->xany.window == H.root && e->xproperty.atom == H.atom[A_RESOURCES]) || (e->xany.window == H.settings_win && e->xproperty.atom == H.atom[A_SETTINGS]));
        int daemon = (e->type == ClientMessage && e->xclient.message_type == H.atom[A_MANAGER] && (Atom)e->xclient.data.l[1] == H.settings) || (e->type == DestroyNotify && e->xany.window == H.settings_win);
        if (text || daemon) settings_changed();
        return;
    }
    switch (e->type) {
    case ClientMessage:
        if (e->xclient.message_type == H.atom[A_PROTOCOLS] && (Atom)e->xclient.data.l[0] == H.atom[A_DELETE]) queue_push(EV_CLOSE, 0, 0, 0, 0, 0);
        break;
    case ConfigureNotify:
        if (e->xconfigure.width != H.w || e->xconfigure.height != H.h) {
            H.w = e->xconfigure.width;
            H.h = e->xconfigure.height;
            queue_push(EV_RESIZE, H.w, H.h, 0, 0, 0);
        }
        break;
    case Expose:
        if (e->xexpose.count == 0) queue_push(EV_EXPOSE, 0, 0, 0, 0, 0);
        break;
    case MapNotify:
        H.minimized = 0;
        break;
    case UnmapNotify:
        H.minimized = 1;
        lose_pointer();
        break;
    case MotionNotify:
        H.time = e->xmotion.time;
        if (e->xmotion.x == H.last_x && e->xmotion.y == H.last_y) break;
        H.last_x = e->xmotion.x;
        H.last_y = e->xmotion.y;
        queue_push(EV_MOVE, H.last_x, H.last_y, 0, 0, 0);
        break;
    case LeaveNotify:
        // While a button is down the window keeps the pointer; the leave comes after it.
        if (H.buttons || e->xcrossing.mode == NotifyGrab) break;
        H.last_x = H.last_y = -32768;
        queue_push(EV_LEAVE, 0, 0, 0, 0, 0);
        break;
    case ButtonPress: case ButtonRelease:
        button_event(&e->xbutton);
        break;
    case KeyPress: case KeyRelease:
        key_event(&e->xkey);
        break;
    case FocusIn: case FocusOut:
        // A window manager's shortcut takes the keyboard for a moment; the focus stays.
        if (e->xfocus.mode == NotifyGrab || e->xfocus.mode == NotifyUngrab || e->xfocus.detail == NotifyPointer) break;
        H.focused = e->type == FocusIn;
        if (!H.focused) end_marked(1);
        H.asked_n = 0;
        if (H.ic && !H.no_text) (H.focused ? XSetICFocus : XUnsetICFocus)(H.ic);
        memset(H.down, 0, sizeof H.down);
        queue_push(EV_FOCUS, e->type == FocusIn, 0, 0, 0, 0);
        break;
    case SelectionRequest:
        give_clip(&e->xselectionrequest);
        break;
    case SelectionClear:
        // Another program copied something.
        if (e->xselectionclear.selection != H.atom[A_CLIPBOARD]) break;
        free(H.clip);
        H.clip = NULL;
        H.clip_len = 0;
        break;
    }
}

// ---------------------------------------------------------------- files

static void end_dialog(void) {
    if (!H.asking) return;
    close(H.answer_fd);
    waitpid(H.asking, NULL, 0);
    H.asking = 0;
}

static int show_dialog(const char *start);

// Whether `path` ends in one of the endings asked for, in any case, or none were.
static int has_kind(const char *path, size_t n) {
    const char *k = H.ask_kinds;
    if (!*k) return 1;
    while (*k) {
        size_t len = strcspn(k, ";");
        if (n > len && path[n - len - 1] == '.' && strncasecmp(path + n - len, k, len) == 0) return 1;
        k += len + (k[len] == ';');
    }
    return 0;
}

// The path a save dialog gave. These dialogs add no ending, so it is added
// here; when that names a file that is there, which the user was not asked
// about, the dialog comes again with the whole name, and asks.
static void answer_save(const uint8_t *s, int n) {
    char path[PATH_BYTES + 1];
    if (n <= 0 || n > PATH_BYTES) return;
    memcpy(path, s, (size_t)n);
    path[n] = 0;
    if (!has_kind(path, (size_t)n)) {
        int first = (int)strcspn(H.ask_kinds, ";");
        if (snprintf(path + n, sizeof path - (size_t)n, ".%.*s", first, H.ask_kinds) >= (int)sizeof path - n) return;
        n += first + 1;
        struct stat there;
        if (lstat(path, &there) == 0) {
            show_dialog(path);
            return;
        }
    }
    queue_save((const uint8_t *)path, n);
}

// Take what the dialog wrote: a path and a line end, or nothing when the
// user cancelled. It ends when it closes its side.
static void read_answer(void) {
    if (!H.asking) return;
    uint8_t rest[256];
    ssize_t n;
    for (;;) {
        int room = (int)sizeof H.answer - H.answer_len;
        n = room > 0 ? read(H.answer_fd, H.answer + H.answer_len, (size_t)room) : read(H.answer_fd, rest, sizeof rest);
        if (n <= 0) break;
        // Longer than any path that counts: the length alone says so.
        if (room > 0) H.answer_len += (int)n;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    int got = H.answer_len && H.answer[H.answer_len - 1] == '\n' ? H.answer_len - 1 : 0;
    end_dialog();
    if (H.saving) answer_save(H.answer, got);
    else queue_file(H.answer, got);
}

// Whether the shell would find the program `name`.
static int installed(const char *name) {
    const char *dir = getenv("PATH");
    while (dir && *dir) {
        size_t n = strcspn(dir, ":");
        char path[PATH_BYTES];
        if (n && snprintf(path, sizeof path, "%.*s/%s", (int)n, dir, name) < (int)sizeof path && access(path, X_OK) == 0) return 1;
        dir += n + (dir[n] == ':');
    }
    return 0;
}

// Copy text with a 0 at its end, cut before a character that does not fit.
static size_t copy_text(char *to, size_t room, const uint8_t *s, size_t len) {
    size_t n = len < room ? len : room - 1;
    while (n && n < len && (s[n] & 0xC0) == 0x80) n--;
    if (n) memcpy(to, s, n);
    to[n] = 0;
    return n;
}

// Start zenity or kdialog for what `H.ask_title`, `H.ask_kinds` and
// `H.saving` say. A save dialog starts at `start`, a path or "./name".
static int show_dialog(const char *start) {
    int pipes[2], zenity = installed("zenity");
    if ((!zenity && !installed("kdialog")) || pipe2(pipes, O_CLOEXEC)) return 0;
    char filter[1024] = "--file-filter=", *mask = filter + strlen(filter);
    // "*.pdf *.PDF" for each ending.
    const char *kinds = H.ask_kinds;
    size_t at = 0, kinds_len = strlen(kinds);
    while (at < kinds_len) {
        size_t end = at;
        while (end < kinds_len && kinds[end] != ';') end++;
        for (int upper = 0; upper < 2 && strlen(filter) + (end - at) + 4 < sizeof filter; upper++) {
            char *to = filter + strlen(filter);
            memcpy(to, "*.", 2);
            to += 2;
            for (size_t i = at; i < end; i++) *to++ = (char)(upper ? toupper(kinds[i]) : tolower(kinds[i]));
            *to = ' ';
        }
        at = end + 1;
    }
    char filename[PATH_BYTES + 16];
    snprintf(filename, sizeof filename, "--filename=%s", start ? start : "");
    const char *args[10];
    int n = 0;
    if (zenity) {
        args[n++] = "zenity";
        args[n++] = "--file-selection";
        args[n++] = "--title";
        args[n++] = H.ask_title;
        if (H.saving) {
            args[n++] = "--save";
            // Newer ones always ask, and only warn about this.
            args[n++] = "--confirm-overwrite";
            args[n++] = filename;
        }
        if (*mask) args[n++] = filter;
    } else {
        args[n++] = "kdialog";
        args[n++] = "--title";
        args[n++] = H.ask_title;
        args[n++] = H.saving ? "--getsavefilename" : "--getopenfilename";
        args[n++] = H.saving ? start : ".";
        if (*mask) args[n++] = mask;
    }
    args[n] = NULL;
    pid_t child = fork();
    if (child == 0) {
        dup2(pipes[1], STDOUT_FILENO);
        execvp(args[0], (char *const *)args);
        _exit(127);
    }
    close(pipes[1]);
    if (child < 0) {
        close(pipes[0]);
        return 0;
    }
    fcntl(pipes[0], F_SETFL, O_NONBLOCK);
    H.asking = child;
    H.answer_fd = pipes[0];
    H.answer_len = 0;
    return 1;
}

// Show the dialog that asks for a file ending in one of `kinds`, "pdf;png",
// or for any file. The path comes as an EV_FILE. 0 when one is open
// already, or when there is neither zenity nor kdialog.
int32_t ovel_window_ask_file(const uint8_t *title, size_t title_len, const uint8_t *kinds, size_t kinds_len) {
    if (!H.win || H.asking) return 0;
    H.saving = 0;
    copy_text(H.ask_title, sizeof H.ask_title, title, title_len);
    copy_text(H.ask_kinds, sizeof H.ask_kinds, kinds, kinds_len);
    return show_dialog(NULL);
}

// The dialog that asks where to save, with `name` filled in. The path, with
// one of `kinds` at its end, comes as an EV_SAVE. 0 as for `ask_file`.
int32_t ovel_window_ask_save(const uint8_t *title, size_t title_len, const uint8_t *name, size_t name_len, const uint8_t *kinds, size_t kinds_len) {
    if (!H.win || H.asking) return 0;
    H.saving = 1;
    copy_text(H.ask_title, sizeof H.ask_title, title, title_len);
    copy_text(H.ask_kinds, sizeof H.ask_kinds, kinds, kinds_len);
    char start[512] = "./";
    copy_text(start + 2, sizeof start - 2, name, name_len);
    // A name, not a way to another folder.
    for (char *c = start + 2; *c; c++) if (*c == '/') *c = '_';
    return show_dialog(start);
}

// ---------------------------------------------------------------- opening

// Hand `what` to the desktop's opener. A child in between ends at once, so
// no process is left to wait for.
static int32_t hand_over(const uint8_t *what, size_t len) {
    char arg[8192];
    if (!len || len >= sizeof arg || !installed("xdg-open")) return 0;
    memcpy(arg, what, len);
    arg[len] = 0;
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            execlp("xdg-open", "xdg-open", arg, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child < 0) return 0;
    waitpid(child, NULL, 0);
    return 1;
}

// Open an address that `open_url` let through.
int32_t ovel_window_browse(const uint8_t *url, size_t len) {
    return hand_over(url, len);
}

// Show a folder in the file manager. Anything but a folder is refused.
int32_t ovel_window_explore(const uint8_t *path, size_t len) {
    char dir[PATH_BYTES + 1];
    struct stat s;
    if (!len || len > PATH_BYTES || path[0] != '/') return 0;
    memcpy(dir, path, len);
    dir[len] = 0;
    return stat(dir, &s) == 0 && S_ISDIR(s.st_mode) ? hand_over(path, len) : 0;
}

// Open a document that `open_file` let through, if it is a file that is there.
int32_t ovel_window_open_file(const uint8_t *path, size_t len) {
    char name[PATH_BYTES + 1];
    struct stat s;
    if (!len || len > PATH_BYTES || path[0] != '/') return 0;
    memcpy(name, path, len);
    name[len] = 0;
    return stat(name, &s) == 0 && S_ISREG(s.st_mode) ? hand_over(path, len) : 0;
}

// Turn all that has arrived into events.
static void pump(void) {
    while (XPending(H.d)) {
        XEvent e;
        XNextEvent(H.d, &e);
        // An input method keeps the events it needs, but no keys while it is off.
        int key = e.type == KeyPress || e.type == KeyRelease, drawn = H.drawn;
        // The next key starts a text of its own.
        if (e.type == KeyPress && e.xkey.keycode) H.late = 0;
        if ((key && H.no_text) || !XFilterEvent(&e, None)) {
            if (key) key_back(&e.xkey);
            handle(&e);
        } else if (key) {
            key_sent(&e.xkey, drawn);
        }
    }
    read_answer();
    uint64_t calls;
    if (read(wake_fd, &calls, sizeof calls) == sizeof calls) queue_push(EV_WAKE, 0, 0, 0, 0, 0);
    // An answer to another program must not wait for our next event.
    XFlush(H.d);
}

// Give the app its events. WAIT_EVENT sleeps until there is one; WAIT_TICK
// returns at the next display tick if none comes first, twice a second while
// the window is minimized; WAIT_POLL returns at once.
int32_t ovel_window_wait(int32_t mode, int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    if (!H.win) return 0;
    int64_t end = now_ns();
    if (H.minimized) end += 500000000;
    else if (H.tick > end) end = H.tick;
    else end = H.tick = end + TICK_NS - (end - H.tick) % TICK_NS;
    for (;;) {
        pump();
        int64_t left = end - now_ns();
        if (Q.n || mode == WAIT_POLL || (mode == WAIT_TICK && left <= 0)) return queue_take(out, out_len, text, text_len);
        sleep_for(mode == WAIT_TICK ? left : -1);
    }
}

// Wake the app out of `wait`. Any thread may call it, at any time.
void ovel_window_wake(void) {
    pthread_mutex_lock(&lock);
    uint64_t one = 1;
    if (wake_fd >= 0 && write(wake_fd, &one, sizeof one) < 0) {}
    pthread_mutex_unlock(&lock);
}

// ---------------------------------------------------------------- window

void ovel_window_title(const uint8_t *s, size_t len) {
    if (!H.win) return;
    char t[1024];
    size_t n = copy_text(t, sizeof t, s, len);
    // The name window managers read now, and the old one in its old encoding.
    XChangeProperty(H.d, H.win, H.atom[A_NAME], H.atom[A_UTF8], 8, PropModeReplace, (uint8_t *)t, (int)n);
    Xutf8SetWMProperties(H.d, H.win, t, t, NULL, 0, NULL, NULL, NULL);
    XFlush(H.d);
}

// The theme of the frame around the window, which the window manager draws: 0 the desktop's, 1 light, 2 dark.
void ovel_window_theme(int32_t theme) {
    if (!H.win) return;
    const char *name = theme == 2 ? "dark" : "light";
    if (theme) XChangeProperty(H.d, H.win, H.atom[A_VARIANT], H.atom[A_UTF8], 8, PropModeReplace, (const uint8_t *)name, (int)strlen(name));
    else XDeleteProperty(H.d, H.win, H.atom[A_VARIANT]);
    XFlush(H.d);
}

// 0 arrow, 1 hand, 2 text, 3 left-right, 4 up-down.
void ovel_window_cursor(int32_t shape) {
    static const unsigned names[5] = {XC_left_ptr, XC_hand2, XC_xterm, XC_sb_h_double_arrow, XC_sb_v_double_arrow};
    if (!H.win) return;
    Cursor c = XCreateFontCursor(H.d, names[shape >= 0 && shape < 5 ? shape : 0]);
    XDefineCursor(H.d, H.win, c);
    if (H.cursor) XFreeCursor(H.d, H.cursor);
    H.cursor = c;
    XFlush(H.d);
}

// Where the app's text caret is, for the input method's list; a height of 0
// when no text field has the focus, which turns the input method off.
void ovel_window_caret(int32_t x, int32_t y, int32_t h) {
    if (!H.win) return;
    int off = h <= 0;
    if (off != H.no_text) {
        H.no_text = off;
        if (off) end_marked(0);
        H.asked_n = 0;
        if (H.ic && H.focused) (off ? XUnsetICFocus : XSetICFocus)(H.ic);
    }
    if (!off && H.draws && H.ic) {
        // The list opens below this point.
        XPoint at = {(short)x, (short)(y + h)};
        XVaNestedList l = XVaCreateNestedList(0, XNSpotLocation, &at, NULL);
        if (l) XSetICValues(H.ic, XNPreeditAttributes, l, NULL);
        if (l) XFree(l);
    }
    XFlush(H.d);
}

// The smallest client size the user can drag to, in pixels at 100%; 0 for no limit.
void ovel_window_min_size(int32_t w, int32_t h) {
    if (!H.win) return;
    H.min_w = w;
    H.min_h = h;
    send_min_size();
    XFlush(H.d);
}

void ovel_window_close(void) {
    if (H.asking) kill(H.asking, SIGTERM);
    end_dialog();
    if (H.d) {
        if (H.ic) XDestroyIC(H.ic);
        if (H.im) XCloseIM(H.im);
        if (H.pix) XFreePixmap(H.d, H.pix);
        if (H.cursor) XFreeCursor(H.d, H.cursor);
        if (H.gc) XFreeGC(H.d, H.gc);
        if (H.win) XDestroyWindow(H.d, H.win);
        if (H.colors) XFreeColormap(H.d, H.colors);
        XCloseDisplay(H.d);
        XSetErrorHandler(H.was);
    }
    free(H.image);
    free(H.clip);
    free(H.paste);
    memset(&H, 0, sizeof H);
    queue_free();
    pthread_mutex_lock(&lock);
    if (wake_fd >= 0) close(wake_fd);
    wake_fd = -1;
    open_now = 0;
    pthread_mutex_unlock(&lock);
}

static int make_window(int w, int h, uint32_t clear) {
    // Text comes in the locale's encoding, so it has to be a UTF-8 one.
    if (strcmp(setlocale(LC_CTYPE, NULL), "C") == 0) setlocale(LC_CTYPE, "");
    if (strcmp(nl_langinfo(CODESET), "UTF-8") != 0) setlocale(LC_CTYPE, "C.UTF-8");
    H.d = XOpenDisplay(NULL);
    if (!H.d) return 0;
    H.was = XSetErrorHandler(ignore_error);
    int screen = DefaultScreen(H.d);
    H.root = RootWindow(H.d, screen);
    // The frame goes to the server as it is, so the pixels must be 0x00RRGGBB.
    if (!XMatchVisualInfo(H.d, screen, 24, TrueColor, &H.visual) || H.visual.red_mask != 0xFF0000 || H.visual.green_mask != 0xFF00 || H.visual.blue_mask != 0xFF) return 0;
    XInternAtoms(H.d, (char **)ATOMS, A_COUNT, False, H.atom);
    char name[32];
    snprintf(name, sizeof name, "_XSETTINGS_S%d", screen);
    H.settings = XInternAtom(H.d, name, False);
    XSelectInput(H.d, H.root, PropertyChangeMask | StructureNotifyMask);
    desktop(&H.scale, &H.dark);
    H.w = w * H.scale / 1000;
    H.h = h * H.scale / 1000;
    if (H.w < 1) H.w = 1;
    if (H.h < 1) H.h = 1;
    H.last_x = H.last_y = -32768;
    H.colors = XCreateColormap(H.d, H.root, H.visual.visual, AllocNone);
    XSetWindowAttributes a = {0};
    a.background_pixel = clear >> 8;
    a.colormap = H.colors;
    // A resize keeps the pixels there are, and the server fills the rest.
    a.bit_gravity = NorthWestGravity;
    a.event_mask = ExposureMask | StructureNotifyMask | PropertyChangeMask | FocusChangeMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
    H.win = XCreateWindow(H.d, H.root, 0, 0, (unsigned)H.w, (unsigned)H.h, 0, 24, InputOutput, H.visual.visual, CWBackPixel | CWBorderPixel | CWColormap | CWBitGravity | CWEventMask, &a);
    if (!H.win) return 0;
    XGCValues g = {0};
    g.foreground = clear >> 8;
    H.gc = XCreateGC(H.d, H.win, GCForeground, &g);
    XSetWMProtocols(H.d, H.win, &H.atom[A_DELETE], 1);
    XClassHint class = {"ovel", "Ovel"};
    XSetClassHint(H.d, H.win, &class);
    XWMHints hints = {0};
    hints.flags = InputHint;
    hints.input = True;
    XSetWMHints(H.d, H.win, &hints);
    // A time of 0 asks the window manager to leave the focus where it is.
    long never = 0;
    if (H.flags & OPEN_INACTIVE) XChangeProperty(H.d, H.win, H.atom[A_USER_TIME], XA_CARDINAL, 32, PropModeReplace, (uint8_t *)&never, 1);
    // A held key then sends presses only, not a release before each.
    XkbSetDetectableAutoRepeat(H.d, True, NULL);
    open_method(1);
    return 1;
}

// Open a window with a client area of `w` x `h` pixels at 100%, times its
// screen's scale. It shows at its first `present`, so it never flashes
// empty. 0, or a negative step; one window at a time.
int32_t ovel_window_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, uint32_t clear, int32_t flags) {
    pthread_mutex_lock(&lock);
    int taken = open_now;
    if (!taken) {
        open_now = 1;
        wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    }
    int ok = wake_fd >= 0;
    pthread_mutex_unlock(&lock);
    if (taken) return -1;
    H.flags = flags;
    if (ok && make_window(w, h, clear)) {
        ovel_window_title(title, title_len);
        return 0;
    }
    ovel_window_close();
    return -2;
}

// The client size in pixels, the scale in 1/1000 and whether the desktop's theme is dark, at `open`.
void ovel_window_info(int32_t *w, int32_t *h, int32_t *scale, int32_t *dark) {
    *w = H.w;
    *h = H.h;
    *scale = H.scale;
    *dark = H.dark;
}

// What the frame is drawn on: the window, or a hidden window's stand-in, at the window's size.
static Drawable canvas(void) {
    if (!(H.flags & OPEN_HIDDEN)) return H.win;
    if (!H.pix || H.pix_w != H.w || H.pix_h != H.h) {
        if (H.pix) XFreePixmap(H.d, H.pix);
        H.pix = XCreatePixmap(H.d, H.win, (unsigned)H.w, (unsigned)H.h, 24);
        H.pix_w = H.w;
        H.pix_h = H.h;
        XFillRectangle(H.d, H.pix, H.gc, 0, 0, (unsigned)H.w, (unsigned)H.h);
    }
    return H.pix;
}

// Copy `rects` (x0, y0, x1, y1 each, inside the frame) of the `w` x `h` frame
// `px`, 0xRRGGBBAA a pixel, to the same place in the window. The first call
// shows the window.
void ovel_window_present(const uint32_t *px, size_t len, int32_t w, int32_t h, const int32_t *rects, size_t rects_len) {
    if (!H.win || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h) return;
    if (!H.shown) {
        H.shown = 1;
        // The server sends an expose once the window is on the screen, and `poll` then presents again.
        if (!(H.flags & OPEN_HIDDEN)) XMapWindow(H.d, H.win);
    }
    if (H.minimized) return;
    Drawable to = canvas();
    for (size_t i = 0; i + 3 < rects_len; i += 4) {
        int32_t x0 = rects[i], y0 = rects[i + 1], x1 = rects[i + 2], y1 = rects[i + 3];
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        if (x0 >= x1 || y0 >= y1) continue;
        int rw = x1 - x0, rh = y1 - y0;
        if (!grow((void **)&H.image, &H.image_cap, rw * rh, sizeof(uint32_t))) return;
        uint32_t *d = H.image;
        for (int y = y0; y < y1; y++) {
            const uint32_t *s = px + (size_t)y * (size_t)w + x0;
            for (int x = 0; x < rw; x++) d[x] = s[x] >> 8;
            d += rw;
        }
        XImage *im = XCreateImage(H.d, H.visual.visual, 24, ZPixmap, 0, (char *)H.image, (unsigned)rw, (unsigned)rh, 32, rw * 4);
        if (!im) return;
        const uint16_t one = 1;
        im->byte_order = *(const uint8_t *)&one ? LSBFirst : MSBFirst;
        XPutImage(H.d, to, H.gc, im, 0, 0, x0, y0, (unsigned)rw, (unsigned)rh);
        im->data = NULL;
        XDestroyImage(im);
    }
    XFlush(H.d);
}

// For tests: the window's own pixels, 0xRRGGBBAA each. 0 when it is not `w` x `h`.
int32_t ovel_window_read(uint32_t *out, size_t len, int32_t w, int32_t h) {
    if (!H.win || w != H.w || h != H.h || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h) return 0;
    XImage *im = XGetImage(H.d, canvas(), 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!im) return 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) out[(size_t)y * (size_t)w + (size_t)x] = (uint32_t)XGetPixel(im, x, y) << 8 | 0xFF;
    }
    XDestroyImage(im);
    return 1;
}

// A window without the system's title bar is not made on this system: it keeps
// the bar, `ovel_window_frameless` says so, and these do nothing.
int32_t ovel_window_frameless(void) {
    return 0;
}

void ovel_window_frame_areas(const int32_t *areas, size_t len) {
    (void)areas;
    (void)len;
}

void ovel_window_command(int32_t command) {
    (void)command;
}

int32_t ovel_window_probe(int32_t what, int32_t a, int32_t b) {
    (void)what;
    (void)a;
    (void)b;
    return 0;
}

// For tests: send the window what the server sends for an event of `kind`,
// so a test goes through the same code as the user's hand.
void ovel_window_fake(int32_t kind, int32_t a, int32_t b, int32_t c) {
    if (!H.win) return;
    XEvent e = {0};
    e.xany.window = H.win;
    e.xany.display = H.d;
    switch (kind) {
    case EV_CLOSE:
        e.type = ClientMessage;
        e.xclient.message_type = H.atom[A_PROTOCOLS];
        e.xclient.format = 32;
        e.xclient.data.l[0] = (long)H.atom[A_DELETE];
        break;
    case EV_RESIZE: {
        // A window manager keeps to the least size.
        int w = H.min_w * H.scale / 1000, h = H.min_h * H.scale / 1000;
        XResizeWindow(H.d, H.win, (unsigned)(a > w ? a : w), (unsigned)(b > h ? b : h));
        return;
    }
    case EV_MOVE:
        e.type = MotionNotify;
        e.xmotion.x = a;
        e.xmotion.y = b;
        break;
    case EV_DOWN: case EV_UP: case EV_WHEEL:
        e.type = kind == EV_UP ? ButtonRelease : ButtonPress;
        e.xbutton.x = a;
        e.xbutton.y = b;
        e.xbutton.button = kind == EV_WHEEL ? (c > 0 ? 4 : 5) : c == 0 ? 1 : c == 1 ? 3 : 2;
        e.xbutton.time = (Time)(uint32_t)(now_ns() / 1000000);
        break;
    // `a` is an Ovel key code, `b` is 1 down, 0 up, 2 repeating.
    case EV_KEY:
        e.type = b ? KeyPress : KeyRelease;
        e.xkey.root = H.root;
        e.xkey.keycode = 8;
        while (e.xkey.keycode < 255 && key_of(e.xkey.keycode, 0) != a) e.xkey.keycode++;
        break;
    case EV_CHAR: {
        uint8_t s[4];
        int n = a < 0x80 ? 1 : a < 0x800 ? 2 : a < 0x10000 ? 3 : 4;
        for (int i = n - 1, v = a; i >= 0; i--, v >>= 6) s[i] = (uint8_t)(i ? 0x80 | (v & 63) : n == 1 ? v : (0xF00 >> n & 0xFF) | v);
        type_text(s, n, 0);
        return;
    }
    // `a` times the two characters U+65E5 U+672C.
    case EV_IME: {
        uint8_t *s = malloc((size_t)a * 6);
        for (int i = 0; s && i < a; i++) memcpy(s + i * 6, "\xE6\x97\xA5\xE6\x9C\xAC", 6);
        if (s) type_text(s, a * 6, 1);
        free(s);
        return;
    }
    // The same characters, unfinished, with `b` to `c` of them selected.
    case EV_MARKED: {
        wchar_t s[64];
        XIMFeedback look[64];
        for (int i = 0; i < 64; i++) {
            s[i] = i % 2 ? 0x672C : 0x65E5;
            look[i] = i >= b && i < c ? XIMReverse : XIMUnderline;
        }
        XIMText t = {(unsigned short)(a * 2), look, True, {.wide_char = s}};
        XIMPreeditDrawCallbackStruct d = {c, 0, H.mark_len, a ? &t : NULL};
        mark_draw(NULL, NULL, (XPointer)&d);
        return;
    }
    // `a` answers of a save dialog.
    case EV_SAVE:
        for (int i = 0; i < a; i++) queue_save((const uint8_t *)"/\xE6\x97\xA5\xE6\x9C\xAC.pdf", 11);
        return;
    // `a` files at once.
    case EV_FILE:
        for (int i = 0; i < a; i++) queue_file((const uint8_t *)"/\xE6\x97\xA5\xE6\x9C\xAC.pdf", 11);
        return;
    case EV_SCALE:
        change_scale(a);
        return;
    case EV_LOST:
        lose_pointer();
        return;
    case EV_LEAVE:
        e.type = LeaveNotify;
        break;
    case EV_EXPOSE:
        e.type = Expose;
        break;
    case EV_FOCUS:
        e.type = a ? FocusIn : FocusOut;
        break;
    // As if the last theme seen was the other one.
    case EV_THEME:
        H.dark = !H.dark;
        settings_changed();
        return;
    default:
        return;
    }
    XSendEvent(H.d, H.win, False, NoEventMask, &e);
}

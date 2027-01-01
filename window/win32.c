// Ovel's window on Windows: one window, its events and its pixels.
//
// The window lives on a thread of its own, because Windows runs a loop of
// its own while the user drags an edge or the title bar: on the app's
// thread that loop would stop the app, and the window would not redraw
// until the drag ends. The window thread turns messages into small events
// in a queue; the app's thread sleeps on `signal` until there is one, and
// copies its frame buffer to the window itself. With no event and no
// animation neither thread runs.

#define COBJMACROS

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>

#include "events.h"

// Sent to the window, so that they run on its thread.
#define WM_APP_QUIT (WM_APP + 1)
#define WM_APP_CURSOR (WM_APP + 2)
#define WM_APP_COPY (WM_APP + 3)
#define WM_APP_PASTE (WM_APP + 4)
#define WM_APP_COMMIT (WM_APP + 5)
#define WM_APP_CARET (WM_APP + 6)
#define WM_APP_MARK (WM_APP + 7)
#define WM_APP_ASK (WM_APP + 8)
#define TIMER_QUIT 0x5155
// For tests: see `press_save`.
#define WM_APP_PRESS (WM_APP + 9)
#define TIMER_PRESS 0x5156
// The most endings the save dialog offers one by one.
#define SAVE_KINDS 16
// The most areas of a frameless window, and the ints each takes: part, x0, y0, x1, y1.
#define FRAME_AREAS 64
#define AREA_INTS 5
// For tests: what the system sends over a caption and its buttons.
#define FAKE_NC_MOVE 101
#define FAKE_NC_DOWN 102
#define FAKE_NC_DOUBLE 103

typedef struct {
    HWND hwnd;
    HANDLE thread, ready, signal, timer;
    // What `open` asks for.
    WCHAR *title;
    int want_w, want_h, flags;
    uint32_t clear;
    // The window's state. Its thread writes it; `wait` gives it to the app as events.
    int w, h, dpi, dark;
    int shown;
    volatile LONG minimized;
    HBRUSH brush;
    HCURSOR cursor;
    int min_w, min_h;  // client size at 100%, 0 for none
    int theme;         // of the title bar: 0 the system's, 1 light, 2 dark
    int tracking, buttons, last_x, last_y;
    WCHAR high;        // a UTF-16 high surrogate waiting for its pair
    // The input method.
    int marking;       // the app shows text it has not finished
    int no_text;       // no text field has the focus, so it is off
    RECT caret;        // the app's caret, empty until the app says
    uint8_t *paste;    // the clipboard's text between its two calls
    int paste_len;
    IFileDialog *dialog;  // the one that is open now
    volatile LONG asking;     // one is open, or was asked for
    int quitting;      // the app closed the window under it
    // A window without a title bar.
    int32_t areas[FRAME_AREAS * AREA_INTS];  // under `lock`
    int n_areas;
    int pressed;       // the hit code of the button the left press is on, or 0
    int on_button;     // the pointer is on one of the three buttons
    int nc_tracking;
    int maximized;
    int show_as;       // how the first `present` shows it, 0 as it was opened
} Host;

// What `ask_file` or `ask_save` wants, on its way to the window's thread.
typedef struct {
    WCHAR *title, *kinds, *name;  // `kinds` as "*.pdf;*.png"
    int save;
} Ask;

static Host H;
// Guards the queue and `open_now`, so `wake` is safe from any thread, also
// while the window opens or closes.
static SRWLOCK lock = SRWLOCK_INIT;
static int open_now;

// Add an event, and wake the app.
static void push_locked(int32_t kind, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e) {
    queue_push(kind, a, b, c, d, e);
    SetEvent(H.signal);
}

static void push(int32_t kind, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e) {
    AcquireSRWLockExclusive(&lock);
    push_locked(kind, a, b, c, d, e);
    ReleaseSRWLockExclusive(&lock);
}

// The bytes that `n` units of UTF-16 take in UTF-8.
static int utf8_len(const WCHAR *s, int n) {
    return n > 0 ? WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL) : 0;
}

static uint8_t *utf8_of(const WCHAR *s, int n, int len) {
    uint8_t *utf8 = len > 0 ? malloc((size_t)len) : NULL;
    if (utf8) WideCharToMultiByte(CP_UTF8, 0, s, n, (char *)utf8, len, NULL, NULL);
    return utf8;
}

// Queue text an input method finished, or the path of a file.
static void push_text(const WCHAR *s, int n, void (*queue)(const uint8_t *, int)) {
    int len = utf8_len(s, n);
    uint8_t *utf8 = utf8_of(s, n, len);
    if (!utf8) return;
    AcquireSRWLockExclusive(&lock);
    queue(utf8, len);
    SetEvent(H.signal);
    ReleaseSRWLockExclusive(&lock);
    free(utf8);
}

// Queue text an input method finished. The app puts it where the unfinished
// text was.
static void push_commit(const WCHAR *s, int n) {
    push_text(s, n, queue_commit);
    if (n > 0) H.marking = 0;
}

// Queue the text an input method has not finished, of which it selects `lo`
// to `hi`; `n` is 0 when none is left.
static void push_marked(const WCHAR *s, int n, int lo, int hi) {
    int len = utf8_len(s, n);
    uint8_t *utf8 = utf8_of(s, n, len);
    if (!utf8) len = 0;
    if (!len && !H.marking) return;
    H.marking = len > 0;
    AcquireSRWLockExclusive(&lock);
    queue_marked(utf8, len, utf8_len(s, lo), utf8_len(s, hi));
    SetEvent(H.signal);
    ReleaseSRWLockExclusive(&lock);
    free(utf8);
}

// What the input method holds under `what`, to free with `free`; its bytes go to `len`.
static void *ime_data(HIMC ime, DWORD what, int *len) {
    LONG n = ImmGetCompositionStringW(ime, what, NULL, 0);
    void *p = n > 0 ? malloc((size_t)n) : NULL;
    if (p) n = ImmGetCompositionStringW(ime, what, p, (DWORD)n);
    *len = p && n > 0 ? (int)n : 0;
    return p;
}

// The input method finished a part of its text, or changed the rest.
static void ime_text(HWND hwnd, LPARAM what) {
    HIMC ime = ImmGetContext(hwnd);
    if (!ime) return;
    int n, marks;
    if (what & GCS_RESULTSTR) {
        WCHAR *s = ime_data(ime, GCS_RESULTSTR, &n);
        push_commit(s, n / (int)sizeof(WCHAR));
        free(s);
    }
    // With nothing named, the user gave the text up.
    if (!what || (what & (GCS_COMPSTR | GCS_COMPATTR | GCS_CURSORPOS))) {
        WCHAR *s = ime_data(ime, GCS_COMPSTR, &n);
        BYTE *mark = ime_data(ime, GCS_COMPATTR, &marks);
        n /= (int)sizeof(WCHAR);
        LONG at = ImmGetCompositionStringW(ime, GCS_CURSORPOS, NULL, 0);
        int lo = 0, hi;
        // The part it converts now, or else its caret.
        while (lo < marks && mark[lo] != ATTR_TARGET_CONVERTED && mark[lo] != ATTR_TARGET_NOTCONVERTED) lo++;
        for (hi = lo; hi < marks && (mark[hi] == ATTR_TARGET_CONVERTED || mark[hi] == ATTR_TARGET_NOTCONVERTED);) hi++;
        if (lo == hi) lo = hi = at >= 0 ? LOWORD(at) : n;
        push_marked(s, n, lo < n ? lo : n, hi < n ? hi : n);
        free(mark);
        free(s);
    }
    ImmReleaseContext(hwnd, ime);
}

// End the unfinished text: keep it as it is, or drop it.
static void end_marked(HWND hwnd, int keep) {
    if (!H.marking) return;
    HIMC ime = ImmGetContext(hwnd);
    if (ime) {
        // Windows sends what this finishes before it returns.
        ImmNotifyIME(ime, NI_COMPOSITIONSTR, keep ? CPS_COMPLETE : CPS_CANCEL, 0);
        ImmReleaseContext(hwnd, ime);
    }
    push_marked(NULL, 0, 0, 0);
}

// Have the input method open its list at the caret, and not over its line.
static void place_list(HWND hwnd) {
    HIMC ime = H.caret.bottom > H.caret.top ? ImmGetContext(hwnd) : NULL;
    if (!ime) return;
    COMPOSITIONFORM text = {CFS_POINT, {H.caret.left, H.caret.top}, {0, 0, 0, 0}};
    CANDIDATEFORM list = {0, CFS_EXCLUDE, {H.caret.left, H.caret.bottom}, H.caret};
    ImmSetCompositionWindow(ime, &text);
    ImmSetCandidateWindow(ime, &list);
    ImmReleaseContext(hwnd, ime);
}

static int32_t mods(void) {
    int32_t m = 0;
    if (GetKeyState(VK_SHIFT) < 0) m |= MOD_SHIFT_BIT;
    // AltGr comes as left Ctrl with right Alt. It types a character, so it is no shortcut.
    if (!(GetKeyState(VK_RMENU) < 0 && GetKeyState(VK_LCONTROL) < 0)) {
        if (GetKeyState(VK_CONTROL) < 0) m |= MOD_CTRL_BIT;
        if (GetKeyState(VK_MENU) < 0) m |= MOD_ALT_BIT;
    }
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) m |= MOD_META_BIT;
    return m;
}

// UTF-8 to a string for Windows, to free with `free`. NULL when there is no memory.
static WCHAR *wide_of(const uint8_t *s, size_t len) {
    // Longer than any title bar; the cut goes between characters.
    size_t n = len < 32000 ? len : 32000;
    while (n && n < len && (s[n] & 0xC0) == 0x80) n--;
    // UTF-16 never has more units than UTF-8 has bytes.
    WCHAR *w = malloc((n + 1) * sizeof(WCHAR));
    if (w) w[n ? MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, w, (int)n) : 0] = 0;
    return w;
}

// The key code of a virtual key, or 0 for one Ovel has no code for.
static int32_t key_of(WPARAM vk) {
    if (vk >= 'A' && vk <= 'Z') return (int32_t)vk + 32;
    if (vk >= '0' && vk <= '9') return (int32_t)vk;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return '0' + (int32_t)(vk - VK_NUMPAD0);
    if (vk >= VK_F1 && vk <= VK_F12) return KEY_F1 + (int32_t)(vk - VK_F1);
    switch (vk) {
    case VK_BACK: case VK_TAB: case VK_RETURN: case VK_ESCAPE: case VK_SPACE: return (int32_t)vk;
    case VK_LEFT: return KEY_LEFT;
    case VK_RIGHT: return KEY_RIGHT;
    case VK_UP: return KEY_UP;
    case VK_DOWN: return KEY_DOWN;
    case VK_HOME: return KEY_HOME;
    case VK_END: return KEY_END;
    case VK_DELETE: return KEY_DELETE;
    case VK_INSERT: return KEY_INSERT;
    case VK_PRIOR: return KEY_PAGE_UP;
    case VK_NEXT: return KEY_PAGE_DOWN;
    }
    // Punctuation: what the key types in this layout. The high bit marks a dead key.
    UINT c = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_CHAR) & 0x7FFFFFFF;
    if (c > 126) {
        // A layout without Latin letters there, such as Russian: take the key
        // from its place on the keyboard, so shortcuts work in it too.
        static const char places[] = "\0\0001234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
        UINT place = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
        c = place < sizeof places - 1 ? (UINT)places[place] : 0;
    }
    if (c < 32) return 0;
    return c >= 'A' && c <= 'Z' ? (int32_t)c + 32 : (int32_t)c;
}

static int system_dark(void) {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
    return light == 0;
}

// A title bar in the system's theme, or in the one the program asks for.
static void theme_title(HWND hwnd) {
    BOOL dark = H.theme ? H.theme == 2 : H.dark;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
}

static int32_t scale_of(int dpi) {
    return MulDiv(dpi, 1000, 96);
}

// The window's size around a client area of `w` x `h`. A frameless window
// keeps the system's borders, invisible ones, at the sides and below, and
// nothing above.
static SIZE outer_size(int w, int h, int dpi) {
    RECT r = {0, 0, w, h};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, (UINT)dpi);
    if (H.flags & OPEN_FRAMELESS) r.top = 0;
    SIZE s = {r.right - r.left, r.bottom - r.top};
    return s;
}

// How thick the border is that the user resizes by.
static int border_of(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The client area of a frameless window: the system's, but from the window's
// top. A maximized window reaches past the screen by its border, so there the
// client starts below that.
static void frameless_client(HWND hwnd, RECT *r, WPARAM wp, LPARAM lp) {
    LONG top = r->top;
    DefWindowProcW(hwnd, WM_NCCALCSIZE, wp, lp);
    r->top = top;
    if (!IsZoomed(hwnd)) return;
    r->top += border_of(hwnd);
    // A client area that covers the whole screen counts as full screen, and a
    // hidden taskbar would not come up: leave it a line at its edge.
    MONITORINFO mon = {0};
    mon.cbSize = sizeof mon;
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mon)) return;
    for (UINT edge = ABE_LEFT; edge <= ABE_BOTTOM; edge++) {
        APPBARDATA bar = {0};
        bar.cbSize = sizeof bar;
        bar.uEdge = edge;
        bar.rc = mon.rcMonitor;
        if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar)) continue;
        if (edge == ABE_LEFT) r->left += 2;
        else if (edge == ABE_TOP) r->top += 2;
        else if (edge == ABE_RIGHT) r->right -= 2;
        else r->bottom -= 2;
    }
}

// The hit code of what the app has at a client point: the last area there.
static int area_hit(int x, int y) {
    int part = PART_CLIENT;
    AcquireSRWLockShared(&lock);
    for (int i = 0; i < H.n_areas; i++) {
        const int32_t *a = H.areas + i * AREA_INTS;
        if (x >= a[1] && y >= a[2] && x < a[3] && y < a[4]) part = a[0];
    }
    ReleaseSRWLockShared(&lock);
    switch (part) {
    case PART_DRAG: return HTCAPTION;
    case PART_MINIMIZE: return HTMINBUTTON;
    case PART_MAXIMIZE: return HTMAXBUTTON;
    case PART_CLOSE: return HTCLOSE;
    }
    return HTCLIENT;
}

static int is_button(WPARAM hit) {
    return hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE;
}

// What is at a point of a frameless window. Windows moves, resizes, snaps and
// maximizes by this: a caption drags and takes double clicks, and the maximize
// button shows the menu of places to snap to.
static LRESULT frame_hit(HWND hwnd, LPARAM lp) {
    LRESULT theirs = DefWindowProcW(hwnd, WM_NCHITTEST, 0, lp);
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    RECT c;
    ScreenToClient(hwnd, &p);
    GetClientRect(hwnd, &c);
    int zoomed = IsZoomed(hwnd), border = border_of(hwnd);
    // The borders outside the client are the system's, up to the corners.
    if (!PtInRect(&c, p)) {
        if (!zoomed && p.y < border && theirs == HTLEFT) return HTTOPLEFT;
        if (!zoomed && p.y < border && theirs == HTRIGHT) return HTTOPRIGHT;
        return theirs;
    }
    // The top border lies over the client, as it has no room of its own.
    if (!zoomed && p.y < border) return p.x < border ? HTTOPLEFT : p.x >= c.right - border ? HTTOPRIGHT : HTTOP;
    return area_hit(p.x, p.y);
}

// What is under the real pointer, or HTNOWHERE when it is over another window.
static LRESULT hit_under_pointer(HWND hwnd) {
    POINT p;
    if (!GetCursorPos(&p) || WindowFromPoint(p) != hwnd) return HTNOWHERE;
    return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y));
}

// The pointer is at a client point: a move, if it is a new one.
static void moved(int x, int y) {
    // Windows also sends a move when something under a still pointer changed.
    if (H.last_x == x && H.last_y == y) return;
    H.last_x = x;
    H.last_y = y;
    push(EV_MOVE, x, y, 0, 0, 0);
}

static void left_the_app(void) {
    H.last_x = H.last_y = -32768;
    push(EV_LEAVE, 0, 0, 0, 0, 0);
}

static void toggle_maximize(HWND hwnd) {
    PostMessageW(hwnd, WM_SYSCOMMAND, IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
}

static LPCWSTR cursor_name(int32_t shape) {
    switch (shape) {
    case 1: return (LPCWSTR)IDC_HAND;
    case 2: return (LPCWSTR)IDC_IBEAM;
    case 3: return (LPCWSTR)IDC_SIZEWE;
    case 4: return (LPCWSTR)IDC_SIZENS;
    }
    return (LPCWSTR)IDC_ARROW;
}

// Another program may hold the clipboard for a moment.
static int open_clipboard(HWND hwnd) {
    for (int i = 0; i < 10; i++) {
        if (OpenClipboard(hwnd)) return 1;
        Sleep(5);
    }
    return 0;
}

// UTF-8 to the clipboard, with Windows line ends.
static LRESULT copy_text(HWND hwnd, const char *s, int len) {
    int n = len > 0 ? MultiByteToWideChar(CP_UTF8, 0, s, len, NULL, 0) : 0;
    if (len > 0 && n == 0) return 0;
    WCHAR *wide = malloc(((size_t)n + 1) * sizeof(WCHAR));
    if (!wide) return 0;
    if (n) MultiByteToWideChar(CP_UTF8, 0, s, len, wide, n);
    size_t out = 1;
    for (int i = 0; i < n; i++) out += wide[i] == L'\n' && (i == 0 || wide[i - 1] != L'\r') ? 2 : 1;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, out * sizeof(WCHAR));
    WCHAR *d = mem ? GlobalLock(mem) : NULL;
    if (d) {
        for (int i = 0; i < n; i++) {
            if (wide[i] == L'\n' && (i == 0 || wide[i - 1] != L'\r')) *d++ = L'\r';
            *d++ = wide[i];
        }
        *d = 0;
        GlobalUnlock(mem);
    }
    free(wide);
    if (!d) {
        if (mem) GlobalFree(mem);
        return 0;
    }
    if (!open_clipboard(hwnd)) {
        GlobalFree(mem);
        return 0;
    }
    EmptyClipboard();
    int ok = SetClipboardData(CF_UNICODETEXT, mem) != NULL;
    if (!ok) GlobalFree(mem);
    CloseClipboard();
    return ok;
}

// The clipboard's text into `H.paste`, as UTF-8 with plain line ends. Its
// length, or -1 when it holds no text.
static LRESULT paste_text(HWND hwnd) {
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !open_clipboard(hwnd)) return -1;
    LRESULT r = -1;
    HANDLE mem = GetClipboardData(CF_UNICODETEXT);
    const WCHAR *s = mem ? GlobalLock(mem) : NULL;
    if (s) {
        // The text ends at its NUL, or at the block's end if it has none.
        size_t max = GlobalSize(mem) / sizeof(WCHAR), n = 0;
        while (n < max && s[n]) n++;
        int len = n > 0 && n < 0x20000000 ? WideCharToMultiByte(CP_UTF8, 0, s, (int)n, NULL, 0, NULL, NULL) : 0;
        H.paste = malloc((size_t)len + 1);
        if (H.paste) {
            if (len) WideCharToMultiByte(CP_UTF8, 0, s, (int)n, (char *)H.paste, len, NULL, NULL);
            int k = 0;
            for (int i = 0; i < len; i++) {
                if (H.paste[i] == '\r' && i + 1 < len && H.paste[i + 1] == '\n') continue;
                H.paste[k++] = H.paste[i];
            }
            H.paste_len = k;
            r = k;
        }
        GlobalUnlock(mem);
    }
    CloseClipboard();
    return r;
}

static void drop_files(HDROP drop) {
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    for (UINT i = 0; i < count; i++) {
        UINT n = DragQueryFileW(drop, i, NULL, 0);
        WCHAR *path = malloc((n + 1) * sizeof(WCHAR));
        if (path && DragQueryFileW(drop, i, path, n + 1)) push_text(path, (int)n, queue_file);
        free(path);
    }
    DragFinish(drop);
}

// One entry in the save dialog for each ending, so the user chooses what to
// save as; the dialog gives a name without one the chosen ending.
static void save_kinds(IFileDialog *d, WCHAR *kinds) {
    COMDLG_FILTERSPEC spec[SAVE_KINDS];
    UINT n = 0;
    while (*kinds && n < SAVE_KINDS) {
        WCHAR *end = kinds;
        while (*end && *end != L';') end++;
        spec[n].pszName = spec[n].pszSpec = kinds;
        n++;
        kinds = *end ? end + 1 : end;
        *end = 0;
    }
    if (!n) return;
    IFileDialog_SetFileTypes(d, n, spec);
    // Past the "*.". Without this no ending is added at all.
    IFileDialog_SetDefaultExtension(d, spec[0].pszSpec + 2);
}

// Show the system's dialog until the user is done with it. It runs a loop of
// its own on this thread, so the window goes on hearing the system.
static void show_dialog(HWND hwnd, Ask *ask) {
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileDialog *d = NULL;
    if (SUCCEEDED(CoCreateInstance(ask->save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&d))) {
        if (ask->title && *ask->title) IFileDialog_SetTitle(d, ask->title);
        if (ask->save) {
            DWORD options = 0;
            if (SUCCEEDED(IFileDialog_GetOptions(d, &options))) IFileDialog_SetOptions(d, options | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM);
            if (ask->kinds) save_kinds(d, ask->kinds);
            if (ask->name && *ask->name) IFileDialog_SetFileName(d, ask->name);
        } else if (ask->kinds && *ask->kinds) {
            COMDLG_FILTERSPEC spec = {ask->kinds, ask->kinds};
            IFileDialog_SetFileTypes(d, 1, &spec);
        }
        H.dialog = d;
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileDialog_Show(d, hwnd)) && SUCCEEDED(IFileDialog_GetResult(d, &item))) {
            WCHAR *path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path))) push_text(path, lstrlenW(path), ask->save ? queue_save : queue_file);
            CoTaskMemFree(path);
            IShellItem_Release(item);
        }
        H.dialog = NULL;
        IFileDialog_Release(d);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

// The window that `owner` shows over itself, such as a box that says a file is not there.
typedef struct { HWND owner; HWND *found; } Owned;

static BOOL CALLBACK find_owned(HWND w, LPARAM lp) {
    Owned *o = (Owned *)lp;
    if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) != o->owner) return TRUE;
    *o->found = w;
    return FALSE;
}

// For tests: as a user who types the name of a file that is there, this
// program's own, and presses Save, until the dialog asks whether to replace
// it. EV_WAKE says that it asks. The dialog writes nothing.
static void press_save(HWND hwnd) {
    IOleWindow *shown = NULL;
    HWND box = NULL, top = NULL;
    if (H.dialog && SUCCEEDED(IFileDialog_QueryInterface(H.dialog, &IID_IOleWindow, (void **)&shown))) {
        if (FAILED(IOleWindow_GetWindow(shown, &box))) box = NULL;
        IOleWindow_Release(shown);
    }
    if (!box || !IsWindowVisible(box)) return;
    Owned owned = {box, &top};
    EnumThreadWindows(GetCurrentThreadId(), find_owned, (LPARAM)&owned);
    if (top) {
        KillTimer(hwnd, TIMER_PRESS);
        push(EV_WAKE, 0, 0, 0, 0, 0);
        return;
    }
    WCHAR self[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    IFileDialog_SetFileName(H.dialog, self);
    PostMessageW(box, WM_COMMAND, IDOK, 0);
}

static void free_ask(Ask *ask) {
    free(ask->title);
    free(ask->kinds);
    free(ask->name);
    free(ask);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE:
        push(EV_CLOSE, 0, 0, 0, 0, 0);
        return 0;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            InterlockedExchange(&H.minimized, 1);
            return 0;
        }
        if (InterlockedExchange(&H.minimized, 0)) push(EV_EXPOSE, 0, 0, 0, 0, 0);
        if (LOWORD(lp) != H.w || HIWORD(lp) != H.h) {
            H.w = LOWORD(lp);
            H.h = HIWORD(lp);
            push(EV_RESIZE, H.w, H.h, 0, 0, 0);
        }
        if ((wp == SIZE_MAXIMIZED || wp == SIZE_RESTORED) && H.maximized != (wp == SIZE_MAXIMIZED)) {
            H.maximized = wp == SIZE_MAXIMIZED;
            push(EV_MAXIMIZED, H.maximized, 0, 0, 0, 0);
        }
        return 0;
    case WM_DPICHANGED: {
        // The scale goes first: the size that follows is in the new scale's pixels.
        RECT *r = (RECT *)lp;
        H.dpi = HIWORD(wp);
        push(EV_SCALE, scale_of(H.dpi), 0, 0, 0, 0);
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        // Also when the window kept its size in pixels, as one that fills the
        // screen may: the app has counted on it growing with the scale.
        push(EV_RESIZE, H.w, H.h, 0, 0, 0);
        return 0;
    }
    case WM_GETMINMAXINFO:
        if (H.min_w > 0 || H.min_h > 0) {
            SIZE r = outer_size(MulDiv(H.min_w, H.dpi, 96), MulDiv(H.min_h, H.dpi, 96), H.dpi);
            MINMAXINFO *m = (MINMAXINFO *)lp;
            if (H.min_w > 0) m->ptMinTrackSize.x = r.cx;
            if (H.min_h > 0) m->ptMinTrackSize.y = r.cy;
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if (!H.tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
            H.tracking = TrackMouseEvent(&t);
        }
        H.on_button = 0;
        moved(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_MOUSELEAVE:
        H.tracking = 0;
        // Onto a button of the app's title bar is not away from the app.
        if ((H.flags & OPEN_FRAMELESS) && is_button((WPARAM)hit_under_pointer(hwnd))) return 0;
        left_the_app();
        return 0;
    case WM_NCCALCSIZE:
        if (!(H.flags & OPEN_FRAMELESS)) break;
        // `lp` starts with the rect whether or not `wp` is set.
        frameless_client(hwnd, (RECT *)lp, wp, lp);
        return 0;
    case WM_NCHITTEST:
        if (!(H.flags & OPEN_FRAMELESS)) break;
        return frame_hit(hwnd, lp);
    // To Windows the app's three buttons are part of the frame. The app hears
    // of the pointer on them as anywhere else, so it can light them.
    case WM_NCMOUSEMOVE:
        if (!(H.flags & OPEN_FRAMELESS)) break;
        if (is_button(wp)) {
            if (!H.nc_tracking) {
                TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE | TME_NONCLIENT, hwnd, 0};
                H.nc_tracking = TrackMouseEvent(&t);
            }
            POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &p);
            H.on_button = 1;
            moved(p.x, p.y);
        } else if (H.on_button) {
            H.on_button = 0;
            left_the_app();
        }
        break;
    case WM_NCMOUSELEAVE: {
        if (!(H.flags & OPEN_FRAMELESS)) break;
        H.nc_tracking = 0;
        LRESULT on = hit_under_pointer(hwnd);
        if (H.on_button && on != HTCLIENT && !is_button((WPARAM)on)) left_the_app();
        if (!is_button((WPARAM)on)) H.on_button = 0;
        break;
    }
    case WM_NCLBUTTONDOWN: case WM_NCLBUTTONDBLCLK: {
        if (!(H.flags & OPEN_FRAMELESS) || !is_button(wp)) break;
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        end_marked(hwnd, 1);
        // Held by the window from here, so the release comes as one of the client's.
        SetCapture(hwnd);
        H.buttons |= 1;
        H.pressed = (int)wp;
        H.last_x = p.x;
        H.last_y = p.y;
        push(EV_DOWN, p.x, p.y, 0, mods(), (int32_t)GetMessageTime());
        return 0;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: {
        int b = msg == WM_LBUTTONDOWN ? 0 : msg == WM_RBUTTONDOWN ? 1 : 2;
        // The press may move the caret, and the text belongs where it was.
        end_marked(hwnd, 1);
        // Keep getting the pointer while a button is down, also outside the window.
        if (!H.buttons) SetCapture(hwnd);
        H.buttons |= 1 << b;
        if (!b) H.pressed = 0;
        H.last_x = GET_X_LPARAM(lp);
        H.last_y = GET_Y_LPARAM(lp);
        push(EV_DOWN, H.last_x, H.last_y, b, mods(), (int32_t)GetMessageTime());
        return 0;
    }
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
        int b = msg == WM_LBUTTONUP ? 0 : msg == WM_RBUTTONUP ? 1 : 2;
        if (!(H.buttons & (1 << b))) return 0;
        H.buttons &= ~(1 << b);
        push(EV_UP, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), b, mods(), 0);
        // A button of the frame does its work when let go on it.
        int on = b == 0 ? H.pressed : 0;
        if (on && area_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) == on) {
            if (on == HTCLOSE) push(EV_CLOSE, 0, 0, 0, 0, 0);
            else if (on == HTMINBUTTON) PostMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            else toggle_maximize(hwnd);
            // The window goes from under the pointer, so no button stays lit.
            if (on != HTCLOSE) {
                H.on_button = 0;
                left_the_app();
            }
        }
        if (!b) H.pressed = 0;
        // This sends WM_CAPTURECHANGED, which then finds no button held.
        if (!H.buttons) ReleaseCapture();
        return 0;
    }
    case WM_CAPTURECHANGED:
        // Another window took the pointer mid-drag. The user did not let go.
        if (H.buttons) push(EV_LOST, 0, 0, 0, 0, 0);
        H.buttons = 0;
        H.pressed = 0;
        return 0;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        int across = msg == WM_MOUSEHWHEEL;
        UINT lines = 3;
        SystemParametersInfoW(across ? SPI_GETWHEELSCROLLCHARS : SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        // "One screen at a time" has no line count; a big step stands in.
        if (lines == WHEEL_PAGESCROLL) lines = 10;
        // Turning the wheel away from the user is positive and shows what is above.
        int32_t d = GET_WHEEL_DELTA_WPARAM(wp) * (int32_t)lines;
        if (!d) return 0;
        push(EV_WHEEL, p.x, p.y, across ? d : 0, across ? 0 : -d, mods());
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        // An input method is using this key.
        if (wp == VK_PROCESSKEY) break;
        int32_t key = key_of(wp);
        if (key) push(EV_KEY, key, mods(), 1, (lp >> 30) & 1, 0);
        // Alt+F4 and Alt+Space stay the system's.
        if (msg == WM_SYSKEYDOWN && (wp == VK_F4 || wp == VK_SPACE)) break;
        return 0;
    }
    case WM_KEYUP: case WM_SYSKEYUP: {
        int32_t key = key_of(wp);
        if (key) push(EV_KEY, key, mods(), 0, 0, 0);
        return 0;
    }
    case WM_SYSCHAR:
        // Alt with a letter would beep, since the window has no menu.
        if (wp == ' ') break;
        return 0;
    case WM_CHAR: {
        WCHAR c = (WCHAR)wp;
        if (c >= 0xD800 && c < 0xDC00) { H.high = c; return 0; }
        int32_t cp = c;
        if (c >= 0xDC00 && c < 0xE000) {
            if (!H.high) return 0;
            cp = 0x10000 + ((H.high - 0xD800) << 10) + (c - 0xDC00);
        }
        H.high = 0;
        // Enter, Tab, Backspace and Ctrl with a letter come as control codes: those are keys.
        // Ctrl+Space comes as a space all the same. With Alt it is AltGr, which types.
        if ((mods() & (MOD_CTRL_BIT | MOD_ALT_BIT)) == MOD_CTRL_BIT) return 0;
        if (cp >= 32 && cp != 127) push(EV_CHAR, cp, 0, 0, 0, 0);
        return 0;
    }
    // The app draws the unfinished text, so Windows must not: it does if it
    // gets one of these, and then sends the finished text again as characters.
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(hwnd, msg, wp, lp & ~(LPARAM)ISC_SHOWUICOMPOSITIONWINDOW);
    case WM_IME_STARTCOMPOSITION:
        place_list(hwnd);
        return 0;
    case WM_IME_COMPOSITION:
        ime_text(hwnd, lp);
        return 0;
    case WM_IME_ENDCOMPOSITION:
        push_marked(NULL, 0, 0, 0);
        return 0;
    case WM_SETFOCUS:
        push(EV_FOCUS, 1, 0, 0, 0, 0);
        break;
    case WM_KILLFOCUS:
        H.high = 0;
        end_marked(hwnd, 1);
        push(EV_FOCUS, 0, 0, 0, 0, 0);
        break;
    case WM_SETTINGCHANGE:
        if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) {
            int dark = system_dark();
            if (dark != H.dark) {
                H.dark = dark;
                theme_title(hwnd);
                push(EV_THEME, dark, 0, 0, 0, 0);
            }
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(H.cursor);
            return TRUE;
        }
        break;
    case WM_PAINT: {
        // Windows fills what was uncovered with the clear color; the app then
        // presents its frame over it.
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        push(EV_EXPOSE, 0, 0, 0, 0, 0);
        return 0;
    }
    case WM_APP_CURSOR: {
        H.cursor = LoadCursorW(NULL, cursor_name((int32_t)wp));
        POINT p;
        // Show it now, not at the next move, if the pointer is over the window.
        if (GetCursorPos(&p) && WindowFromPoint(p) == hwnd && SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)) == HTCLIENT) SetCursor(H.cursor);
        return 0;
    }
    case WM_APP_COPY:
        return copy_text(hwnd, (const char *)lp, (int)wp);
    case WM_APP_PASTE:
        return paste_text(hwnd);
    case WM_APP_COMMIT:
        push_commit((const WCHAR *)lp, (int)wp);
        return 0;
    case WM_DROPFILES:
        drop_files((HDROP)wp);
        return 0;
    case WM_APP_ASK:
        if (!H.quitting) show_dialog(hwnd, (Ask *)lp);
        free_ask((Ask *)lp);
        InterlockedExchange(&H.asking, 0);
        if (H.quitting) DestroyWindow(hwnd);
        return 0;
    case WM_APP_MARK:
        push_marked((const WCHAR *)lp, LOBYTE(wp), HIBYTE(wp), HIWORD(wp));
        return 0;
    // The caret's place in `lp`, and its height or 0 for no text field in `wp`.
    case WM_APP_CARET: {
        int off = wp == 0, x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        SetRect(&H.caret, x, y, x + 1, y + (int)wp);
        if (off != H.no_text) {
            if (off) end_marked(hwnd, 0);
            ImmAssociateContextEx(hwnd, NULL, off ? 0 : IACE_DEFAULT);
            H.no_text = off;
        }
        place_list(hwnd);
        return 0;
    }
    case WM_APP_QUIT:
        H.quitting = 1;
        // An open dialog ends first; the window goes when its loop is done.
        // Before the dialog shows, `Close` ends it, and after that only its own window does.
        if (H.dialog) {
            IOleWindow *shown = NULL;
            HWND box = NULL;
            IFileDialog_Close(H.dialog, HRESULT_FROM_WIN32(ERROR_CANCELLED));
            if (SUCCEEDED(IFileDialog_QueryInterface(H.dialog, &IID_IOleWindow, (void **)&shown))) {
                if (SUCCEEDED(IOleWindow_GetWindow(shown, &box)) && box) {
                    // A message box of the dialog's own disables it, so that one goes first.
                    HWND top = NULL;
                    Owned owned = {box, &top};
                    EnumThreadWindows(GetCurrentThreadId(), find_owned, (LPARAM)&owned);
                    if (top) {
                        // The save dialog's question whether to replace a file
                        // can't be closed, only answered: no. Others close.
                        PostMessageW(top, TDM_CLICK_BUTTON, IDNO, 0);
                        PostMessageW(top, WM_CLOSE, 0, 0);
                    } else PostMessageW(box, WM_COMMAND, IDCANCEL, 0);
                }
                IOleWindow_Release(shown);
            }
            // Ask again until the dialog is gone.
            SetTimer(hwnd, TIMER_QUIT, 50, NULL);
        } else if (!H.asking) DestroyWindow(hwnd);
        return 0;
    case WM_APP_PRESS:
        SetTimer(hwnd, TIMER_PRESS, 500, NULL);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_PRESS) {
            press_save(hwnd);
            return 0;
        }
        if (wp == TIMER_QUIT) {
            KillTimer(hwnd, TIMER_QUIT);
            PostMessageW(hwnd, WM_APP_QUIT, 0, 0);
            return 0;
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Make the window `want_w` x `want_h` at 100%, times its screen's scale.
static void make_window(void) {
    HINSTANCE inst = GetModuleHandleW(NULL);
    H.brush = CreateSolidBrush(RGB((H.clear >> 24) & 255, (H.clear >> 16) & 255, (H.clear >> 8) & 255));
    H.cursor = LoadCursorW(NULL, IDC_ARROW);
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hbrBackground = H.brush;
    wc.lpszClassName = L"OvelWindowHost";
    // The first icon in the program's file, in the size that each place asks for.
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    if (!RegisterClassExW(&wc)) return;
    H.dpi = (int)GetDpiForSystem();
    SIZE r = outer_size(MulDiv(H.want_w, H.dpi, 96), MulDiv(H.want_h, H.dpi, 96), H.dpi);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, H.title ? H.title : L"", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.cx, r.cy, NULL, NULL, inst, NULL);
    if (!hwnd) return;
    int dpi = (int)GetDpiForWindow(hwnd);
    // A frameless window has its client worked out again now that it is made.
    if (dpi != H.dpi || (H.flags & OPEN_FRAMELESS)) {
        H.dpi = dpi;
        SIZE q = outer_size(MulDiv(H.want_w, dpi, 96), MulDiv(H.want_h, dpi, 96), dpi);
        SetWindowPos(hwnd, NULL, 0, 0, q.cx, q.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    RECT c;
    GetClientRect(hwnd, &c);
    H.w = c.right;
    H.h = c.bottom;
    H.dark = system_dark();
    H.last_x = H.last_y = -32768;
    theme_title(hwnd);
    // A hidden window is open and gets its pixels, but the desktop leaves it out.
    BOOL cloak = TRUE;
    if (H.flags & OPEN_HIDDEN) DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof cloak);
    DragAcceptFiles(hwnd, TRUE);
    H.hwnd = hwnd;
}

static DWORD WINAPI window_thread(LPVOID unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    make_window();
    SetEvent(H.ready);
    if (H.hwnd) {
        MSG m;
        while (GetMessageW(&m, NULL, 0, 0) > 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    UnregisterClassW(L"OvelWindowHost", GetModuleHandleW(NULL));
    return 0;
}

void ovel_window_close(void);

// Open a window with a client area of `w` x `h` pixels at 100%, times its
// screen's scale. It shows at its first `present`, so it never flashes
// empty. 0, or a negative step; one window at a time.
int32_t ovel_window_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, uint32_t clear, int32_t flags) {
    AcquireSRWLockExclusive(&lock);
    int taken = open_now;
    if (!taken) open_now = 1;
    ReleaseSRWLockExclusive(&lock);
    if (taken) return -1;
    memset(&H, 0, sizeof H);
    H.want_w = w;
    H.want_h = h;
    H.clear = clear;
    H.flags = flags;
    H.title = wide_of(title, title_len);
    H.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    H.signal = CreateEventW(NULL, TRUE, FALSE, NULL);
    H.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    H.thread = H.ready && H.signal ? CreateThread(NULL, 0, window_thread, NULL, 0, NULL) : NULL;
    if (H.thread) WaitForSingleObject(H.ready, INFINITE);
    if (H.hwnd) return 0;
    ovel_window_close();
    return -2;
}

// The client size in pixels, the scale in 1/1000 and whether the system's theme is dark, at `open`.
void ovel_window_info(int32_t *w, int32_t *h, int32_t *scale, int32_t *dark) {
    *w = H.w;
    *h = H.h;
    *scale = scale_of(H.dpi);
    *dark = H.dark;
}

static int32_t take(int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    AcquireSRWLockExclusive(&lock);
    int32_t n = queue_take(out, out_len, text, text_len);
    if (!Q.n) ResetEvent(H.signal);
    ReleaseSRWLockExclusive(&lock);
    return n;
}

// The first vertical blank after `now`, when one comes every `period` and
// `blank` is any of them: Windows names the last one or the coming one.
static int64_t next_blank(int64_t now, int64_t blank, int64_t period) {
    int64_t into = (now - blank) % period;
    if (into < 0) into += period;
    return now + period - into;
}

// Set the timer to just after the next vertical blank.
static void arm_tick(void) {
    DWM_TIMING_INFO t = {0};
    t.cbSize = sizeof t;
    LARGE_INTEGER now, freq, due;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    int64_t next = now.QuadPart + freq.QuadPart / 60;
    if (SUCCEEDED(DwmGetCompositionTimingInfo(NULL, &t)) && t.qpcRefreshPeriod > 0) {
        next = next_blank(now.QuadPart, (int64_t)t.qpcVBlank, (int64_t)t.qpcRefreshPeriod);
    }
    // Relative, in 100 ns units.
    due.QuadPart = -((next - now.QuadPart) * 10000000 / freq.QuadPart);
    if (due.QuadPart > -1) due.QuadPart = -1;
    SetWaitableTimer(H.timer, &due, 0, NULL, NULL, FALSE);
}

// Give the app its events. WAIT_EVENT sleeps until there is one; WAIT_TICK
// returns at the next display tick if none comes first, twice a second while
// the window is minimized; WAIT_POLL returns at once.
int32_t ovel_window_wait(int32_t mode, int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    if (!H.hwnd) return 0;
    int32_t n = take(out, out_len, text, text_len);
    if (n || mode == WAIT_POLL) return n;
    if (mode == WAIT_TICK) {
        if (H.minimized || !H.timer) {
            WaitForSingleObject(H.signal, H.minimized ? 500 : 16);
        } else {
            arm_tick();
            HANDLE on[2] = {H.signal, H.timer};
            WaitForMultipleObjects(2, on, FALSE, 1000);
            CancelWaitableTimer(H.timer);
        }
        return take(out, out_len, text, text_len);
    }
    while (!n) {
        WaitForSingleObject(H.signal, INFINITE);
        n = take(out, out_len, text, text_len);
    }
    return n;
}

// A frame goes to the window in bands of this many pixels. Windows can take
// the frame as it is, but moves the channels one pixel at a time, which takes
// 40 times as long as to hand it pixels of its own kind.
#define BAND_PIXELS (1 << 17)
static uint32_t band[BAND_PIXELS];

// From 0xRRGGBBAA to 0x00RRGGBB.
static void to_window_pixels(uint32_t *restrict out, const uint32_t *restrict in, size_t n) {
    for (size_t i = 0; i < n; i++) out[i] = in[i] >> 8;
}

// Copy `rects` (x0, y0, x1, y1 each, inside the frame) of the `w` x `h` frame
// `px`, 0xRRGGBBAA a pixel, to the same place in the window. The first call
// shows the window.
void ovel_window_present(const uint32_t *px, size_t len, int32_t w, int32_t h, const int32_t *rects, size_t rects_len) {
    if (!H.hwnd || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h) return;
    if (!H.shown) {
        H.shown = 1;
        int quiet = H.flags & (OPEN_HIDDEN | OPEN_INACTIVE);
        ShowWindow(H.hwnd, H.show_as ? H.show_as : quiet ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    }
    if (H.minimized) return;
    // The app's thread may still count in the pixels of a 100% screen.
    DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HDC dc = GetDC(H.hwnd);
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), 0, 0, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0}}};
    for (size_t i = 0; dc && i + 3 < rects_len; i += 4) {
        int32_t x0 = rects[i], y0 = rects[i + 1], x1 = rects[i + 2], y1 = rects[i + 3];
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        if (x0 >= x1 || y0 >= y1) continue;
        int32_t wide = x1 - x0, rows = BAND_PIXELS / wide;
        if (rows < 1) continue;
        bmi.bmiHeader.biWidth = wide;
        for (int32_t y = y0; y < y1; y += rows) {
            int32_t n = y1 - y < rows ? y1 - y : rows;
            for (int32_t r = 0; r < n; r++) to_window_pixels(band + (size_t)r * (size_t)wide, px + (size_t)(y + r) * (size_t)w + x0, (size_t)wide);
            // The top row comes first.
            bmi.bmiHeader.biHeight = -n;
            SetDIBitsToDevice(dc, x0, y, (DWORD)wide, (DWORD)n, 0, 0, 0, (UINT)n, band, &bmi, DIB_RGB_COLORS);
        }
    }
    GdiFlush();
    if (dc) ReleaseDC(H.hwnd, dc);
    SetThreadDpiAwarenessContext(was);
}

void ovel_window_title(const uint8_t *s, size_t len) {
    WCHAR *t = H.hwnd ? wide_of(s, len) : NULL;
    if (t) SetWindowTextW(H.hwnd, t);
    free(t);
}

// Whether the window has no title bar of the system's.
int32_t ovel_window_frameless(void) {
    return H.hwnd && (H.flags & OPEN_FRAMELESS) != 0;
}

// What a frameless window's title bar holds: part, x0, y0, x1, y1 each, in
// client pixels; where areas overlap, the last counts.
void ovel_window_frame_areas(const int32_t *areas, size_t len) {
    if (!H.hwnd) return;
    size_t n = len / AREA_INTS;
    if (n > FRAME_AREAS) n = FRAME_AREAS;
    AcquireSRWLockExclusive(&lock);
    if (n) memcpy(H.areas, areas, n * AREA_INTS * sizeof(int32_t));
    H.n_areas = (int)n;
    ReleaseSRWLockExclusive(&lock);
}

// Minimize, maximize or restore, as the frame's buttons do.
void ovel_window_command(int32_t command) {
    if (!H.hwnd) return;
    // Before the window shows, this says how it will.
    if (!H.shown) {
        if (command == COMMAND_TOGGLE_MAXIMIZE) H.show_as = H.show_as == SW_SHOWMAXIMIZED ? 0 : SW_SHOWMAXIMIZED;
        else H.show_as = command == COMMAND_MINIMIZE ? SW_SHOWMINNOACTIVE : 0;
    } else if (command == COMMAND_TOGGLE_MAXIMIZE) {
        toggle_maximize(H.hwnd);
    } else {
        PostMessageW(H.hwnd, WM_SYSCOMMAND, command == COMMAND_MINIMIZE ? SC_MINIMIZE : SC_RESTORE, 0);
    }
}

// For tests. 0: the hit code at the client point `a`, `b`. 1: how far the
// client reaches past the work area of its screen. 2: the rows of the window
// above its client. 3: whether it is minimized.
int32_t ovel_window_probe(int32_t what, int32_t a, int32_t b) {
    if (!H.hwnd) return 0;
    DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int32_t r = 0;
    RECT c, outer;
    POINT origin = {0, 0};
    GetClientRect(H.hwnd, &c);
    ClientToScreen(H.hwnd, &origin);
    OffsetRect(&c, origin.x, origin.y);
    if (what == 0) {
        r = (int32_t)SendMessageW(H.hwnd, WM_NCHITTEST, 0, MAKELPARAM(origin.x + a, origin.y + b));
    } else if (what == 1) {
        MONITORINFO mon = {0};
        mon.cbSize = sizeof mon;
        if (GetMonitorInfoW(MonitorFromWindow(H.hwnd, MONITOR_DEFAULTTONEAREST), &mon)) {
            LONG over[4] = {mon.rcWork.left - c.left, mon.rcWork.top - c.top, c.right - mon.rcWork.right, c.bottom - mon.rcWork.bottom};
            for (int i = 0; i < 4; i++) if (over[i] > r) r = over[i];
        }
    } else if (what == 2) {
        GetWindowRect(H.hwnd, &outer);
        r = origin.y - outer.top;
    } else if (what == 3) {
        r = IsIconic(H.hwnd) != 0;
    }
    SetThreadDpiAwarenessContext(was);
    return r;
}

// The title bar's theme: 0 the system's, 1 light, 2 dark.
void ovel_window_theme(int32_t theme) {
    H.theme = theme;
    if (H.hwnd) theme_title(H.hwnd);
}

// 0 arrow, 1 hand, 2 text, 3 left-right, 4 up-down.
void ovel_window_cursor(int32_t shape) {
    if (H.hwnd) PostMessageW(H.hwnd, WM_APP_CURSOR, (WPARAM)shape, 0);
}

// The smallest client size the user can drag to, in pixels at 100%; 0 for no limit.
void ovel_window_min_size(int32_t w, int32_t h) {
    H.min_w = w;
    H.min_h = h;
}

// Where the app's text caret is, for the input method's list; a height of 0
// when no text field has the focus, which turns the input method off.
void ovel_window_caret(int32_t x, int32_t y, int32_t h) {
    if (H.hwnd) PostMessageW(H.hwnd, WM_APP_CARET, (WPARAM)(h > 0 ? h : 0), MAKELPARAM(x, y));
}

int32_t ovel_window_copy(const uint8_t *s, size_t len) {
    if (!H.hwnd || len > 0x20000000) return 0;
    return (int32_t)SendMessageW(H.hwnd, WM_APP_COPY, (WPARAM)len, (LPARAM)s);
}

// Fetch the clipboard's text: its bytes, which `paste_into` then copies, or -1 for no text.
int32_t ovel_window_paste(void) {
    return H.hwnd ? (int32_t)SendMessageW(H.hwnd, WM_APP_PASTE, 0, 0) : -1;
}

void ovel_window_paste_into(uint8_t *out, size_t len) {
    if (H.paste && len >= (size_t)H.paste_len) memcpy(out, H.paste, (size_t)H.paste_len);
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
}

// Have the window's thread show a dialog; `save` with `name` filled in.
static int32_t ask_dialog(int save, const uint8_t *title, size_t title_len, const uint8_t *name, size_t name_len, const uint8_t *kinds, size_t kinds_len) {
    if (!H.hwnd || InterlockedExchange(&H.asking, 1)) return 0;
    Ask *ask = calloc(1, sizeof *ask);
    // "*." before each ending.
    uint8_t *mask = malloc(kinds_len * 3 + 2);
    if (!ask || !mask) {
        free(ask);
        free(mask);
        InterlockedExchange(&H.asking, 0);
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < kinds_len; i++) {
        if (i == 0 || kinds[i - 1] == ';') {
            mask[n++] = '*';
            mask[n++] = '.';
        }
        mask[n++] = kinds[i];
    }
    ask->save = save;
    ask->title = wide_of(title, title_len);
    ask->kinds = wide_of(mask, n);
    ask->name = wide_of(name, name_len);
    free(mask);
    // What no file name may hold, so the dialog takes the suggestion as one.
    for (WCHAR *c = ask->name; c && *c; c++) if (*c < 32 || wcschr(L"<>:\"/\\|?*", *c)) *c = L'_';
    if (PostMessageW(H.hwnd, WM_APP_ASK, 0, (LPARAM)ask)) return 1;
    free_ask(ask);
    InterlockedExchange(&H.asking, 0);
    return 0;
}

// Show the dialog that asks for a file ending in one of `kinds`, "pdf;png",
// or for any file. The path comes as an EV_FILE. 0 when one is open already.
int32_t ovel_window_ask_file(const uint8_t *title, size_t title_len, const uint8_t *kinds, size_t kinds_len) {
    return ask_dialog(0, title, title_len, NULL, 0, kinds, kinds_len);
}

// The dialog that asks where to save, with `name` filled in. The system adds
// the chosen ending and asks before an existing file. The path comes as an
// EV_SAVE. 0 when a dialog is open already.
int32_t ovel_window_ask_save(const uint8_t *title, size_t title_len, const uint8_t *name, size_t name_len, const uint8_t *kinds, size_t kinds_len) {
    return ask_dialog(1, title, title_len, name, name_len, kinds, kinds_len);
}

// Have the shell do `verb` with `what`, without a box of its own for errors.
static int32_t shell_open(const WCHAR *verb, const WCHAR *what) {
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW e = {0};
    e.cbSize = sizeof e;
    e.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    e.lpVerb = verb;
    e.lpFile = what;
    e.nShow = SW_SHOWNORMAL;
    int32_t ok = ShellExecuteExW(&e) ? 1 : 0;
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

// Open an address that `open_url` let through.
int32_t ovel_window_browse(const uint8_t *url, size_t len) {
    WCHAR *u = wide_of(url, len);
    int32_t ok = u ? shell_open(L"open", u) : 0;
    free(u);
    return ok;
}

// Show a folder in Explorer. The path ends in a backslash and the verb is
// "explore", so the shell cannot take it for a program of the same name.
int32_t ovel_window_explore(const uint8_t *path, size_t len) {
    WCHAR *p = len && len < 32000 ? wide_of(path, len) : NULL;
    size_t n = p ? wcslen(p) : 0;
    WCHAR *dir = n > 2 ? malloc((n + 2) * sizeof(WCHAR)) : NULL;
    int32_t ok = 0;
    if (dir) {
        for (size_t i = 0; i < n; i++) dir[i] = p[i] == L'/' ? L'\\' : p[i];
        if (dir[n - 1] != L'\\') dir[n++] = L'\\';
        dir[n] = 0;
        // With a drive, or on another computer: never relative to here.
        int absolute = (dir[1] == L':' && dir[2] == L'\\') || (dir[0] == L'\\' && dir[1] == L'\\');
        DWORD a = absolute ? GetFileAttributesW(dir) : INVALID_FILE_ATTRIBUTES;
        if (a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_DIRECTORY) ok = shell_open(L"explore", dir);
    }
    free(dir);
    free(p);
    return ok;
}

// Open a document that `open_file` let through, if it is a file that is there
// at an absolute path. A colon after the drive would name a stream in a file of
// another kind.
int32_t ovel_window_open_file(const uint8_t *path, size_t len) {
    WCHAR *p = len && len < 32000 ? wide_of(path, len) : NULL;
    size_t n = p ? wcslen(p) : 0;
    int32_t ok = 0;
    if (n > 3) {
        for (size_t i = 0; i < n; i++) if (p[i] == L'/') p[i] = L'\\';
        int drive = p[1] == L':' && p[2] == L'\\';
        int absolute = drive || (p[0] == L'\\' && p[1] == L'\\');
        DWORD a = absolute && !wcschr(p + (drive ? 2 : 0), L':') ? GetFileAttributesW(p) : INVALID_FILE_ATTRIBUTES;
        if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) ok = shell_open(L"open", p);
    }
    free(p);
    return ok;
}

// Wake the app out of `wait`. Any thread may call it, at any time.
void ovel_window_wake(void) {
    AcquireSRWLockExclusive(&lock);
    if (open_now && H.signal) push_locked(EV_WAKE, 0, 0, 0, 0, 0);
    ReleaseSRWLockExclusive(&lock);
}

void ovel_window_close(void) {
    if (H.thread) {
        // Posted, not sent: an open dialog ends when its loop takes a message.
        if (H.hwnd) PostMessageW(H.hwnd, WM_APP_QUIT, 0, 0);
        WaitForSingleObject(H.thread, INFINITE);
        CloseHandle(H.thread);
    }
    AcquireSRWLockExclusive(&lock);
    if (H.ready) CloseHandle(H.ready);
    if (H.signal) CloseHandle(H.signal);
    if (H.timer) CloseHandle(H.timer);
    if (H.brush) DeleteObject(H.brush);
    free(H.title);
    free(H.paste);
    queue_free();
    memset(&H, 0, sizeof H);
    open_now = 0;
    ReleaseSRWLockExclusive(&lock);
}

// For tests: the window's own pixels, 0xRRGGBBAA each. 0 when it is not `w` x `h`.
int32_t ovel_window_read(uint32_t *out, size_t len, int32_t w, int32_t h) {
    if (!H.hwnd || w != H.w || h != H.h || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h) return 0;
    DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0}}};
    uint32_t *bits = NULL;
    int32_t ok = 0;
    HDC dc = GetDC(H.hwnd), mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (mem && bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = BitBlt(mem, 0, 0, w, h, dc, 0, 0, SRCCOPY);
        GdiFlush();
        for (size_t i = 0; ok && i < (size_t)w * (size_t)h; i++) out[i] = bits[i] << 8 | 0xFF;
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(H.hwnd, dc);
    SetThreadDpiAwarenessContext(was);
    return ok;
}

// For tests: send the window what the system sends for an event of `kind`,
// so a test goes through the same code as the user's hand.
void ovel_window_fake(int32_t kind, int32_t a, int32_t b, int32_t c) {
    HWND w = H.hwnd;
    if (!w) return;
    LPARAM at = MAKELPARAM(a, b);
    switch (kind) {
    case EV_CLOSE: PostMessageW(w, WM_CLOSE, 0, 0); break;
    case EV_RESIZE: {
        SIZE r = outer_size(a, b, H.dpi);
        SetWindowPos(w, NULL, 0, 0, r.cx, r.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        break;
    }
    case EV_MOVE: PostMessageW(w, WM_MOUSEMOVE, 0, at); break;
    case EV_DOWN: PostMessageW(w, c == 0 ? WM_LBUTTONDOWN : c == 1 ? WM_RBUTTONDOWN : WM_MBUTTONDOWN, 0, at); break;
    case EV_UP: PostMessageW(w, c == 0 ? WM_LBUTTONUP : c == 1 ? WM_RBUTTONUP : WM_MBUTTONUP, 0, at); break;
    case EV_WHEEL: {
        POINT p = {a, b};
        ClientToScreen(w, &p);
        PostMessageW(w, WM_MOUSEWHEEL, MAKEWPARAM(0, c), MAKELPARAM(p.x, p.y));
        break;
    }
    // `a` is an Ovel key code, `b` is 1 down, 0 up, 2 repeating.
    case EV_KEY: {
        WPARAM vk = 1;
        while (vk < 255 && key_of(vk) != a) vk++;
        PostMessageW(w, b ? WM_KEYDOWN : WM_KEYUP, vk, b == 1 ? 1 : b == 2 ? 0x40000001 : 0xC0000001);
        break;
    }
    case EV_CHAR:
        if (a >= 0x10000) {
            PostMessageW(w, WM_CHAR, 0xD800 + ((a - 0x10000) >> 10), 0);
            PostMessageW(w, WM_CHAR, 0xDC00 + ((a - 0x10000) & 0x3FF), 0);
        } else {
            PostMessageW(w, WM_CHAR, (WPARAM)a, 0);
        }
        break;
    // `a` times the two characters U+65E5 U+672C.
    case EV_IME: {
        WCHAR *s = malloc((size_t)a * 2 * sizeof(WCHAR));
        for (int i = 0; s && i < a; i++) { s[i * 2] = 0x65E5; s[i * 2 + 1] = 0x672C; }
        if (s) SendMessageW(w, WM_APP_COMMIT, (WPARAM)(a * 2), (LPARAM)s);
        free(s);
        break;
    }
    // The same characters, unfinished, with `b` to `c` of them selected.
    case EV_MARKED: {
        WCHAR s[64];
        for (int i = 0; i < 64; i++) s[i] = i % 2 ? 0x672C : 0x65E5;
        SendMessageW(w, WM_APP_MARK, MAKEWPARAM(MAKEWORD(a * 2, b), c), (LPARAM)s);
        break;
    }
    // `a` answers of a save dialog; 0 to press Save in the one that is open,
    // over a file that is there.
    case EV_SAVE:
        if (!a) PostMessageW(w, WM_APP_PRESS, 0, 0);
        for (int i = 0; i < a; i++) push_text(L"C:\\\x65E5\x672C.pdf", 9, queue_save);
        break;
    // `a` files dropped at once.
    case EV_FILE: {
        static const WCHAR name[] = L"C:\\\x65E5\x672C.pdf";
        HGLOBAL g = GlobalAlloc(GHND, sizeof(DROPFILES) + ((size_t)a * 32 + 1) * sizeof(WCHAR));
        DROPFILES *d = g ? GlobalLock(g) : NULL;
        if (!d) break;
        d->pFiles = sizeof *d;
        d->fWide = TRUE;
        WCHAR *at = (WCHAR *)(d + 1);
        for (int i = 0; i < a; i++, at += sizeof name / sizeof *name) memcpy(at, name, sizeof name);
        GlobalUnlock(g);
        PostMessageW(w, WM_DROPFILES, (WPARAM)g, 0);
        break;
    }
    // `a` is the scale in 1/1000; the window grows with it, as on a real change.
    case EV_SCALE: {
        int dpi = MulDiv(a, 96, 1000);
        SIZE size = outer_size(MulDiv(H.w, dpi, H.dpi), MulDiv(H.h, dpi, H.dpi), H.dpi);
        RECT r = {0, 0, size.cx, size.cy};
        SendMessageW(w, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), (LPARAM)&r);
        break;
    }
    case EV_LEAVE: PostMessageW(w, WM_MOUSELEAVE, 0, 0); break;
    // Windows answers this by taking the pointer from the window.
    case EV_LOST: PostMessageW(w, WM_CANCELMODE, 0, 0); break;
    case EV_EXPOSE: PostMessageW(w, WM_PAINT, 0, 0); break;
    case EV_FOCUS: PostMessageW(w, a ? WM_SETFOCUS : WM_KILLFOCUS, 0, 0); break;
    // As if the last theme seen was the other one.
    case EV_THEME:
        H.dark = !H.dark;
        SendMessageW(w, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        break;
    case FAKE_NC_MOVE: case FAKE_NC_DOWN: case FAKE_NC_DOUBLE: {
        DPI_AWARENESS_CONTEXT was = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        POINT p = {a, b};
        ClientToScreen(w, &p);
        LPARAM screen = MAKELPARAM(p.x, p.y);
        UINT msg = kind == FAKE_NC_MOVE ? WM_NCMOUSEMOVE : kind == FAKE_NC_DOWN ? WM_NCLBUTTONDOWN : WM_NCLBUTTONDBLCLK;
        PostMessageW(w, msg, (WPARAM)SendMessageW(w, WM_NCHITTEST, 0, screen), screen);
        SetThreadDpiAwarenessContext(was);
        break;
    }
    }
}

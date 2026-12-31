// Ovel's Windows host: one window, Direct3D 11 and a flip-model swap chain.
//
// The Blood side keeps the tree and the draw list. This file keeps the GPU
// objects, turns window messages into a queue of small events, and draws
// what it is given: instance spans to copy, layer views, images, the glyph atlas's
// dirty rect, and a short program of draws per damage rect. Nothing here
// runs between frames: with no event and no animation the thread sleeps in
// the message wait.

#include <windows.h>
#include <windowsx.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <dwmapi.h>
#include <psapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "shaders.h"

#define RELEASE(x) do { if (x) { (x)->lpVtbl->Release(x); (x) = NULL; } } while (0)

// Event kinds, five i32 each: kind, a, b, c, d.
enum {
    EV_CLOSE = 1,
    EV_RESIZE = 2,   // width, height in pixels
    EV_MOVE = 3,     // x, y
    EV_DOWN = 4,     // x, y, button (0 left, 1 right, 2 middle)
    EV_UP = 5,       // x, y, button
    EV_WHEEL = 6,    // x, y, dy, dx (120 a notch)
    EV_KEY = 7,      // virtual key, modifiers (1 shift, 2 ctrl, 4 alt), down
    EV_CHAR = 8,     // Unicode code point
    EV_DPI = 9,      // dots per inch
    EV_LEAVE = 10,
    EV_EXPOSE = 11,  // the window shows again after being hidden: redraw it all
};

// Posted by DXGI when the window's occlusion changes.
#define WM_OCCLUSION (WM_APP + 1)

// Draw program ops.
enum { OP_DRAW = 1, OP_BEGIN = 2, OP_COMPOSITE = 3, OP_SCOPE = 4, OP_TURN = 5, OP_NEAR = 6, OP_GLASS = 7 };
// The floats of ps_turned's constants, in an OP_TURN as their bits.
#define TURN_FLOATS 24
#define GLASS_INTS 13

// Open flags.
enum { OPEN_ACTIVATE = 1, OPEN_OFFSCREEN = 2, OPEN_WARP = 4 };

#define EVENT_INTS 5
#define QUEUE 512
#define MAX_PLANES 16
#define INSTANCE_BYTES 32

typedef struct {
    ID3D11Texture2D *tex;
    ID3D11RenderTargetView *rtv;
    ID3D11ShaderResourceView *srv;
} Plane;

typedef struct {
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
} Image;

// A pane's blurred picture, and the one between its passes. They hold
// cap_w x cap_h points, at least as many as the pane needs.
typedef struct {
    Plane kept, half;
    int cap_w, cap_h;
} Frost;

typedef struct {
    HWND hwnd;
    int activate, shown, tracking;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    ID3D11DeviceContext1 *ctx1;
    IDXGISwapChain1 *chain;
    HANDLE waitable;
    IDXGIAdapter3 *adapter;
    ID3D11Texture2D *offscreen;
    ID3D11RenderTargetView *rtv;
    int w, h;            // the target's size now
    int want_w, want_h;  // the client size the next draw resizes to
    int full;            // the next draw redraws the whole target
    int dpi;
    ID3D11VertexShader *vs_quad, *vs_full;
    ID3D11PixelShader *ps_quad, *ps_composite, *ps_turned, *ps_shrink, *ps_across, *ps_down;
    ID3D11InputLayout *layout;
    ID3D11Buffer *frame_cb, *views, *inst;
    ID3D11ShaderResourceView *views_srv;
    uint32_t inst_cap, views_cap, layers;
    float alpha;  // what the frame constants hold now
    float turn[TURN_FLOATS];
    ID3D11Texture2D *atlas;
    ID3D11ShaderResourceView *atlas_srv;
    uint32_t atlas_w, atlas_h;
    Image *images;
    uint32_t image_cap;
    ID3D11BlendState *blend;
    ID3D11RasterizerState *raster;
    Plane planes[MAX_PLANES];
    Plane under;  // a copy of the frame, which a pane's blur reads
    Frost *frosts;
    int frost_cap;
    int32_t queue[QUEUE * EVENT_INTS];
    int queued;
    WCHAR high;  // a UTF-16 high surrogate waiting for its pair
    HANDLE timer;
    IDXGIFactory2 *factory;
    DWORD occlusion_cookie;
    int occluded;   // DXGI said nothing of the window shows: frames are not drawn
    int minimized;  // the same, for a minimized window
    int buttons;    // mouse buttons held down, a bit each
    int last_x, last_y;
    int close_asked;  // the user asked to close; reported after the queue
    int warp;       // the device is Windows' software rasterizer
    // Messages are pumped on a fiber of their own. Moving or sizing the
    // window, and its window menu, run a modal loop inside DispatchMessage;
    // on that fiber the loop can hand control back between its messages,
    // so frames go on.
    void *main_fiber, *pump_fiber;
    int made_fiber;  // this host turned the thread into a fiber
    int in_modal;    // inside such a modal loop
} Host;

static Host H;

void ovel_win_close(void);

static void push_event(int32_t kind, int32_t a, int32_t b, int32_t c, int32_t d) {
    // A move right after a move replaces it: only the last position counts.
    if (kind == EV_MOVE && H.queued > 0 && H.queue[(H.queued - 1) * EVENT_INTS] == EV_MOVE) {
        H.queue[(H.queued - 1) * EVENT_INTS + 1] = a;
        H.queue[(H.queued - 1) * EVENT_INTS + 2] = b;
        return;
    }
    if (H.queued == QUEUE) {
        // The app has not waited for a while. Motion goes first: the newest
        // move or wheel is dropped, and to make room for any other event,
        // the oldest one; with none queued, the oldest event of all.
        if (kind == EV_MOVE || kind == EV_WHEEL) return;
        int at = 0;
        for (int i = 0; i < H.queued; i++) {
            int32_t k = H.queue[i * EVENT_INTS];
            if (k == EV_MOVE || k == EV_WHEEL) { at = i; break; }
        }
        memmove(H.queue + at * EVENT_INTS, H.queue + (at + 1) * EVENT_INTS, (size_t)(H.queued - at - 1) * EVENT_INTS * sizeof(int32_t));
        H.queued--;
    }
    int32_t *e = &H.queue[H.queued * EVENT_INTS];
    e[0] = kind; e[1] = a; e[2] = b; e[3] = c; e[4] = d;
    H.queued++;
}

static int32_t mods(void) {
    int32_t m = 0;
    if (GetKeyState(VK_SHIFT) < 0) m |= 1;
    if (GetKeyState(VK_CONTROL) < 0) m |= 2;
    if (GetKeyState(VK_MENU) < 0) m |= 4;
    return m;
}

// While hidden: ask DXGI whether the window shows again, and if it does,
// tell the app to redraw it whole.
static void retest_occlusion(void) {
    if (!H.occluded || !H.chain) return;
    DXGI_PRESENT_PARAMETERS pp = {0};
    if (IDXGISwapChain1_Present1(H.chain, 0, DXGI_PRESENT_TEST, &pp) == DXGI_STATUS_OCCLUDED) return;
    H.occluded = 0;
    H.full = 1;
    push_event(EV_EXPOSE, 0, 0, 0, 0);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE:
        // Kept apart from the queue, so no burst of other events can drop it.
        H.close_asked = 1;
        return 0;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            H.minimized = 1;
        } else {
            if (H.minimized) {
                H.minimized = 0;
                H.full = 1;
                push_event(EV_EXPOSE, 0, 0, 0, 0);
            }
            H.want_w = LOWORD(lp);
            H.want_h = HIWORD(lp);
            push_event(EV_RESIZE, H.want_w, H.want_h, 0, 0);
            // Sized by a drag: draw the new size now, not when the mouse lets go.
            if (H.in_modal && H.pump_fiber && GetCurrentFiber() == H.pump_fiber) SwitchToFiber(H.main_fiber);
        }
        return 0;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        H.dpi = HIWORD(wp);
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        push_event(EV_DPI, H.dpi, 0, 0, 0);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!H.tracking) {
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, hwnd, 0};
            H.tracking = TrackMouseEvent(&t);
        }
        H.last_x = GET_X_LPARAM(lp);
        H.last_y = GET_Y_LPARAM(lp);
        push_event(EV_MOVE, H.last_x, H.last_y, 0, 0);
        return 0;
    case WM_MOUSELEAVE:
        H.tracking = 0;
        push_event(EV_LEAVE, 0, 0, 0, 0);
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: {
        int b = msg == WM_LBUTTONDOWN ? 0 : msg == WM_RBUTTONDOWN ? 1 : 2;
        if (!H.buttons) SetCapture(hwnd);
        H.buttons |= 1 << b;
        push_event(EV_DOWN, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), b, 0);
        return 0;
    }
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
        int b = msg == WM_LBUTTONUP ? 0 : msg == WM_RBUTTONUP ? 1 : 2;
        if (!(H.buttons & (1 << b))) return 0;
        H.buttons &= ~(1 << b);
        push_event(EV_UP, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), b, 0);
        // Releasing capture sends WM_CAPTURECHANGED, which then finds no button held.
        if (!H.buttons) ReleaseCapture();
        return 0;
    }
    case WM_CAPTURECHANGED:
        // Capture lost mid-drag (another window took it): the buttons count as released.
        for (int b = 0; b < 3; b++) {
            if (H.buttons & (1 << b)) push_event(EV_UP, H.last_x, H.last_y, b, 0);
        }
        H.buttons = 0;
        return 0;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        int32_t d = GET_WHEEL_DELTA_WPARAM(wp);
        push_event(EV_WHEEL, p.x, p.y, msg == WM_MOUSEWHEEL ? d : 0, msg == WM_MOUSEHWHEEL ? d : 0);
        return 0;
    }
    case WM_KEYDOWN:
        push_event(EV_KEY, (int32_t)wp, mods(), 1, 0);
        return 0;
    case WM_KEYUP:
        push_event(EV_KEY, (int32_t)wp, mods(), 0, 0);
        return 0;
    // Alt and F10 keys go to the app and to Windows: Alt+F4 closes, Alt+Space
    // and F10 open the window menu.
    case WM_SYSKEYDOWN:
        push_event(EV_KEY, (int32_t)wp, mods(), 1, 0);
        break;
    case WM_SYSKEYUP:
        push_event(EV_KEY, (int32_t)wp, mods(), 0, 0);
        break;
    case WM_SYSCHAR:
        // Alt+letter is the app's; Windows would only beep, as there is no menu bar.
        if (wp == ' ') break;
        return 0;
    case WM_CHAR: {
        WCHAR c = (WCHAR)wp;
        if (c >= 0xD800 && c < 0xDC00) { H.high = c; return 0; }
        uint32_t cp = c;
        if (c >= 0xDC00 && c < 0xE000) {
            if (!H.high) return 0;
            cp = 0x10000 + (((uint32_t)H.high - 0xD800) << 10) + (c - 0xDC00);
            H.high = 0;
        }
        if (cp >= 32 && cp != 127) push_event(EV_CHAR, (int32_t)cp, 0, 0, 0);
        return 0;
    }
    case WM_ENTERSIZEMOVE: case WM_ENTERMENULOOP:
        H.in_modal = 1;
        SetTimer(hwnd, 1, USER_TIMER_MINIMUM, NULL);
        return 0;
    case WM_EXITSIZEMOVE: case WM_EXITMENULOOP:
        H.in_modal = 0;
        KillTimer(hwnd, 1);
        return 0;
    case WM_SYSCOMMAND:
        // Alt alone or F10 would put the window in menu mode, where the
        // next keys go to a menu bar it does not have. Alt+Space still opens
        // the window menu.
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        break;
    case WM_TIMER:
        // Inside a modal loop: let the app draw a frame, then come back.
        if (wp == 1 && H.in_modal && H.pump_fiber && GetCurrentFiber() == H.pump_fiber) SwitchToFiber(H.main_fiber);
        return 0;
    case WM_OCCLUSION:
        retest_occlusion();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        // The swap chain keeps the last frame; nothing to paint here.
        ValidateRect(hwnd, NULL);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void release_plane(Plane *p) {
    RELEASE(p->srv);
    RELEASE(p->rtv);
    RELEASE(p->tex);
}

static void release_planes(void) {
    for (int i = 0; i < MAX_PLANES; i++) release_plane(&H.planes[i]);
    release_plane(&H.under);
}

static void release_frosts(void) {
    for (int i = 0; i < H.frost_cap; i++) {
        release_plane(&H.frosts[i].kept);
        release_plane(&H.frosts[i].half);
    }
    free(H.frosts);
    H.frosts = NULL;
    H.frost_cap = 0;
}

// Make `p` a texture that can be drawn into and read. 0, or -1.
static int make_plane(Plane *p, int w, int h) {
    D3D11_TEXTURE2D_DESC d = {0};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(H.dev, &d, NULL, &p->tex)) ||
        FAILED(ID3D11Device_CreateRenderTargetView(H.dev, (ID3D11Resource *)p->tex, NULL, &p->rtv)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(H.dev, (ID3D11Resource *)p->tex, NULL, &p->srv))) {
        release_plane(p);
        return -1;
    }
    return 0;
}

// A group layer the size of the target, made the first time it is used.
static Plane *plane(int i) {
    if (i < 0 || i >= MAX_PLANES) return NULL;
    Plane *p = &H.planes[i];
    return p->tex || make_plane(p, H.w, H.h) == 0 ? p : NULL;
}

// The points along a side of `n` pixels, as frost_side in glass.blood.
static int frost_side(int n) {
    return (n + 3) / 4;
}

// Room for the picture of pane `slot`, `w` x `h` pixels. 0, or -1.
static int make_frost(int slot, int w, int h) {
    if (slot < 0 || w <= 0 || h <= 0) return -1;
    if (slot >= H.frost_cap) {
        int cap = slot + 4;
        Frost *next = realloc(H.frosts, cap * sizeof *next);
        if (!next) return -1;
        memset(next + H.frost_cap, 0, (cap - H.frost_cap) * sizeof *next);
        H.frosts = next;
        H.frost_cap = cap;
    }
    if (!H.under.tex && make_plane(&H.under, H.w, H.h) != 0) return -1;
    Frost *f = &H.frosts[slot];
    int pw = frost_side(w), ph = frost_side(h);
    if (f->kept.tex && f->cap_w >= pw && f->cap_h >= ph) return 0;
    release_plane(&f->kept);
    release_plane(&f->half);
    // A pane that grows does not need new textures at every step.
    f->cap_w = (pw + 63) & ~63;
    f->cap_h = (ph + 63) & ~63;
    return make_plane(&f->kept, f->cap_w, f->cap_h) || make_plane(&f->half, f->cap_w, f->cap_h) ? -1 : 0;
}

// The length of the op at prog[i], or 0 when it is unknown or cut off.
static size_t op_len(const int32_t *prog, size_t prog_len, size_t i) {
    static const size_t lens[] = {0, 6, 2, 4, 5, 8 + TURN_FLOATS, 6, GLASS_INTS};
    int32_t op = prog[i];
    size_t n = op >= OP_DRAW && op <= OP_GLASS ? lens[op] : 0;
    return n <= prog_len - i ? n : 0;
}

// Every layer the program names exists, made now if new. 0, or -1 when one
// cannot be made: drawing without it would lose the group.
static int make_planes(const int32_t *prog, size_t prog_len) {
    size_t n;
    for (size_t i = 0; i < prog_len && (n = op_len(prog, prog_len, i)) > 0; i += n) {
        int32_t op = prog[i];
        if (op == OP_DRAW && prog[i + 3] >= 0 && !plane(prog[i + 3])) return -1;
        if (op == OP_BEGIN && !plane(prog[i + 1])) return -1;
        if (op == OP_GLASS && make_frost(prog[i + 2], prog[i + 5], prog[i + 6]) != 0) return -1;
        if ((op == OP_COMPOSITE || op == OP_TURN) &&
            (!plane(prog[i + 1]) || (prog[i + 2] >= 0 && !plane(prog[i + 2])))) return -1;
    }
    return 0;
}

static int make_target_view(void) {
    ID3D11Texture2D *back = NULL;
    if (H.chain) {
        if (FAILED(IDXGISwapChain1_GetBuffer(H.chain, 0, &IID_ID3D11Texture2D, (void **)&back))) return -20;
    } else {
        back = H.offscreen;
        ID3D11Texture2D_AddRef(back);
    }
    HRESULT hr = ID3D11Device_CreateRenderTargetView(H.dev, (ID3D11Resource *)back, NULL, &H.rtv);
    ID3D11Texture2D_Release(back);
    return FAILED(hr) ? -21 : 0;
}

// The frame constants: target size, the alpha draws and composites take,
// and how many layers have views.
static void update_frame_cb(float alpha) {
    struct { float w, h, alpha; uint32_t layers; float turn[TURN_FLOATS]; } f = {(float)H.w, (float)H.h, alpha, H.layers, {0}};
    memcpy(f.turn, H.turn, sizeof f.turn);
    ID3D11DeviceContext_UpdateSubresource(H.ctx, (ID3D11Resource *)H.frame_cb, 0, NULL, &f, 0, 0);
    H.alpha = alpha;
}

static int make_pipeline(void) {
    if (FAILED(ID3D11Device_CreateVertexShader(H.dev, g_vs_quad, sizeof g_vs_quad, NULL, &H.vs_quad))) return -30;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_quad, sizeof g_ps_quad, NULL, &H.ps_quad))) return -31;
    if (FAILED(ID3D11Device_CreateVertexShader(H.dev, g_vs_full, sizeof g_vs_full, NULL, &H.vs_full))) return -32;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_composite, sizeof g_ps_composite, NULL, &H.ps_composite))) return -33;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_turned, sizeof g_ps_turned, NULL, &H.ps_turned))) return -39;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_shrink, sizeof g_ps_shrink, NULL, &H.ps_shrink))) return -40;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_across, sizeof g_ps_across, NULL, &H.ps_across))) return -41;
    if (FAILED(ID3D11Device_CreatePixelShader(H.dev, g_ps_down, sizeof g_ps_down, NULL, &H.ps_down))) return -42;
    D3D11_INPUT_ELEMENT_DESC el[2] = {
        {"RECT", 0, DXGI_FORMAT_R32G32B32A32_SINT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"DATA", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    if (FAILED(ID3D11Device_CreateInputLayout(H.dev, el, 2, g_vs_quad, sizeof g_vs_quad, &H.layout))) return -34;
    D3D11_BUFFER_DESC b = {0};
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    b.ByteWidth = 16 + sizeof H.turn;
    if (FAILED(ID3D11Device_CreateBuffer(H.dev, &b, NULL, &H.frame_cb))) return -35;
    D3D11_BLEND_DESC bd = {0};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(ID3D11Device_CreateBlendState(H.dev, &bd, &H.blend))) return -37;
    D3D11_RASTERIZER_DESC rd = {0};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(ID3D11Device_CreateRasterizerState(H.dev, &rd, &H.raster))) return -38;
    return 0;
}

static void CALLBACK pump_proc(void *arg) {
    (void)arg;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        SwitchToFiber(H.main_fiber);
    }
}

static int open_window(const uint8_t *title, size_t title_len, int32_t w, int32_t h) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"OvelWindow";
    RegisterClassExW(&wc);
    WCHAR name[256];
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)title, (int)title_len, name, 255);
    name[n > 0 ? n : 0] = 0;
    DWORD style = WS_OVERLAPPEDWINDOW;
    H.dpi = (int)GetDpiForSystem();
    RECT r = {0, 0, MulDiv(w, H.dpi, 96), MulDiv(h, H.dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, H.dpi);
    H.hwnd = CreateWindowExW(0, wc.lpszClassName, name, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    if (!H.hwnd) return -1;
    int dpi = (int)GetDpiForWindow(H.hwnd);
    if (dpi != H.dpi) {
        H.dpi = dpi;
        RECT q = {0, 0, MulDiv(w, dpi, 96), MulDiv(h, dpi, 96)};
        AdjustWindowRectExForDpi(&q, style, FALSE, 0, dpi);
        SetWindowPos(H.hwnd, NULL, 0, 0, q.right - q.left, q.bottom - q.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT c;
    GetClientRect(H.hwnd, &c);
    H.w = c.right; H.h = c.bottom;
    H.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!H.timer) H.timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    if (IsThreadAFiber()) {
        H.main_fiber = GetCurrentFiber();
    } else {
        H.main_fiber = ConvertThreadToFiber(NULL);
        H.made_fiber = H.main_fiber != NULL;
    }
    // Without fibers, messages are pumped inline and a drag pauses frames.
    if (H.main_fiber) H.pump_fiber = CreateFiber(0, pump_proc, NULL);
    return 0;
}

// The device and everything made from it, at the target's size now.
static int make_gpu(void) {
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    D3D_DRIVER_TYPE type = H.warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    if (FAILED(D3D11CreateDevice(NULL, type, NULL, 0, &level, 1, D3D11_SDK_VERSION, &H.dev, NULL, &H.ctx))) return -2;
    if (FAILED(ID3D11DeviceContext_QueryInterface(H.ctx, &IID_ID3D11DeviceContext1, (void **)&H.ctx1))) return -3;
    IDXGIDevice *xdev = NULL;
    IDXGIAdapter *adapter = NULL;
    if (FAILED(ID3D11Device_QueryInterface(H.dev, &IID_IDXGIDevice, (void **)&xdev))) return -4;
    HRESULT got = IDXGIDevice_GetAdapter(xdev, &adapter);
    IDXGIDevice_Release(xdev);
    if (FAILED(got)) return -4;
    IDXGIAdapter_QueryInterface(adapter, &IID_IDXGIAdapter3, (void **)&H.adapter);
    HRESULT parent = IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&H.factory);
    IDXGIAdapter_Release(adapter);
    if (FAILED(parent)) return -5;
    if (H.hwnd) {
        DXGI_SWAP_CHAIN_DESC1 d = {0};
        d.Width = H.w; d.Height = H.h;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_NONE;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        d.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        if (FAILED(IDXGIFactory2_CreateSwapChainForHwnd(H.factory, (IUnknown *)H.dev, H.hwnd, &d, NULL, NULL, &H.chain))) return -6;
        IDXGIFactory2_MakeWindowAssociation(H.factory, H.hwnd, DXGI_MWA_NO_ALT_ENTER);
        IDXGIFactory2_RegisterOcclusionStatusWindow(H.factory, H.hwnd, WM_OCCLUSION, &H.occlusion_cookie);
        IDXGISwapChain2 *chain2 = NULL;
        if (SUCCEEDED(IDXGISwapChain1_QueryInterface(H.chain, &IID_IDXGISwapChain2, (void **)&chain2))) {
            IDXGISwapChain2_SetMaximumFrameLatency(chain2, 1);
            H.waitable = IDXGISwapChain2_GetFrameLatencyWaitableObject(chain2);
            IDXGISwapChain2_Release(chain2);
        }
    } else {
        D3D11_TEXTURE2D_DESC d = {0};
        d.Width = H.w; d.Height = H.h; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(H.dev, &d, NULL, &H.offscreen))) return -7;
    }
    int r = make_target_view();
    if (r) return r;
    r = make_pipeline();
    if (r) return r;
    update_frame_cb(1);
    H.full = 1;
    return 0;
}

static void release_images(void) {
    for (uint32_t i = 0; i < H.image_cap; i++) {
        RELEASE(H.images[i].srv);
        RELEASE(H.images[i].tex);
    }
    free(H.images);
    H.images = NULL;
    H.image_cap = 0;
}

// Everything make_gpu made. The window, the events and the fibers stay.
static void release_gpu(void) {
    if (H.ctx) {
        // Destroy what was unbound now, not later: a new swap chain for the
        // same window fails while the old one still exists.
        ID3D11DeviceContext_ClearState(H.ctx);
        ID3D11DeviceContext_Flush(H.ctx);
    }
    release_planes();
    release_frosts();
    release_images();
    RELEASE(H.atlas_srv);
    RELEASE(H.atlas);
    RELEASE(H.inst);
    RELEASE(H.views_srv);
    RELEASE(H.views);
    RELEASE(H.frame_cb);
    RELEASE(H.raster);
    RELEASE(H.blend);
    RELEASE(H.layout);
    RELEASE(H.ps_composite);
    RELEASE(H.ps_turned);
    RELEASE(H.ps_shrink);
    RELEASE(H.ps_across);
    RELEASE(H.ps_down);
    RELEASE(H.vs_full);
    RELEASE(H.ps_quad);
    RELEASE(H.vs_quad);
    RELEASE(H.rtv);
    RELEASE(H.offscreen);
    if (H.factory && H.occlusion_cookie) IDXGIFactory2_UnregisterOcclusionStatus(H.factory, H.occlusion_cookie);
    H.occlusion_cookie = 0;
    RELEASE(H.chain);
    RELEASE(H.factory);
    RELEASE(H.adapter);
    RELEASE(H.ctx1);
    RELEASE(H.ctx);
    RELEASE(H.dev);
    if (H.waitable) CloseHandle(H.waitable);
    H.waitable = NULL;
    H.inst_cap = H.views_cap = H.layers = 0;
    H.atlas_w = H.atlas_h = 0;
    H.occluded = 0;
}

// Open the window (or, with OPEN_OFFSCREEN, a target of that size with no
// window) at `w` x `h` logical pixels, times the screen's scale. It shows
// at its first frame, so it never flashes empty. 0, or a negative step;
// -100 while another host is open, since there is one per process.
int32_t ovel_win_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, int32_t flags) {
    if (H.dev || H.hwnd) return -100;
    memset(&H, 0, sizeof H);
    H.activate = (flags & OPEN_ACTIVATE) != 0;
    H.warp = (flags & OPEN_WARP) != 0;
    H.dpi = 96;
    int r = 0;
    if (!(flags & OPEN_OFFSCREEN)) {
        r = open_window(title, title_len, w, h);
    } else {
        H.w = w; H.h = h;
    }
    H.want_w = H.w; H.want_h = H.h;
    if (r == 0) r = make_gpu();
    if (r != 0) ovel_win_close();
    return r;
}

// After the device was lost: make it and everything on it again, for the
// same window. 0, or a negative step. The caller then sends everything
// again: instances, images, the atlas and the views.
int32_t ovel_win_recover(void) {
    if (!H.dev && !H.hwnd && !H.w) return -1;
    release_gpu();
    H.w = H.want_w > 0 ? H.want_w : H.w;
    H.h = H.want_h > 0 ? H.want_h : H.h;
    return make_gpu();
}

// The video card the device draws on: its name in UTF-8, cut to `len`, and
// whether it is no card but a software rasterizer (WARP, or the Basic Render
// Driver Windows falls back to). The name's length in bytes, or -1.
int32_t ovel_win_adapter(uint8_t *name, size_t len, int32_t *software) {
    DXGI_ADAPTER_DESC1 d;
    *software = 0;
    if (!H.adapter || FAILED(IDXGIAdapter3_GetDesc1(H.adapter, &d))) return -1;
    *software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || (d.VendorId == 0x1414 && d.DeviceId == 0x8c);
    int n = WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, (char *)name, (int)len, NULL, NULL);
    return n > 0 ? n - 1 : -1;
}

int32_t ovel_win_dpi(void) { return H.dpi; }

void ovel_win_size(int32_t *w, int32_t *h) {
    *w = H.want_w;
    *h = H.want_h;
}

// The first vertical blank after `now`, when one comes every `period` and
// `blank` is any of them: Windows names the last one or the coming one.
int64_t ovel_win_next_blank(int64_t now, int64_t blank, int64_t period) {
    int64_t into = (now - blank) % period;
    if (into < 0) into += period;
    return now + period - into;
}

// Wait for the next display tick: the moment after the next vertical blank.
static void arm_tick(void) {
    DWM_TIMING_INFO t = {sizeof t};
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    int64_t next = now.QuadPart + freq.QuadPart / 60;
    if (SUCCEEDED(DwmGetCompositionTimingInfo(NULL, &t)) && t.qpcRefreshPeriod > 0) {
        next = ovel_win_next_blank(now.QuadPart, (int64_t)t.qpcVBlank, (int64_t)t.qpcRefreshPeriod);
    }
    LARGE_INTEGER due;
    // A relative due time, in 100 ns units.
    due.QuadPart = -((next - now.QuadPart) * 10000000 / freq.QuadPart);
    if (due.QuadPart > -1) due.QuadPart = -1;
    SetWaitableTimer(H.timer, &due, 0, NULL, NULL, FALSE);
}

static int has_events(void) { return H.queued > 0 || H.close_asked; }

static void pump(void) {
    if (H.pump_fiber) {
        SwitchToFiber(H.pump_fiber);
        return;
    }
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// Copy queued events into `out` and return the i32s written. `mode` 0
// sleeps until an event comes; 1 returns at the next display tick if none
// comes first, with 0 events; 2 returns at once. While the window is
// hidden a tick comes twice a second, not at every vertical blank.
int32_t ovel_win_wait(int32_t mode, int32_t *out, size_t out_len) {
    pump();
    if (mode == 1 && H.in_modal) {
        // Inside a modal loop its timer gives the ticks.
    } else if (mode == 1 && !has_events() && (H.occluded || H.minimized)) {
        MsgWaitForMultipleObjectsEx(0, NULL, 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        pump();
        retest_occlusion();
    } else if (mode == 1 && !has_events() && !H.timer) {
        MsgWaitForMultipleObjectsEx(0, NULL, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        pump();
    } else if (mode == 1 && !has_events()) {
        arm_tick();
        for (;;) {
            DWORD r = MsgWaitForMultipleObjectsEx(1, &H.timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            pump();
            if (r == WAIT_OBJECT_0 || has_events()) break;
        }
        CancelWaitableTimer(H.timer);
    } else if (mode == 0) {
        while (!has_events()) {
            // Hidden: DXGI's message may come before the window shows, so
            // look again twice a second until it does.
            if (H.occluded) {
                MsgWaitForMultipleObjectsEx(0, NULL, 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            } else {
                WaitMessage();
            }
            pump();
            retest_occlusion();
        }
    }
    int n = H.queued;
    int room = (int)(out_len / EVENT_INTS);
    if (n > room) n = room;
    memcpy(out, H.queue, (size_t)n * EVENT_INTS * sizeof(int32_t));
    memmove(H.queue, H.queue + n * EVENT_INTS, (size_t)(H.queued - n) * EVENT_INTS * sizeof(int32_t));
    H.queued -= n;
    int written = n * EVENT_INTS;
    if (H.close_asked && H.queued == 0 && (size_t)written + EVENT_INTS <= out_len) {
        int32_t *e = out + written;
        e[0] = EV_CLOSE; e[1] = e[2] = e[3] = e[4] = 0;
        written += EVENT_INTS;
        H.close_asked = 0;
    }
    return written;
}

// Room on the GPU for `n` instances. 1 when the buffer was made anew: the
// caller then copies every instance again. -1 when it cannot be made, or
// there is no device: the caller recovers.
int32_t ovel_win_reserve(uint32_t n) {
    if (!H.dev) return -1;
    if (n <= H.inst_cap && H.inst) return 0;
    uint32_t cap = H.inst_cap ? H.inst_cap : 1024;
    while (cap < n) cap *= 2;
    D3D11_BUFFER_DESC b = {0};
    b.Usage = D3D11_USAGE_DEFAULT;
    b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    b.ByteWidth = cap * INSTANCE_BYTES;
    ID3D11Buffer *next = NULL;
    if (FAILED(ID3D11Device_CreateBuffer(H.dev, &b, NULL, &next))) return -1;
    if (H.inst) ID3D11Buffer_Release(H.inst);
    H.inst = next;
    H.inst_cap = cap;
    return 1;
}

// Copy packed instances (eight u32 each) to the GPU, starting at instance `at`.
void ovel_win_upload(uint32_t at, const uint32_t *data, size_t len) {
    if (!H.dev || !H.inst || len == 0) return;
    uint32_t count = (uint32_t)(len / 8);
    if (at + count > H.inst_cap) count = at < H.inst_cap ? H.inst_cap - at : 0;
    if (count == 0) return;
    D3D11_BOX box = {at * INSTANCE_BYTES, 0, 0, (at + count) * INSTANCE_BYTES, 1, 1};
    ID3D11DeviceContext_UpdateSubresource(H.ctx, (ID3D11Resource *)H.inst, 0, &box, data, 0, 0);
}

// Layer views: eight ints each (dx, dy, 0, 0, x0, y0, x1, y1), in pixels,
// as many layers as the tree has. A layer past them draws unscrolled and
// unclipped. -1 when the buffer cannot grow, or there is no device.
int32_t ovel_win_views(const int32_t *v, size_t len) {
    if (!H.dev) return -1;
    uint32_t layers = (uint32_t)(len / 8);
    if (layers > H.views_cap || !H.views) {
        uint32_t cap = H.views_cap ? H.views_cap : 64;
        while (cap < layers) cap *= 2;
        D3D11_BUFFER_DESC b = {0};
        b.Usage = D3D11_USAGE_DEFAULT;
        b.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        b.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        b.StructureByteStride = 16;
        b.ByteWidth = cap * 32;
        ID3D11Buffer *next = NULL;
        ID3D11ShaderResourceView *srv = NULL;
        if (FAILED(ID3D11Device_CreateBuffer(H.dev, &b, NULL, &next))) return -1;
        D3D11_SHADER_RESOURCE_VIEW_DESC d = {0};
        d.Format = DXGI_FORMAT_UNKNOWN;
        d.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        d.Buffer.NumElements = cap * 2;
        if (FAILED(ID3D11Device_CreateShaderResourceView(H.dev, (ID3D11Resource *)next, &d, &srv))) {
            ID3D11Buffer_Release(next);
            return -1;
        }
        if (H.views_srv) ID3D11ShaderResourceView_Release(H.views_srv);
        if (H.views) ID3D11Buffer_Release(H.views);
        H.views = next;
        H.views_srv = srv;
        H.views_cap = cap;
    }
    if (layers > 0) {
        D3D11_BOX box = {0, 0, 0, layers * 32, 1, 1};
        ID3D11DeviceContext_UpdateSubresource(H.ctx, (ID3D11Resource *)H.views, 0, &box, v, 0, 0);
    }
    H.layers = layers;
    update_frame_cb(1);
    return 0;
}

// The glyph atlas is `w` x `h`; copy its rect (x, y, rw, rh) from `px`,
// the whole atlas, one byte a texel. A new size makes a new texture.
int32_t ovel_win_atlas(const uint8_t *px, size_t len, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t rw, uint32_t rh) {
    if (!H.dev) return -1;
    if (w == 0 || h == 0 || len < (size_t)w * h) return 0;
    if (w != H.atlas_w || h != H.atlas_h || !H.atlas) {
        if (H.atlas_srv) ID3D11ShaderResourceView_Release(H.atlas_srv);
        if (H.atlas) ID3D11Texture2D_Release(H.atlas);
        H.atlas = NULL; H.atlas_srv = NULL;
        D3D11_TEXTURE2D_DESC d = {0};
        d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init = {px, w, 0};
        if (FAILED(ID3D11Device_CreateTexture2D(H.dev, &d, &init, &H.atlas)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(H.dev, (ID3D11Resource *)H.atlas, NULL, &H.atlas_srv))) {
            RELEASE(H.atlas_srv);
            RELEASE(H.atlas);
            return -1;
        }
        H.atlas_w = w; H.atlas_h = h;
        return 0;
    }
    if (rw == 0 || rh == 0 || x + rw > w || y + rh > h) return 0;
    D3D11_BOX box = {x, y, 0, x + rw, y + rh, 1};
    ID3D11DeviceContext_UpdateSubresource(H.ctx, (ID3D11Resource *)H.atlas, 0, &box, px + (size_t)y * w + x, w, 0);
    return 0;
}

// Make the texture of image `slot` from `w` x `h` pixels, 0xRRGGBBAA each,
// in place of the one the slot has; with no pixels, only drop that one. 0,
// or -1 when it cannot be made.
int32_t ovel_win_image(uint32_t slot, const uint32_t *px, size_t len, uint32_t w, uint32_t h) {
    if (!H.dev) return -1;
    if (slot >= H.image_cap) {
        if (len == 0) return 0;
        uint32_t cap = slot + 1 > H.image_cap * 2 ? slot + 1 : H.image_cap * 2;
        Image *next = realloc(H.images, cap * sizeof *next);
        if (!next) return -1;
        memset(next + H.image_cap, 0, (cap - H.image_cap) * sizeof *next);
        H.images = next;
        H.image_cap = cap;
    }
    Image *m = &H.images[slot];
    RELEASE(m->srv);
    RELEASE(m->tex);
    if (len == 0) return 0;
    if (w == 0 || h == 0 || len < (size_t)w * h) return -1;
    D3D11_TEXTURE2D_DESC d = {0};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = {px, w * 4, 0};
    if (FAILED(ID3D11Device_CreateTexture2D(H.dev, &d, &init, &m->tex)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(H.dev, (ID3D11Resource *)m->tex, NULL, &m->srv))) {
        RELEASE(m->tex);
        return -1;
    }
    return 0;
}

// Resize the swap chain to the client size, if it changed. 0, or -1 when
// that failed: the caller then makes the device again at the new size.
static int resize_if_asked(void) {
    if (H.want_w == H.w && H.want_h == H.h) return 0;
    if (!H.chain || H.want_w <= 0 || H.want_h <= 0) return 0;
    ID3D11DeviceContext_OMSetRenderTargets(H.ctx, 0, NULL, NULL);
    RELEASE(H.rtv);
    release_planes();
    ID3D11DeviceContext_Flush(H.ctx);
    if (FAILED(IDXGISwapChain1_ResizeBuffers(H.chain, 0, H.want_w, H.want_h, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT))) return -1;
    H.w = H.want_w; H.h = H.want_h;
    if (make_target_view() != 0) return -1;
    update_frame_cb(1);
    H.full = 1;
    return 0;
}

static void quad_state(void) {
    UINT stride = INSTANCE_BYTES, offset = 0;
    ID3D11DeviceContext_IASetPrimitiveTopology(H.ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(H.ctx, H.layout);
    ID3D11DeviceContext_IASetVertexBuffers(H.ctx, 0, 1, &H.inst, &stride, &offset);
    ID3D11DeviceContext_VSSetShader(H.ctx, H.vs_quad, NULL, 0);
    ID3D11DeviceContext_PSSetShader(H.ctx, H.ps_quad, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(H.ctx, 0, 1, &H.frame_cb);
    ID3D11DeviceContext_PSSetConstantBuffers(H.ctx, 0, 1, &H.frame_cb);
    ID3D11DeviceContext_VSSetShaderResources(H.ctx, 2, 1, &H.views_srv);
    ID3D11ShaderResourceView *srvs[2] = {H.atlas_srv, NULL};
    ID3D11DeviceContext_PSSetShaderResources(H.ctx, 0, 2, srvs);
}

static int is_empty(D3D11_RECT r) {
    return r.left >= r.right || r.top >= r.bottom;
}

static D3D11_RECT cut(D3D11_RECT a, D3D11_RECT b) {
    D3D11_RECT r = {a.left > b.left ? a.left : b.left, a.top > b.top ? a.top : b.top,
                    a.right < b.right ? a.right : b.right, a.bottom < b.bottom ? a.bottom : b.bottom};
    if (is_empty(r)) r = (D3D11_RECT){0, 0, 0, 0};
    return r;
}

static ID3D11RenderTargetView *target_of(int32_t t) {
    if (t < 0) return H.rtv;
    Plane *p = plane(t);
    return p ? p->rtv : NULL;
}

// One pass of a blur: `from` through `ps` onto `w` x `h` points of `to`.
static void blur_pass(Plane *from, Plane *to, ID3D11PixelShader *ps, int w, int h) {
    ID3D11ShaderResourceView *nul = NULL;
    ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &nul);
    ID3D11DeviceContext_OMSetRenderTargets(H.ctx, 1, &to->rtv, NULL);
    ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &from->srv);
    ID3D11DeviceContext_PSSetShader(H.ctx, ps, NULL, 0);
    D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    D3D11_RECT all = {0, 0, w, h};
    ID3D11DeviceContext_RSSetViewports(H.ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &all);
    ID3D11DeviceContext_Draw(H.ctx, 3, 0);
}

// Blur the frame behind a pane into its picture. `g` is its OP_GLASS and
// `seen` the part of it on the target. The caller sets the state again.
static void blur_behind(const int32_t *g, D3D11_RECT seen) {
    Frost *f = &H.frosts[g[2]];
    int w = frost_side(g[5]), h = frost_side(g[6]);
    ID3D11Resource *frame = NULL;
    ID3D11RenderTargetView_GetResource(H.rtv, &frame);
    D3D11_BOX box = {seen.left, seen.top, 0, seen.right, seen.bottom, 1};
    ID3D11DeviceContext_CopySubresourceRegion(H.ctx, (ID3D11Resource *)H.under.tex, 0, seen.left, seen.top, 0, frame, 0, &box);
    ID3D11Resource_Release(frame);
    memset(H.turn, 0, sizeof H.turn);
    float *source = H.turn + 12, *middle = H.turn + 20;
    source[0] = (float)seen.left; source[1] = (float)seen.top;
    source[2] = (float)seen.right; source[3] = (float)seen.bottom;
    middle[0] = (float)g[3]; middle[1] = (float)g[4]; middle[2] = (float)g[11];
    update_frame_cb(1);
    ID3D11DeviceContext_VSSetShader(H.ctx, H.vs_full, NULL, 0);
    blur_pass(&H.under, &f->kept, H.ps_shrink, w, h);
    source[0] = source[1] = 0;
    source[2] = (float)w; source[3] = (float)h;
    update_frame_cb(1);
    blur_pass(&f->kept, &f->half, H.ps_across, w, h);
    blur_pass(&f->half, &f->kept, H.ps_down, w, h);
}

// Draw the frame: per damage rect (x0, y0, x1, y1 each; none, or `full`,
// means the whole target), clear it to `clear` and run `prog`, scissored
// to the rect. Then present, naming the rects. 0 when drawn, 1 when the
// window is hidden and nothing was drawn, 2 when no rect touches the
// target, or -1 when the device is lost or broken: the caller recovers.
int32_t ovel_win_draw(const int32_t *prog, size_t prog_len, const int32_t *rects, size_t rects_len, uint32_t clear, int32_t full) {
    if (!H.dev) return -1;
    if (resize_if_asked() != 0 || !H.rtv) return -1;
    if (H.minimized || H.w <= 0 || H.h <= 0) return 1;
    if (H.occluded) {
        DXGI_PRESENT_PARAMETERS test = {0};
        if (IDXGISwapChain1_Present1(H.chain, 0, DXGI_PRESENT_TEST, &test) == DXGI_STATUS_OCCLUDED) return 1;
        H.occluded = 0;
        H.full = 1;
    }
    full = full || H.full || rects_len < 4;
    RECT whole = {0, 0, H.w, H.h};
    RECT list[16];
    UINT n = 0;
    if (full) {
        list[n++] = whole;
    } else {
        for (size_t i = 0; i + 3 < rects_len && n < 16; i += 4) {
            RECT r = {rects[i], rects[i + 1], rects[i + 2], rects[i + 3]};
            if (r.left < 0) r.left = 0;
            if (r.top < 0) r.top = 0;
            if (r.right > H.w) r.right = H.w;
            if (r.bottom > H.h) r.bottom = H.h;
            if (r.left < r.right && r.top < r.bottom) list[n++] = r;
        }
        if (n == 0) return 2;
    }
    if (make_planes(prog, prog_len) != 0) return -1;
    // Wait only for a frame that will present: each wait takes one slot
    // that only a present gives back.
    if (H.waitable) WaitForSingleObjectEx(H.waitable, 1000, TRUE);
    float bg[4] = {((clear >> 24) & 255) / 255.0f, ((clear >> 16) & 255) / 255.0f, ((clear >> 8) & 255) / 255.0f, 1.0f};
    float none[4] = {0, 0, 0, 0};
    D3D11_VIEWPORT vp = {0, 0, (float)H.w, (float)H.h, 0, 1};
    ID3D11DeviceContext_RSSetViewports(H.ctx, 1, &vp);
    ID3D11DeviceContext_RSSetState(H.ctx, H.raster);
    ID3D11DeviceContext_OMSetBlendState(H.ctx, H.blend, NULL, 0xffffffff);
    for (UINT k = 0; k < n; k++) {
        D3D11_RECT r = list[k];
        ID3D11DeviceContext1_ClearView(H.ctx1, (ID3D11View *)H.rtv, bg, &r, 1);
        ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &r);
        quad_state();
        int32_t bound = -2;
        D3D11_RECT scope = r;  // what is drawn into now
        size_t len;
        for (size_t i = 0; i < prog_len && (len = op_len(prog, prog_len, i)) > 0; i += len) {
            int32_t op = prog[i];
            if (op == OP_DRAW) {
                int32_t first = prog[i + 1], count = prog[i + 2], t = prog[i + 3];
                int m = prog[i + 5];
                float alpha = prog[i + 4] / 255.0f;
                if (t != bound) {
                    ID3D11RenderTargetView *v = target_of(t);
                    ID3D11DeviceContext_OMSetRenderTargets(H.ctx, 1, &v, NULL);
                    bound = t;
                }
                if (alpha != H.alpha) update_frame_cb(alpha);
                if (m >= 0) {
                    ID3D11ShaderResourceView *srv = (uint32_t)m < H.image_cap ? H.images[m].srv : NULL;
                    ID3D11DeviceContext_PSSetShaderResources(H.ctx, 3, 1, &srv);
                }
                if (count > 0) ID3D11DeviceContext_DrawInstanced(H.ctx, 4, (UINT)count, 0, (UINT)first);
            } else if (op == OP_BEGIN) {
                Plane *p = plane(prog[i + 1]);
                if (p && !is_empty(scope)) ID3D11DeviceContext1_ClearView(H.ctx1, (ID3D11View *)p->rtv, none, &scope, 1);
            } else if (op == OP_SCOPE) {
                // A posed node fills its whole flat rect, whatever is damaged.
                D3D11_RECT all = {0, 0, H.w, H.h}, to = {prog[i + 1], prog[i + 2], prog[i + 3], prog[i + 4]};
                scope = is_empty(to) ? r : cut(to, all);
                ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &scope);
            } else if (op == OP_NEAR) {
                D3D11_RECT to = {prog[i + 1], prog[i + 2], prog[i + 3], prog[i + 4]};
                if (is_empty(cut(to, r)) && prog[i + 5] > 0) len += (size_t)prog[i + 5];
            } else if (op == OP_GLASS) {
                const int32_t *g = prog + i;
                D3D11_RECT all = {0, 0, H.w, H.h}, seen = {g[7], g[8], g[9], g[10]};
                seen = cut(seen, all);
                if (is_empty(cut(seen, r))) continue;
                // One that is stale is damaged whole, so all behind it is drawn by now.
                if (g[12] || full) {
                    blur_behind(g, seen);
                    ID3D11DeviceContext_RSSetViewports(H.ctx, 1, &vp);
                    ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &scope);
                    quad_state();
                }
                ID3D11DeviceContext_OMSetRenderTargets(H.ctx, 1, &H.rtv, NULL);
                bound = -1;
                if (H.alpha != 1) update_frame_cb(1);
                ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &H.frosts[g[2]].kept.srv);
                ID3D11DeviceContext_DrawInstanced(H.ctx, 4, 1, 0, (UINT)g[1]);
                ID3D11ShaderResourceView *nul = NULL;
                ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &nul);
            } else {
                Plane *from = plane(prog[i + 1]);
                ID3D11RenderTargetView *into = target_of(prog[i + 2]);
                if (!from || !into) continue;
                ID3D11DeviceContext_OMSetRenderTargets(H.ctx, 1, &into, NULL);
                if (op == OP_TURN) {
                    D3D11_RECT to = {prog[i + 4], prog[i + 5], prog[i + 6], prog[i + 7]};
                    to = cut(to, scope);
                    ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &to);
                    memcpy(H.turn, prog + i + 8, sizeof H.turn);
                }
                update_frame_cb(prog[i + 3] / 255.0f);
                ID3D11DeviceContext_VSSetShader(H.ctx, H.vs_full, NULL, 0);
                ID3D11DeviceContext_PSSetShader(H.ctx, op == OP_TURN ? H.ps_turned : H.ps_composite, NULL, 0);
                ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &from->srv);
                ID3D11DeviceContext_Draw(H.ctx, 3, 0);
                ID3D11ShaderResourceView *nul = NULL;
                ID3D11DeviceContext_PSSetShaderResources(H.ctx, 1, 1, &nul);
                update_frame_cb(1);
                quad_state();
                if (op == OP_TURN) ID3D11DeviceContext_RSSetScissorRects(H.ctx, 1, &scope);
                bound = prog[i + 2];
            }
        }
    }
    H.full = 0;
    if (!H.chain) {
        ID3D11DeviceContext_Flush(H.ctx);
        return FAILED(ID3D11Device_GetDeviceRemovedReason(H.dev)) ? -1 : 0;
    }
    DXGI_PRESENT_PARAMETERS pp = {0};
    if (!full) {
        pp.DirtyRectsCount = n;
        pp.pDirtyRects = list;
    }
    HRESULT hr = IDXGISwapChain1_Present1(H.chain, 1, 0, &pp);
    if (!H.shown) {
        ShowWindow(H.hwnd, H.activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        H.shown = 1;
    }
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) return -1;
    if (hr == DXGI_STATUS_OCCLUDED) {
        // Hidden: stop drawing until DXGI says the window shows again, and
        // then redraw it all, since this frame may not have reached it.
        H.occluded = 1;
        H.full = 1;
    }
    return 0;
}

// Read the offscreen target back as 0xRRGGBBAA pixels, row by row: what a
// test compares with the CPU rasterizer. 0, or a negative failure.
int32_t ovel_win_read(uint32_t *out, size_t len) {
    if (!H.offscreen || len < (size_t)H.w * H.h) return -1;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(H.offscreen, &d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *staging = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(H.dev, &d, NULL, &staging))) return -2;
    ID3D11DeviceContext_CopyResource(H.ctx, (ID3D11Resource *)staging, (ID3D11Resource *)H.offscreen);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(H.ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m))) {
        ID3D11Texture2D_Release(staging);
        return -3;
    }
    for (int y = 0; y < H.h; y++) {
        const uint8_t *row = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
        for (int x = 0; x < H.w; x++) {
            const uint8_t *p = row + x * 4;  // B, G, R, A
            out[(size_t)y * H.w + x] = ((uint32_t)p[2] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[0] << 8) | 255u;
        }
    }
    ID3D11DeviceContext_Unmap(H.ctx, (ID3D11Resource *)staging, 0);
    ID3D11Texture2D_Release(staging);
    return 0;
}

// What the process holds: private bytes, working set, the GPU's local and
// non-local memory it uses, and the CPU cycles of this thread and of the
// whole process.
void ovel_win_stats(uint64_t *out, size_t len) {
    uint64_t v[6] = {0};
    PROCESS_MEMORY_COUNTERS_EX pm = {sizeof pm};
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof pm)) {
        v[0] = pm.PrivateUsage;
        v[1] = pm.WorkingSetSize;
    }
    if (H.adapter) {
        DXGI_QUERY_VIDEO_MEMORY_INFO mi;
        if (SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(H.adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi))) v[2] = mi.CurrentUsage;
        if (SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(H.adapter, 0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &mi))) v[3] = mi.CurrentUsage;
    }
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    v[4] = cycles;
    QueryProcessCycleTime(GetCurrentProcess(), &cycles);
    v[5] = cycles;
    for (size_t i = 0; i < len && i < 6; i++) out[i] = v[i];
}

// This thread's CPU cycles so far: cheap enough to call around every frame.
uint64_t ovel_win_cycles(void) {
    ULONG64 c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}

void ovel_win_close(void) {
    release_gpu();
    if (H.timer) CloseHandle(H.timer);
    if (H.hwnd) DestroyWindow(H.hwnd);
    // A fiber stopped inside a modal loop cannot be deleted; it is left.
    if (H.pump_fiber && !H.in_modal) DeleteFiber(H.pump_fiber);
    if (H.made_fiber) ConvertFiberToThread();
    memset(&H, 0, sizeof H);
}

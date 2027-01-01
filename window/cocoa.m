// Ovel's window on macOS: one AppKit window, its events and its pixels.
//
// AppKit belongs to the main thread, which is the app's thread too, and it
// does not come back while the user drags an edge or holds a menu open: it
// runs a loop of its own inside one event. So the code that takes AppKit's
// events, the pump, has a stack of its own. `wait` switches to it, and it
// switches back once there is something to tell, also from inside such a loop.
// The app then draws and calls `wait` again, which goes on where AppKit was.
// All of it is one thread. Only `wake` may come from another.

#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE

#import <AppKit/AppKit.h>
#import <IOSurface/IOSurface.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <math.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <ucontext.h>

#include "events.h"

// As large as the main thread's own; memory is taken only where it is touched.
#define STACK_BYTES ((size_t)8 << 20)
#define STACK_GUARD ((size_t)64 << 10)
#define STACK_TOP ((size_t)64 << 10)
#define SURFACES 3

typedef struct { int x0, y0, x1, y1; } Rect4;

// The system's screen program reads a surface while it shows it, so each frame goes into another one.
typedef struct {
    IOSurfaceRef ref;
    Rect4 stale;               // what changed since this surface was last drawn into
} Surface;

typedef struct {
    int flags;
    int w, h, scale, dark;     // the content in pixels, `scale` in 1/1000
    int min_w, min_h;          // at 100%, 0 for none
    int shown;
    Surface s[SURFACES];
    int front, sw, sh;         // the surface on the screen, -1 for none, and the size of them all
    // Input.
    uint8_t down[32];          // a bit for each key held down
    int buttons, last_x, last_y;
    int left_is_right;         // the left button went down with Control, which means the right one
    int typing;                // inside `keyDown`, which sorts out the text itself
    int no_text;               // no text field has the focus, so the input method is off
    int composing;             // there was unfinished text when the key being handled went down
    int caret_x, caret_y, caret_h;  // the app's caret, or where the last click was
    int caret_set;             // it is the app's
    uint8_t *paste;            // the clipboard's text between its two calls
    int paste_len;
    // What `wait` asks of the pump.
    int mode;
    int64_t until, tick;
    int in_pump;               // the pump's stack is running
    int sending;               // the pump is inside an event, and AppKit may be running a loop there
    int quitting;
    int leaving;               // the system is ending the session, and AppKit waits for the app's answer
    int lost;                  // a frame did not reach the window
    uint8_t *stack;
} Host;

@interface OvelWindowView : NSView <NSTextInputClient, NSWindowDelegate, NSApplicationDelegate>
@end

static Host H;
static ucontext_t app_side, pump_side;
static NSWindow *window;
static OvelWindowView *view;
static NSCursor *cursor;
static NSMutableString *marked;    // text the input method has not finished
static NSRange picked;             // what it selects there
static NSMutableString *typed;     // text of the key being handled
static CFRunLoopTimerRef timer;
// Guards these two, so `wake` is safe at any time.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int open_now, woken;
static NSSavePanel *panel;         // the dialog that asks for a file, while it is open; an open panel is one too

static int64_t now_ns(void) { return (int64_t)clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

// ---------------------------------------------------------------- pump

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

// Run the pump until it has something for the app.
static void run_pump(void) {
    H.in_pump = 1;
    swapcontext(&app_side, &pump_side);
}

// Back to the app, from the pump's stack.
static void hand_back(void) {
    H.in_pump = 0;
    swapcontext(&pump_side, &app_side);
}

static void pump(void);

static int make_pump(void) {
    H.stack = mmap(NULL, STACK_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (H.stack == MAP_FAILED) {
        H.stack = NULL;
        return 0;
    }
    mprotect(H.stack, STACK_GUARD, PROT_NONE);
    getcontext(&pump_side);
    // `makecontext` clears what it is given, so it gets only the top, where the
    // stack starts. The rest below is there for it to grow into.
    pump_side.uc_stack.ss_sp = H.stack + STACK_BYTES - STACK_TOP;
    pump_side.uc_stack.ss_size = STACK_TOP;
    pump_side.uc_link = NULL;
    makecontext(&pump_side, pump, 0);
    return 1;
}

#pragma clang diagnostic pop

// How long `wait` may still sleep: 0 once it must return, negative for no limit.
static int64_t time_left(void) {
    pthread_mutex_lock(&lock);
    if (woken) queue_push(EV_WAKE, 0, 0, 0, 0, 0);
    woken = 0;
    pthread_mutex_unlock(&lock);
    if (Q.n || H.quitting || H.mode == WAIT_POLL) return 0;
    if (H.mode == WAIT_EVENT) return -1;
    int64_t left = H.until - now_ns();
    return left > 0 ? left : 0;
}

static void deliver(NSEvent *e) {
    H.sending = 1;
    // AppKit keeps the release of a key to itself while Command is down.
    if (e.type == NSEventTypeKeyUp && e.modifierFlags & NSEventModifierFlagCommand) [window sendEvent:e];
    else [NSApp sendEvent:e];
    [NSApp updateWindows];
    H.sending = 0;
}

static void pump(void) {
    for (;;) {
        @autoreleasepool {
            // A flood of events must not keep the app from drawing.
            for (int n = 0; n < 500; n++) {
                int64_t left = time_left();
                NSDate *until = left < 0 ? NSDate.distantFuture : left == 0 ? NSDate.distantPast : [NSDate dateWithTimeIntervalSinceNow:(double)left / 1e9];
                NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES];
                if (e) deliver(e);
                else if (left == 0) break;
            }
        }
        hand_back();
    }
}

// Runs only in AppKit's own loops, so an idle window has no timer at all.
static void loop_tick(CFRunLoopTimerRef t, void *info) {
    (void)t;
    (void)info;
    if (H.in_pump && !H.quitting && time_left() == 0) hand_back();
}

// Give the app its events. WAIT_EVENT sleeps until there is one; WAIT_TICK
// returns at the next display tick if none comes first, twice a second while
// nothing of the window can be seen; WAIT_POLL returns at once.
int32_t ovel_window_wait(int32_t mode, int32_t *out, size_t out_len, uint8_t *text, size_t text_len) {
    if (!window) return 0;
    int64_t now = now_ns();
    H.mode = mode;
    if (mode == WAIT_TICK) {
        // The app's side has no pool of its own, and this runs at every tick.
        @autoreleasepool {
            NSInteger hz = window.screen.maximumFramesPerSecond;
            int64_t step = 1000000000LL / (hz > 0 ? hz : 60);
            if (H.shown && !(H.flags & OPEN_HIDDEN) && !(window.occlusionState & NSWindowOcclusionStateVisible)) H.until = now + 500000000;
            else if (H.tick > now) H.until = H.tick;
            else H.until = H.tick = now + step - (now - H.tick) % step;
        }
    } else if (H.lost && mode == WAIT_EVENT) {
        // Try the lost frame again soon, but do not spin on it.
        H.mode = WAIT_TICK;
        H.until = now + 100000000;
    }
    run_pump();
    if (H.lost) queue_push(EV_EXPOSE, 0, 0, 0, 0, 0);
    H.lost = 0;
    return queue_take(out, out_len, text, text_len);
}

// End AppKit's sleep, so that the pump looks at the queue again.
static void nudge(void) {
    @autoreleasepool {
        NSEvent *e = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:0 context:nil subtype:0 data1:0 data2:0];
        [NSApp postEvent:e atStart:NO];
    }
}

// Wake the app out of `wait`. Any thread may call it, at any time.
void ovel_window_wake(void) {
    pthread_mutex_lock(&lock);
    if (open_now && !woken) {
        woken = 1;
        nudge();
    }
    pthread_mutex_unlock(&lock);
}

static void push_paths(NSArray<NSURL *> *urls, void (*queue)(const uint8_t *, int)) {
    for (NSURL *u in urls) {
        const char *path = u.fileURL ? u.fileSystemRepresentation : NULL;
        size_t n = path ? strlen(path) : 0;
        if (n <= PATH_BYTES) queue((const uint8_t *)path, (int)n);
    }
    nudge();
}

static void push_files(NSArray<NSURL *> *urls) {
    push_paths(urls, queue_file);
}

// ---------------------------------------------------------------- window's state

static int is_dark(void) {
    NSAppearanceName name = [view.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
    return [name isEqualToString:NSAppearanceNameDarkAqua];
}

static void theme_changed(void) {
    // The program chose this one, so it says nothing about the system's.
    if (window.appearance) return;
    int dark = is_dark();
    if (dark == H.dark) return;
    H.dark = dark;
    queue_push(EV_THEME, dark, 0, 0, 0, 0);
}

static int to_px(CGFloat points) {
    int px = (int)lround(points * H.scale / 1000);
    return px > 0 ? px : 1;
}

static void size_changed(void) {
    NSSize s = view.bounds.size;
    int w = to_px(s.width), h = to_px(s.height);
    if (w == H.w && h == H.h) return;
    H.w = w;
    H.h = h;
    queue_push(EV_RESIZE, w, h, 0, 0, 0);
}

// The window keeps its size in points. The scale goes first: the size that
// follows is in the new scale's pixels.
static void change_scale(int scale) {
    if (scale == H.scale || scale <= 0) return;
    H.scale = scale;
    queue_push(EV_SCALE, scale, 0, 0, 0, 0);
    size_changed();
}

// ---------------------------------------------------------------- keyboard

static int32_t mods_of(NSEventModifierFlags f) {
    return (f & NSEventModifierFlagShift ? MOD_SHIFT_BIT : 0) | (f & NSEventModifierFlagControl ? MOD_CTRL_BIT : 0) | (f & NSEventModifierFlagOption ? MOD_ALT_BIT : 0) | (f & NSEventModifierFlagCommand ? MOD_META_BIT : 0);
}

static int32_t key_with(NSEvent *e, NSEventModifierFlags mods) {
    NSString *s = [e charactersByApplyingModifiers:mods];
    return s.length ? [s characterAtIndex:0] : 0;
}

// The key code of a key, or 0 for one Ovel has no code for. AppKit's numbers
// name places on the keyboard.
static int32_t key_of(NSEvent *e) {
    static const uint8_t f_keys[12] = {122, 120, 99, 118, 96, 97, 98, 100, 101, 109, 103, 111};
    unsigned code = e.keyCode;
    for (int i = 0; i < 12; i++) if (f_keys[i] == code) return KEY_F1 + i;
    switch (code) {
    case 36: case 76: return 13;
    case 48: return 9;
    case 51: return 8;
    case 53: return 27;
    case 114: return KEY_INSERT;
    case 115: return KEY_HOME;
    case 116: return KEY_PAGE_UP;
    case 117: return KEY_DELETE;
    case 119: return KEY_END;
    case 121: return KEY_PAGE_DOWN;
    case 123: return KEY_LEFT;
    case 124: return KEY_RIGHT;
    case 125: return KEY_DOWN;
    case 126: return KEY_UP;
    }
    int32_t k = key_with(e, 0);
    // A layout without Latin letters, such as Russian, has them under Command.
    if (k < 32 || k > 126) {
        int32_t latin = key_with(e, NSEventModifierFlagCommand);
        if (latin > 32 && latin <= 126) k = latin;
    }
    // Else take the key from its place.
    if (k < 32 || k > 126) {
        static const char places[] = "asdfhgzxcv`bqweryt123465=97-80]ou[ip\0lj'k;\\,/nm.\0 `";
        if (code < sizeof places - 1 && places[code]) k = places[code];
    }
    if (k >= 'A' && k <= 'Z') k += 32;
    return k >= 32 && k <= 0xFF && k != 127 ? k : 0;
}

// Queue typed text, or text an input method finished. Control codes, and the
// codes AppKit gives the arrows and the F keys, are keys, not text.
static void push_text(NSString *s, int commit) {
    if (commit) {
        NSData *d = [s dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
        if (d.length < 0x20000000) queue_commit(d.bytes, (int)d.length);
        return;
    }
    NSData *d = [s dataUsingEncoding:NSUTF32LittleEndianStringEncoding allowLossyConversion:YES];
    for (NSUInteger i = 0; i + 4 <= d.length; i += 4) {
        int32_t c;
        [d getBytes:&c range:NSMakeRange(i, 4)];
        if (c >= 32 && (c < 127 || c >= 160) && !(c >= 0xF700 && c <= 0xF8FF)) queue_push(EV_CHAR, c, 0, 0, 0, 0);
    }
}

// Queue the text of the key being handled.
static void flush_typed(void) {
    push_text(typed, H.composing);
    [typed setString:@""];
}

// Queue the unfinished text, none for an empty string.
static void push_marked(NSString *s, NSRange sel) {
    NSUInteger n = s.length, lo = sel.location < n ? sel.location : n, hi = sel.length < n - lo ? lo + sel.length : n;
    [marked setString:s];
    picked = NSMakeRange(lo, hi - lo);
    NSData *d = [s dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
    int from = (int)[[s substringToIndex:lo] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    int to = (int)[[s substringToIndex:hi] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (d.length < 0x20000000) queue_marked(d.bytes, (int)d.length, from, to);
}

// End the unfinished text: keep it as it is, or drop it.
static void end_marked(int keep) {
    if (!marked.length) return;
    NSString *s = [marked copy];
    [marked setString:@""];
    [view.inputContext discardMarkedText];
    if (keep) push_text(s, 1);
    else push_marked(@"", NSMakeRange(0, 0));
}

// ---------------------------------------------------------------- pointer

static void locate(NSEvent *e, int *x, int *y) {
    NSPoint p = [view convertPoint:e.locationInWindow fromView:nil];
    // AppKit counts up from the bottom. The small addition undoes a rounding error just below a pixel.
    *x = (int)floor(p.x * H.scale / 1000 + 1e-3);
    *y = (int)floor((view.bounds.size.height - p.y) * H.scale / 1000 + 1e-3);
}

static void move(NSEvent *e) {
    int x, y;
    locate(e, &x, &y);
    if (x == H.last_x && y == H.last_y) return;
    H.last_x = x;
    H.last_y = y;
    queue_push(EV_MOVE, x, y, 0, 0, 0);
}

static void leave(void) {
    H.last_x = H.last_y = -32768;
    queue_push(EV_LEAVE, 0, 0, 0, 0, 0);
}

static void button(NSEvent *e, int b, int down) {
    int x, y;
    locate(e, &x, &y);
    H.last_x = x;
    H.last_y = y;
    if (down) {
        H.buttons |= 1 << b;
        // The press may move the caret, and the text belongs where it was.
        end_marked(1);
        if (!H.caret_set) {
            H.caret_x = x;
            H.caret_h = to_px(20);
            H.caret_y = y - H.caret_h / 2;
        }
        queue_push(EV_DOWN, x, y, b, mods_of(e.modifierFlags), (int32_t)(uint32_t)(uint64_t)(e.timestamp * 1000));
        return;
    }
    if (!(H.buttons & (1 << b))) return;
    H.buttons &= ~(1 << b);
    queue_push(EV_UP, x, y, b, mods_of(e.modifierFlags), 0);
    // A drag that ended outside: the pointer left while the button was down.
    if (!H.buttons && (x < 0 || y < 0 || x >= H.w || y >= H.h)) leave();
}

// The window went away under a drag. The user did not let go.
static void lose_pointer(void) {
    if (H.buttons) queue_push(EV_LOST, 0, 0, 0, 0, 0);
    H.buttons = 0;
}

@implementation OvelWindowView

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isOpaque { return YES; }
// `present` gives the layer its pixels; AppKit draws nothing.
- (BOOL)wantsUpdateLayer { return YES; }
- (void)updateLayer {}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    if (window) change_scale((int)lround(window.backingScaleFactor * 1000));
}

- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    if (window) theme_changed();
}

- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:cursor]; }

// The pointer.

- (void)mouseMoved:(NSEvent *)e { move(e); }
- (void)mouseDragged:(NSEvent *)e { move(e); }
- (void)rightMouseDragged:(NSEvent *)e { move(e); }
- (void)otherMouseDragged:(NSEvent *)e { move(e); }

- (void)mouseExited:(NSEvent *)e {
    (void)e;
    // While a button is down the window keeps the pointer; the leave comes after it.
    if (!H.buttons) leave();
}

- (void)mouseDown:(NSEvent *)e {
    H.left_is_right = (e.modifierFlags & NSEventModifierFlagControl) != 0;
    button(e, H.left_is_right, 1);
}
- (void)mouseUp:(NSEvent *)e { button(e, H.left_is_right, 0); }
- (void)rightMouseDown:(NSEvent *)e { button(e, 1, 1); }
- (void)rightMouseUp:(NSEvent *)e { button(e, 1, 0); }
- (void)otherMouseDown:(NSEvent *)e { if (e.buttonNumber == 2) button(e, 2, 1); }
- (void)otherMouseUp:(NSEvent *)e { if (e.buttonNumber == 2) button(e, 2, 0); }

- (void)scrollWheel:(NSEvent *)e {
    int x, y;
    CGFloat dx = -e.scrollingDeltaX, dy = -e.scrollingDeltaY;
    if (dx == 0 && dy == 0) return;
    locate(e, &x, &y);
    int32_t mods = mods_of(e.modifierFlags);
    // A trackpad says how far the fingers went, and the content goes as far.
    if (e.hasPreciseScrollingDeltas) queue_push(EV_SCROLL, x, y, (int32_t)lround(dx * H.scale), (int32_t)lround(dy * H.scale), mods);
    // A wheel counts notches, more the faster it turns. A slow one is two lines.
    else queue_push(EV_WHEEL, x, y, (int32_t)lround(dx * 240), (int32_t)lround(dy * 240), mods);
}

// The keyboard.

- (void)keyDown:(NSEvent *)e {
    int32_t mods = mods_of(e.modifierFlags);
    int types = !(mods & (MOD_CTRL_BIT | MOD_META_BIT));
    H.composing = marked.length > 0;
    [typed setString:@""];
    H.typing = 1;
    if (H.no_text) [typed setString:types && e.characters ? e.characters : @""];
    else if (H.composing || types) [self interpretKeyEvents:@[e]];
    H.typing = 0;
    // A key the input method took is not the app's.
    if (!H.composing && !marked.length) {
        int32_t key = key_of(e);
        unsigned code = e.keyCode & 255;
        if (key) {
            H.down[code / 8] |= (uint8_t)(1 << code % 8);
            queue_push(EV_KEY, key, mods, 1, e.isARepeat, 0);
        }
    }
    flush_typed();
}

- (void)keyUp:(NSEvent *)e {
    unsigned code = e.keyCode & 255;
    if (!(H.down[code / 8] >> code % 8 & 1)) return;
    H.down[code / 8] &= (uint8_t)~(1 << code % 8);
    int32_t key = key_of(e);
    if (key) queue_push(EV_KEY, key, mods_of(e.modifierFlags), 0, 0, 0);
}

- (void)insertText:(id)s replacementRange:(NSRange)r {
    (void)r;
    NSString *t = [s isKindOfClass:NSAttributedString.class] ? [(NSAttributedString *)s string] : s;
    // The app puts this where the unfinished text was. Nothing at all still ends that.
    if (marked.length && !t.length) push_marked(@"", NSMakeRange(0, 0));
    [marked setString:@""];
    // Text from no key: dictation, or the panel with the emoji.
    if (H.typing) [typed appendString:t];
    else push_text(t, 1);
}

- (void)setMarkedText:(id)s selectedRange:(NSRange)sel replacementRange:(NSRange)r {
    (void)r;
    NSString *t = [s isKindOfClass:NSAttributedString.class] ? [(NSAttributedString *)s string] : s;
    // What the same key finished comes before it.
    flush_typed();
    if (marked.length || t.length) push_marked(t, sel);
}

// The text stays as it is, and is no longer the input method's.
- (void)unmarkText {
    NSString *s = [marked copy];
    if (s.length) [self insertText:s replacementRange:NSMakeRange(NSNotFound, 0)];
}
- (BOOL)hasMarkedText { return marked.length > 0; }
- (NSRange)markedRange { return marked.length ? NSMakeRange(0, marked.length) : NSMakeRange(NSNotFound, 0); }
- (NSRange)selectedRange { return marked.length ? picked : NSMakeRange(0, 0); }
- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText { return @[]; }
- (NSUInteger)characterIndexForPoint:(NSPoint)p { (void)p; return NSNotFound; }
// Without this AppKit beeps at every key that types nothing.
- (void)doCommandBySelector:(SEL)command { (void)command; }

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)r actualRange:(NSRangePointer)actual {
    (void)r;
    (void)actual;
    return nil;
}

- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)actual {
    (void)r;
    (void)actual;
    CGFloat px = 1000.0 / H.scale;
    NSRect at = NSMakeRect(H.caret_x * px, view.bounds.size.height - (H.caret_y + H.caret_h) * px, 1, H.caret_h * px);
    return [window convertRectToScreen:[view convertRect:at toView:nil]];
}

// The window and the app.

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { (void)d; return NSDragOperationCopy; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d {
    push_files([d.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]);
    return YES;
}

// Files opened with the app from the Finder or the Dock.
- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls {
    (void)app;
    push_files(urls);
}

- (BOOL)windowShouldClose:(NSWindow *)w {
    (void)w;
    queue_push(EV_CLOSE, 0, 0, 0, 0, 0);
    return NO;
}

- (void)windowDidResize:(NSNotification *)n {
    (void)n;
    size_changed();
    // The app draws this size before the window shows it.
    if (H.in_pump && !H.quitting && Q.n) hand_back();
}

- (void)windowDidBecomeKey:(NSNotification *)n {
    (void)n;
    queue_push(EV_FOCUS, 1, 0, 0, 0, 0);
}

- (void)windowDidResignKey:(NSNotification *)n {
    (void)n;
    end_marked(1);
    memset(H.down, 0, sizeof H.down);
    queue_push(EV_FOCUS, 0, 0, 0, 0, 0);
}

- (void)windowDidMiniaturize:(NSNotification *)n {
    (void)n;
    lose_pointer();
}

// Quit, from the menu, the Dock or the system: the app decides, as for its close button.
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app {
    (void)app;
    queue_push(EV_CLOSE, 0, 0, 0, 0, 0);
    // At a logout or a restart the system takes this answer as a refusal and
    // stops. So ask the app first: if it closes and ends, that is the answer,
    // and if it goes on and waits for more events, it has refused.
    if (H.in_pump && !H.sending && !H.quitting && [NSAppleEventManager.sharedAppleEventManager.currentAppleEvent attributeDescriptorForKeyword:kAEQuitReason]) {
        H.leaving = 1;
        hand_back();
        H.leaving = 0;
    }
    return NSTerminateCancel;
}

- (BOOL)applicationSupportsSecureRestorableState:(NSApplication *)app { (void)app; return YES; }

@end

// ---------------------------------------------------------------- clipboard

static NSString *string_of(const uint8_t *s, size_t len) {
    NSString *t = len ? [[NSString alloc] initWithBytes:s length:len encoding:NSUTF8StringEncoding] : @"";
    return t ? t : @"";
}

int32_t ovel_window_copy(const uint8_t *s, size_t len) {
    if (!window) return 0;
    @autoreleasepool {
        NSPasteboard *board = NSPasteboard.generalPasteboard;
        [board clearContents];
        return [board setString:string_of(s, len) forType:NSPasteboardTypeString];
    }
}

// Fetch the clipboard's text: its bytes, which `paste_into` then copies, or -1 for no text.
int32_t ovel_window_paste(void) {
    if (!window) return -1;
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
    @autoreleasepool {
        NSString *s = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
        s = [s stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n" options:NSLiteralSearch range:NSMakeRange(0, s.length)];
        NSData *d = [s dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
        if (!d || d.length > 0x3FFFFFFF) return -1;
        H.paste = malloc(d.length + 1);
        if (!H.paste) return -1;
        H.paste_len = (int)d.length;
        [d getBytes:H.paste length:d.length];
        return H.paste_len;
    }
}

void ovel_window_paste_into(uint8_t *out, size_t len) {
    if (H.paste && H.paste_len && len >= (size_t)H.paste_len) memcpy(out, H.paste, (size_t)H.paste_len);
    free(H.paste);
    H.paste = NULL;
    H.paste_len = 0;
}

// The file types of the endings in "pdf;png".
static NSArray<UTType *> *types_of(const uint8_t *kinds, size_t kinds_len) {
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (NSString *k in [string_of(kinds, kinds_len) componentsSeparatedByString:@";"]) {
        UTType *t = k.length ? [UTType typeWithFilenameExtension:k] : nil;
        if (t) [types addObject:t];
    }
    return types;
}

// Show the dialog that asks for a file ending in one of `kinds`, "pdf;png",
// or for any file. The path comes as an EV_FILE. 0 when one is open already.
int32_t ovel_window_ask_file(const uint8_t *title, size_t title_len, const uint8_t *kinds, size_t kinds_len) {
    if (!window || panel) return 0;
    @autoreleasepool {
        NSArray<UTType *> *types = types_of(kinds, kinds_len);
        NSOpenPanel *open = [NSOpenPanel openPanel];
        panel = open;
        open.message = string_of(title, title_len);
        if (types.count) open.allowedContentTypes = types;
        [open beginSheetModalForWindow:window completionHandler:^(NSModalResponse answer) {
            if (answer == NSModalResponseOK) push_files(open.URLs);
            panel = nil;
        }];
    }
    return 1;
}

// The dialog that asks where to save, with `name` filled in. The panel adds
// the ending and asks before an existing file. The path comes as an EV_SAVE.
// 0 when a dialog is open already.
int32_t ovel_window_ask_save(const uint8_t *title, size_t title_len, const uint8_t *name, size_t name_len, const uint8_t *kinds, size_t kinds_len) {
    if (!window || panel) return 0;
    @autoreleasepool {
        NSArray<UTType *> *types = types_of(kinds, kinds_len);
        NSSavePanel *save = [NSSavePanel savePanel];
        panel = save;
        save.message = string_of(title, title_len);
        if (types.count) save.allowedContentTypes = types;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150000
        // A list to choose what to save as.
        if (@available(macOS 15.0, *)) save.showsContentTypes = types.count > 1;
#endif
        // A slash shows as a colon there, and the other way round.
        save.nameFieldStringValue = [string_of(name, name_len) stringByReplacingOccurrencesOfString:@"/" withString:@"_"];
        [save beginSheetModalForWindow:window completionHandler:^(NSModalResponse answer) {
            if (answer == NSModalResponseOK && save.URL) push_paths(@[save.URL], queue_save);
            panel = nil;
        }];
    }
    return 1;
}

// Open an address that `open_url` let through.
int32_t ovel_window_browse(const uint8_t *url, size_t len) {
    @autoreleasepool {
        NSURL *u = [NSURL URLWithString:string_of(url, len)];
        return u && [NSWorkspace.sharedWorkspace openURL:u];
    }
}

// Show a folder in the Finder. It only shows what is in it, so an app, which
// is a folder too, does not start.
int32_t ovel_window_explore(const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSString *p = string_of(path, len);
        BOOL dir = NO;
        if (!p.absolutePath || ![NSFileManager.defaultManager fileExistsAtPath:p isDirectory:&dir] || !dir) return 0;
        return [NSWorkspace.sharedWorkspace selectFile:nil inFileViewerRootedAtPath:p];
    }
}

// Open a document that `open_file` let through, if it is a file that is there.
int32_t ovel_window_open_file(const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSString *p = string_of(path, len);
        BOOL dir = NO;
        if (!p.absolutePath || ![NSFileManager.defaultManager fileExistsAtPath:p isDirectory:&dir] || dir) return 0;
        return [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:p]];
    }
}

// ---------------------------------------------------------------- window

void ovel_window_title(const uint8_t *s, size_t len) {
    if (!window) return;
    @autoreleasepool { window.title = string_of(s, len); }
}

// The theme of the window and its title bar: 0 the system's, 1 light, 2 dark.
void ovel_window_theme(int32_t theme) {
    if (!window) return;
    @autoreleasepool { window.appearance = theme ? [NSAppearance appearanceNamed:theme == 2 ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua] : nil; }
    // Going back to the system's theme may change nothing that AppKit tells about.
    theme_changed();
}

// 0 arrow, 1 hand, 2 text, 3 left-right, 4 up-down.
void ovel_window_cursor(int32_t shape) {
    if (!window) return;
    @autoreleasepool {
        cursor = shape == 1 ? NSCursor.pointingHandCursor : shape == 2 ? NSCursor.IBeamCursor : shape == 3 ? NSCursor.resizeLeftRightCursor : shape == 4 ? NSCursor.resizeUpDownCursor : NSCursor.arrowCursor;
        [window invalidateCursorRectsForView:view];
        // The rects count from the next event on; the pointer may rest.
        if (window.keyWindow && H.last_x >= 0 && H.last_y >= 0 && H.last_x < H.w && H.last_y < H.h) [cursor set];
    }
}

// Where the app's text caret is, for the input method's list; a height of 0
// when no text field has the focus, which turns the input method off.
void ovel_window_caret(int32_t x, int32_t y, int32_t h) {
    if (!window) return;
    @autoreleasepool {
        H.no_text = h <= 0;
        if (H.no_text) {
            end_marked(0);
            return;
        }
        H.caret_x = x;
        H.caret_y = y;
        H.caret_h = h;
        H.caret_set = 1;
        [view.inputContext invalidateCharacterCoordinates];
    }
}

// The smallest client size the user can drag to, in pixels at 100%; 0 for no limit.
void ovel_window_min_size(int32_t w, int32_t h) {
    if (!window) return;
    H.min_w = w > 0 ? w : 0;
    H.min_h = h > 0 ? h : 0;
    @autoreleasepool { window.contentMinSize = NSMakeSize(H.min_w, H.min_h); }
}

static void free_surfaces(void) {
    for (int i = 0; i < SURFACES; i++) if (H.s[i].ref) CFRelease(H.s[i].ref);
    memset(H.s, 0, sizeof H.s);
    H.front = -1;
}

// The stack that AppKit stands on after a close in the middle of the system's
// question whether the app will quit.
static uint8_t *left;

// The app opens a window instead of ending: that is its answer. Without one
// AppKit would take no other request to quit. None of our pools may be open.
static void stay(void) {
    if (!left) return;
    H.stack = left;
    H.quitting = 1;
    run_pump();
    munmap(left, STACK_BYTES);
    left = NULL;
    memset(&H, 0, sizeof H);
    queue_free();
}

void ovel_window_close(void) {
    @autoreleasepool {
        // Its own question, as whether to replace a file, goes first.
        if (panel.attachedSheet) [panel endSheet:panel.attachedSheet returnCode:NSModalResponseCancel];
        [panel cancel:nil];
        [window orderOut:nil];
    }
    // AppKit may be inside a drag or a menu, on the pump's stack: let it come
    // out, which for a drag is when the user lets go. It empties its pools on
    // the way, so none of ours may be open.
    H.quitting = 1;
    while (H.sending) run_pump();
    @autoreleasepool {
        if (timer) {
            CFRunLoopTimerInvalidate(timer);
            CFRelease(timer);
            timer = NULL;
        }
        if (view && NSApp.delegate == view) NSApp.delegate = nil;
        window.delegate = nil;
        view.layer.contents = nil;
        [window close];
        window = nil;
        view = nil;
        cursor = nil;
        marked = typed = nil;
        free_surfaces();
    }
    // AppKit may still stand on it, waiting for an answer that the program's end gives.
    if (H.leaving) left = H.stack;
    else if (H.stack) munmap(H.stack, STACK_BYTES);
    free(H.paste);
    memset(&H, 0, sizeof H);
    queue_free();
    pthread_mutex_lock(&lock);
    open_now = woken = 0;
    pthread_mutex_unlock(&lock);
}

// The menus every Mac app has. The app hears of Quit as a close request.
static void make_menus(void) {
    NSString *name = NSProcessInfo.processInfo.processName;
    NSMenu *bar = [NSMenu new], *app = [NSMenu new], *win = [[NSMenu alloc] initWithTitle:@"Window"];
    [app addItemWithTitle:[@"Hide " stringByAppendingString:name] action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem *others = [app addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    others.keyEquivalentModifierMask = NSEventModifierFlagOption | NSEventModifierFlagCommand;
    [app addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:[@"Quit " stringByAppendingString:name] action:@selector(terminate:) keyEquivalent:@"q"];
    [win addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [win addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [bar addItemWithTitle:@"" action:NULL keyEquivalent:@""].submenu = app;
    [bar addItemWithTitle:@"Window" action:NULL keyEquivalent:@""].submenu = win;
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = win;
}

static int make_window(int w, int h, uint32_t clear) {
    // AppKit ends the program when there is no desktop, such as over SSH.
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) return 0;
    CFRelease(session);
    if (!make_pump()) return 0;
    [NSApplication sharedApplication];
    cursor = NSCursor.arrowCursor;
    marked = [NSMutableString new];
    typed = [NSMutableString new];
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    NSWindow *made = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, w, h) styleMask:style backing:NSBackingStoreBuffered defer:NO];
    if (!made) return 0;
    made.releasedWhenClosed = NO;
    made.restorable = NO;
    made.tabbingMode = NSWindowTabbingModeDisallowed;
    made.backgroundColor = [NSColor colorWithSRGBRed:(clear >> 24) / 255.0 green:(clear >> 16 & 255) / 255.0 blue:(clear >> 8 & 255) / 255.0 alpha:1];
    view = [[OvelWindowView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    view.wantsLayer = YES;
    view.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
    view.layerContentsPlacement = NSViewLayerContentsPlacementTopLeft;
    NSTrackingAreaOptions track = NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect;
    [view registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    [view addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:track owner:view userInfo:nil]];
    made.contentView = view;
    [made makeFirstResponder:view];
    [made center];
    H.scale = (int)lround(made.backingScaleFactor * 1000);
    H.w = to_px(view.bounds.size.width);
    H.h = to_px(view.bounds.size.height);
    H.dark = is_dark();
    // From here on the view's changes are events.
    window = made;
    window.delegate = view;
    if (!NSApp.delegate) NSApp.delegate = view;
    if (!(H.flags & OPEN_HIDDEN)) {
        if (!NSApp.mainMenu) make_menus();
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    }
    static int launched;
    if (!launched) {
        launched = 1;
        // A held key repeats. The panel of accents that comes instead has to
        // replace the letter it stands on, which the app cannot be told yet.
        [NSUserDefaults.standardUserDefaults registerDefaults:@{@"ApplePressAndHoldEnabled": @NO}];
        [NSApp finishLaunching];
    }
    timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(), 1.0 / 120, 0, 0, loop_tick, NULL);
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, (__bridge CFStringRef)NSEventTrackingRunLoopMode);
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, (__bridge CFStringRef)NSModalPanelRunLoopMode);
    return 1;
}

// Open a window with a client area of `w` x `h` points, which are pixels at
// 100%. It shows at its first `present`, so it never flashes empty. 0, or a
// negative step; one window at a time, and only on the main thread.
int32_t ovel_window_open(const uint8_t *title, size_t title_len, int32_t w, int32_t h, uint32_t clear, int32_t flags) {
    if (!pthread_main_np()) return -2;
    pthread_mutex_lock(&lock);
    int taken = open_now;
    pthread_mutex_unlock(&lock);
    if (taken) return -1;
    stay();
    H.flags = flags;
    H.front = -1;
    H.last_x = H.last_y = -32768;
    int ok;
    @autoreleasepool { ok = make_window(w, h, clear); }
    if (!ok) {
        ovel_window_close();
        return -2;
    }
    ovel_window_title(title, title_len);
    pthread_mutex_lock(&lock);
    open_now = 1;
    pthread_mutex_unlock(&lock);
    return 0;
}

// The client size in pixels, the scale in 1/1000 and whether the system's theme is dark, at `open`.
void ovel_window_info(int32_t *w, int32_t *h, int32_t *scale, int32_t *dark) {
    *w = H.w;
    *h = H.h;
    *scale = H.scale;
    *dark = H.dark;
}

static IOSurfaceRef make_surface(int w, int h) {
    NSDictionary *want = @{
        (__bridge NSString *)kIOSurfaceWidth: @(w),
        (__bridge NSString *)kIOSurfaceHeight: @(h),
        (__bridge NSString *)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString *)kIOSurfacePixelFormat: @((uint32_t)'BGRA'),
    };
    IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef)want);
    if (!s) return NULL;
    // Without its color space the frame would look too vivid on a wide-gamut screen.
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CFTypeRef space = CGColorSpaceCopyPropertyList(srgb);
    if (space) {
        IOSurfaceSetValue(s, kIOSurfaceColorSpace, space);
        CFRelease(space);
    }
    CGColorSpaceRelease(srgb);
    return s;
}

// A surface to draw the next frame into: never the one on the screen, and not one still being read if there is another.
static int next_surface(int w, int h) {
    if (H.sw != w || H.sh != h) {
        free_surfaces();
        H.sw = w;
        H.sh = h;
    }
    for (int i = 0; i < SURFACES; i++) {
        if (i != H.front && H.s[i].ref && !IOSurfaceIsInUse(H.s[i].ref)) return i;
    }
    for (int i = 0; i < SURFACES; i++) {
        if (H.s[i].ref) continue;
        H.s[i].ref = make_surface(w, h);
        H.s[i].stale = (Rect4){0, 0, w, h};
        return H.s[i].ref ? i : -1;
    }
    return (H.front + 1) % SURFACES;
}

static void copy_rect(IOSurfaceRef s, const uint32_t *px, int w, Rect4 r) {
    uint8_t *base = IOSurfaceGetBaseAddress(s);
    size_t stride = IOSurfaceGetBytesPerRow(s);
    for (int y = r.y0; y < r.y1; y++) {
        const uint32_t *from = px + (size_t)y * (size_t)w;
        uint32_t *to = (uint32_t *)(void *)(base + (size_t)y * stride);
        for (int x = r.x0; x < r.x1; x++) to[x] = from[x] >> 8 | 0xFF000000;
    }
}

static int empty(Rect4 r) { return r.x0 >= r.x1 || r.y0 >= r.y1; }

static Rect4 join(Rect4 a, Rect4 b) {
    if (empty(a)) return b;
    return (Rect4){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1};
}

static void show(void) {
    H.shown = 1;
    if (H.flags & OPEN_HIDDEN) return;
    if (H.flags & OPEN_INACTIVE) {
        [window orderFrontRegardless];
        return;
    }
    [window makeKeyAndOrderFront:nil];
    [NSApp activate];
}

// Copy `rects` (x0, y0, x1, y1 each, inside the frame) of the `w` x `h` frame
// `px`, 0xRRGGBBAA a pixel, to the same place in the window. The first call
// shows the window.
void ovel_window_present(const uint32_t *px, size_t len, int32_t w, int32_t h, const int32_t *rects, size_t rects_len) {
    if (!window || w <= 0 || h <= 0 || len < (size_t)w * (size_t)h) return;
    @autoreleasepool {
        int at = next_surface(w, h);
        IOSurfaceRef s = at < 0 ? NULL : H.s[at].ref;
        if (!s || IOSurfaceLock(s, 0, NULL) != 0) {
            // The app thinks this frame is shown: `wait` asks for it again.
            H.lost = 1;
            return;
        }
        // First what the frames in between changed, then this frame's own.
        if (!empty(H.s[at].stale)) copy_rect(s, px, w, H.s[at].stale);
        H.s[at].stale = (Rect4){0};
        for (size_t i = 0; i + 3 < rects_len; i += 4) {
            Rect4 r = {rects[i] > 0 ? rects[i] : 0, rects[i + 1] > 0 ? rects[i + 1] : 0, rects[i + 2] < w ? rects[i + 2] : w, rects[i + 3] < h ? rects[i + 3] : h};
            if (empty(r)) continue;
            copy_rect(s, px, w, r);
            for (int k = 0; k < SURFACES; k++) if (k != at) H.s[k].stale = join(H.s[k].stale, r);
        }
        IOSurfaceUnlock(s, 0, NULL);
        H.front = at;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        view.layer.contentsScale = H.scale / 1000.0;
        view.layer.contents = (__bridge id)s;
        [CATransaction commit];
        // Inside a drag AppKit shows the new size and these pixels together.
        if (!H.sending) [CATransaction flush];
        if (!H.shown) show();
    }
}

// ---------------------------------------------------------------- tests

// For tests: the window's own pixels, 0xRRGGBBAA each. 0 when it is not `w` x `h`.
int32_t ovel_window_read(uint32_t *out, size_t len, int32_t w, int32_t h) {
    if (!window || H.front < 0 || w != H.sw || h != H.sh || w != H.w || h != H.h || len < (size_t)w * (size_t)h) return 0;
    IOSurfaceRef s = H.s[H.front].ref;
    if (IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL) != 0) return 0;
    const uint8_t *base = IOSurfaceGetBaseAddress(s);
    size_t stride = IOSurfaceGetBytesPerRow(s);
    for (int y = 0; y < h; y++) {
        const uint32_t *from = (const uint32_t *)(const void *)(base + (size_t)y * stride);
        for (int x = 0; x < w; x++) out[(size_t)y * (size_t)w + (size_t)x] = from[x] << 8 | 0xFF;
    }
    IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
    return 1;
}

static NSEvent *fake_mouse(NSEventType type, int x, int y) {
    NSPoint at = {x * 1000.0 / H.scale, view.bounds.size.height - y * 1000.0 / H.scale};
    return [NSEvent mouseEventWithType:type location:at modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
}

static void fake_key(int32_t key, int down) {
    for (int code = 0; code < 128; code++) {
        NSEvent *e = [NSEvent keyEventWithType:down ? NSEventTypeKeyDown : NSEventTypeKeyUp location:NSZeroPoint modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:down == 2 keyCode:(unsigned short)code];
        if (key_of(e) != key) continue;
        if (down) {
            [view keyDown:e];
        } else {
            H.down[code / 8] |= (uint8_t)(1 << code % 8);
            [view keyUp:e];
        }
        return;
    }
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

// For tests: give the window what AppKit gives it for an event of `kind`, so
// a test goes through the same code as the user's hand.
void ovel_window_fake(int32_t kind, int32_t a, int32_t b, int32_t c) {
    if (!window) return;
    @autoreleasepool {
        switch (kind) {
        case EV_CLOSE:
            [view windowShouldClose:window];
            break;
        case EV_RESIZE: {
            // AppKit keeps the user to the least size.
            CGFloat w = a * 1000.0 / H.scale, h = b * 1000.0 / H.scale;
            [window setContentSize:NSMakeSize(w > H.min_w ? w : H.min_w, h > H.min_h ? h : H.min_h)];
            break;
        }
        case EV_MOVE:
            [view mouseMoved:fake_mouse(NSEventTypeMouseMoved, a, b)];
            break;
        case EV_DOWN:
            if (c == 0) [view mouseDown:fake_mouse(NSEventTypeLeftMouseDown, a, b)];
            else if (c == 1) [view rightMouseDown:fake_mouse(NSEventTypeRightMouseDown, a, b)];
            else button(fake_mouse(NSEventTypeOtherMouseDown, a, b), 2, 1);
            break;
        case EV_UP:
            if (c == 0) [view mouseUp:fake_mouse(NSEventTypeLeftMouseUp, a, b)];
            else if (c == 1) [view rightMouseUp:fake_mouse(NSEventTypeRightMouseUp, a, b)];
            else button(fake_mouse(NSEventTypeOtherMouseUp, a, b), 2, 0);
            break;
        case EV_WHEEL: {
            CGEventRef turn = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 1, c / 120);
            if (!turn) break;
            [view scrollWheel:[NSEvent eventWithCGEvent:turn]];
            CFRelease(turn);
            break;
        }
        // `a` is an Ovel key code, `b` is 1 down, 0 up, 2 repeating.
        case EV_KEY:
            fake_key(a, b);
            break;
        case EV_CHAR: {
            NSString *s = [[NSString alloc] initWithBytes:&a length:4 encoding:NSUTF32LittleEndianStringEncoding];
            [typed setString:@""];
            H.typing = 1;
            [view insertText:s replacementRange:NSMakeRange(NSNotFound, 0)];
            H.typing = 0;
            H.composing = 0;
            flush_typed();
            break;
        }
        // `a` times the two characters U+65E5 U+672C.
        case EV_IME: {
            NSString *s = [@"" stringByPaddingToLength:(NSUInteger)a * 2 withString:@"\u65E5\u672C" startingAtIndex:0];
            [view insertText:s replacementRange:NSMakeRange(NSNotFound, 0)];
            break;
        }
        // The same characters, unfinished, with `b` to `c` of them selected.
        case EV_MARKED: {
            NSString *s = [@"" stringByPaddingToLength:(NSUInteger)a * 2 withString:@"\u65E5\u672C" startingAtIndex:0];
            [view setMarkedText:s selectedRange:NSMakeRange((NSUInteger)b, (NSUInteger)(c - b)) replacementRange:NSMakeRange(NSNotFound, 0)];
            break;
        }
        // `a` answers of a save dialog.
        case EV_SAVE: {
            NSMutableArray<NSURL *> *urls = [NSMutableArray array];
            for (int i = 0; i < a; i++) [urls addObject:[NSURL fileURLWithPath:@"/\u65E5\u672C.pdf"]];
            push_paths(urls, queue_save);
            break;
        }
        // `a` files at once.
        case EV_FILE: {
            NSMutableArray<NSURL *> *urls = [NSMutableArray array];
            for (int i = 0; i < a; i++) [urls addObject:[NSURL fileURLWithPath:@"/\u65E5\u672C.pdf"]];
            push_files(urls);
            break;
        }
        case EV_SCALE:
            change_scale(a);
            break;
        case EV_LOST:
            lose_pointer();
            break;
        case EV_LEAVE:
            leave();
            break;
        // The system keeps a window's pixels, so this one never comes by itself.
        case EV_EXPOSE:
            queue_push(EV_EXPOSE, 0, 0, 0, 0, 0);
            break;
        case EV_FOCUS:
            if (a) [view windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:window]];
            else [view windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:window]];
            break;
        // As if the last theme seen was the other one.
        case EV_THEME:
            H.dark = !H.dark;
            theme_changed();
            break;
        }
    }
}

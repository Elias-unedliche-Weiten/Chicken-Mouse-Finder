/* Mouse Finder Chicken - macOS layer. Talks to Apple's built-in frameworks directly
    through the Objective-C runtime; no networking, no third-party libraries. */
#include "chicken.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    double x, y;
} Point2;

typedef struct {
    double x, y, w, h;
} Rect4;

typedef void *id;
typedef void *SEL;
typedef signed char ObjCBool;
static id (*getClass)(const char *);
static SEL (*selRegister)(const char *);
static void *msgSend;
static void *(*poolPush)(void);
static void (*poolPop)(void *);
static id (*allocClass)(id, const char *, size_t);
static void (*registerClass)(id);
static ObjCBool (*addMethod)(id, SEL, void *, const char *);
#define MSG(T, ...) ((T(*)(id, SEL, ##__VA_ARGS__))msgSend)
#define SEL_(n) selRegister(n)
#define msg0(o, n) (MSG(id)(o, SEL_(n)))
/* CoreGraphics / CoreFoundation */
static id (*eventCreate)(id);
static Point2 (*eventLocation)(id);
static void (*cfRelease)(id);
static int (*displayList)(uint32_t, uint32_t *, uint32_t *);
static Rect4 (*displayBounds)(uint32_t);
static uint32_t (*mainDisplay)(void);
static id (*colorSpaceCreate)(void);
static id (*contextCreate)(void *, size_t, size_t, size_t, size_t, id, uint32_t);
static id (*contextImage)(id);
static void (*contextDraw)(id, Rect4, id);
static void (*contextQuality)(id, int);
static id (*windowListImage)(Rect4, uint32_t, uint32_t, uint32_t);
static id (*imageRetain)(id);
static _Bool (*captureAllowed)(void), (*captureRequest)(void);
static id (*timerCreate)(id, double, double, unsigned long, long, void (*)(id, void *), void *);
static void (*timerAdd)(id, id, id);
static id (*mainRunLoop)(void);
static double (*cfNow)(void);
static id *commonModes;
static id (*cfString)(id, const char *, uint32_t);
static id (*prefValue)(id, id);
static ObjCBool (*numberValue)(id, long, void *);
static unsigned long (*cfTypeOf)(id), (*numberType)(void);
/* libdispatch (part of libSystem) */
extern void *dispatch_semaphore_create(long);
extern long dispatch_semaphore_signal(void *);
extern long dispatch_semaphore_wait(void *, unsigned long long);
extern unsigned long long dispatch_time(unsigned long long, long long);

static Chicken H;
static Input E;
static Image B;
static id app, win, layer, cs, ctrl, status, sizeItems[3], CATr;
static float sizeChoice = 1, cursorScale = 1;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Ground groundNow, groundNew;
static volatile int stopping;

static struct {
    float x, y, vx, h;
    int active;
    Rect4 mon;
} request;

static uint32_t windowId;
static double mainHeight;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static id nsstring(const char *s) {
    return MSG(id, const char *)(getClass("NSString"), SEL_("stringWithUTF8String:"), s);
}

static Rect4 monitor(double x, double y) {
    uint32_t d[16], n = 0;
    Rect4 best = displayBounds(mainDisplay());
    double bd = 1e18;
    if (displayList(16, d, &n)) {
        return best;
    }
    for (uint32_t i = 0; i < n; i++) {
        Rect4 r = displayBounds(d[i]);
        double dx = x < r.x          ? r.x - x
                    : x >= r.x + r.w ? x - r.x - r.w + 1
                                     : 0,
               dy = y < r.y          ? r.y - y
                    : y >= r.y + r.h ? y - r.y - r.h + 1
                                     : 0,
               q = dx * dx + dy * dy;
        if (q < bd) {
            bd = q;
            best = r;
        }
    }
    return best;
}

static void read_input(int first) {
    id ev = eventCreate(NULL);
    if (ev) {
        Point2 p = eventLocation(ev);
        cfRelease(ev);
        E.mx = (float)p.x;
        E.my = (float)p.y;
    }
    Rect4 hm = first ? monitor(E.mx, E.my) : monitor(H.x, H.groundY),
          mm = H.leaving ? hm : monitor(E.mx, E.my);
    E.left = (float)mm.x;
    E.top = (float)mm.y;
    E.right = (float)(mm.x + mm.w);
    E.bottom = (float)(mm.y + mm.h);
    request.mon = hm;
    E.scale = 1;
    double f = MSG(double)(win, SEL_("backingScaleFactor"));
    E.density = f > 1.4 ? 2 : 1;
    E.baseSize = 64 * sizeChoice * cursorScale;
    E.ground = &groundNow;
}

static void read_cursor_size(void) {
    id k = cfString(NULL, "mouseDriverCursorSize", 0x08000100),
       a = cfString(NULL, "com.apple.universalaccess", 0x08000100), v = prefValue(k, a);
    double d = 1;
    if (v) {
        if (cfTypeOf(v) == numberType() && numberValue(v, 13, &d) && d >= 1 && d <= 4) {
            cursorScale = (float)d;
        }
        cfRelease(v);
    }
    cfRelease(k);
    cfRelease(a);
}

/* ---- screen crop (stays in memory) ---- */
static id scMgr;
static void *scSem;
static id scBild;

static id grab_screen(Rect4 r, int *includesSelf) {
    static int failures;
    *includesSelf = 0;
    if (windowListImage && failures < 8) {
        id b = windowListImage(r, 1u << 2 /* everything below the chicken window */, windowId, 1u << 4);
        if (b) {
            failures = 0;
            return b;
        }
        failures++;
    }
    if (!scMgr) {
        return NULL;
    }
    *includesSelf = 1; /* newer macOS API: also shows the chicken itself, hence the mask */
    if (!scSem) {
        scSem = dispatch_semaphore_create(0);
    }
    void (^handler)(id, id) = ^(id b, id error) {
      (void)error;
      scBild = b ? imageRetain(b) : NULL;
      dispatch_semaphore_signal(scSem);
    };
    MSG(void, Rect4, void *)(scMgr, SEL_("captureImageInRect:completionHandler:"), r, (void *)handler);
    dispatch_semaphore_wait(scSem, ~0ull);
    id b = scBild;
    scBild = NULL;
    return b;
}

static void *watcher_thread(void *u) {
    (void)u;
    uint8_t *px = NULL, *mk = NULL;
    int cap = 0;
    while (!stopping) {
        pthread_mutex_lock(&lock);
        float x = request.x, y = request.y, vx = request.vx, h = request.h;
        int active = request.active;
        Rect4 mo = request.mon;
        pthread_mutex_unlock(&lock);
        if (h > 0) {
            void *pool = poolPush();
            int gx, gy, w, hh;
            ground_region(x, y, vx, h, 1, &gx, &gy, &w, &hh);
            if (w * hh > cap) {
                free(px);
                free(mk);
                cap = w * hh;
                px = malloc((size_t)cap * 4);
                mk = malloc((size_t)cap);
            }
            Rect4 r;
            double x0 = fmax(gx, mo.x), y0 = fmax(gy, mo.y), x1 = fmin(gx + w, mo.x + mo.w),
                   y1 = fmin(gy + hh, mo.y + mo.h);
            if (x1 - x0 >= 32 && y1 - y0 >= 32) {
                r = (Rect4){x0, y0, x1 - x0, y1 - y0};
                int includesSelf;
                id b = grab_screen(r, &includesSelf);
                if (b) {
                    memset(px, 0, (size_t)w * hh * 4);
                    id c = contextCreate(px, (size_t)w, (size_t)hh, 8, (size_t)w * 4, cs, 2 | (2 << 12));
                    if (c) {
                        contextQuality(c, 2);
                        contextDraw(c, (Rect4){x0 - gx, hh - (y1 - gy), x1 - x0, y1 - y0}, b);
                        cfRelease(c);
                        if (includesSelf) {
                            pthread_mutex_lock(&lock);
                            mask_build(mk, gx, gy, w, hh);
                            pthread_mutex_unlock(&lock);
                        }
                        ground_detect(&groundNew, px, w, hh, (float)gx, (float)gy, 1,
                                      includesSelf ? mk : NULL);
                        pthread_mutex_lock(&lock);
                        groundNow = groundNew;
                        pthread_mutex_unlock(&lock);
                        memset(px, 0, (size_t)w * hh * 4);
                    }
                    cfRelease(b);
                }
            }
            poolPop(pool);
        }
        usleep(active ? 70000 : 450000);
    }
    return NULL;
}

static void present(void) {
    int ox, oy;
    chicken_draw(&H, &E, &B, &ox, &oy);
    int f = (int)E.density;
    mask_remember(&B, ox, oy, f);
    id c = contextCreate(B.px, (size_t)B.w, (size_t)B.h, 8, (size_t)B.w * 4, cs, 2 | (2 << 12));
    if (!c) {
        return;
    }
    id b = contextImage(c);
    cfRelease(c);
    if (!b) {
        return;
    }
    double w = B.w / (double)f, h = B.h / (double)f, x = ox / (double)f, y = oy / (double)f;
    msg0(CATr, "begin");
    MSG(void, ObjCBool)(CATr, SEL_("setDisableActions:"), 1);
    MSG(void, double)(layer, SEL_("setContentsScale:"), (double)f);
    MSG(void, id)(layer, SEL_("setContents:"), b);
    MSG(void, Rect4, ObjCBool)(win, SEL_("setFrame:display:"), (Rect4){x, mainHeight - y - h, w, h}, 0);
    msg0(CATr, "commit");
    cfRelease(b);
}

static void tick(id t, void *u) {
    (void)t;
    (void)u;
    static double prev;
    static int nr;
    double n = now();
    if (H.state == ST_GONE) {
        return;
    }
    if (!prev) {
        prev = n - 1 / 60.;
    }
    if (chicken_is_calm(&H) && (++nr & 1)) {
        return;
    }
    void *pool = poolPush();
    mainHeight = displayBounds(mainDisplay()).h;
    pthread_mutex_lock(&lock);
    read_input(0);
    E.dt = (float)(n - prev);
    prev = n;
    chicken_step(&H, &E);
    request.x = H.x;
    request.y = H.groundY;
    request.vx = H.vx;
    request.h = E.baseSize * H.size;
    request.active = H.state != ST_PECKING;
    present();
    pthread_mutex_unlock(&lock);
    if (H.state == ST_GONE) {
        stopping = 1;
        MSG(void, id)(app, SEL_("terminate:"), NULL);
    }
    poolPop(pool);
}

/* ---- menu ---- */
static void update_checkmarks(void) {
    for (int i = 0; i < 3; i++) {
        MSG(void, long)
        (sizeItems[i], SEL_("setState:"),
         (i == 0 && sizeChoice < .9f) || (i == 1 && sizeChoice > .9f && sizeChoice < 1.1f) ||
             (i == 2 && sizeChoice > 1.1f));
    }
}

static void on_leave(id s, SEL c, id x) {
    (void)s;
    (void)c;
    (void)x;
    chicken_leave(&H);
}

static void on_size(id s, SEL c, id x) {
    (void)s;
    (void)c;
    long t = MSG(long)(x, SEL_("tag"));
    sizeChoice = t == 0 ? .75f : t == 2 ? 1.5f : 1;
    update_checkmarks();
}

static ObjCBool on_reopen(id s, SEL c, id a, ObjCBool v) {
    (void)s;
    (void)c;
    (void)a;
    (void)v;
    if (H.t > 2) {
        chicken_leave(&H);
    }
    return 0;
} /* app was opened a second time */

static id add_menu_item(id menu, const char *t, const char *active, long tag) {
    id i = MSG(id, id, SEL, id)(msg0(getClass("NSMenuItem"), "alloc"),
                                SEL_("initWithTitle:action:keyEquivalent:"), nsstring(t), SEL_(active),
                                nsstring(""));
    MSG(void, id)(i, SEL_("setTarget:"), ctrl);
    MSG(void, long)(i, SEL_("setTag:"), tag);
    MSG(void, id)(menu, SEL_("addItem:"), i);
    return i;
}

static int load_frameworks(void) {
    static const char *fw[] = {"/usr/lib/libobjc.A.dylib",
                               "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
                               "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics",
                               "/System/Library/Frameworks/QuartzCore.framework/QuartzCore",
                               "/System/Library/Frameworks/AppKit.framework/AppKit"};
    for (int i = 0; i < 5; i++) {
        if (!dlopen(fw[i], RTLD_NOW | RTLD_GLOBAL)) {
            fprintf(stderr, "Chicken: %s\n", dlerror());
            return 0;
        }
    }
    dlopen("/System/Library/Frameworks/ScreenCaptureKit.framework/ScreenCaptureKit", RTLD_NOW | RTLD_GLOBAL);
    int ok = 1;
#define REQUIRED(v, n)                                                                                       \
    do {                                                                                                     \
        *(void **)&v = dlsym(RTLD_DEFAULT, n);                                                               \
        if (!v) {                                                                                            \
            fprintf(stderr, "Chicken: %s is missing\n", n);                                                  \
            ok = 0;                                                                                          \
        }                                                                                                    \
    } while (0)
#define OPTIONAL(v, n) *(void **)&v = dlsym(RTLD_DEFAULT, n)
    REQUIRED(getClass, "objc_getClass");
    REQUIRED(selRegister, "sel_registerName");
    REQUIRED(msgSend, "objc_msgSend");
    REQUIRED(poolPush, "objc_autoreleasePoolPush");
    REQUIRED(poolPop, "objc_autoreleasePoolPop");
    REQUIRED(allocClass, "objc_allocateClassPair");
    REQUIRED(registerClass, "objc_registerClassPair");
    REQUIRED(addMethod, "class_addMethod");
    REQUIRED(eventCreate, "CGEventCreate");
    REQUIRED(eventLocation, "CGEventGetLocation");
    REQUIRED(cfRelease, "CFRelease");
    REQUIRED(displayList, "CGGetActiveDisplayList");
    REQUIRED(displayBounds, "CGDisplayBounds");
    REQUIRED(mainDisplay, "CGMainDisplayID");
    REQUIRED(colorSpaceCreate, "CGColorSpaceCreateDeviceRGB");
    REQUIRED(contextCreate, "CGBitmapContextCreate");
    REQUIRED(contextImage, "CGBitmapContextCreateImage");
    REQUIRED(contextDraw, "CGContextDrawImage");
    REQUIRED(contextQuality, "CGContextSetInterpolationQuality");
    REQUIRED(imageRetain, "CGImageRetain");
    REQUIRED(timerCreate, "CFRunLoopTimerCreate");
    REQUIRED(timerAdd, "CFRunLoopAddTimer");
    REQUIRED(mainRunLoop, "CFRunLoopGetMain");
    REQUIRED(cfNow, "CFAbsoluteTimeGetCurrent");
    REQUIRED(commonModes, "kCFRunLoopCommonModes");
    REQUIRED(cfString, "CFStringCreateWithCString");
    REQUIRED(prefValue, "CFPreferencesCopyAppValue");
    REQUIRED(numberValue, "CFNumberGetValue");
    REQUIRED(cfTypeOf, "CFGetTypeID");
    REQUIRED(numberType, "CFNumberGetTypeID");
    OPTIONAL(windowListImage, "CGWindowListCreateImage");
    OPTIONAL(captureAllowed, "CGPreflightScreenCaptureAccess");
    OPTIONAL(captureRequest, "CGRequestScreenCaptureAccess");
    return ok;
}

int main(void) {
    if (!load_frameworks()) {
        return 1;
    }
    void *pool = poolPush();
    app = msg0(getClass("NSApplication"), "sharedApplication");
    MSG(void, long)(app, SEL_("setActivationPolicy:"), 1); /* no Dock icon */
    id K = allocClass(getClass("NSObject"), "ChickenController", 0);
    addMethod(K, SEL_("leave:"), (void *)on_leave, "v@:@");
    addMethod(K, SEL_("changeSize:"), (void *)on_size, "v@:@");
    addMethod(K, SEL_("applicationShouldHandleReopen:hasVisibleWindows:"), (void *)on_reopen, "c@:@c");
    registerClass(K);
    ctrl = msg0(msg0(K, "alloc"), "init");
    MSG(void, id)(app, SEL_("setDelegate:"), ctrl);
    /* no throttling (App Nap) while the chicken is alive */
    id active = MSG(id, unsigned long long, id)(
        msg0(getClass("NSProcessInfo"), "processInfo"), SEL_("beginActivityWithOptions:reason:"),
        0x00EFFFFFull | 0xFF00000000ull, nsstring("Chicken animation"));
    if (active) {
        msg0(active, "retain");
    }

    win = MSG(id, Rect4, unsigned long, unsigned long, ObjCBool)(
        msg0(getClass("NSWindow"), "alloc"), SEL_("initWithContentRect:styleMask:backing:defer:"),
        (Rect4){0, 0, 128, 128}, 0, 2, 0);
    if (!win) {
        return 1;
    }
    MSG(void, ObjCBool)(win, SEL_("setOpaque:"), 0);
    MSG(void, ObjCBool)(win, SEL_("setHasShadow:"), 0);
    MSG(void, ObjCBool)(win, SEL_("setIgnoresMouseEvents:"), 1);
    MSG(void, ObjCBool)(win, SEL_("setReleasedWhenClosed:"), 0);
    MSG(void, id)(win, SEL_("setBackgroundColor:"), msg0(getClass("NSColor"), "clearColor"));
    MSG(void, long)(win, SEL_("setLevel:"), 1000);
    MSG(void, unsigned long)(win, SEL_("setCollectionBehavior:"), 1 | 16 | 64 | 256);
    MSG(void, long)(win, SEL_("setAnimationBehavior:"), 2);
    id view = msg0(win, "contentView");
    layer = msg0(msg0(getClass("CALayer"), "layer"), "retain");
    MSG(void, id)(view, SEL_("setLayer:"), layer);
    MSG(void, ObjCBool)(view, SEL_("setWantsLayer:"), 1);
    CATr = getClass("CATransaction");
    cs = colorSpaceCreate();
    mainHeight = displayBounds(mainDisplay()).h;

    status = msg0(MSG(id, double)(msg0(getClass("NSStatusBar"), "systemStatusBar"),
                                  SEL_("statusItemWithLength:"), -1.0),
                  "retain");
    MSG(void, id)(msg0(status, "button"), SEL_("setTitle:"), nsstring("\xF0\x9F\x90\x94"));
    id me = msg0(msg0(getClass("NSMenu"), "alloc"), "init");
    sizeItems[0] = add_menu_item(me, "Small", "changeSize:", 0);
    sizeItems[1] = add_menu_item(me, "Normal", "changeSize:", 1);
    sizeItems[2] = add_menu_item(me, "Large", "changeSize:", 2);
    update_checkmarks();
    MSG(void, id)(me, SEL_("addItem:"), msg0(getClass("NSMenuItem"), "separatorItem"));
    add_menu_item(me, "Say goodbye to the chicken (quit)", "leave:", 0);
    MSG(void, id)(status, SEL_("setMenu:"), me);

    read_cursor_size();
    read_input(1);
    chicken_init(&H, &E, (uint32_t)(now() * 1e6));
    present();
    msg0(win, "orderFrontRegardless"); /* returns nothing */
    windowId = (uint32_t)MSG(long)(win, SEL_("windowNumber"));
    /* contrast detection only runs with the user's permission */
    {
        id sc = getClass("SCScreenshotManager");
        if (sc && MSG(ObjCBool, SEL)(sc, SEL_("respondsToSelector:"),
                                     SEL_("captureImageInRect:completionHandler:"))) {
            scMgr = sc;
        }
    }
    int allowed = captureAllowed ? captureAllowed() : 1;
    if (!allowed && captureRequest) {
        allowed = captureRequest();
    }
    pthread_t f;
    if (allowed) {
        pthread_create(&f, NULL, watcher_thread, NULL);
    }
    timerAdd(mainRunLoop(), timerCreate(NULL, cfNow(), 1 / 60., 0, 0, tick, NULL), *commonModes);
    poolPop(pool);
    msg0(app, "run");
    return 0;
}

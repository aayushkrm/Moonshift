// Moonshift: a menu bar Night Shift slider with no AppKit, Swift, or Carbon code.
//
// The moon icon and the capsule panel are SkyLight windows with 2x CALayer
// surfaces. The moon is rasterized directly into the icon's RGBA buffer at
// launch, and CoreGraphics draws the capsule as vectors. The layer image shares
// the bitmap buffer (no copy). Mouse events come from the SkyLight connection
// event port on CFRunLoop, so no Accessibility permission is needed. Night
// Shift runs through the bundled moonshift-cli helper (posix_spawn), so
// CoreBrightness never loads into this resident process.
#include <CoreGraphics/CoreGraphics.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <malloc/malloc.h>
#include <math.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <unistd.h>

extern char **environ;


// Private SkyLight API. These symbols are in the dyld shared cache.
extern int SLSMainConnectionID(void);
extern CGError SLSGetEventPort(int cid, mach_port_t *port_out);
extern CGEventRef SLEventCreateNextEvent(int cid);
extern CGError SLSSetEventMask(int cid, CGEventMask mask);
extern CGError SLSSetBackgroundEventMask(int cid, int mask);
extern CGError CGSNewRegionWithRect(CGRect *rect, CFTypeRef *outRegion);
extern CFTypeRef CGRegionCreateEmptyRegion(void);
extern CGError SLSNewWindowWithOpaqueShapeAndContext(int cid, int type, CFTypeRef region, CFTypeRef opaque_shape, int options, uint64_t *tags, float x, float y, int tag_size, uint32_t *wid, void *context);
extern CGError SLSSetWindowResolution(int cid, uint32_t wid, double res);
extern CGError SLSSetWindowTags(int cid, uint32_t wid, uint64_t *tags, int tag_size);
extern CGError SLSClearWindowTags(int cid, uint32_t wid, uint64_t *tags, int tag_size);
extern CGError SLSSetWindowOpacity(int cid, uint32_t wid, bool isOpaque);
extern CGContextRef SLWindowContextCreate(int cid, uint32_t wid, CFDictionaryRef options);
extern CGError SLSOrderWindow(int cid, uint32_t wid, int mode, uint32_t relativeToWID);
extern CGError SLSSetWindowLevel(int cid, uint32_t wid, int level);
extern CGError SLSReleaseWindow(int cid, uint32_t wid);
extern CGError SLSGetDisplayMenubarHeight(uint32_t did, uint32_t *height);
extern int SLSGetAppearanceThemeLegacy(void);
extern int SLSSpaceCreate(int cid, int one, int zero);
extern CFArrayRef SLSCopySpaces(int cid, uint64_t mask);
extern void SLSAddWindowsToSpaces(int cid, CFArrayRef windows, CFArrayRef spaces);
extern CGError SLSSpaceSetAbsoluteLevel(int cid, int sid, int level);
extern CGError SLSShowSpaces(int cid, CFArrayRef space_list);
extern CGError SLSSpaceAddWindowsAndRemoveFromSpaces(int cid, int sid, CFArrayRef array, int seven);
extern CGError SLSAddSurface(int cid, uint32_t wid, uint32_t *outSID);
extern CGError SLSRemoveSurface(int cid, uint32_t wid, uint32_t sid);
extern CGError SLSBindSurface(int cid, uint32_t wid, uint32_t sid, int param1, int param2, unsigned int context_id);
extern CGError SLSSetSurfaceBounds(int cid, uint32_t wid, uint32_t sid, CGRect bounds);
extern CGError SLSSetSurfaceResolution(int cid, uint32_t wid, uint32_t sid, CGFloat scale);
extern CGError SLSSetSurfaceOpacity(int cid, uint32_t wid, uint32_t sid, bool opaque);
extern CGError SLSOrderSurface(int cid, uint32_t wid, uint32_t sid, int mode, uint32_t other);
extern CGError SLSFlushSurface(int cid, uint32_t wid, uint32_t sid, int param);
extern CGError SLSSetSurfaceColorSpace(int cid, uint32_t wid, uint32_t sid, CGColorSpaceRef color_space);

extern void *LayerCreate(uint32_t cid, CGRect bounds);
extern uint32_t LayerGetContextId(void *layer);
extern void LayerSetContents(void *layer, CGImageRef image);
extern void LayerDestroy(void *layer);

enum {
    kOrderOut = 0,
    kOrderFront = 1,
    kLevelPanel = 3,
    kLevelStatus = 25,
    kIconSize = 24,
    kPanelW = 232,
    kPanelH = 50,
};

typedef struct {
    uint32_t wid;
    uint32_t sid;
    void *layer;
    CGContextRef wctx;  // window context, cleared once to avoid stale content
    CGContextRef bmp;   // 2x RGBA bitmap that layer.contents shows
    unsigned char *pixels;
    size_t pixelBytes;
    size_t pw, ph;
    CGColorSpaceRef cs;
    CGRect frame;  // global screen coordinates, origin at top left
} Win;

static int gCid = 0;
static Win gIcon = {0};
static Win gPanel = {0};
static bool gPanelOpen = false;
static bool gDragging = false;
static bool gIconDown = false;
static bool gIconWhite = true;
static bool gQuitDown = false;
static int gValue = 0;
static int gLastApplied = -1;
static CGFloat gScreenW = 1440;
static CGFloat gScreenH = 932;
static CGFloat gMenuBarH = 29;
static FILE *gLog = NULL;
static int gStickySpace = 0;
static CFMachPortRef gEventTap = NULL;
static CFRunLoopSourceRef gEventTapSource = NULL;

#define LOG(...) do { if (gLog) { fprintf(gLog, __VA_ARGS__); fflush(gLog); } } while (0)

// ---- Night Shift helper ----

// CoreBrightness stays out of this process. A short-lived moonshift-cli child
// reads or writes the strength and exits, so the resident footprint does not
// keep CoreBrightness pages or caches after the panel closes.

static bool HelperPath(char *out, size_t size) {
    char exe[PATH_MAX];
    uint32_t exeSize = (uint32_t)sizeof(exe);
    if (_NSGetExecutablePath(exe, &exeSize) != 0) return false;
    char resolved[PATH_MAX];
    if (realpath(exe, resolved) == NULL) return false;
    char *slash = strrchr(resolved, '/');
    if (slash == NULL) return false;
    *slash = '\0';
    int n = snprintf(out, size, "%s/moonshift-cli", resolved);
    return n > 0 && (size_t)n < size;
}

static bool GetPercent(int *percent) {
    char path[PATH_MAX];
    if (!HelperPath(path, sizeof(path))) return false;
    int fds[2];
    if (pipe(fds) != 0) return false;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    char *argv[] = { "moonshift-cli", "--get-percent", NULL };
    pid_t pid = 0;
    int rc = posix_spawn(&pid, path, &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return false;
    }
    char buf[32];
    ssize_t used = 0;
    for (;;) {
        ssize_t r = read(fds[0], buf + used, sizeof(buf) - 1 - (size_t)used);
        if (r <= 0) break;
        used += r;
        if ((size_t)used >= sizeof(buf) - 1) break;
    }
    close(fds[0]);
    if (used <= 0) return false;
    buf[used] = '\0';
    int v = atoi(buf);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    *percent = v;
    LOG("helper get %d pid=%d\n", v, (int)pid);
    return true;
}

static bool ApplyPercent(int percent) {
    char path[PATH_MAX];
    if (!HelperPath(path, sizeof(path))) return false;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    char value[16];
    snprintf(value, sizeof(value), "%d", percent);
    char *argv[] = { "moonshift-cli", "--set", value, NULL };
    pid_t pid = 0;
    int rc = posix_spawn(&pid, path, NULL, NULL, argv, environ);
    LOG("helper set %d rc=%d pid=%d\n", percent, rc, (int)pid);
    return rc == 0;
}

// ---- Windows ----

// The app never becomes active, so WindowServer treats its windows as
// background windows. Both the connection mask and the background mask are
// needed for clicks on the icon and panel to reach the event port. The
// background mask also sends left clicks from other apps; a click outside the
// panel closes it.
static CGEventMask MouseMask(void) {
    return CGEventMaskBit(kCGEventLeftMouseDown) |
           CGEventMaskBit(kCGEventLeftMouseUp) |
           CGEventMaskBit(kCGEventLeftMouseDragged);
}

static bool MakeWindow(Win *w, CGRect frame, int level) {
    uint64_t set_tags = (1ULL << 1) | (1ULL << 3) | (1ULL << 16);  // expose fade, disable shadow, prevent activation
    uint64_t clear_tags = 0;
    CGRect local = { { 0, 0 }, { frame.size.width, frame.size.height } };
    CFTypeRef region = NULL;
    CFTypeRef empty = CGRegionCreateEmptyRegion();
    if (CGSNewRegionWithRect(&local, &region) != kCGErrorSuccess || region == NULL) return false;
    uint32_t wid = 0;
    CGError err = SLSNewWindowWithOpaqueShapeAndContext(gCid, kCGBackingStoreBuffered,
                                                        region, empty, 13 | (1 << 18), &set_tags,
                                                        (float)frame.origin.x, (float)frame.origin.y, 64,
                                                        &wid, NULL);
    CFRelease(region);
    CFRelease(empty);
    LOG("new window level=%d frame=(%.0f,%.0f %.0fx%.0f) err=%d wid=%u\n", level,
        frame.origin.x, frame.origin.y, frame.size.width, frame.size.height, err, wid);
    if (err != kCGErrorSuccess || wid == 0) return false;

    SLSSetWindowResolution(gCid, wid, 2.0f);
    SLSSetWindowTags(gCid, wid, &set_tags, 64);
    SLSClearWindowTags(gCid, wid, &clear_tags, 64);
    SLSSetWindowLevel(gCid, wid, level);
    SLSSetWindowOpacity(gCid, wid, 0);

    // The window context is cleared once. The visible content comes from a
    // CALayer surface, which supports alpha for the menu bar icon.
    CGContextRef wctx = SLWindowContextCreate(gCid, wid, NULL);
    if (wctx != NULL) {
        CGContextClearRect(wctx, local);
        CGContextFlush(wctx);
        CGContextRelease(wctx);
        wctx = NULL;
    }
    void *layer = LayerCreate((uint32_t)gCid, local);
    uint32_t sid = 0;
    if (layer == NULL || SLSAddSurface(gCid, wid, &sid) != kCGErrorSuccess || sid == 0) {
        if (layer != NULL) LayerDestroy(layer);
        if (wctx != NULL) CGContextRelease(wctx);
        SLSReleaseWindow(gCid, wid);
        return false;
    }
    SLSBindSurface(gCid, wid, sid, 0x4, 0, LayerGetContextId(layer));
    SLSSetSurfaceBounds(gCid, wid, sid, local);
    SLSSetSurfaceResolution(gCid, wid, sid, 2.0);
    SLSSetSurfaceOpacity(gCid, wid, sid, false);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    SLSSetSurfaceColorSpace(gCid, wid, sid, cs);
    size_t pw = (size_t)lround(frame.size.width * 2.0);
    size_t ph = (size_t)lround(frame.size.height * 2.0);
    size_t pixelBytes = pw * ph * 4;
    unsigned char *pixels = calloc(1, pixelBytes);
    CGContextRef bmp = pixels != NULL ? CGBitmapContextCreate(pixels, pw, ph, 8, pw * 4, cs,
                                             kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host) : NULL;
    if (bmp == NULL) {
        free(pixels);
        CGColorSpaceRelease(cs);
        SLSRemoveSurface(gCid, wid, sid);
        LayerDestroy(layer);
        if (wctx != NULL) CGContextRelease(wctx);
        SLSReleaseWindow(gCid, wid);
        return false;
    }
    SLSOrderSurface(gCid, wid, sid, kOrderFront, 0);
    SLSFlushSurface(gCid, wid, sid, 0);

    CGContextScaleCTM(bmp, 2.0, 2.0);
    CGContextSetShouldAntialias(bmp, true);

    w->wid = wid;
    w->sid = sid;
    w->layer = layer;
    w->wctx = wctx;
    w->bmp = bmp;
    w->pixels = pixels;
    w->pixelBytes = pixelBytes;
    w->pw = pw;
    w->ph = ph;
    w->cs = cs;
    w->frame = frame;
    return true;
}

static void FlushWindow(Win *w) {
    if (w->bmp == NULL || w->layer == NULL || w->pixels == NULL) return;
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, w->pixels, w->pixelBytes, NULL);
    if (provider == NULL) return;
    CGImageRef img = CGImageCreate(w->pw, w->ph, 8, 32, w->pw * 4, w->cs,
                                   kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Host,
                                   provider, NULL, true, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    if (img == NULL) return;
    LayerSetContents(w->layer, img);
    CGImageRelease(img);
    SLSFlushSurface(gCid, w->wid, w->sid, 0);
}

static CFArrayRef ArrayOfU32(const uint32_t *values, size_t count) {
    CFMutableArrayRef array = CFArrayCreateMutable(NULL, (CFIndex)count, &kCFTypeArrayCallBacks);
    for (size_t i = 0; i < count; i++) {
        CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt32Type, &values[i]);
        CFArrayAppendValue(array, number);
        CFRelease(number);
    }
    return array;
}

// Put the icon window in every user Space, so each desktop's menu bar owns
// a copy that stays with that desktop. A private sticky space keeps the panel
// visible if you switch Space while it is open.
static void AddIconToSpaces(uint32_t wid) {
    CFArrayRef spaces = SLSCopySpaces(gCid, 0x7);
    if (spaces == NULL) return;
    CFArrayRef windows = ArrayOfU32(&wid, 1);
    SLSAddWindowsToSpaces(gCid, windows, spaces);
    LOG("icon in %ld spaces\n", (long)CFArrayGetCount(spaces));
    CFRelease(windows);
    CFRelease(spaces);
}

// Keep the window visible on every Space by moving it to a dedicated space
// shown alongside the normal spaces. This is the same mechanism SketchyBar
// uses for its "sticky" bar.
static void MakeSticky(uint32_t wid) {
    if (gStickySpace == 0) {
        gStickySpace = SLSSpaceCreate(gCid, 1, 0);
        LOG("sticky space=%d\n", gStickySpace);
        if (gStickySpace == 0) return;
        SLSSpaceSetAbsoluteLevel(gCid, gStickySpace, 0);
        uint32_t space = (uint32_t)gStickySpace;
        CFArrayRef spaces = ArrayOfU32(&space, 1);
        SLSShowSpaces(gCid, spaces);
        CFRelease(spaces);
    }
    CFArrayRef windows = ArrayOfU32(&wid, 1);
    SLSSpaceAddWindowsAndRemoveFromSpaces(gCid, gStickySpace, windows, 0x7);
    CFRelease(windows);
}

static void DestroyWindow(Win *w) {
    if (w->wid == 0) return;
    SLSOrderWindow(gCid, w->wid, kOrderOut, 0);
    if (w->sid != 0) SLSRemoveSurface(gCid, w->wid, w->sid);
    if (w->layer != NULL) LayerDestroy(w->layer);
    if (w->bmp != NULL) CGContextRelease(w->bmp);
    if (w->cs != NULL) CGColorSpaceRelease(w->cs);
    free(w->pixels);
    if (w->wctx != NULL) CGContextRelease(w->wctx);
    SLSReleaseWindow(gCid, w->wid);
    memset(w, 0, sizeof(*w));
}

// ---- Drawing ----

// Draw the solid crescent directly into the layer's RGBA pixel buffer. A 4x4
// supersample per pixel gives smooth edges at startup without any CoreGraphics
// path, clip, or curve cache. The shape is white in Dark mode and black in
// Light mode, like the neighboring template status icons.
static void DrawIcon(void) {
    const int W = (int)gIcon.pw, H = (int)gIcon.ph;
    const CGFloat c1x = 12.0, c1y = 12.0;
    const CGFloat mR2 = 8.5 * 8.5, mr2 = 7.24 * 7.24;
    const CGFloat m2x = c1x + 3.27, m2y = c1y + 2.10;
    unsigned char *px = gIcon.pixels;
    const unsigned int ink = gIconWhite ? 255u : 0u;
    for (int row = 0; row < H; row++) {
        for (int col = 0; col < W; col++) {
            int hit = 0;
            for (int sy = 0; sy < 4; sy++) {
                CGFloat y = 24.0 - ((CGFloat)row + ((CGFloat)sy + 0.5) * 0.25) * 0.5;
                for (int sx = 0; sx < 4; sx++) {
                    CGFloat x = ((CGFloat)col + ((CGFloat)sx + 0.5) * 0.25) * 0.5;
                    CGFloat dx = x - c1x, dy = y - c1y;
                    if (dx * dx + dy * dy <= mR2) {
                        CGFloat ex = x - m2x, ey = y - m2y;
                        if (ex * ex + ey * ey > mr2) hit++;
                    }
                }
            }
            unsigned int a = (unsigned int)((hit * 255 + 8) / 16);
            unsigned int v = (ink * a + 127u) / 255u;
            size_t i = ((size_t)row * (size_t)W + (size_t)col) * 4;
            px[i + 0] = (unsigned char)v;
            px[i + 1] = (unsigned char)v;
            px[i + 2] = (unsigned char)v;
            px[i + 3] = (unsigned char)a;
        }
    }
    FlushWindow(&gIcon);
}

static void RefreshTheme(void) {
    bool white = SLSGetAppearanceThemeLegacy() != 0;
    if (white != gIconWhite) {
        gIconWhite = white;
        DrawIcon();
        LOG("theme changed white=%d\n", (int)white);
    }
}

static void OnThemeChanged(CFNotificationCenterRef center, void *observer, CFStringRef name,
                           const void *object, CFDictionaryRef info) {
    (void)center;
    (void)observer;
    (void)name;
    (void)object;
    (void)info;
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{
        RefreshTheme();
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());
}

static void AddRoundedRect(CGContextRef ctx, CGRect r, CGFloat radius) {
    CGFloat x0 = CGRectGetMinX(r), x1 = CGRectGetMaxX(r);
    CGFloat y0 = CGRectGetMinY(r), y1 = CGRectGetMaxY(r);
    CGContextMoveToPoint(ctx, x0 + radius, y0);
    CGContextAddLineToPoint(ctx, x1 - radius, y0);
    CGContextAddArcToPoint(ctx, x1, y0, x1, y0 + radius, radius);
    CGContextAddLineToPoint(ctx, x1, y1 - radius);
    CGContextAddArcToPoint(ctx, x1, y1, x1 - radius, y1, radius);
    CGContextAddLineToPoint(ctx, x0 + radius, y1);
    CGContextAddArcToPoint(ctx, x0, y1, x0, y1 - radius, radius);
    CGContextAddLineToPoint(ctx, x0, y0 + radius);
    CGContextAddArcToPoint(ctx, x0, y0, x0 + radius, y0, radius);
    CGContextClosePath(ctx);
}

// One path for the capsule body and its top-center hump, so the fill and
// border have no seam where the hump meets the body.
static void AddPanelPath(CGContextRef ctx) {
    const CGFloat left = 6.0, right = kPanelW - 6.0;
    const CGFloat bottom = 2.0, top = 39.0, radius = 10.5;
    const CGFloat humpLeft = 103.0, humpRight = 129.0, apexX = 116.0, apexY = 49.0;
    CGContextMoveToPoint(ctx, left + radius, top);
    CGContextAddLineToPoint(ctx, humpLeft, top);
    CGContextAddCurveToPoint(ctx, humpLeft + 5.0, top + 1.0, apexX - 4.0, apexY - 1.0, apexX, apexY);
    CGContextAddCurveToPoint(ctx, apexX + 4.0, apexY - 1.0, humpRight - 5.0, top + 1.0, humpRight, top);
    CGContextAddLineToPoint(ctx, right - radius, top);
    CGContextAddArcToPoint(ctx, right, top, right, top - radius, radius);
    CGContextAddLineToPoint(ctx, right, bottom + radius);
    CGContextAddArcToPoint(ctx, right, bottom, right - radius, bottom, radius);
    CGContextAddLineToPoint(ctx, left + radius, bottom);
    CGContextAddArcToPoint(ctx, left, bottom, left, bottom + radius, radius);
    CGContextAddLineToPoint(ctx, left, top - radius);
    CGContextAddArcToPoint(ctx, left, top, left + radius, top, radius);
    CGContextClosePath(ctx);
}

static void DrawPanel(void) {
    if (gPanel.bmp == NULL) return;
    CGContextRef ctx = gPanel.bmp;
    const CGFloat W = kPanelW, H = kPanelH;
    CGContextClearRect(ctx, CGRectMake(0, 0, W, H));

    const CGFloat locs[2] = { 0.0, 1.0 };

    // Dark capsule with a subtle vertical gradient, translucent over blur.
    CGContextSaveGState(ctx);
    AddPanelPath(ctx);
    CGContextClip(ctx);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGFloat bg[8] = { 40/255.0, 40/255.0, 40/255.0, 0.90,
                      49/255.0, 49/255.0, 49/255.0, 0.90 };
    CGGradientRef bgGrad = CGGradientCreateWithColorComponents(cs, bg, locs, 2);
    CGContextDrawLinearGradient(ctx, bgGrad, CGPointMake(0, 2.0), CGPointMake(0, 49.0), 0);
    CGGradientRelease(bgGrad);
    CGColorSpaceRelease(cs);
    CGContextRestoreGState(ctx);
    AddPanelPath(ctx);
    CGContextSetRGBStrokeColor(ctx, 150/255.0, 150/255.0, 150/255.0, 0.35);
    CGContextSetLineWidth(ctx, 0.7);
    CGContextStrokePath(ctx);

    const CGFloat cy = 20.5;
    const CGFloat trackStart = 47.0, trackEnd = 204.0;

    // Track: thin rounded gray bar
    const CGFloat trackH = 2.6;
    CGContextSetRGBFillColor(ctx, 108/255.0, 108/255.0, 108/255.0, 0.95);
    AddRoundedRect(ctx, CGRectMake(trackStart, cy - trackH / 2.0, trackEnd - trackStart, trackH), trackH / 2.0);
    CGContextFillPath(ctx);

    // Knob: large gray circle
    CGFloat frac = (CGFloat)gValue / 100.0;
    CGFloat kx = trackStart + (trackEnd - trackStart) * frac;
    const CGFloat kr = 9.8;
    CGRect knob = CGRectMake(kx - kr, cy - kr, kr * 2.0, kr * 2.0);
    CGContextSaveGState(ctx);
    CGContextAddEllipseInRect(ctx, knob);
    CGContextClip(ctx);
    cs = CGColorSpaceCreateDeviceRGB();
    CGFloat kc[8] = { 146/255.0, 146/255.0, 146/255.0, 1.0,
                      172/255.0, 172/255.0, 172/255.0, 1.0 };
    CGGradientRef kGrad = CGGradientCreateWithColorComponents(cs, kc, locs, 2);
    CGContextDrawLinearGradient(ctx, kGrad, CGPointMake(kx, cy - kr), CGPointMake(kx, cy + kr), 0);
    CGGradientRelease(kGrad);
    CGColorSpaceRelease(cs);
    CGContextRestoreGState(ctx);
    CGContextSetRGBStrokeColor(ctx, 1, 1, 1, 0.22);
    CGContextSetLineWidth(ctx, 0.7);
    CGContextStrokeEllipseInRect(ctx, CGRectInset(knob, 0.35, 0.35));

    // Round light button with an X (Quit)
    const CGFloat bx = 26.0, br = 9.5;
    CGRect btn = CGRectMake(bx - br, cy - br, br * 2.0, br * 2.0);
    CGContextSaveGState(ctx);
    CGContextAddEllipseInRect(ctx, btn);
    CGContextClip(ctx);
    cs = CGColorSpaceCreateDeviceRGB();
    CGFloat bc[8] = { 186/255.0, 186/255.0, 186/255.0, 1.0,
                      207/255.0, 207/255.0, 207/255.0, 1.0 };
    CGGradientRef bGrad = CGGradientCreateWithColorComponents(cs, bc, locs, 2);
    CGContextDrawLinearGradient(ctx, bGrad, CGPointMake(bx, cy - br), CGPointMake(bx, cy + br), 0);
    CGGradientRelease(bGrad);
    CGColorSpaceRelease(cs);
    CGContextRestoreGState(ctx);
    CGContextSetRGBStrokeColor(ctx, 1, 1, 1, 0.28);
    CGContextSetLineWidth(ctx, 0.7);
    CGContextStrokeEllipseInRect(ctx, CGRectInset(btn, 0.35, 0.35));
    CGContextSetRGBStrokeColor(ctx, 38/255.0, 38/255.0, 38/255.0, 1.0);
    CGContextSetLineWidth(ctx, 1.6);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    const CGFloat xr = 3.2;
    CGContextMoveToPoint(ctx, bx - xr, cy - xr);
    CGContextAddLineToPoint(ctx, bx + xr, cy + xr);
    CGContextMoveToPoint(ctx, bx - xr, cy + xr);
    CGContextAddLineToPoint(ctx, bx + xr, cy - xr);
    CGContextStrokePath(ctx);

    FlushWindow(&gPanel);
}

// ---- Panel logic ----

static CGRect SliderHitRect(void) { return CGRectMake(40.0, 6.0, 180.0, 29.0); }
static CGRect QuitRect(void) { return CGRectMake(14.0, 8.0, 24.0, 25.0); }

static CGPoint ToLocal(const Win *w, CGPoint screen) {
    // Local coordinates use a bottom-left origin, as CoreGraphics does.
    return (CGPoint){ screen.x - w->frame.origin.x, w->frame.origin.y + w->frame.size.height - screen.y };
}

static bool InsideRect(CGRect r, CGPoint p) {
    return p.x >= CGRectGetMinX(r) && p.x <= CGRectGetMaxX(r) &&
           p.y >= CGRectGetMinY(r) && p.y <= CGRectGetMaxY(r);
}

static void UpdateValueFromLocalX(CGFloat lx) {
    CGFloat frac = (lx - 47.0) / 157.0;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    int v = (int)lround(frac * 100.0);
    if (v != gValue) {
        gValue = v;
        DrawPanel();
    }
}

static void CommitValue(void) {
    if (gValue == gLastApplied) return;
    bool ok = ApplyPercent(gValue);
    LOG("commit value=%d ok=%d\n", gValue, ok);
    if (ok) gLastApplied = gValue;
}

static void EnsureEventTap(void);

static void ClosePanel(void) {
    if (!gPanelOpen) return;
    gPanelOpen = false;
    gDragging = false;
    gQuitDown = false;
    if (gEventTap != NULL) CGEventTapEnable(gEventTap, false);
    DestroyWindow(&gPanel);
    malloc_zone_pressure_relief(NULL, 0);
    LOG("panel closed\n");
}

static void OpenPanel(void) {
    if (gPanelOpen) return;
    CGFloat px = gIcon.frame.origin.x + kIconSize / 2.0 - kPanelW / 2.0;
    if (px < 4.0) px = 4.0;
    if (px + kPanelW > gScreenW - 4.0) px = gScreenW - kPanelW - 4.0;
    CGRect frame = { { px, gMenuBarH - 1.0 }, { kPanelW, kPanelH } };
    if (!MakeWindow(&gPanel, frame, kLevelPanel)) return;
    MakeSticky(gPanel.wid);
    int pct = 0;
    if (GetPercent(&pct)) {
        gValue = pct;
        gLastApplied = pct;
    } else {
        gValue = 0;
        gLastApplied = -1;
    }
    DrawPanel();
    SLSOrderWindow(gCid, gPanel.wid, kOrderFront, 0);
    gPanelOpen = true;
    EnsureEventTap();
    if (gEventTap != NULL) CGEventTapEnable(gEventTap, true);
    LOG("panel opened value=%d tap=%d\n", gValue, gEventTap != NULL);
}

// Optional: if the app is trusted for Accessibility, an active event tap
// adds the keyboard controls (Esc closes, Return commits, arrow keys step).
// Clicking outside the panel closes it without a tap. Without permission no
// tap is created and nothing is added to the run loop.
static void AdjustValue(int delta) {
    int v = gValue + delta;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v == gValue) return;
    gValue = v;
    DrawPanel();
}

static CGEventRef OnTap(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *user) {
    (void)proxy;
    (void)user;
    if (type == kCGEventTapDisabledByTimeout) {
        if (gEventTap != NULL) CGEventTapEnable(gEventTap, true);
        return event;
    }
    if (type == kCGEventTapDisabledByUserInput) return event;
    if (!gPanelOpen) return event;  // tap is disabled when closed
    if (type == kCGEventLeftMouseDown || type == kCGEventRightMouseDown || type == kCGEventOtherMouseDown) {
        CGPoint p = CGEventGetLocation(event);
        if (!InsideRect(gPanel.frame, p) && !InsideRect(gIcon.frame, p)) ClosePanel();
        return event;
    }
    if (type == kCGEventKeyDown) {
        int code = (int)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
        switch (code) {
            case 53: ClosePanel(); return NULL;                 // Escape
            case 36: case 76: CommitValue(); return NULL;      // Return, keypad Enter
            case 123: case 125: AdjustValue(-1); return NULL;  // Left, Down
            case 124: case 126: AdjustValue(+1); return NULL;  // Right, Up
            default: break;
        }
    }
    return event;
}

static void EnsureEventTap(void) {
    if (gEventTap != NULL || !CGPreflightPostEventAccess()) return;
    CGEventMask mask = CGEventMaskBit(kCGEventLeftMouseDown) |
                       CGEventMaskBit(kCGEventRightMouseDown) |
                       CGEventMaskBit(kCGEventOtherMouseDown) |
                       CGEventMaskBit(kCGEventKeyDown);
    // Active tap: only created when the app is trusted for Accessibility.
    // The keys it handles are swallowed while the panel is open.
    CFMachPortRef tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
                                         kCGEventTapOptionDefault, mask, OnTap, NULL);
    if (tap == NULL) return;
    CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(NULL, tap, 0);
    if (source == NULL) {
        CFRelease(tap);
        return;
    }
    gEventTap = tap;
    gEventTapSource = source;
    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
    CGEventTapEnable(tap, false);
    LOG("event tap ready\n");
}

static void TogglePanel(void) {
    if (gPanelOpen) ClosePanel();
    else OpenPanel();
}

static CGFloat ClampIconX(CGFloat x) {
    if (x < 8.0) x = 8.0;
    if (x > gScreenW - kIconSize - 8.0) x = gScreenW - kIconSize - 8.0;
    return x;
}

static void HandleDown(CGPoint p) {
    LOG("down %.1f,%.1f\n", p.x, p.y);
    if (InsideRect(gIcon.frame, p)) {
        gIconDown = true;
        return;
    }
    if (!gPanelOpen) return;
    CGPoint l = ToLocal(&gPanel, p);
    if (l.x < 0.0 || l.y < 0.0 || l.x > kPanelW || l.y > kPanelH) {
        ClosePanel();
        return;
    }
    if (InsideRect(SliderHitRect(), l)) {
        gDragging = true;
        UpdateValueFromLocalX(l.x);
    } else if (InsideRect(QuitRect(), l)) {
        gQuitDown = true;
    }
}

static void HandleDragged(CGPoint p) {
    if (!gDragging || !gPanelOpen) return;
    CGPoint l = ToLocal(&gPanel, p);
    UpdateValueFromLocalX(l.x);
}

static void HandleUp(CGPoint p) {
    LOG("up %.1f,%.1f\n", p.x, p.y);
    if (gIconDown) {
        gIconDown = false;
        if (InsideRect(gIcon.frame, p)) TogglePanel();
        return;
    }
    if (gQuitDown) {
        gQuitDown = false;
        if (gPanelOpen) {
            CGPoint l = ToLocal(&gPanel, p);
            if (InsideRect(QuitRect(), l)) {
                LOG("quit\n");
                ClosePanel();
                DestroyWindow(&gIcon);
                exit(0);
            }
        }
        return;
    }
    if (gDragging && gPanelOpen) {
        gDragging = false;
        CGPoint l = ToLocal(&gPanel, p);
        UpdateValueFromLocalX(l.x);
        CommitValue();
    }
}

static void OnEventPort(CFMachPortRef port, void *message, CFIndex size, void *context) {
    (void)port;
    (void)message;
    (void)size;
    (void)context;
    for (;;) {
        CGEventRef event = SLEventCreateNextEvent(gCid);
        if (event == NULL) break;
        CGEventType type = CGEventGetType(event);
        CGPoint p = CGEventGetLocation(event);
        LOG("event type=%d at %.1f,%.1f\n", (int)type, p.x, p.y);
        if (type == kCGEventLeftMouseDown) HandleDown(p);
        else if (type == kCGEventLeftMouseDragged) HandleDragged(p);
        else if (type == kCGEventLeftMouseUp) HandleUp(p);
        CFRelease(event);
    }
}

// ---- Icon placement ----

static CGFloat ChooseIconX(void) {
    // Fixed slot: immediately left of the status cluster at normal spacing
    // (940 on a 1440 wide screen). Edit this offset to pin it elsewhere.
    return ClampIconX(gScreenW - 500.0);
}

int main(void) {
    signal(SIGCHLD, SIG_IGN);
    // One menu bar icon only: a second instance exits at once.
    int lockFD = open("/tmp/dev.moonshift.app.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (lockFD >= 0 && flock(lockFD, LOCK_EX | LOCK_NB) != 0) return 0;

    const char *logPath = getenv("MOONSHIFT_LOG");
    if (logPath != NULL && *logPath != '\0') gLog = fopen(logPath, "a");

    gCid = SLSMainConnectionID();
    CGRect screen = CGDisplayBounds(CGMainDisplayID());
    gScreenW = screen.size.width;
    gScreenH = screen.size.height;
    uint32_t mbh = 0;
    if (SLSGetDisplayMenubarHeight(CGMainDisplayID(), &mbh) == kCGErrorSuccess && mbh > 0 && mbh < 80) {
        gMenuBarH = (CGFloat)mbh;
    }
    gIconWhite = SLSGetAppearanceThemeLegacy() != 0;
    LOG("start cid=%d screen=%.0fx%.0f menubar=%.0f white=%d\n", gCid, gScreenW, gScreenH, gMenuBarH, (int)gIconWhite);

    CGFloat iconX = ChooseIconX();
    CGFloat iconY = floor((gMenuBarH - kIconSize) / 2.0);
    if (iconY < 0) iconY = 0;
    CGRect iconFrame = { { iconX, iconY }, { kIconSize, kIconSize } };
    if (!MakeWindow(&gIcon, iconFrame, kLevelStatus)) return 1;
    AddIconToSpaces(gIcon.wid);
    DrawIcon();
    SLSOrderWindow(gCid, gIcon.wid, kOrderFront, 0);
    CGError maskErr = SLSSetEventMask(gCid, MouseMask());
    CGError bgMaskErr = SLSSetBackgroundEventMask(gCid, (int)MouseMask());
    LOG("connection mask err=%d bg=%d\n", maskErr, bgMaskErr);

    mach_port_t eventPort = MACH_PORT_NULL;
    CGError portErr = SLSGetEventPort(gCid, &eventPort);
    if (portErr == kCGErrorSuccess && eventPort != MACH_PORT_NULL) {
        CFMachPortRef machPort = CFMachPortCreateWithPort(NULL, eventPort, OnEventPort, NULL, false);
        if (machPort != NULL) {
            CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(NULL, machPort, 0);
            if (source != NULL) {
                CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
                CFRelease(source);
            }
            CFRelease(machPort);
        }
    }

    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), NULL,
        OnThemeChanged, CFSTR("AppleInterfaceThemeChangedNotification"), NULL,
        CFNotificationSuspensionBehaviorDeliverImmediately);

    LOG("ready icon x=%.0f wid=%u portErr=%d\n", iconX, gIcon.wid, portErr);
    CFRunLoopRun();
    return 0;
}

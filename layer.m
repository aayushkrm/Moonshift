// Layer helper: a CALayer hosted by a CAContext, bound to an SLS window surface.
// Only QuartzCore and libobjc are used. No AppKit, no Foundation headers.
#include <CoreGraphics/CoreGraphics.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdlib.h>

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

typedef struct {
    id ctx;
    id layer;
} Layer;

static SEL S(const char *name) { return sel_registerName(name); }

void *LayerCreate(uint32_t cid, CGRect bounds) {
    Class layerClass = objc_getClass("CALayer");
    Class contextClass = objc_getClass("CAContext");
    if (layerClass == Nil || contextClass == Nil) return NULL;

    void *pool = objc_autoreleasePoolPush();
    id layer = ((id (*)(id, SEL))objc_msgSend)((id)layerClass, S("alloc"));
    layer = ((id (*)(id, SEL))objc_msgSend)(layer, S("init"));
    if (layer == nil) {
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    ((void (*)(id, SEL, CGPoint))objc_msgSend)(layer, S("setAnchorPoint:"), CGPointZero);
    ((void (*)(id, SEL, CGPoint))objc_msgSend)(layer, S("setPosition:"), CGPointZero);
    ((void (*)(id, SEL, CGRect))objc_msgSend)(layer, S("setBounds:"), bounds);
    ((void (*)(id, SEL, CGFloat))objc_msgSend)(layer, S("setContentsScale:"), (CGFloat)2.0);
    ((void (*)(id, SEL, BOOL))objc_msgSend)(layer, S("setOpaque:"), NO);
    ((void (*)(id, SEL, BOOL))objc_msgSend)(layer, S("setGeometryFlipped:"), NO);
    ((void (*)(id, SEL, BOOL))objc_msgSend)(layer, S("setMasksToBounds:"), NO);

    id ctx = ((id (*)(id, SEL, uint32_t, id))objc_msgSend)((id)contextClass,
                                                          S("contextWithCGSConnection:options:"),
                                                          cid, nil);
    if (ctx == nil) {
        ((void (*)(id, SEL))objc_msgSend)(layer, S("release"));
        objc_autoreleasePoolPop(pool);
        return NULL;
    }
    ((void (*)(id, SEL, id))objc_msgSend)(ctx, S("setLayer:"), layer);
    ((id (*)(id, SEL))objc_msgSend)(ctx, S("retain"));

    Layer *result = calloc(1, sizeof(Layer));
    result->ctx = ctx;
    result->layer = layer;
    objc_autoreleasePoolPop(pool);
    return result;
}

uint32_t LayerGetContextId(void *handle) {
    Layer *l = handle;
    if (l == NULL) return 0;
    return ((uint32_t (*)(id, SEL))objc_msgSend)(l->ctx, S("contextId"));
}

void LayerSetContents(void *handle, CGImageRef image) {
    Layer *l = handle;
    if (l == NULL) return;
    void *pool = objc_autoreleasePoolPush();
    Class transaction = objc_getClass("CATransaction");
    if (transaction != Nil) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)((id)transaction, S("setDisableActions:"), YES);
    }
    ((void (*)(id, SEL, CGFloat))objc_msgSend)(l->layer, S("setContentsScale:"), (CGFloat)2.0);
    ((void (*)(id, SEL, id))objc_msgSend)(l->layer, S("setContents:"), (id)image);
    if (transaction != Nil) {
        ((void (*)(id, SEL))objc_msgSend)((id)transaction, S("flush"));
    }
    objc_autoreleasePoolPop(pool);
}

void LayerDestroy(void *handle) {
    Layer *l = handle;
    if (l == NULL) return;
    void *pool = objc_autoreleasePoolPush();
    ((void (*)(id, SEL, id))objc_msgSend)(l->ctx, S("setLayer:"), nil);
    ((void (*)(id, SEL))objc_msgSend)(l->ctx, S("invalidate"));
    ((void (*)(id, SEL))objc_msgSend)(l->ctx, S("release"));
    ((void (*)(id, SEL))objc_msgSend)(l->layer, S("release"));
    objc_autoreleasePoolPop(pool);
    free(l);
}

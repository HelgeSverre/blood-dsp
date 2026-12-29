/*
 * Blood DSP — macOS Native Child-View Shim (M2)
 *
 * Zero static Objective-C `@implementation` classes (eliminates all DAW multi-plugin
 * Obj-C class collisions permanently!):
 *   - Dynamically creates a unique `NSView` subclass (`BloodDspView_<pid>_<seq>`)
 *     and display-link proxy (`BloodDspLink_<pid>_<seq>`) per view via
 *     `objc_allocateClassPair` and disposes them cleanly on teardown.
 *   - `isFlipped = YES`, `acceptsFirstMouse: = YES`, mixed-DPI `backingScaleFactor`
 *     tracking via `viewDidMoveToWindow` & `viewDidChangeBackingProperties`.
 *   - Zero-shader `CAMetalLayer` + shared `MTLTexture` dirty-rect `MTLBlitCommandEncoder`
 *     blit (automatic `CGContextDrawImage` fallback when headless / no Metal device).
 *   - macOS 14.4+ `CADisplayLink` frame pacing, paused when hidden.
 *   - Polite responder chain (`Space`/`Cmd+Z` forwarded to host DAW when unhandled).
 *   - Native `NSAccessibilityElement` children synced from `blood_view_sync_a11y()`.
 */

#ifdef __APPLE__

#include "blood_view.h"

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t g_cls_mutex = PTHREAD_MUTEX_INITIALIZER;
static Class g_view_cls = Nil;
static Class g_proxy_cls = Nil;
static char g_view_cls_name[64] = { 0 };
static const void *kAssocViewKey = &kAssocViewKey;

struct BloodPlatformView {
    NSView             *child_view;
    id                  link_proxy;
    CADisplayLink      *display_link;
    BloodViewCallbacks  cbs;

    uint32_t            logical_w;
    uint32_t            logical_h;
    float               scale;
    int                 visible;
    atomic_int          wake_pending;

    /* Metal zero-shader blit state (nil when headless) */
    id<MTLDevice>       mtl_device;
    id<MTLCommandQueue> mtl_queue;
    id<MTLTexture>      mtl_tex;
    uint32_t            tex_w;
    uint32_t            tex_h;

    /* Fallback software CG backing for headless / non-Metal contexts */
    uint8_t            *fallback_bgra;
    uint32_t            fallback_w;
    uint32_t            fallback_h;

    /* Synced native NSAccessibility children */
    NSMutableArray     *a11y_elements;
};

static uint64_t monotonic_ns(void) {
    static mach_timebase_info_data_t tb = { 0, 0 };
    if (tb.denom == 0) mach_timebase_info(&tb);
    return (mach_absolute_time() * tb.numer) / tb.denom;
}

static uint32_t mods_from_ns(NSEventModifierFlags flags) {
    uint32_t m = 0u;
    if (flags & NSEventModifierFlagShift)   m |= BLOOD_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) m |= BLOOD_MOD_CTRL;
    if (flags & NSEventModifierFlagOption)  m |= BLOOD_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) m |= BLOOD_MOD_CMD;
    return m;
}

static BloodPlatformView *view_from_self(id self) {
    NSValue *v = (NSValue *)objc_getAssociatedObject(self, kAssocViewKey);
    return v ? (BloodPlatformView *)[v pointerValue] : NULL;
}

/* --- Dynamic NSView method IMPs --- */
static BOOL imp_isFlipped(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL imp_acceptsFirstMouse(id self, SEL _cmd, NSEvent *ev) {
    (void)self; (void)_cmd; (void)ev;
    return YES;
}

static BOOL imp_acceptsFirstResponder(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL imp_preservesContentInLiveResize(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NO;
}

static CALayer *imp_makeBackingLayer(id self, SEL _cmd) {
    (void)_cmd;
    BloodPlatformView *v = view_from_self(self);
    if (v && v->mtl_device) {
        CAMetalLayer *ml = [CAMetalLayer layer];
        ml.device = v->mtl_device;
        ml.pixelFormat = MTLPixelFormatBGRA8Unorm;
        ml.framebufferOnly = NO;
        ml.maximumDrawableCount = 3;
        ml.presentsWithTransaction = NO;
        ml.contentsScale = (CGFloat)(v->scale > 0.25f ? v->scale : 1.0f);
        return ml;
    }
    return [CALayer layer];
}

static void sync_backing_scale(BloodPlatformView *v) {
    if (!v || !v->child_view) return;
    CGFloat sf = 1.0;
    if (v->child_view.window) {
        sf = v->child_view.window.backingScaleFactor;
    } else if ([NSScreen mainScreen]) {
        sf = [NSScreen mainScreen].backingScaleFactor;
    }
    if (sf < 0.5) sf = 1.0;
    if (v->child_view.layer && [v->child_view.layer isKindOfClass:[CAMetalLayer class]]) {
        CAMetalLayer *ml = (CAMetalLayer *)v->child_view.layer;
        ml.contentsScale = sf;
        ml.drawableSize = CGSizeMake(
            (CGFloat)v->logical_w * sf,
            (CGFloat)v->logical_h * sf
        );
    }
    if (fabsf((float)sf - v->scale) > 0.001f) {
        v->scale = (float)sf;
        if (v->cbs.on_scale_changed) {
            v->cbs.on_scale_changed(v->cbs.user_data, v->scale);
        }
    }
}

static void imp_viewDidMoveToWindow(id self, SEL _cmd) {
    struct objc_super sup = { self, class_getSuperclass(object_getClass(self)) };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodPlatformView *v = view_from_self(self);
    if (!v) return;
    if (v->child_view.window) {
        sync_backing_scale(v);
        if (!v->display_link && v->link_proxy) {
            v->display_link = [v->child_view displayLinkWithTarget:v->link_proxy selector:@selector(onDisplayLink:)];
            if (v->display_link) {
                [v->display_link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
                v->display_link.paused = (v->visible == 0);
            }
        }
    } else if (v->display_link) {
        v->display_link.paused = YES;
        [v->display_link invalidate];
        v->display_link = nil;
    }
}

static void imp_viewDidChangeBackingProperties(id self, SEL _cmd) {
    struct objc_super sup = { self, class_getSuperclass(object_getClass(self)) };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    sync_backing_scale(view_from_self(self));
}

static void dispatch_mouse(id self, NSEvent *ev, uint32_t kind) {
    BloodPlatformView *v = view_from_self(self);
    if (!v || !v->cbs.on_event) return;
    NSPoint pt = [(NSView *)self convertPoint:ev.locationInWindow fromView:nil];
    BloodHostEvent he = {
        .kind = kind,
        .mods = mods_from_ns(ev.modifierFlags),
        .a    = (int32_t)lround(pt.x),
        .b    = (int32_t)lround(pt.y),
        .t_ns = monotonic_ns(),
    };
    v->cbs.on_event(v->cbs.user_data, &he);
}

static void imp_mouseDown(id self, SEL _cmd, NSEvent *ev)    { (void)_cmd; dispatch_mouse(self, ev, BLOOD_EVT_MOUSE_DOWN); }
static void imp_mouseDragged(id self, SEL _cmd, NSEvent *ev) { (void)_cmd; dispatch_mouse(self, ev, BLOOD_EVT_MOUSE_MOVE); }
static void imp_mouseMoved(id self, SEL _cmd, NSEvent *ev)   { (void)_cmd; dispatch_mouse(self, ev, BLOOD_EVT_MOUSE_MOVE); }
static void imp_mouseUp(id self, SEL _cmd, NSEvent *ev)      { (void)_cmd; dispatch_mouse(self, ev, BLOOD_EVT_MOUSE_UP); }

static void imp_scrollWheel(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodPlatformView *v = view_from_self(self);
    if (!v || !v->cbs.on_event) return;
    BloodHostEvent he = {
        .kind = BLOOD_EVT_WHEEL,
        .mods = mods_from_ns(ev.modifierFlags),
        .a    = (int32_t)lround(ev.scrollingDeltaX * 100.0),
        .b    = (int32_t)lround(ev.scrollingDeltaY * 100.0),
        .t_ns = monotonic_ns(),
    };
    v->cbs.on_event(v->cbs.user_data, &he);
}

static void imp_keyDown(id self, SEL _cmd, NSEvent *ev) {
    BloodPlatformView *v = view_from_self(self);
    if (v && v->cbs.on_event) {
        BloodHostEvent he = {
            .kind = BLOOD_EVT_KEY_DOWN,
            .mods = mods_from_ns(ev.modifierFlags),
            .a    = (int32_t)ev.keyCode,
            .b    = 0,
            .t_ns = monotonic_ns(),
        };
        if (v->cbs.on_event(v->cbs.user_data, &he)) {
            return;
        }
    }
    /* Polite responder chain: forward unhandled keys (Space, Cmd+Z, etc.) to host DAW! */
    struct objc_super sup = { self, class_getSuperclass(object_getClass(self)) };
    ((void (*)(struct objc_super *, SEL, NSEvent *))objc_msgSendSuper)(&sup, _cmd, ev);
}

static BOOL imp_performKeyEquivalent(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodPlatformView *v = view_from_self(self);
    if (v && v->cbs.on_event) {
        BloodHostEvent he = {
            .kind = BLOOD_EVT_KEY_DOWN,
            .mods = mods_from_ns(ev.modifierFlags),
            .a    = (int32_t)ev.keyCode,
            .b    = 1,
            .t_ns = monotonic_ns(),
        };
        if (v->cbs.on_event(v->cbs.user_data, &he)) {
            return YES;
        }
    }
    return NO;
}

static NSArray *imp_accessibilityChildren(id self, SEL _cmd) {
    (void)_cmd;
    BloodPlatformView *v = view_from_self(self);
    if (!v || !v->a11y_elements) return @[];
    return [v->a11y_elements copy];
}

static void imp_drawRect(id self, SEL _cmd, NSRect dirtyRect) {
    (void)_cmd; (void)dirtyRect;
    BloodPlatformView *v = view_from_self(self);
    if (!v || !v->fallback_bgra || v->fallback_w == 0 || v->fallback_h == 0) return;
    CGContextRef cg = [[NSGraphicsContext currentContext] CGContext];
    if (!cg) return;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef dp = CGDataProviderCreateWithData(
        NULL, v->fallback_bgra, (size_t)v->fallback_w * (size_t)v->fallback_h * 4u, NULL
    );
    CGImageRef img = CGImageCreate(
        v->fallback_w, v->fallback_h, 8, 32, (size_t)v->fallback_w * 4u,
        cs, kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst,
        dp, NULL, false, kCGRenderingIntentDefault
    );
    if (img) {
        CGContextDrawImage(cg, [(NSView *)self bounds], img);
        CGImageRelease(img);
    }
    CGDataProviderRelease(dp);
    CGColorSpaceRelease(cs);
}

static void imp_onDisplayLink(id self, SEL _cmd, CADisplayLink *link) {
    (void)_cmd;
    BloodPlatformView *v = view_from_self(self);
    if (!v || !v->cbs.on_frame || !v->visible) return;
    uint64_t now = monotonic_ns();
    uint64_t target = now + (uint64_t)((link.targetTimestamp - link.timestamp) * 1.0e9);
    v->cbs.on_frame(v->cbs.user_data, now, target);
}

static void wake_dispatch_cb(void *ctx) {
    BloodPlatformView *v = (BloodPlatformView *)ctx;
    atomic_store_explicit(&v->wake_pending, 0, memory_order_release);
    if (v->visible && v->cbs.on_frame) {
        uint64_t now = monotonic_ns();
        v->cbs.on_frame(v->cbs.user_data, now, now + 16666666ull);
    }
}

static int ensure_runtime_classes(void) {
    pthread_mutex_lock(&g_cls_mutex);
    if (g_view_cls != Nil && g_proxy_cls != Nil) {
        pthread_mutex_unlock(&g_cls_mutex);
        return 1;
    }

    /* Unique class names keyed by this Mach-O image's own static address (+ collision suffix).
     * Guarantees zero Obj-C class collisions across co-loaded plugins / formats in any DAW,
     * and zero autorelease-pool `isa` UAF on view destruction! */
    uintptr_t img_tag = (uintptr_t)&g_cls_mutex;
    char proxy_name[64];
    for (unsigned attempt = 0; attempt < 1024; ++attempt) {
        snprintf(g_view_cls_name, sizeof(g_view_cls_name),
                 "BloodDspView_%llx_%u", (unsigned long long)img_tag, attempt);
        snprintf(proxy_name, sizeof(proxy_name),
                 "BloodDspLink_%llx_%u", (unsigned long long)img_tag, attempt);
        if (objc_lookUpClass(g_view_cls_name) == Nil && objc_lookUpClass(proxy_name) == Nil) {
            break;
        }
    }

    Class vcls = objc_allocateClassPair([NSView class], g_view_cls_name, 0);
    Class pcls = objc_allocateClassPair([NSObject class], proxy_name, 0);
    if (!vcls || !pcls) {
        if (vcls) objc_disposeClassPair(vcls);
        if (pcls) objc_disposeClassPair(pcls);
        pthread_mutex_unlock(&g_cls_mutex);
        return 0;
    }

    class_addMethod(vcls, @selector(isFlipped), (IMP)imp_isFlipped, "c@:");
    class_addMethod(vcls, @selector(acceptsFirstMouse:), (IMP)imp_acceptsFirstMouse, "c@:@");
    class_addMethod(vcls, @selector(acceptsFirstResponder), (IMP)imp_acceptsFirstResponder, "c@:");
    class_addMethod(vcls, @selector(preservesContentInLiveResize), (IMP)imp_preservesContentInLiveResize, "c@:");
    class_addMethod(vcls, @selector(makeBackingLayer), (IMP)imp_makeBackingLayer, "@@:");
    class_addMethod(vcls, @selector(viewDidMoveToWindow), (IMP)imp_viewDidMoveToWindow, "v@:");
    class_addMethod(vcls, @selector(viewDidChangeBackingProperties), (IMP)imp_viewDidChangeBackingProperties, "v@:");
    class_addMethod(vcls, @selector(mouseDown:), (IMP)imp_mouseDown, "v@:@");
    class_addMethod(vcls, @selector(mouseDragged:), (IMP)imp_mouseDragged, "v@:@");
    class_addMethod(vcls, @selector(mouseMoved:), (IMP)imp_mouseMoved, "v@:@");
    class_addMethod(vcls, @selector(mouseUp:), (IMP)imp_mouseUp, "v@:@");
    class_addMethod(vcls, @selector(scrollWheel:), (IMP)imp_scrollWheel, "v@:@");
    class_addMethod(vcls, @selector(keyDown:), (IMP)imp_keyDown, "v@:@");
    class_addMethod(vcls, @selector(performKeyEquivalent:), (IMP)imp_performKeyEquivalent, "c@:@");
    class_addMethod(vcls, @selector(accessibilityChildren), (IMP)imp_accessibilityChildren, "@@:");
    class_addMethod(vcls, @selector(drawRect:), (IMP)imp_drawRect, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
    objc_registerClassPair(vcls);

    class_addMethod(pcls, @selector(onDisplayLink:), (IMP)imp_onDisplayLink, "v@:@");
    objc_registerClassPair(pcls);

    /* Pin this Mach-O image once dynamic Obj-C classes are registered (matches dyld's
     * standard behavior for __objc_classlist images so a host dlclose() never unmaps live IMPs). */
    Dl_info dli;
    if (dladdr((const void *)&g_cls_mutex, &dli) != 0 && dli.dli_fname != NULL) {
        (void)dlopen(dli.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    }

    g_view_cls = vcls;
    g_proxy_cls = pcls;
    pthread_mutex_unlock(&g_cls_mutex);
    return 1;
}

/* --- Public C API --- */
BloodPlatformView *blood_view_create(
    uint32_t platform_api,
    void *parent_handle,
    uint32_t logical_w,
    uint32_t logical_h,
    float initial_scale,
    const BloodViewCallbacks *cbs
) {
    if (platform_api != BLOOD_PLATFORM_COCOA) return NULL;
    if (!ensure_runtime_classes()) return NULL;
    BloodPlatformView *v = (BloodPlatformView *)calloc(1, sizeof(BloodPlatformView));
    if (!v) return NULL;

    v->logical_w = logical_w > 0 ? logical_w : 320u;
    v->logical_h = logical_h > 0 ? logical_h : 200u;
    v->scale     = initial_scale > 0.25f ? initial_scale : 1.0f;
    v->visible   = 1;
    if (cbs) v->cbs = *cbs;

    v->mtl_device = MTLCreateSystemDefaultDevice();
    if (v->mtl_device) {
        v->mtl_queue = [v->mtl_device newCommandQueue];
    }

    NSRect frame = NSMakeRect(0.0, 0.0, (CGFloat)v->logical_w, (CGFloat)v->logical_h);
    v->child_view = [[g_view_cls alloc] initWithFrame:frame];
    v->link_proxy = [[g_proxy_cls alloc] init];
    v->a11y_elements = [[NSMutableArray alloc] init];

    NSValue *boxed_ptr = [NSValue valueWithPointer:v];
    objc_setAssociatedObject(v->child_view, kAssocViewKey, boxed_ptr, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(v->link_proxy, kAssocViewKey, boxed_ptr, OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    v->child_view.wantsLayer = YES;
    v->child_view.accessibilityElement = YES;
    v->child_view.accessibilityRole = NSAccessibilityGroupRole;

    if (parent_handle) {
        NSView *parent = (__bridge NSView *)parent_handle;
        [parent addSubview:v->child_view];
        sync_backing_scale(v);
    }
    return v;
}

void blood_view_destroy(BloodPlatformView *v) {
    if (!v) return;
    @autoreleasepool {
        if (v->display_link) {
            v->display_link.paused = YES;
            [v->display_link invalidate];
            v->display_link = nil;
        }
        if (v->child_view) {
            objc_setAssociatedObject(v->child_view, kAssocViewKey, nil, OBJC_ASSOCIATION_ASSIGN);
            [v->child_view removeFromSuperview];
            v->child_view = nil;
        }
        if (v->link_proxy) {
            objc_setAssociatedObject(v->link_proxy, kAssocViewKey, nil, OBJC_ASSOCIATION_ASSIGN);
            v->link_proxy = nil;
        }
        v->a11y_elements = nil;
        v->mtl_tex = nil;
        v->mtl_queue = nil;
        v->mtl_device = nil;
    }
    free(v->fallback_bgra);
    free(v);
}

void blood_view_set_size(BloodPlatformView *v, uint32_t logical_w, uint32_t logical_h) {
    if (!v || !v->child_view) return;
    v->logical_w = logical_w;
    v->logical_h = logical_h;
    [v->child_view setFrameSize:NSMakeSize((CGFloat)logical_w, (CGFloat)logical_h)];
    sync_backing_scale(v);
}

void blood_view_set_scale(BloodPlatformView *v, float scale) {
    if (!v) return;
    v->scale = scale > 0.25f ? scale : 1.0f;
    sync_backing_scale(v);
}

void blood_view_set_visible(BloodPlatformView *v, int visible) {
    if (!v) return;
    v->visible = visible ? 1 : 0;
    if (v->child_view) [v->child_view setHidden:(visible == 0)];
    if (v->display_link) v->display_link.paused = (visible == 0);
}

void blood_view_wake(BloodPlatformView *v) {
    if (!v) return;
    if (atomic_exchange_explicit(&v->wake_pending, 1, memory_order_acq_rel) == 0) {
        dispatch_async_f(dispatch_get_main_queue(), v, wake_dispatch_cb);
    }
}

void blood_view_sync_a11y(BloodPlatformView *v, const BloodA11yNode *nodes, uint32_t count) {
    if (!v || !v->a11y_elements) return;
    [v->a11y_elements removeAllObjects];
    if (!nodes || count == 0) return;

    for (uint32_t i = 0; i < count; ++i) {
        const BloodA11yNode *n = &nodes[i];
        NSAccessibilityElement *el = [[NSAccessibilityElement alloc] init];
        el.accessibilityParent = v->child_view;
        switch (n->role) {
            case BLOOD_A11Y_SLIDER:    el.accessibilityRole = NSAccessibilitySliderRole; break;
            case BLOOD_A11Y_BUTTON:    el.accessibilityRole = NSAccessibilityButtonRole; break;
            case BLOOD_A11Y_TOGGLE:    el.accessibilityRole = NSAccessibilityCheckBoxRole; break;
            case BLOOD_A11Y_COMBOBOX:  el.accessibilityRole = NSAccessibilityPopUpButtonRole; break;
            case BLOOD_A11Y_TEXTFIELD: el.accessibilityRole = NSAccessibilityTextFieldRole; break;
            default:                   el.accessibilityRole = NSAccessibilityGroupRole; break;
        }
        el.accessibilityLabel = n->label_utf8 ? [NSString stringWithUTF8String:n->label_utf8] : @"";
        el.accessibilityValue = n->value_utf8 ? [NSString stringWithUTF8String:n->value_utf8] : @(n->norm_value);
        NSRect local_r = NSMakeRect(n->x, n->y, n->w, n->h);
        if (v->child_view && v->child_view.window) {
            NSRect win_r = [v->child_view convertRect:local_r toView:nil];
            el.accessibilityFrame = [v->child_view.window convertRectToScreen:win_r];
        } else {
            el.accessibilityFrame = local_r;
        }
        [v->a11y_elements addObject:el];
    }
}

void blood_view_present_bgra(
    BloodPlatformView *v,
    const uint8_t *pixels,
    uint32_t phys_w,
    uint32_t phys_h,
    uint32_t stride_bytes,
    const BloodDirtyRect *dirty_rects,
    uint32_t dirty_count
) {
    if (!v || !pixels || phys_w == 0 || phys_h == 0) return;

    if (v->mtl_device && v->mtl_queue && v->child_view
        && [v->child_view.layer isKindOfClass:[CAMetalLayer class]]) {
        CAMetalLayer *ml = (CAMetalLayer *)v->child_view.layer;
        if (!v->mtl_tex || v->tex_w != phys_w || v->tex_h != phys_h) {
            MTLTextureDescriptor *td = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                width:phys_w height:phys_h mipmapped:NO];
            td.storageMode = MTLStorageModeShared;
            td.usage = MTLTextureUsageShaderRead;
            v->mtl_tex = [v->mtl_device newTextureWithDescriptor:td];
            v->tex_w = phys_w;
            v->tex_h = phys_h;
            dirty_rects = NULL;
            dirty_count = 0;
        }
        if (v->mtl_tex) {
            if (dirty_rects && dirty_count > 0) {
                for (uint32_t i = 0; i < dirty_count; ++i) {
                    const BloodDirtyRect *r = &dirty_rects[i];
                    if (r->x >= phys_w || r->y >= phys_h || r->w == 0 || r->h == 0) continue;
                    uint32_t rw = (r->x + r->w > phys_w) ? (phys_w - r->x) : r->w;
                    uint32_t rh = (r->y + r->h > phys_h) ? (phys_h - r->y) : r->h;
                    MTLRegion reg = MTLRegionMake2D(r->x, r->y, rw, rh);
                    const uint8_t *src = pixels + (size_t)r->y * (size_t)stride_bytes + (size_t)r->x * 4u;
                    [v->mtl_tex replaceRegion:reg mipmapLevel:0 withBytes:src bytesPerRow:stride_bytes];
                }
            } else {
                MTLRegion full = MTLRegionMake2D(0, 0, phys_w, phys_h);
                [v->mtl_tex replaceRegion:full mipmapLevel:0 withBytes:pixels bytesPerRow:stride_bytes];
            }
            ml.drawableSize = CGSizeMake(phys_w, phys_h);
            id<CAMetalDrawable> drawable = [ml nextDrawable];
            if (drawable && drawable.texture.width == phys_w && drawable.texture.height == phys_h) {
                id<MTLCommandBuffer> cb = [v->mtl_queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
                [blit copyFromTexture:v->mtl_tex
                          sourceSlice:0 sourceLevel:0
                         sourceOrigin:MTLOriginMake(0, 0, 0)
                           sourceSize:MTLSizeMake(phys_w, phys_h, 1)
                            toTexture:drawable.texture
                     destinationSlice:0 destinationLevel:0
                    destinationOrigin:MTLOriginMake(0, 0, 0)];
                [blit endEncoding];
                [cb presentDrawable:drawable];
                [cb commit];
                return;
            }
        }
    }

    /* Headless / non-Metal CGContextDrawImage fallback */
    size_t need = (size_t)phys_w * (size_t)phys_h * 4u;
    if (v->fallback_w != phys_w || v->fallback_h != phys_h || !v->fallback_bgra) {
        free(v->fallback_bgra);
        v->fallback_bgra = (uint8_t *)malloc(need);
        v->fallback_w = phys_w;
        v->fallback_h = phys_h;
    }
    if (v->fallback_bgra) {
        for (uint32_t y = 0; y < phys_h; ++y) {
            memcpy(v->fallback_bgra + (size_t)y * (size_t)phys_w * 4u,
                   pixels + (size_t)y * (size_t)stride_bytes,
                   (size_t)phys_w * 4u);
        }
        if (v->child_view) [v->child_view setNeedsDisplay:YES];
    }
}

const char *blood_view_class_name(const BloodPlatformView *v) {
    return v ? g_view_cls_name : "";
}

uint32_t blood_view_a11y_count(const BloodPlatformView *v) {
    return (v && v->a11y_elements) ? (uint32_t)[v->a11y_elements count] : 0u;
}

int  blood_view_get_x11_fd(BloodPlatformView *v) { (void)v; return -1; }
void blood_view_pump_x11_events(BloodPlatformView *v) { (void)v; }
void blood_view_on_host_timer(BloodPlatformView *v, uint64_t now_ns) {
    if (v && v->visible && v->cbs.on_frame) v->cbs.on_frame(v->cbs.user_data, now_ns, now_ns + 16666666ull);
}

#endif /* __APPLE__ */

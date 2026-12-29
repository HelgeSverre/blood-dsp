/*
 * Blood DSP — Plugin-Agnostic macOS Cocoa Standalone Tier-1 CPU GUI Host
 *
 * Links against ANY Blood DSP plugin `staticlib` that exports the optional
 * `blood_dsp_v1_gui_{size,render_bgra,pointer}` symbols (plus standard
 * `blood_dsp_v1_*` lifecycle exports). Opens a native Retina NSWindow, blits
 * Blood's `CpuRenderer` premultiplied BGRA8888 framebuffer at 60 fps, and
 * forwards mouse press/drag/release/scroll + Shift fine-adjust into Blood.
 *
 * Pass `--snapshot <path.png>` to render a headless PNG and exit cleanly.
 */

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "blood_dsp_v1.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BLOOD_STANDALONE_TITLE
#define BLOOD_STANDALONE_TITLE "Blood DSP Standalone"
#endif

extern int32_t blood_dsp_v1_gui_size(uint64_t shared_handle, uint32_t *out_w, uint32_t *out_h);
extern int32_t blood_dsp_v1_gui_render_bgra(
    uint64_t shared_handle,
    uint32_t *dst_bgra,
    uint32_t phys_w,
    uint32_t phys_h,
    float scale
);
extern int32_t blood_dsp_v1_gui_pointer(
    uint64_t shared_handle,
    uint32_t kind,
    float x,
    float y,
    float delta,
    uint32_t modifiers
);

enum {
    BLOOD_PTR_DOWN   = 0u,
    BLOOD_PTR_DRAG   = 1u,
    BLOOD_PTR_UP     = 2u,
    BLOOD_PTR_MOVE   = 3u,
    BLOOD_PTR_SCROLL = 4u,
};

@interface BloodGuiView : NSView {
    uint64_t       _sharedHandle;
    uint32_t       _logicalW;
    uint32_t       _logicalH;
    uint32_t       _physW;
    uint32_t       _physH;
    float          _scale;
    uint32_t      *_pixels;
    size_t         _pixelsCap;
    CGColorSpaceRef _colorSpace;
}
- (instancetype)initWithFrame:(NSRect)frame
                 sharedHandle:(uint64_t)sharedHandle
                     logicalW:(uint32_t)w
                     logicalH:(uint32_t)h;
- (void)renderNow;
@end

@implementation BloodGuiView

- (instancetype)initWithFrame:(NSRect)frame
                 sharedHandle:(uint64_t)sharedHandle
                     logicalW:(uint32_t)w
                     logicalH:(uint32_t)h {
    self = [super initWithFrame:frame];
    if (self) {
        _sharedHandle = sharedHandle;
        _logicalW = w;
        _logicalH = h;
        _scale = 1.0f;
        _pixels = NULL;
        _pixelsCap = 0;
        _colorSpace = CGColorSpaceCreateDeviceRGB();
    }
    return self;
}

- (void)dealloc {
    if (_pixels) free(_pixels);
    if (_colorSpace) CGColorSpaceRelease(_colorSpace);
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)ensureBufferForScale:(float)scale {
    if (scale < 1.0f) scale = 1.0f;
    if (scale > 2.0f) scale = 2.0f;
    uint32_t pw = (uint32_t)((float)_logicalW * scale + 0.5f);
    uint32_t ph = (uint32_t)((float)_logicalH * scale + 0.5f);
    size_t need = (size_t)pw * (size_t)ph;
    if (need > _pixelsCap) {
        uint32_t *next = (uint32_t *)realloc(_pixels, need * sizeof(uint32_t));
        if (!next) return;
        _pixels = next;
        _pixelsCap = need;
    }
    _physW = pw;
    _physH = ph;
    _scale = scale;
}

- (void)renderNow {
    CGFloat backing = self.window ? self.window.backingScaleFactor : 1.0;
    [self ensureBufferForScale:(float)backing];
    if (!_pixels || _physW == 0 || _physH == 0) return;
    blood_dsp_v1_gui_render_bgra(_sharedHandle, _pixels, _physW, _physH, _scale);
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_pixels || _physW == 0 || _physH == 0) {
        [self renderNow];
        if (!_pixels) return;
    }
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;

    CGDataProviderRef prov = CGDataProviderCreateWithData(
        NULL, _pixels, (size_t)_physW * (size_t)_physH * 4u, NULL
    );
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef img = CGImageCreate(
        _physW, _physH, 8, 32, (size_t)_physW * 4u,
        _colorSpace, bmi, prov, NULL, false, kCGRenderingIntentDefault
    );
    if (img) {
        /* Flip draw transform because NSView isFlipped=YES while CGContextDrawImage draws bottom-up */
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, 0.0, self.bounds.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        CGContextDrawImage(ctx, self.bounds, img);
        CGContextRestoreGState(ctx);
        CGImageRelease(img);
    }
    CGDataProviderRelease(prov);
}

- (uint32_t)modsFromEvent:(NSEvent *)ev {
    uint32_t m = 0u;
    if (ev.modifierFlags & NSEventModifierFlagShift)   m |= 1u << 0;
    if (ev.modifierFlags & NSEventModifierFlagOption)  m |= 1u << 1;
    if (ev.modifierFlags & NSEventModifierFlagCommand) m |= 1u << 2;
    return m;
}

- (NSPoint)logicalPoint:(NSEvent *)ev {
    NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    return p;
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DOWN, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self renderNow];
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DRAG, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self renderNow];
}

- (void)mouseUp:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_UP, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self renderNow];
}

- (void)scrollWheel:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    float dy = (float)event.scrollingDeltaY;
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_SCROLL, (float)p.x, (float)p.y, dy, [self modsFromEvent:event]);
    [self renderNow];
}

@end

@interface BloodAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate> {
    NSWindow     *_window;
    BloodGuiView *_view;
    NSTimer      *_timer;
    BloodInstanceHandlesV1 _handles;
    uint32_t _w;
    uint32_t _h;
}
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h;
@end

@implementation BloodAppDelegate

- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h {
    self = [super init];
    if (self) {
        _handles = handles;
        _w = w;
        _h = h;
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    NSRect rect = NSMakeRect(0, 0, _w, _h);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    _window = [[NSWindow alloc] initWithContentRect:rect
                                          styleMask:style
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @BLOOD_STANDALONE_TITLE;
    _window.delegate = self;
    [_window center];

    _view = [[BloodGuiView alloc] initWithFrame:rect
                                   sharedHandle:_handles.shared_handle
                                       logicalW:_w
                                       logicalH:_h];
    _window.contentView = _view;
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    [_view renderNow];
    _timer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 30.0)
                                              target:_view
                                            selector:@selector(renderNow)
                                            userInfo:nil
                                             repeats:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    if (_timer) { [_timer invalidate]; _timer = nil; }
    blood_dsp_v1_deactivate(&_handles);
    blood_dsp_v1_destroy(&_handles);
    blood_dsp_v1_module_deinit();
}

@end

static int write_png_snapshot(const char *path, uint64_t shared_handle, uint32_t w, uint32_t h) {
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!px) return 1;
    if (blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f) != BLOOD_OK) {
        free(px);
        return 1;
    }
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, px, (size_t)w * (size_t)h * 4u, NULL);
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef img = CGImageCreate(w, h, 8, 32, (size_t)w * 4u, cs, bmi, prov, NULL, false, kCGRenderingIntentDefault);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    BOOL ok = [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
    CGImageRelease(img);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    free(px);
    if (!ok) return 1;
    fprintf(stderr, "[OK] Wrote standalone GUI snapshot -> %s (%ux%u)\n", path, w, h);
    return 0;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        BLOOD_RT_THREAD_ENTER();
        if (blood_dsp_v1_module_init() != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
            return 1;
        }
        BloodInstanceHandlesV1 handles = { 0, 0 };
        if (blood_dsp_v1_create(0u, &handles) != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_create(0) failed\n");
            return 1;
        }
        BloodChannelPairConfigV1 layout = { 0u, 2u };
        blood_dsp_v1_activate(&handles, 48000.0, 1u, 512u, &layout);

        uint32_t w = 1280u, h = 800u;
        blood_dsp_v1_gui_size(handles.shared_handle, &w, &h);

        for (int i = 1; i + 1 < argc; ++i) {
            if (strcmp(argv[i], "--snapshot") == 0) {
                int rc = write_png_snapshot(argv[i + 1], handles.shared_handle, w, h);
                blood_dsp_v1_deactivate(&handles);
                blood_dsp_v1_destroy(&handles);
                blood_dsp_v1_module_deinit();
                return rc;
            }
        }

        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        BloodAppDelegate *del = [[BloodAppDelegate alloc] initWithHandles:handles w:w h:h];
        [NSApp setDelegate:del];
        [NSApp run];
    }
    return 0;
}

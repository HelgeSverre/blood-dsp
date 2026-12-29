#ifndef BLOOD_UI_MACOS_H
#define BLOOD_UI_MACOS_H

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "blood_dsp_ui_v1.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodMacCanvasCtx BloodMacCanvasCtx;

BloodMacCanvasCtx *blood_mac_canvas_create(void);
void blood_mac_canvas_destroy(BloodMacCanvasCtx *r);

/* Replay Blood's Tier-2 Canvas2D vector stream (including shadows, dashed strokes,
 * bottom-only rrects, and 11 embedded/system font slots) onto a top-down flipped CGContext.
 * If `clip_rect` is non-NULL, skips draw commands whose shadow-expanded bounds do not intersect it. */
void blood_mac_canvas_draw(
    BloodMacCanvasCtx    *r,
    CGContextRef          ctx,
    const CGRect         *clip_rect,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

/* Persistent 2x Retina backing surface with prefix/suffix command diffing for <1 ms drag updates. */
typedef struct BloodMacRetinaSurface BloodMacRetinaSurface;

BloodMacRetinaSurface *blood_mac_surface_create(uint32_t logical_w, uint32_t logical_h, float scale);
void blood_mac_surface_destroy(BloodMacRetinaSurface *surf);

/* Updates only the dirty bounding region on the 2x Retina backing surface. Returns dirty area in logical px^2. */
float blood_mac_surface_update(
    BloodMacRetinaSurface *surf,
    BloodMacCanvasCtx     *r,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
);

/* Zero-copy CGImage view over the Retina backing surface (caller must CGImageRelease). */
CGImageRef blood_mac_surface_create_image(BloodMacRetinaSurface *surf);

/* Headless PNG snapshot at arbitrary scale (1.0f = exact logical, 2.0f = 2x Retina). */
int blood_mac_canvas_write_png(
    BloodMacCanvasCtx    *r,
    const char           *path,
    uint32_t              logical_w,
    uint32_t              logical_h,
    float                 scale,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_UI_MACOS_H */

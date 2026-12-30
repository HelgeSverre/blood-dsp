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

/* Replay Blood's Tier-2 Canvas2D vector stream (including transforms, group opacity,
 * procedural tiled patterns, shadows, dashed strokes, bottom-only rrects, and 16 font slots
 * [0..10 embedded/system + 11..14 per-plugin user fonts]) onto a top-down flipped CGContext.
 * If `clip_rect` is non-NULL, skips draw commands whose transformed shadow-expanded bounds do not intersect it. */
void blood_mac_canvas_draw(
    BloodMacCanvasCtx    *r,
    CGContextRef          ctx,
    const CGRect         *clip_rect,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

/* Multi-rect dirty repaint region list (up to 16 disjoint coalesced rects; falls back to full bounds
 * when >16 disjoint rects or >55% of total canvas area is dirty). */
#define BLOOD_DIRTY_RECT_MAX 16u

typedef struct BloodDirtyRectList {
    CGRect   rects[BLOOD_DIRTY_RECT_MAX];
    uint32_t count;
    bool     full_repaint;
} BloodDirtyRectList;

/* Computes the disjoint coalesced dirty rect list between previous and current draw streams. */
void blood_mac_compute_dirty_rects(
    const BloodDrawCmdV1 *prev_cmds, uint32_t prev_cmds_len,
    const BloodPathSegV1 *prev_segs, uint32_t prev_segs_len,
    const uint8_t        *prev_text, uint32_t prev_text_len,
    const BloodDrawCmdV1 *cmds,      uint32_t cmds_len,
    const BloodPathSegV1 *segs,      uint32_t segs_len,
    const uint8_t        *text,      uint32_t text_len,
    uint32_t              logical_w, uint32_t logical_h,
    BloodDirtyRectList   *out_list
);

/* Persistent 2x Retina backing surface with multi-rect command diffing for <1 ms drag updates. */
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

/* Decodes a PNG/JPEG image asset by name (plugin-embedded asset, file path, or
 * `$BLOOD_DSP_ASSET_DIR/<name>`). Returns NULL when missing; caller must CGImageRelease. */
CGImageRef blood_mac_decode_image_asset(const uint8_t *name, uint32_t name_len);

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

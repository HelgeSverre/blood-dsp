#ifndef BLOOD_UI_METAL_H
#define BLOOD_UI_METAL_H

/*
 * Blood DSP — Tier-2 Hardware-Accelerated macOS Metal GPU 2D Vector Renderer
 *
 * Executes Blood's plugin-agnostic `BloodDrawCmdV1` + `BloodPathSegV1` vector command
 * stream (all 20 opcodes `0..19`) directly on Apple Silicon / Metal GPUs:
 *   - Analytical SDF anti-aliased instanced shaders (`blood_ui_shaders.metal`) for rounded
 *     rects, bottom-only rrects, circles, lines, arcs, gradients, dashes, patterns & shadows
 *   - CoreText shelf-allocated `MTLTexture` glyph atlas covering all 16 font slots
 *     (embedded OFL fonts + `BLOOD_DRAW_REGISTER_FONT` custom user fonts + fallback fonts)
 *   - Hash-cached CoreGraphics tile upload for complex Bezier `FILL_PATH`/`STROKE_PATH`
 *   - Nested transformed rounded-rect SDF clipping & true offscreen group-opacity layers
 *   - Zero-copy live `CAMetalLayer` presentation + headless `MTLTexture` PNG readback
 */

#include <stdint.h>
#include "blood_dsp_ui_v1.h"

#ifdef __OBJC__
#import <QuartzCore/CAMetalLayer.h>
#else
typedef void CAMetalLayer;
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodUiMetal BloodUiMetal;

typedef struct BloodUiMetalStats {
    uint32_t instances_drawn;
    uint32_t draw_calls;
    uint32_t glyph_atlas_hits;
    uint32_t glyph_atlas_misses;
    uint32_t path_atlas_hits;
    uint32_t path_atlas_misses;
    uint32_t opacity_layers;
    double   encode_ms;
    double   gpu_ms;
} BloodUiMetalStats;

BloodUiMetal *blood_ui_metal_create(uint32_t logical_w, uint32_t logical_h, float scale);
void          blood_ui_metal_destroy(BloodUiMetal *m);

/* Renders the full `BloodDrawCmdV1` stream onto the Metal offscreen Retina render target.
 * Returns 0 on success, negative on error. */
int32_t blood_ui_metal_render(
    BloodUiMetal         *m,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

/* Zero-copy GPU-to-GPU presentation of the rendered Metal texture to a live `CAMetalLayer`.
 * Returns 0 on success, negative on error (e.g. drawable unavailable). */
int32_t blood_ui_metal_present_layer(BloodUiMetal *m, CAMetalLayer *layer);

/* Offscreen `MTLTexture` readback -> PNG snapshot (ImageIO, works headlessly in CI).
 * Returns 0 on success, negative on error. */
int32_t blood_ui_metal_write_png(BloodUiMetal *m, const char *path);

/* Returns the active Metal GPU device name (e.g. "Apple M2 Max"). */
const char *blood_ui_metal_device_name(const BloodUiMetal *m);

/* Optional telemetry from the most recent `blood_ui_metal_render` call. */
void blood_ui_metal_get_stats(const BloodUiMetal *m, BloodUiMetalStats *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_UI_METAL_H */

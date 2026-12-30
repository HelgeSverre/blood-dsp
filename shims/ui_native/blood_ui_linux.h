#ifndef BLOOD_UI_LINUX_H
#define BLOOD_UI_LINUX_H

/*
 * Blood DSP — Linux Cairo + Pango Tier-2 Vector Canvas Renderer
 *
 * Pure C11 (zero OpenGL required). Replays all 20 `BloodDrawOpV1` opcodes
 * identically onto any Cairo surface (`cairo_xlib_surface` or offscreen PNG).
 */

#if defined(__linux__)

#include <cairo/cairo.h>
#include "blood_dsp_ui_v1.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodLinuxCanvasCtx BloodLinuxCanvasCtx;

BloodLinuxCanvasCtx *blood_linux_canvas_create(void);
void blood_linux_canvas_destroy(BloodLinuxCanvasCtx *ctx);

void blood_linux_canvas_draw(
    BloodLinuxCanvasCtx  *ctx,
    cairo_t              *cr,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

int blood_linux_canvas_write_png(
    BloodLinuxCanvasCtx  *ctx,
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

#endif /* __linux__ */
#endif /* BLOOD_UI_LINUX_H */

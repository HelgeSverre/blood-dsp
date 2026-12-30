#ifndef BLOOD_UI_WIN32_H
#define BLOOD_UI_WIN32_H

/*
 * Blood DSP — Windows Direct2D + DirectWrite Tier-2 Vector Canvas Renderer
 *
 * Pure MSVC-native C++17 (zero MinGW / OpenGL dependencies). Replays Blood's
 * `BloodDrawCmdV1` + `BloodPathSegV1` vector command stream with Per-Monitor V2
 * DPI sharpness and embedded SIL OFL 1.1 typography via DirectWrite `IDWriteFactory5`.
 */

#ifdef _WIN32

#include <d2d1.h>
#include <dwrite.h>
#include "blood_dsp_ui_v1.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodWinCanvasCtx BloodWinCanvasCtx;

BloodWinCanvasCtx *blood_win_canvas_create(void);
void blood_win_canvas_destroy(BloodWinCanvasCtx *ctx);

ID2D1Factory *blood_win_canvas_d2d_factory(BloodWinCanvasCtx *ctx);

/* Returns the number of embedded SIL OFL font families loaded in DirectWrite (0 if fallback). */
uint32_t blood_win_canvas_embedded_font_families(const BloodWinCanvasCtx *ctx);

void blood_win_canvas_draw(
    BloodWinCanvasCtx    *ctx,
    ID2D1RenderTarget    *rt,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* BLOOD_UI_WIN32_H */

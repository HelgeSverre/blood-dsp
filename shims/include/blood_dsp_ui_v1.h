#ifndef BLOOD_DSP_UI_V1_H
#define BLOOD_DSP_UI_V1_H

/*
 * Blood DSP — Tier-2 Native 2D Vector Canvas C-ABI (v1)
 *
 * Plugin-agnostic command stream emitted by pure Blood (`caps: []`) `blood_dsp_ui.canvas.Canvas2D`
 * and executed at native Retina (2x+) resolution by platform GPU/2D backends:
 *   - macOS: CoreGraphics + CoreText (`shims/ui_native/blood_ui_macos.m`)
 *   - Web:   HTML5 Canvas2D / WebGPU decoder (WASM linear memory)
 *   - Future Windows/Linux: Direct2D / Skia / Cairo
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum BloodDrawOpV1 {
    BLOOD_DRAW_SAVE          = 0u,
    BLOOD_DRAW_RESTORE       = 1u,
    BLOOD_DRAW_CLIP_RRECT    = 2u,
    BLOOD_DRAW_FILL_RRECT    = 3u,
    BLOOD_DRAW_STROKE_RRECT  = 4u,
    BLOOD_DRAW_FILL_CIRCLE   = 5u,
    BLOOD_DRAW_STROKE_CIRCLE = 6u,
    BLOOD_DRAW_LINE          = 7u,
    BLOOD_DRAW_ARC           = 8u,
    BLOOD_DRAW_FILL_PATH     = 9u,
    BLOOD_DRAW_STROKE_PATH   = 10u,
    BLOOD_DRAW_TEXT          = 11u,
    BLOOD_DRAW_SET_SHADOW    = 12u, /* color0=RGBA, gx0=dx, gy0=dy, radius=blur */
    BLOOD_DRAW_CLEAR_SHADOW  = 13u,
};

enum BloodPaintKindV1 {
    BLOOD_PAINT_SOLID  = 0u,
    BLOOD_PAINT_LINEAR = 1u,
    BLOOD_PAINT_RADIAL = 2u,
};

enum BloodPathVerbV1 {
    BLOOD_PATH_MOVE  = 0u,
    BLOOD_PATH_LINE  = 1u,
    BLOOD_PATH_CUBIC = 2u,
    BLOOD_PATH_CLOSE = 3u,
};

/* Stroke & shape flags */
#define BLOOD_STROKE_CAP_ROUND   (1u << 0)
#define BLOOD_STROKE_JOIN_ROUND  (1u << 1)
#define BLOOD_STROKE_DASHED      (1u << 2) /* gx0=dash_len, gy0=gap_len, gx1=phase */
#define BLOOD_RRECT_BOTTOM_ONLY  (1u << 4) /* sharp top corners, rounded bottom-left/bottom-right */

/* Text flags: bits 0..3 = font_slot (0..10), bits 4..7 = align_h, bits 8..11 = align_v */
#define BLOOD_FONT_REGULAR         0u
#define BLOOD_FONT_BOLD            1u
#define BLOOD_FONT_WORDMARK        2u
#define BLOOD_FONT_MONO            3u
#define BLOOD_FONT_CHAKRA_MEDIUM   4u
#define BLOOD_FONT_CHAKRA_SEMIBOLD 5u
#define BLOOD_FONT_CHAKRA_BOLD     6u
#define BLOOD_FONT_CHAKRA_ITALIC   7u
#define BLOOD_FONT_JBMONO_MEDIUM   8u
#define BLOOD_FONT_JBMONO_BOLD     9u
#define BLOOD_FONT_VT323           10u

#define BLOOD_ALIGN_LEFT         0u
#define BLOOD_ALIGN_CENTER       1u
#define BLOOD_ALIGN_RIGHT        2u

#define BLOOD_VALIGN_MIDDLE      0u
#define BLOOD_VALIGN_TOP         1u
#define BLOOD_VALIGN_BOTTOM      2u

/* Pointer event kinds */
enum BloodPtrKindV1 {
    BLOOD_PTR_DOWN         = 0u,
    BLOOD_PTR_DRAG         = 1u,
    BLOOD_PTR_UP           = 2u,
    BLOOD_PTR_MOVE         = 3u,
    BLOOD_PTR_SCROLL       = 4u,
    BLOOD_PTR_RIGHT_DOWN   = 5u,
    BLOOD_PTR_DOUBLE_CLICK = 6u,
};

/* Dynamic host cursor hints */
enum BloodCursorKindV1 {
    BLOOD_CURSOR_ARROW     = 0u,
    BLOOD_CURSOR_HAND      = 1u,
    BLOOD_CURSOR_UP_DOWN   = 2u,
    BLOOD_CURSOR_LEFT_RIGHT= 3u,
    BLOOD_CURSOR_CROSSHAIR = 4u,
};

/* Keyboard event kinds */
enum BloodKeyKindV1 {
    BLOOD_KEY_CHAR      = 0u,
    BLOOD_KEY_BACKSPACE = 1u,
    BLOOD_KEY_ENTER     = 2u,
    BLOOD_KEY_ESCAPE    = 3u,
    BLOOD_KEY_UP        = 4u,
    BLOOD_KEY_DOWN      = 5u,
    BLOOD_KEY_LEFT      = 6u,
    BLOOD_KEY_RIGHT     = 7u,
    BLOOD_KEY_TAB       = 8u,
};

/* Native file-dialog actions requested by plugin UI (e.g. .syx import/export) */
enum BloodFileActionKindV1 {
    BLOOD_FILE_ACTION_NONE        = 0u,
    BLOOD_FILE_ACTION_IMPORT_SYX  = 1u,
    BLOOD_FILE_ACTION_EXPORT_SYX  = 2u,
    BLOOD_FILE_ACTION_BACKUP_BANK = 3u,
};

typedef struct BloodDrawCmdV1 {
    uint32_t op;
    uint32_t paint_kind;
    uint32_t flags;
    uint32_t color0;     /* RGBA8 packed: R | (G<<8) | (B<<16) | (A<<24) */
    uint32_t color1;     /* Gradient end RGBA8 packed */
    uint32_t u0;         /* Path seg start OR text byte offset */
    uint32_t u1;         /* Path seg count OR text byte length */
    uint32_t _pad;
    float    x;
    float    y;
    float    w;
    float    h;
    float    radius;
    float    stroke_w;
    float    gx0;
    float    gy0;
    float    gx1;
    float    gy1;
} BloodDrawCmdV1;

typedef struct BloodPathSegV1 {
    uint32_t verb;
    float    x0;
    float    y0;
    float    x1;
    float    y1;
    float    x2;
    float    y2;
} BloodPathSegV1;

extern int32_t blood_dsp_v1_gui_size(uint64_t shared_handle, uint32_t *out_w, uint32_t *out_h);
extern int32_t blood_dsp_v1_gui_pointer(
    uint64_t shared_handle,
    uint32_t kind,
    float x,
    float y,
    float delta,
    uint32_t modifiers
);
/*
 * Builds the 2D vector command list for the current UI state.
 * Returns:
 *   < 0 : error
 *     0 : unchanged since last frame (host skips repaint completely!)
 *     1 : updated commands written into dst_* buffers
 */
extern int32_t blood_dsp_v1_gui_build_canvas(
    uint64_t        shared_handle,
    BloodDrawCmdV1 *dst_cmds, uint32_t cmds_cap, uint32_t *out_cmds_len,
    BloodPathSegV1 *dst_segs, uint32_t segs_cap, uint32_t *out_segs_len,
    uint8_t        *dst_text, uint32_t text_cap, uint32_t *out_text_len,
    uint32_t       *out_cursor
);
extern int32_t blood_dsp_v1_gui_pop_midi(
    uint64_t shared_handle,
    uint8_t *out_status,
    uint8_t *out_d1,
    uint8_t *out_d2
);

/* Optional keyboard / text-input entrypoint (returns >0 if consumed by UI, 0 if unhandled). */
extern int32_t blood_dsp_v1_gui_key(
    uint64_t shared_handle,
    uint32_t kind,
    uint32_t codepoint,
    uint32_t modifiers
);

/* Optional hardware MIDI / SysEx / .syx file-dialog bridge entrypoints (standalone host). */
extern int32_t blood_dsp_v1_hw_sync_ports(
    uint64_t shared_handle,
    uint32_t count,
    const uint8_t *names_nul_sep,
    uint32_t names_len
);
extern int32_t blood_dsp_v1_hw_tick(
    uint64_t shared_handle,
    uint32_t dt_ms
);
extern int32_t blood_dsp_v1_hw_push_rx_sysex(
    uint64_t shared_handle,
    const uint8_t *data,
    uint32_t len
);
extern int32_t blood_dsp_v1_hw_pop_tx_sysex(
    uint64_t shared_handle,
    uint8_t *dst,
    uint32_t cap,
    uint32_t *out_len
);
extern int32_t blood_dsp_v1_hw_get_selected_port(
    uint64_t shared_handle,
    uint32_t *out_port_idx
);
extern int32_t blood_dsp_v1_hw_pop_file_action(
    uint64_t shared_handle,
    uint32_t *out_kind
);
extern int32_t blood_dsp_v1_hw_apply_imported_syx(
    uint64_t shared_handle,
    const uint8_t *data,
    uint32_t len
);
extern int32_t blood_dsp_v1_hw_build_export_syx(
    uint64_t shared_handle,
    uint32_t kind,
    uint8_t *dst,
    uint32_t cap,
    uint32_t *out_len
);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_DSP_UI_V1_H */

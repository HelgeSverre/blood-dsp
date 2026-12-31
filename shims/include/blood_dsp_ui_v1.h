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
    BLOOD_DRAW_ARC           = 8u,  /* angle 0 = +X (3 o'clock), increasing clockwise in Y-down screen coords, radians */
    BLOOD_DRAW_FILL_PATH     = 9u,
    BLOOD_DRAW_STROKE_PATH   = 10u,
    BLOOD_DRAW_TEXT          = 11u,
    BLOOD_DRAW_SET_SHADOW    = 12u, /* color0=RGBA, gx0=dx, gy0=dy, radius=blur */
    BLOOD_DRAW_CLEAR_SHADOW  = 13u,
    /* v1.1 backwards-compatible extensions (Issue #6) */
    BLOOD_DRAW_TRANSLATE     = 14u, /* x=tx, y=ty */
    BLOOD_DRAW_ROTATE        = 15u, /* x=radians (clockwise in Y-down coords) */
    BLOOD_DRAW_SCALE         = 16u, /* x=sx, y=sy */
    BLOOD_DRAW_SET_OPACITY   = 17u, /* x=alpha in [0, 1] (group opacity within save/restore) */
    BLOOD_DRAW_FILL_PATTERN  = 18u, /* x,y,w,h,radius, color0=fg, color1=bg, u0=pattern_kind, gx0=spacing, stroke_w=line_w */
    BLOOD_DRAW_REGISTER_FONT = 19u, /* flags=slot (BLOOD_FONT_USER_0..3), u0=text_off, u1=text_len (asset name, path or font name) */
    /* v1.2 backwards-compatible extensions: bitmap images */
    BLOOD_DRAW_REGISTER_IMAGE = 20u, /* flags=slot (0..BLOOD_IMAGE_MAX_SLOTS-1), u0=text_off, u1=text_len (asset name or path, PNG/JPEG) */
    BLOOD_DRAW_IMAGE          = 21u, /* flags=slot | BLOOD_IMAGE_NEAREST, x,y,w,h=dest rect, color0=multiply tint RGBA,
                                        gx0,gy0,gx1,gy1=normalized source rect (u0,v0,u1,v1) */
};

#define BLOOD_IMAGE_MAX_SLOTS  64u
#define BLOOD_IMAGE_SLOT_MASK  0x3Fu
#define BLOOD_IMAGE_NEAREST    (1u << 8) /* nearest-neighbour sampling */

/* Plugin-embedded binary asset (image, font), generated into `blood_plugin_assets.h` by
 * `tools/embed_assets.py` from the `"assets"` list of the plugin's `plugin.json`. */
typedef struct BloodEmbeddedAssetV1 {
    const char    *name;
    const uint8_t *data;
    uint32_t       len;
} BloodEmbeddedAssetV1;

/* Aliases for state-stack push/pop (identical to SAVE/RESTORE) */
#define BLOOD_DRAW_PUSH_STATE BLOOD_DRAW_SAVE
#define BLOOD_DRAW_POP_STATE  BLOOD_DRAW_RESTORE

/* Tiled pattern kinds for BLOOD_DRAW_FILL_PATTERN (cmd.u0) */
enum BloodPatternKindV1 {
    BLOOD_PATTERN_SCANLINES  = 0u, /* horizontal grain / scanlines */
    BLOOD_PATTERN_DIAGONAL   = 1u, /* 45-degree diagonal hatch */
    BLOOD_PATTERN_DOTS       = 2u, /* regular dot grid */
    BLOOD_PATTERN_CROSSHATCH = 3u, /* 45/-45-degree crosshatch */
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

/* Text flags: bits 0..3 = font_slot (0..10 built-in, 11..14 user-registered), bits 4..7 = align_h, bits 8..11 = align_v */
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
#define BLOOD_FONT_USER_0          11u
#define BLOOD_FONT_USER_1          12u
#define BLOOD_FONT_USER_2          13u
#define BLOOD_FONT_USER_3          14u
#define BLOOD_FONT_MAX_SLOTS       16u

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
    BLOOD_PTR_LEAVE        = 7u, /* dispatched with (-1, -1) when pointer leaves plugin view */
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
    BLOOD_KEY_DELETE    = 9u,
    BLOOD_KEY_HOME      = 10u,
    BLOOD_KEY_END       = 11u,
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

/* Opt-in per-frame timing & reduced-motion contract (Issue #7; zero breaking changes to gui_build_canvas). */
typedef struct blood_ui_frame_info_v1 {
    double   time_sec;
    float    dt_sec;
    uint32_t reduced_motion; /* 0 = normal motion, 1 = user prefers reduced motion */
    uint64_t frame_index;
} blood_ui_frame_info_v1;

#if defined(__cplusplus)
static_assert(sizeof(BloodDrawCmdV1) == 72u, "BloodDrawCmdV1 ABI must remain 72 bytes");
static_assert(sizeof(BloodPathSegV1) == 28u, "BloodPathSegV1 ABI must remain 28 bytes");
static_assert(sizeof(blood_ui_frame_info_v1) == 24u, "blood_ui_frame_info_v1 ABI must remain 24 bytes");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(BloodDrawCmdV1) == 72u, "BloodDrawCmdV1 ABI must remain 72 bytes");
_Static_assert(sizeof(BloodPathSegV1) == 28u, "BloodPathSegV1 ABI must remain 28 bytes");
_Static_assert(sizeof(blood_ui_frame_info_v1) == 24u, "blood_ui_frame_info_v1 ABI must remain 24 bytes");
#endif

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

/*
 * Optional file input (present only when the plugin defines `Shared.gui_file`; native shims
 * enable it from the manifest's "file_types", see BLOOD_PLUGIN_FILE_INPUT in blood_ui_file.h).
 *
 *   - blood_dsp_v1_gui_file hands the plugin one whole file: `name` is the UTF-8 base name
 *     (not NUL-terminated, no directory), `data`/`len` its bytes (at most BLOOD_FILE_MAX_BYTES).
 *     Returns > 0 if the plugin accepted it, 0 if it rejected it, < 0 on error. It may be called
 *     from the UI thread while audio runs; the plugin moves the result to its audio side itself.
 *     Split-memory hosts (web: editor and audio are separate instances) call it once on each
 *     instance's shared handle with the same bytes.
 *   - blood_dsp_v1_gui_take_file_request returns > 0 once after the editor asked for an open
 *     dialog (for example from a LOAD button). Hosts poll it every frame and, when set, show
 *     the platform's open dialog and deliver the chosen file through blood_dsp_v1_gui_file.
 */
#define BLOOD_FILE_MAX_BYTES 268435456u
extern int32_t blood_dsp_v1_gui_file(
    uint64_t       shared_handle,
    const uint8_t *name,
    uint32_t       name_len,
    const uint8_t *data,
    uint32_t       len
);
extern int32_t blood_dsp_v1_gui_take_file_request(uint64_t shared_handle);

/*
 * Optional editor export (present only when the plugin's Shared struct has an
 * `exports: blood_dsp_ui.export.ExportSlot` field; native shims enable it from the manifest's
 * "editor_export": true, see BLOOD_PLUGIN_EXPORT in blood_ui_export.h).
 *
 * The editor asks the host to put something where plugin code cannot reach: text on the
 * clipboard, or a file through the platform's save dialog. Hosts poll once a frame:
 *
 *   - blood_dsp_v1_gui_peek_export returns > 0 when an export waits and writes its kind, the
 *     length of the suggested file name and the length of its bytes. It changes nothing.
 *   - blood_dsp_v1_gui_take_export copies the name (UTF-8, not NUL-terminated, a base name
 *     without directory; empty for clipboard text) and the bytes into the caller's buffers and
 *     removes the export. Returns > 0 on success, 0 when nothing waits, BLOOD_ERR_OVERFLOW (-4)
 *     when a buffer is smaller than peek reported (the export stays). Calling
 *     blood_dsp_v1_gui_take_export(shared_handle, NULL, 0, NULL, 0) clears/discards any waiting
 *     export without copying and returns 0.
 *
 * BLOOD_EXPORT_CLIPBOARD_TEXT: the bytes are UTF-8 text for the system clipboard.
 * BLOOD_EXPORT_SAVE_FILE: the bytes are a whole file; the host shows a save dialog that starts
 * at the suggested name and writes them to the path the user chose.
 * The plugin is not told how the export ended. Both calls run on the UI thread.
 */
enum BloodExportKindV1 {
    BLOOD_EXPORT_NONE           = 0u,
    BLOOD_EXPORT_CLIPBOARD_TEXT = 1u,
    BLOOD_EXPORT_SAVE_FILE      = 2u,
};
#define BLOOD_EXPORT_MAX_BYTES 67108864u
#define BLOOD_EXPORT_NAME_MAX  255u
extern int32_t blood_dsp_v1_gui_peek_export(
    uint64_t  shared_handle,
    uint32_t *out_kind,
    uint32_t *out_name_len,
    uint32_t *out_len
);
extern int32_t blood_dsp_v1_gui_take_export(
    uint64_t  shared_handle,
    uint8_t  *name_dst,
    uint32_t  name_cap,
    uint8_t  *dst,
    uint32_t  cap
);

/* Optional per-frame timing & reduced-motion entrypoint for opt-in plugins. */
extern int32_t blood_dsp_v1_gui_set_frame_info(
    uint64_t shared_handle,
    const blood_ui_frame_info_v1 *info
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
extern int32_t blood_dsp_v1_hw_push_rx_midi(
    uint64_t shared_handle,
    uint8_t status,
    uint8_t d1,
    uint8_t d2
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

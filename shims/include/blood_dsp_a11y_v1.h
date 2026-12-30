#ifndef BLOOD_DSP_A11Y_V1_H
#define BLOOD_DSP_A11Y_V1_H

/*
 * Blood DSP — Semantic Accessibility Tree C-ABI (v1)
 *
 * Pointer-free, fixed-size wire format shared between pure-Blood UI models
 * (`packages/blood_dsp_ui/a11y.blood`) and native/web platform accessibility
 * adapters (macOS NSAccessibility, Windows UIA, Linux AT-SPI, Web ARIA).
 *
 * Identical 80-byte layout on 64-bit native (arm64/x86_64) and 32-bit wasm32.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_DSP_A11Y_ABI_VERSION 0x00010000u

/* Semantic widget roles (1:1 discriminant match with `blood_dsp_ui.a11y.A11yRole`). */
typedef enum BloodA11yRoleV1 {
    BLOOD_A11Y_ROLE_WINDOW     = 0u,
    BLOOD_A11Y_ROLE_GROUP      = 1u,
    BLOOD_A11Y_ROLE_SLIDER     = 2u,
    BLOOD_A11Y_ROLE_KNOB       = 3u,
    BLOOD_A11Y_ROLE_BUTTON     = 4u,
    BLOOD_A11Y_ROLE_TOGGLE     = 5u,
    BLOOD_A11Y_ROLE_MENU       = 6u,
    BLOOD_A11Y_ROLE_TEXT_FIELD = 7u,
    BLOOD_A11Y_ROLE_METER      = 8u,
    BLOOD_A11Y_ROLE_KEYBOARD   = 9u,
} BloodA11yRoleV1;

/* Bitflags for `BloodA11yNodeV1.flags`. */
#define BLOOD_A11Y_FLAG_ENABLED   (1u << 0)
#define BLOOD_A11Y_FLAG_CHECKED   (1u << 1)
#define BLOOD_A11Y_FLAG_FOCUSED   (1u << 2)
#define BLOOD_A11Y_FLAG_FOCUSABLE (1u << 3)
#define BLOOD_A11Y_FLAG_STEPPED   (1u << 4)

/*
 * Pointer-free accessibility node referencing UTF-8 strings by `(offset, len)`
 * inside a companion caller-supplied text buffer (matching `BloodDrawCmdV1`).
 */
typedef struct BloodA11yNodeV1 {
    uint32_t id;
    uint32_t parent_id;
    uint32_t role;           /* BloodA11yRoleV1 */
    uint32_t flags;          /* BLOOD_A11Y_FLAG_* */
    int32_t  param_id;       /* -1 if not bound to a plugin parameter */
    uint32_t label_off;      /* UTF-8 byte offset into companion text buffer */
    uint32_t label_len;      /* UTF-8 byte length of label */
    uint32_t value_text_off; /* UTF-8 byte offset into companion text buffer */
    uint32_t value_text_len; /* UTF-8 byte length of formatted value text */
    uint32_t _pad0;          /* Explicit padding for 8-byte f64 alignment */
    float    x;              /* Logical viewport coordinates (top-left origin) */
    float    y;
    float    w;
    float    h;
    double   min_val;
    double   max_val;
    double   cur_val;
} BloodA11yNodeV1;

#if defined(__cplusplus)
static_assert(sizeof(BloodA11yNodeV1) == 80u, "BloodA11yNodeV1 ABI must remain 80 bytes");
static_assert(offsetof(BloodA11yNodeV1, x) == 40u, "BloodA11yNodeV1.x offset must be 40");
static_assert(offsetof(BloodA11yNodeV1, min_val) == 56u, "BloodA11yNodeV1.min_val offset must be 56");
static_assert(offsetof(BloodA11yNodeV1, cur_val) == 72u, "BloodA11yNodeV1.cur_val offset must be 72");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(BloodA11yNodeV1) == 80u, "BloodA11yNodeV1 ABI must remain 80 bytes");
_Static_assert(offsetof(BloodA11yNodeV1, x) == 40u, "BloodA11yNodeV1.x offset must be 40");
_Static_assert(offsetof(BloodA11yNodeV1, min_val) == 56u, "BloodA11yNodeV1.min_val offset must be 56");
_Static_assert(offsetof(BloodA11yNodeV1, cur_val) == 72u, "BloodA11yNodeV1.cur_val offset must be 72");
#endif

#ifndef BLOOD_DSP_A11Y_V1_TYPES_ONLY
/*
 * Optional future export for plugins emitting custom layout & semantic role trees.
 * Returns:
 *   < 0 : error
 *     0 : unchanged / not implemented
 *     1 : populated `dst_nodes` and `dst_text`
 */
extern int32_t blood_dsp_v1_gui_build_a11y(
    uint64_t         shared_handle,
    BloodA11yNodeV1 *dst_nodes, uint32_t nodes_cap, uint32_t *out_nodes_len,
    uint8_t         *dst_text,  uint32_t text_cap,  uint32_t *out_text_len
);
#endif

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_DSP_A11Y_V1_H */

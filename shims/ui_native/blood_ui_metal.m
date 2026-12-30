/*
 * Blood DSP — Tier-2 Hardware-Accelerated macOS Metal GPU 2D Vector Renderer
 *
 * Executes Blood's plugin-agnostic `BloodDrawCmdV1` + `BloodPathSegV1` command stream
 * (all 20 opcodes `0..19`) directly on Apple Silicon / Metal GPUs:
 *   - Analytical SDF anti-aliased instanced shaders (synced with `blood_ui_shaders.metal`)
 *   - CoreText shelf-allocated R8Unorm glyph texture atlas (all 16 font slots + fallback fonts)
 *   - 128-bit hash-cached CoreGraphics BGRA8Unorm Bezier path tile atlas (4096x4096)
 *   - Nested arbitrary transformed rounded-rect SDF clips & offscreen transparency layers
 *   - Zero-copy live `CAMetalLayer` presentation + ImageIO headless PNG readback
 *
 * Compiled with `-fobjc-arc -O2 -Wall -Wextra -Werror`. Zero ObjC `@interface` classes
 * are defined in this TU so multiple plugins can link it without ObjC runtime collisions.
 */

#import "blood_ui_metal.h"
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/QuartzCore.h>
#include "blood_default_fonts.h"
#include "blood_ui_assets.h"
#include "blood_ui_macos.h" /* blood_mac_decode_image_asset */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* Configuration & Constants                                                 */
/* ========================================================================= */

#define BLOOD_METAL_FONT_SLOTS       BLOOD_FONT_MAX_SLOTS
#define BLOOD_METAL_CTFONT_CAP       256u
#define BLOOD_METAL_FALLBACK_CAP     64u
#define BLOOD_METAL_GRAD_CACHE_CAP   64u
#define BLOOD_METAL_LINE_CACHE_SIZE  1024u
#define BLOOD_METAL_LINE_CACHE_MASK  (BLOOD_METAL_LINE_CACHE_SIZE - 1u)
#define BLOOD_METAL_GSTATE_MAX       32u
#define BLOOD_METAL_LAYER_POOL_MAX   4u

#define BLOOD_METAL_GLYPH_ATLAS_W    2048u
#define BLOOD_METAL_GLYPH_ATLAS_H    2048u
#define BLOOD_METAL_GLYPH_CACHE_SIZE 8192u
#define BLOOD_METAL_GLYPH_CACHE_MASK (BLOOD_METAL_GLYPH_CACHE_SIZE - 1u)

#define BLOOD_METAL_PATH_ATLAS_W     4096u
#define BLOOD_METAL_PATH_ATLAS_H     4096u
#define BLOOD_METAL_PATH_CACHE_SIZE  2048u
#define BLOOD_METAL_PATH_CACHE_MASK  (BLOOD_METAL_PATH_CACHE_SIZE - 1u)

#define BLOOD_METAL_INIT_INST_CAP    4096u
#define BLOOD_METAL_INIT_CLIP_CAP    512u

/* ========================================================================= */
/* GPU-Shared Structures (exact layout match with blood_ui_shaders.metal)    */
/* ========================================================================= */

enum BloodMetalPrimKind {
    BLOOD_METAL_FILL_RRECT          = 0u,
    BLOOD_METAL_STROKE_RRECT        = 1u,
    BLOOD_METAL_FILL_CIRCLE         = 2u,
    BLOOD_METAL_STROKE_CIRCLE       = 3u,
    BLOOD_METAL_LINE                = 4u,
    BLOOD_METAL_ARC                 = 5u,
    BLOOD_METAL_FILL_PATTERN        = 6u,
    BLOOD_METAL_GLYPH_QUAD          = 7u,
    BLOOD_METAL_PATH_QUAD           = 8u,
    BLOOD_METAL_LAYER_QUAD          = 9u,
    BLOOD_METAL_SHADOW_RRECT        = 10u,
    BLOOD_METAL_SHADOW_CIRCLE       = 11u,
    BLOOD_METAL_SHADOW_STROKE_RRECT = 12u,
    BLOOD_METAL_SHADOW_STROKE_CIRCLE= 13u,
    BLOOD_METAL_SHADOW_LINE         = 14u,
    BLOOD_METAL_SHADOW_ARC          = 15u,
    BLOOD_METAL_SHADOW_GLYPH        = 16u,
    BLOOD_METAL_IMAGE_QUAD          = 17u,
};

typedef struct BloodMetalUniforms {
    float viewport_logical[2];
    float scale;
    float inv_scale;
    float glyph_atlas_inv[2];
    float path_atlas_inv[2];
} BloodMetalUniforms;

typedef struct BloodMetalClip {
    float    rect[4];
    float    inv_m0[4];
    float    inv_m1[4];
    int32_t  parent_idx;
    uint32_t flags;
    uint32_t _pad0;
    uint32_t _pad1;
} BloodMetalClip;

typedef struct BloodMetalInstance {
    uint32_t kind;
    uint32_t paint_kind;
    uint32_t flags;
    int32_t  clip_idx;

    uint32_t color0;
    uint32_t color1;
    float    opacity;
    float    px_scale;

    float    geom[4];
    float    style[4];
    float    grad[4];
    float    bbox[4];
    float    m0[4];
    float    m1[4];
} BloodMetalInstance;

_Static_assert(sizeof(BloodMetalUniforms) == 32u, "BloodMetalUniforms must be 32 bytes");
_Static_assert(sizeof(BloodMetalClip) == 64u, "BloodMetalClip must be 64 bytes");
_Static_assert(sizeof(BloodMetalInstance) == 128u, "BloodMetalInstance must be 128 bytes");

/* ========================================================================= */
/* Embedded Canonical MSL Shader Source (synced with blood_ui_shaders.metal) */
/* ========================================================================= */

static const char kBloodUiMetalShaderSource[] =
    "// Blood DSP — Tier-2 Hardware-Accelerated Metal GPU UI Shaders (MSL 2.4+)\n"
    "//\n"
    "// Canonical Metal Shading Language implementation for the BloodDrawCmdV1 command stream:\n"
    "//   - Analytical SDF anti-aliased filled & stroked rounded rects (solid, linear, radial,\n"
    "//     BLOOD_RRECT_BOTTOM_ONLY, dashed strokes with phase)\n"
    "//   - Analytical SDF anti-aliased filled & stroked circles (solid, linear, radial, dashed)\n"
    "//   - Analytical SDF anti-aliased lines (flat & round caps, solid & dashed with phase)\n"
    "//   - Analytical SDF anti-aliased circular arcs (0 = +X / 3 o'clock, CW in Y-down, radians,\n"
    "//     flat & round caps, solid & dashed with phase)\n"
    "//   - Analytical procedural tiled patterns (SCANLINES, DIAGONAL, DOTS, CROSSHATCH)\n"
    "//   - Exact 2D Gaussian analytical shadows for rounded rects & circles + SDF glow shadows\n"
    "//     for strokes + clamped GPU Gaussian glow for shadowed CoreText glyphs\n"
    "//   - Textured quads for CoreText glyph atlas (R8Unorm) & cached Bezier path tiles (BGRA8Unorm)\n"
    "//   - Nested arbitrary transformed rounded-rect SDF clipping + 2D affine transforms + group opacity\n"
    "//   - Zero-copy fullscreen blit pass for live CAMetalLayer presentation\n"
    "\n"
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "\n"
    "// Must match BloodPaintKindV1 / BloodPatternKindV1 / flags in blood_dsp_ui_v1.h\n"
    "constant uint kBloodPaintSolid  = 0u;\n"
    "constant uint kBloodPaintLinear = 1u;\n"
    "constant uint kBloodPaintRadial = 2u;\n"
    "\n"
    "constant uint kBloodPatternScanlines  = 0u;\n"
    "constant uint kBloodPatternDiagonal   = 1u;\n"
    "constant uint kBloodPatternDots       = 2u;\n"
    "constant uint kBloodPatternCrosshatch = 3u;\n"
    "\n"
    "constant uint kBloodStrokeCapRound   = (1u << 0u);\n"
    "constant uint kBloodStrokeDashed     = (1u << 2u);\n"
    "constant uint kBloodRRectBottomOnly  = (1u << 4u);\n"
    "\n"
    "// Primitive kinds matching BloodMetalPrimKind in blood_ui_metal.m\n"
    "constant uint kPrimFillRRect          = 0u;\n"
    "constant uint kPrimStrokeRRect        = 1u;\n"
    "constant uint kPrimFillCircle         = 2u;\n"
    "constant uint kPrimStrokeCircle       = 3u;\n"
    "constant uint kPrimLine               = 4u;\n"
    "constant uint kPrimArc                = 5u;\n"
    "constant uint kPrimFillPattern        = 6u;\n"
    "constant uint kPrimGlyphQuad          = 7u;\n"
    "constant uint kPrimPathQuad           = 8u;\n"
    "constant uint kPrimLayerQuad          = 9u;\n"
    "constant uint kPrimShadowRRect        = 10u;\n"
    "constant uint kPrimShadowCircle       = 11u;\n"
    "constant uint kPrimShadowStrokeRRect  = 12u;\n"
    "constant uint kPrimShadowStrokeCircle = 13u;\n"
    "constant uint kPrimShadowLine         = 14u;\n"
    "constant uint kPrimShadowArc          = 15u;\n"
    "constant uint kPrimShadowGlyph        = 16u;\n"
    "constant uint kPrimImageQuad          = 17u;\n"
    "\n"
    "// Must match BLOOD_IMAGE_NEAREST in blood_dsp_ui_v1.h\n"
    "constant uint kBloodImageNearest = (1u << 8u);\n"
    "\n"
    "constant float kTwoPi  = 6.28318530718f;\n"
    "constant float kPi     = 3.14159265359f;\n"
    "constant float kHalfPi = 1.57079632679f;\n"
    "constant float kSqrt2  = 1.41421356237f;\n"
    "constant float kInvSq2 = 0.70710678118f;\n"
    "\n"
    "struct BloodMetalUniforms {\n"
    "    float2 viewport_logical;\n"
    "    float  scale;\n"
    "    float  inv_scale;\n"
    "    float2 glyph_atlas_inv;\n"
    "    float2 path_atlas_inv;\n"
    "};\n"
    "\n"
    "struct BloodMetalClip {\n"
    "    float4 rect;       // (x, y, w, h) in clip-local space\n"
    "    float4 inv_m0;     // (inv_a, inv_c, inv_tx, radius)\n"
    "    float4 inv_m1;     // (inv_b, inv_d, inv_ty, inv_aa)\n"
    "    int    parent_idx; // -1 if root\n"
    "    uint   flags;      // kBloodRRectBottomOnly\n"
    "    uint   _pad0;\n"
    "    uint   _pad1;\n"
    "};\n"
    "\n"
    "struct BloodMetalInstance {\n"
    "    uint   kind;\n"
    "    uint   paint_kind;\n"
    "    uint   flags;\n"
    "    int    clip_idx;\n"
    "\n"
    "    uint   color0;\n"
    "    uint   color1;\n"
    "    float  opacity;\n"
    "    float  px_scale;\n"
    "\n"
    "    float4 geom;\n"
    "    float4 style;\n"
    "    float4 grad;\n"
    "    float4 bbox;\n"
    "    float4 m0;\n"
    "    float4 m1;\n"
    "};\n"
    "\n"
    "struct PrimVertexOut {\n"
    "    float4 position   [[position]];\n"
    "    float2 local_pos;\n"
    "    float2 canvas_pos;\n"
    "    uint   iid        [[flat]];\n"
    "};\n"
    "\n"
    "// ============================================================================\n"
    "// Helpers: Color, Math, Affine, Analytical SDFs\n"
    "// ============================================================================\n"
    "\n"
    "static inline float4 unpack_rgba8(uint packed) {\n"
    "    return float4(\n"
    "        float(packed & 0xFFu),\n"
    "        float((packed >> 8u) & 0xFFu),\n"
    "        float((packed >> 16u) & 0xFFu),\n"
    "        float((packed >> 24u) & 0xFFu)\n"
    "    ) * (1.0f / 255.0f);\n"
    "}\n"
    "\n"
    "static inline float fmod_pos(float x, float period) {\n"
    "    return x - period * floor(x / period);\n"
    "}\n"
    "\n"
    "static inline float fmod_centered(float x, float period) {\n"
    "    float r = fmod_pos(x + 0.5f * period, period) - 0.5f * period;\n"
    "    return r;\n"
    "}\n"
    "\n"
    "static inline float erf_approx(float x) {\n"
    "    float s = (x < 0.0f) ? -1.0f : 1.0f;\n"
    "    float a = abs(x);\n"
    "    float t = 1.0f + (0.278393f + (0.230389f + (0.000972f + 0.078108f * a) * a) * a) * a;\n"
    "    float t2 = t * t;\n"
    "    return s - s / (t2 * t2);\n"
    "}\n"
    "\n"
    "static inline float gauss_box_1d(float x0, float x1, float sigma) {\n"
    "    float inv = 1.0f / (max(sigma, 1e-4f) * kSqrt2);\n"
    "    return 0.5f * (erf_approx(x1 * inv) - erf_approx(x0 * inv));\n"
    "}\n"
    "\n"
    "static inline float4 eval_paint(\n"
    "    uint paint_kind,\n"
    "    uint color0,\n"
    "    uint color1,\n"
    "    float4 grad,\n"
    "    float2 local_pos\n"
    ") {\n"
    "    float4 c0 = unpack_rgba8(color0);\n"
    "    if (paint_kind == kBloodPaintSolid) {\n"
    "        return c0;\n"
    "    }\n"
    "    float4 c1 = unpack_rgba8(color1);\n"
    "    if (paint_kind == kBloodPaintLinear) {\n"
    "        float2 a = grad.xy;\n"
    "        float2 ab = grad.zw - a;\n"
    "        float denom = dot(ab, ab);\n"
    "        float t = (denom > 1e-8f) ? saturate(dot(local_pos - a, ab) / denom) : 0.0f;\n"
    "        return mix(c0, c1, t);\n"
    "    }\n"
    "    if (paint_kind == kBloodPaintRadial) {\n"
    "        float2 ctr = grad.xy;\n"
    "        float r0 = max(grad.z, 0.0f);\n"
    "        float r1 = max(grad.w, 0.0f);\n"
    "        float d = length(local_pos - ctr);\n"
    "        float denom = r1 - r0;\n"
    "        float t = (abs(denom) > 1e-6f) ? saturate((d - r0) / denom) : ((d >= r1) ? 1.0f : 0.0f);\n"
    "        return mix(c0, c1, t);\n"
    "    }\n"
    "    return c0;\n"
    "}\n"
    "\n"
    "// Signed distance to a rounded rectangle in Y-down coordinates.\n"
    "// `p` is relative to box center, `b` is half-size (w*0.5, h*0.5).\n"
    "// Supports `bottom_only` (sharp top corners, rounded bottom-left/bottom-right, even when rad > h/2).\n"
    "static inline float sd_rrect(float2 p, float2 b, float rad, bool bottom_only) {\n"
    "    if (rad <= 0.15f) {\n"
    "        float2 q = abs(p) - b;\n"
    "        return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f);\n"
    "    }\n"
    "    if (bottom_only) {\n"
    "        float r_bot = clamp(rad, 0.0f, min(b.x, b.y * 2.0f));\n"
    "        float d_top = -b.y - p.y;\n"
    "        float ax = abs(p.x);\n"
    "        if (d_top > 0.0f && ax > b.x) {\n"
    "            return length(float2(ax - b.x, d_top));\n"
    "        }\n"
    "        float2 qc = float2(ax - (b.x - r_bot), p.y - (b.y - r_bot));\n"
    "        float d_bot = (qc.x > 0.0f && qc.y > 0.0f)\n"
    "            ? (length(qc) - r_bot)\n"
    "            : max(ax - b.x, p.y - b.y);\n"
    "        return max(d_bot, d_top);\n"
    "    }\n"
    "    float r = clamp(rad, 0.0f, min(b.x, b.y));\n"
    "    float2 q = abs(p) - b + r;\n"
    "    return min(max(q.x, q.y), 0.0f) + length(max(q, 0.0f)) - r;\n"
    "}\n"
    "\n"
    "// Miter-aware signed distance for stroked rounded rectangles so sharp corners stay crisp 90 deg.\n"
    "static inline float sd_rrect_stroke(float2 p, float2 b, float rad, bool bottom_only, float half_w) {\n"
    "    if (rad <= 0.15f) {\n"
    "        float2 q = abs(p) - b;\n"
    "        return abs(max(q.x, q.y)) - half_w;\n"
    "    }\n"
    "    if (bottom_only) {\n"
    "        float r_bot = clamp(rad, 0.0f, min(b.x, b.y * 2.0f));\n"
    "        if (p.y < (b.y - r_bot)) {\n"
    "            float2 q = float2(abs(p.x) - b.x, -b.y - p.y);\n"
    "            return abs(max(q.x, q.y)) - half_w;\n"
    "        }\n"
    "    }\n"
    "    float sd = sd_rrect(p, b, rad, bottom_only);\n"
    "    return abs(sd) - half_w;\n"
    "}\n"
    "\n"
    "// Clockwise arc-length perimeter coordinate along a rounded rectangle starting at top-left.\n"
    "static inline float rrect_perimeter_pos(float2 p, float2 b, float rad, bool bottom_only) {\n"
    "    float r_bot = (rad <= 0.15f) ? 0.0f\n"
    "        : (bottom_only ? clamp(rad, 0.0f, min(b.x, b.y * 2.0f)) : clamp(rad, 0.0f, min(b.x, b.y)));\n"
    "    float r_top = bottom_only ? 0.0f : r_bot;\n"
    "\n"
    "    float l_top   = max(2.0f * b.x - 2.0f * r_top, 0.0f);\n"
    "    float a_tr    = kHalfPi * r_top;\n"
    "    float l_right = max(2.0f * b.y - r_top - r_bot, 0.0f);\n"
    "    float a_br    = kHalfPi * r_bot;\n"
    "    float l_bot   = max(2.0f * b.x - 2.0f * r_bot, 0.0f);\n"
    "    float a_bl    = kHalfPi * r_bot;\n"
    "    float l_left  = l_right;\n"
    "\n"
    "    // Corner arc checks\n"
    "    if (r_top > 0.0f && p.x > (b.x - r_top) && p.y < -(b.y - r_top)) {\n"
    "        float dx = p.x - (b.x - r_top);\n"
    "        float dy = -(p.y + (b.y - r_top));\n"
    "        float ang = clamp(atan2(dx, dy), 0.0f, kHalfPi);\n"
    "        return l_top + ang * r_top;\n"
    "    }\n"
    "    if (r_bot > 0.0f && p.x > (b.x - r_bot) && p.y > (b.y - r_bot)) {\n"
    "        float dx = p.x - (b.x - r_bot);\n"
    "        float dy = p.y - (b.y - r_bot);\n"
    "        float ang = clamp(atan2(dy, dx), 0.0f, kHalfPi);\n"
    "        return l_top + a_tr + l_right + ang * r_bot;\n"
    "    }\n"
    "    if (r_bot > 0.0f && p.x < -(b.x - r_bot) && p.y > (b.y - r_bot)) {\n"
    "        float dx = -(p.x + (b.x - r_bot));\n"
    "        float dy = p.y - (b.y - r_bot);\n"
    "        float ang = clamp(atan2(dx, dy), 0.0f, kHalfPi);\n"
    "        return l_top + a_tr + l_right + a_br + l_bot + ang * r_bot;\n"
    "    }\n"
    "    if (r_top > 0.0f && p.x < -(b.x - r_top) && p.y < -(b.y - r_top)) {\n"
    "        float dx = -(p.x + (b.x - r_top));\n"
    "        float dy = -(p.y + (b.y - r_top));\n"
    "        float ang = clamp(atan2(dy, dx), 0.0f, kHalfPi);\n"
    "        return l_top + a_tr + l_right + a_br + l_bot + a_bl + l_left + ang * r_top;\n"
    "    }\n"
    "\n"
    "    // Straight edges: pick nearest face\n"
    "    float dx_edge = abs(p.x) - b.x;\n"
    "    float dy_edge = abs(p.y) - b.y;\n"
    "    if (dy_edge >= dx_edge) {\n"
    "        if (p.y <= 0.0f) {\n"
    "            return clamp(p.x + (b.x - r_top), 0.0f, l_top);\n"
    "        } else {\n"
    "            return l_top + a_tr + l_right + a_br + clamp((b.x - r_bot) - p.x, 0.0f, l_bot);\n"
    "        }\n"
    "    } else {\n"
    "        if (p.x >= 0.0f) {\n"
    "            return l_top + a_tr + clamp(p.y + (b.y - r_top), 0.0f, l_right);\n"
    "        } else {\n"
    "            return l_top + a_tr + l_right + a_br + l_bot + a_bl + clamp((b.y - r_bot) - p.y, 0.0f, l_left);\n"
    "        }\n"
    "    }\n"
    "}\n"
    "\n"
    "static inline float sd_line_subseg(\n"
    "    float s,\n"
    "    float d_perp,\n"
    "    float d0,\n"
    "    float d1,\n"
    "    float half_w,\n"
    "    bool round_cap\n"
    ") {\n"
    "    if (round_cap) {\n"
    "        float tc = clamp(s, d0, d1);\n"
    "        return length(float2(s - tc, d_perp)) - half_w;\n"
    "    }\n"
    "    float mid = 0.5f * (d0 + d1);\n"
    "    float hlen = 0.5f * (d1 - d0);\n"
    "    float2 q = float2(abs(s - mid) - hlen, d_perp - half_w);\n"
    "    return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f);\n"
    "}\n"
    "\n"
    "static inline float sd_line_full(\n"
    "    float2 p,\n"
    "    float2 a,\n"
    "    float2 b,\n"
    "    float half_w,\n"
    "    uint flags,\n"
    "    float4 dash_params\n"
    ") {\n"
    "    float2 ba = b - a;\n"
    "    float seg_len = length(ba);\n"
    "    bool round_cap = (flags & kBloodStrokeCapRound) != 0u;\n"
    "    if (seg_len < 1e-5f) {\n"
    "        return round_cap ? (length(p - a) - half_w) : 1e6f;\n"
    "    }\n"
    "    float2 dir = ba / seg_len;\n"
    "    float2 rel = p - a;\n"
    "    float s = dot(rel, dir);\n"
    "    float d_perp = abs(rel.x * (-dir.y) + rel.y * dir.x);\n"
    "\n"
    "    bool dashed = ((flags & kBloodStrokeDashed) != 0u) && (dash_params.x > 0.0f);\n"
    "    if (!dashed) {\n"
    "        return sd_line_subseg(s, d_perp, 0.0f, seg_len, half_w, round_cap);\n"
    "    }\n"
    "\n"
    "    float dash = dash_params.x;\n"
    "    float gap = (dash_params.y > 0.0f) ? dash_params.y : dash;\n"
    "    float phase = dash_params.z;\n"
    "    float period = dash + gap;\n"
    "    float k0 = floor((s + phase) / period);\n"
    "\n"
    "    float best = 1e6f;\n"
    "    for (int dk = -1; dk <= 1; ++dk) {\n"
    "        float k = k0 + float(dk);\n"
    "        float d0 = max(0.0f, k * period - phase);\n"
    "        float d1 = min(seg_len, k * period + dash - phase);\n"
    "        if (d1 > d0) {\n"
    "            best = min(best, sd_line_subseg(s, d_perp, d0, d1, half_w, round_cap));\n"
    "        }\n"
    "    }\n"
    "    return best;\n"
    "}\n"
    "\n"
    "static inline float sd_solid_arc_sector(\n"
    "    float2 p,\n"
    "    float r,\n"
    "    float a0,\n"
    "    float sweep,\n"
    "    float half_w,\n"
    "    bool round_cap\n"
    ") {\n"
    "    float dist_c = length(p);\n"
    "    float d_ring = abs(dist_c - r) - half_w;\n"
    "    if (sweep >= kTwoPi - 1e-4f) {\n"
    "        return d_ring;\n"
    "    }\n"
    "    if (sweep <= 1e-5f) {\n"
    "        return 1e6f;\n"
    "    }\n"
    "\n"
    "    float hsw = 0.5f * sweep;\n"
    "    float amid = a0 + hsw;\n"
    "    float ca = cos(amid);\n"
    "    float sa = sin(amid);\n"
    "    float2 q = float2(ca * p.x + sa * p.y, abs(-sa * p.x + ca * p.y));\n"
    "    float aq = atan2(q.y, q.x);\n"
    "\n"
    "    float ch = cos(hsw);\n"
    "    float sh = sin(hsw);\n"
    "    if (round_cap) {\n"
    "        if (aq <= hsw) {\n"
    "            return d_ring;\n"
    "        }\n"
    "        float2 ep = float2(ch, sh) * r;\n"
    "        return length(q - ep) - half_w;\n"
    "    }\n"
    "\n"
    "    // Flat/butt caps\n"
    "    float2 n_end = float2(ch, sh);\n"
    "    float2 t_end = float2(-sh, ch);\n"
    "    if (aq <= hsw) {\n"
    "        float d_cap = ((hsw - aq) < kHalfPi) ? dot(q, t_end) : -1e6f;\n"
    "        return max(d_ring, d_cap);\n"
    "    }\n"
    "    float proj = clamp(dot(q, n_end), max(r - half_w, 0.0f), r + half_w);\n"
    "    return length(q - n_end * proj);\n"
    "}\n"
    "\n"
    "static inline float sd_arc_full(\n"
    "    float2 p,\n"
    "    float r,\n"
    "    float a0,\n"
    "    float a1,\n"
    "    float half_w,\n"
    "    uint flags,\n"
    "    float4 dash_params\n"
    ") {\n"
    "    if (r <= 1e-4f) return 1e6f;\n"
    "    float sweep = a1 - a0;\n"
    "    if (sweep < 0.0f) {\n"
    "        sweep = fmod_pos(sweep, kTwoPi);\n"
    "        if (sweep <= 1e-5f) sweep = kTwoPi;\n"
    "    }\n"
    "    bool round_cap = (flags & kBloodStrokeCapRound) != 0u;\n"
    "    bool dashed = ((flags & kBloodStrokeDashed) != 0u) && (dash_params.x > 0.0f);\n"
    "    if (!dashed) {\n"
    "        return sd_solid_arc_sector(p, r, a0, sweep, half_w, round_cap);\n"
    "    }\n"
    "\n"
    "    float total_len = min(sweep, kTwoPi) * r;\n"
    "    float dash = dash_params.x;\n"
    "    float gap = (dash_params.y > 0.0f) ? dash_params.y : dash;\n"
    "    float phase = dash_params.z;\n"
    "    float period = dash + gap;\n"
    "\n"
    "    float ang = atan2(p.y, p.x);\n"
    "    float rel = fmod_pos(ang - a0, kTwoPi);\n"
    "    float s = rel * r;\n"
    "    float k0 = floor((s + phase) / period);\n"
    "\n"
    "    float best = 1e6f;\n"
    "    for (int dk = -1; dk <= 1; ++dk) {\n"
    "        float k = k0 + float(dk);\n"
    "        float d0 = max(0.0f, k * period - phase);\n"
    "        float d1 = min(total_len, k * period + dash - phase);\n"
    "        if (d1 > d0) {\n"
    "            float sa0 = a0 + d0 / r;\n"
    "            float ssw = (d1 - d0) / r;\n"
    "            best = min(best, sd_solid_arc_sector(p, r, sa0, ssw, half_w, round_cap));\n"
    "        }\n"
    "    }\n"
    "    // Check wrap-around near start of full circle\n"
    "    if (sweep >= kTwoPi - 1e-3f && rel > kPi) {\n"
    "        float d0 = max(0.0f, -phase);\n"
    "        float d1 = min(total_len, dash - phase);\n"
    "        if (d1 > d0) {\n"
    "            best = min(best, sd_solid_arc_sector(p, r, a0 + d0 / r, (d1 - d0) / r, half_w, round_cap));\n"
    "        }\n"
    "    }\n"
    "    return best;\n"
    "}\n"
    "\n"
    "// Exact 2D Gaussian blur of a rounded rectangle (including bottom-only) via 5-slice vertical\n"
    "// integration with telescoped erf evaluations.\n"
    "static inline float shadow_rrect_gauss(float2 p, float2 b, float rad, bool bottom_only, float blur, float px_scale) {\n"
    "    if (blur <= 0.25f) {\n"
    "        float sd = sd_rrect(p, b, rad, bottom_only);\n"
    "        return saturate(0.5f - sd * px_scale);\n"
    "    }\n"
    "    float sigma = max(blur * 0.5f, 0.5f);\n"
    "    if (rad <= 0.15f) {\n"
    "        float gx = gauss_box_1d(p.x - b.x, p.x + b.x, sigma);\n"
    "        float gy = gauss_box_1d(p.y - b.y, p.y + b.y, sigma);\n"
    "        return saturate(gx * gy);\n"
    "    }\n"
    "    float r_bot = bottom_only\n"
    "        ? clamp(rad, 0.0f, min(b.x, b.y * 2.0f))\n"
    "        : clamp(rad, 0.0f, min(b.x, b.y));\n"
    "    float r_top = bottom_only ? 0.0f : r_bot;\n"
    "\n"
    "    float y_lo = max(-b.y, p.y - 2.8f * sigma);\n"
    "    float y_hi = min(b.y, p.y + 2.8f * sigma);\n"
    "    if (y_hi <= y_lo) return 0.0f;\n"
    "\n"
    "    float inv = 1.0f / (sigma * kSqrt2);\n"
    "    float step = (y_hi - y_lo) * 0.2f; // 1/5\n"
    "    float prev_erf = erf_approx((y_lo - p.y) * inv);\n"
    "    float acc = 0.0f;\n"
    "    for (int i = 0; i < 5; ++i) {\n"
    "        float y0 = y_lo + float(i) * step;\n"
    "        float y1 = y0 + step;\n"
    "        float next_erf = erf_approx((y1 - p.y) * inv);\n"
    "        float wy = 0.5f * (next_erf - prev_erf);\n"
    "        prev_erf = next_erf;\n"
    "\n"
    "        float ym = 0.5f * (y0 + y1);\n"
    "        float hw = b.x;\n"
    "        if (bottom_only) {\n"
    "            if (r_bot > 0.0f && ym > (b.y - r_bot)) {\n"
    "                float dy = ym - (b.y - r_bot);\n"
    "                hw = (b.x - r_bot) + sqrt(max(r_bot * r_bot - dy * dy, 0.0f));\n"
    "            }\n"
    "        } else {\n"
    "            float ay = abs(ym);\n"
    "            if (r_top > 0.0f && ay > (b.y - r_top)) {\n"
    "                float dy = ay - (b.y - r_top);\n"
    "                hw = (b.x - r_top) + sqrt(max(r_top * r_top - dy * dy, 0.0f));\n"
    "            }\n"
    "        }\n"
    "        float gx = 0.5f * (erf_approx((p.x + hw) * inv) - erf_approx((p.x - hw) * inv));\n"
    "        acc += wy * gx;\n"
    "    }\n"
    "    return saturate(acc);\n"
    "}\n"
    "\n"
    "// Exact 2D Gaussian blur of a filled circle exploiting radial symmetry (4 half-slices == 8 full slices).\n"
    "static inline float shadow_circle_gauss(float2 p, float r, float blur, float px_scale) {\n"
    "    float dist = length(p);\n"
    "    if (blur <= 0.25f) {\n"
    "        return saturate(0.5f - (dist - r) * px_scale);\n"
    "    }\n"
    "    float sigma = max(blur * 0.5f, 0.5f);\n"
    "    if (dist > r + 3.0f * sigma) return 0.0f;\n"
    "\n"
    "    float y_hi = min(r, 2.8f * sigma);\n"
    "    if (y_hi <= 1e-5f) return 0.0f;\n"
    "\n"
    "    float inv = 1.0f / (sigma * kSqrt2);\n"
    "    float step = y_hi * 0.25f; // 4 slices on [0, y_hi], mirrored via radial symmetry\n"
    "    float prev_erf = 0.0f;\n"
    "    float acc = 0.0f;\n"
    "    for (int i = 0; i < 4; ++i) {\n"
    "        float y0 = float(i) * step;\n"
    "        float y1 = y0 + step;\n"
    "        float next_erf = erf_approx(y1 * inv);\n"
    "        float wy = next_erf - prev_erf; // 2 * 0.5 * (next - prev)\n"
    "        prev_erf = next_erf;\n"
    "\n"
    "        float ym = 0.5f * (y0 + y1);\n"
    "        float hw = sqrt(max(r * r - ym * ym, 0.0f));\n"
    "        float gx = 0.5f * (erf_approx((dist + hw) * inv) - erf_approx((dist - hw) * inv));\n"
    "        acc += wy * gx;\n"
    "    }\n"
    "    return saturate(acc);\n"
    "}\n"
    "\n"
    "// ============================================================================\n"
    "// Instanced Primitive Vertex & Fragment Shaders\n"
    "// ============================================================================\n"
    "\n"
    "vertex PrimVertexOut blood_ui_prim_vs(\n"
    "    uint vid [[vertex_id]],\n"
    "    uint iid [[instance_id]],\n"
    "    constant BloodMetalUniforms &u [[buffer(0)]],\n"
    "    device const BloodMetalInstance *instances [[buffer(1)]]\n"
    ") {\n"
    "    device const BloodMetalInstance &inst = instances[iid];\n"
    "\n"
    "    // Triangle strip corners: 0=(minX,minY), 1=(maxX,minY), 2=(minX,maxY), 3=(maxX,maxY)\n"
    "    float2 local_pos = float2(\n"
    "        ((vid & 1u) != 0u) ? inst.bbox.z : inst.bbox.x,\n"
    "        ((vid & 2u) != 0u) ? inst.bbox.w : inst.bbox.y\n"
    "    );\n"
    "\n"
    "    float2 canvas_pos = float2(\n"
    "        inst.m0.x * local_pos.x + inst.m0.y * local_pos.y + inst.m0.z,\n"
    "        inst.m1.x * local_pos.x + inst.m1.y * local_pos.y + inst.m1.z\n"
    "    );\n"
    "\n"
    "    float2 ndc = float2(\n"
    "        (canvas_pos.x / u.viewport_logical.x) * 2.0f - 1.0f,\n"
    "        1.0f - (canvas_pos.y / u.viewport_logical.y) * 2.0f\n"
    "    );\n"
    "\n"
    "    PrimVertexOut out;\n"
    "    out.position = float4(ndc, 0.0f, 1.0f);\n"
    "    out.local_pos = local_pos;\n"
    "    out.canvas_pos = canvas_pos;\n"
    "    out.iid = iid;\n"
    "    return out;\n"
    "}\n"
    "\n"
    "fragment float4 blood_ui_prim_fs(\n"
    "    PrimVertexOut in [[stage_in]],\n"
    "    constant BloodMetalUniforms &u [[buffer(0)]],\n"
    "    device const BloodMetalInstance *instances [[buffer(1)]],\n"
    "    device const BloodMetalClip *clips [[buffer(2)]],\n"
    "    texture2d<float, access::sample> glyph_tex [[texture(0)]],\n"
    "    texture2d<float, access::sample> path_tex  [[texture(1)]],\n"
    "    texture2d<float, access::sample> layer_tex [[texture(2)]],\n"
    "    texture2d<float, access::sample> image_tex [[texture(3)]],\n"
    "    sampler lin_sampler [[sampler(0)]],\n"
    "    sampler mip_sampler [[sampler(1)]],\n"
    "    sampler near_sampler [[sampler(2)]]\n"
    ") {\n"
    "    (void)u;\n"
    "    device const BloodMetalInstance &inst = instances[in.iid];\n"
    "\n"
    "    // 1. Evaluate nested arbitrary transformed rounded-rect SDF clips\n"
    "    float clip_cov = 1.0f;\n"
    "    int cidx = inst.clip_idx;\n"
    "    int clip_guard = 0;\n"
    "    while (cidx >= 0 && clip_guard < 32) {\n"
    "        device const BloodMetalClip &cl = clips[cidx];\n"
    "        float2 cp = float2(\n"
    "            cl.inv_m0.x * in.canvas_pos.x + cl.inv_m0.y * in.canvas_pos.y + cl.inv_m0.z,\n"
    "            cl.inv_m1.x * in.canvas_pos.x + cl.inv_m1.y * in.canvas_pos.y + cl.inv_m1.z\n"
    "        );\n"
    "        float2 cb = cl.rect.zw * 0.5f;\n"
    "        float2 cc = cl.rect.xy + cb;\n"
    "        float cd = sd_rrect(cp - cc, cb, cl.inv_m0.w, (cl.flags & kBloodRRectBottomOnly) != 0u);\n"
    "        clip_cov *= saturate(0.5f - cd * cl.inv_m1.w);\n"
    "        if (clip_cov <= 0.001f) {\n"
    "            discard_fragment();\n"
    "        }\n"
    "        cidx = cl.parent_idx;\n"
    "        clip_guard++;\n"
    "    }\n"
    "\n"
    "    float px_scale = max(inst.px_scale, 0.25f);\n"
    "    uint kind = inst.kind;\n"
    "\n"
    "    // 2. Textured quads (glyph atlas, cached Bezier path tile, opacity transparency layer)\n"
    "    if (kind == kPrimGlyphQuad) {\n"
    "        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));\n"
    "        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);\n"
    "        float cov = glyph_tex.sample(lin_sampler, uv).r;\n"
    "        float4 col = unpack_rgba8(inst.color0);\n"
    "        float a = col.a * cov * clip_cov * inst.opacity;\n"
    "        if (a <= 0.0005f) discard_fragment();\n"
    "        return float4(col.rgb * a, a);\n"
    "    }\n"
    "\n"
    "    if (kind == kPrimShadowGlyph) {\n"
    "        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));\n"
    "        float2 uv_min = inst.grad.xy;\n"
    "        float2 uv_max = inst.grad.zw;\n"
    "        float2 base_uv = mix(uv_min, uv_max, t);\n"
    "        float blur = inst.style.y;\n"
    "        float cov = 0.0f;\n"
    "        if (blur <= 0.4f) {\n"
    "            if (base_uv.x >= uv_min.x && base_uv.x <= uv_max.x\n"
    "                && base_uv.y >= uv_min.y && base_uv.y <= uv_max.y) {\n"
    "                cov = glyph_tex.sample(lin_sampler, base_uv).r;\n"
    "            }\n"
    "        } else {\n"
    "            float sigma = max(blur * 0.5f, 0.5f);\n"
    "            float step_l = sigma * 0.85f;\n"
    "            float2 uv_per_local = (uv_max - uv_min) / max(inst.geom.zw, float2(1e-5f));\n"
    "            float2 step_uv = uv_per_local * step_l;\n"
    "            float w_sum = 0.0f;\n"
    "            float inv_2s2 = 0.5f / (sigma * sigma);\n"
    "            for (int iy = -2; iy <= 2; ++iy) {\n"
    "                float dy = float(iy) * step_l;\n"
    "                for (int ix = -2; ix <= 2; ++ix) {\n"
    "                    float dx = float(ix) * step_l;\n"
    "                    float w = exp(-(dx * dx + dy * dy) * inv_2s2);\n"
    "                    float2 suv = base_uv + float2(float(ix), float(iy)) * step_uv;\n"
    "                    float s = 0.0f;\n"
    "                    if (suv.x >= uv_min.x && suv.x <= uv_max.x\n"
    "                        && suv.y >= uv_min.y && suv.y <= uv_max.y) {\n"
    "                        s = glyph_tex.sample(lin_sampler, suv).r;\n"
    "                    }\n"
    "                    cov += w * s;\n"
    "                    w_sum += w;\n"
    "                }\n"
    "            }\n"
    "            cov = (w_sum > 0.0f) ? (cov / w_sum) : 0.0f;\n"
    "        }\n"
    "        float4 col = unpack_rgba8(inst.color0);\n"
    "        float a = col.a * cov * clip_cov * inst.opacity;\n"
    "        if (a <= 0.0005f) discard_fragment();\n"
    "        return float4(col.rgb * a, a);\n"
    "    }\n"
    "\n"
    "    if (kind == kPrimPathQuad) {\n"
    "        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));\n"
    "        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);\n"
    "        float4 texel = path_tex.sample(lin_sampler, uv); // premultiplied RGBA\n"
    "        float mult = clip_cov * inst.opacity;\n"
    "        float4 out_c = texel * mult;\n"
    "        if (out_c.a <= 0.0005f) discard_fragment();\n"
    "        return out_c;\n"
    "    }\n"
    "\n"
    "    if (kind == kPrimLayerQuad) {\n"
    "        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));\n"
    "        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);\n"
    "        float4 texel = layer_tex.sample(lin_sampler, uv); // premultiplied RGBA\n"
    "        float mult = clip_cov * inst.opacity;\n"
    "        float4 out_c = texel * mult;\n"
    "        if (out_c.a <= 0.0005f) discard_fragment();\n"
    "        return out_c;\n"
    "    }\n"
    "\n"
    "    // Registered bitmap image (BLOOD_DRAW_IMAGE): premultiplied RGBA texel x multiply tint,\n"
    "    // with a 1 px analytical edge so rotated sprites do not alias along the quad border.\n"
    "    if (kind == kPrimImageQuad) {\n"
    "        float2 rel = in.local_pos - inst.geom.xy;\n"
    "        float2 t = rel / max(inst.geom.zw, float2(1e-5f));\n"
    "        float2 uv = mix(inst.grad.xy, inst.grad.zw, saturate(t));\n"
    "        float4 texel = ((inst.flags & kBloodImageNearest) != 0u)\n"
    "            ? image_tex.sample(near_sampler, uv)\n"
    "            : image_tex.sample(mip_sampler, uv);\n"
    "        float2 edge_d = min(rel, inst.geom.zw - rel);\n"
    "        float edge_cov = saturate(min(edge_d.x, edge_d.y) * px_scale + 0.5f);\n"
    "        float4 tint = unpack_rgba8(inst.color0);\n"
    "        float4 out_c = texel * float4(tint.rgb * tint.a, tint.a) * (clip_cov * inst.opacity * edge_cov);\n"
    "        if (out_c.a <= 0.0005f) discard_fragment();\n"
    "        return out_c;\n"
    "    }\n"
    "\n"
    "    // 3. Procedural tiled pattern fill (SCANLINES, DIAGONAL, DOTS, CROSSHATCH)\n"
    "    if (kind == kPrimFillPattern) {\n"
    "        float2 b = inst.geom.zw * 0.5f;\n"
    "        float2 c = inst.geom.xy + b;\n"
    "        float sd = sd_rrect(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u);\n"
    "        float shape_cov = saturate(0.5f - sd * px_scale);\n"
    "        if (shape_cov <= 0.0005f) discard_fragment();\n"
    "\n"
    "        float4 bg = unpack_rgba8(inst.color1);\n"
    "        float4 fg = unpack_rgba8(inst.color0);\n"
    "\n"
    "        float2 lp = in.local_pos - inst.geom.xy;\n"
    "        float sp = max(inst.grad.x, 2.0f);\n"
    "        float lw = max(inst.style.y, 0.25f);\n"
    "        float pat_d = 1e6f;\n"
    "\n"
    "        if (inst.paint_kind == kBloodPatternScanlines) {\n"
    "            float ry = fmod_pos(lp.y, sp);\n"
    "            pat_d = abs(ry - 0.5f * sp) - 0.5f * lw;\n"
    "        } else if (inst.paint_kind == kBloodPatternDiagonal) {\n"
    "            pat_d = abs(fmod_centered(lp.x + lp.y, sp)) * kInvSq2 - 0.5f * lw;\n"
    "        } else if (inst.paint_kind == kBloodPatternDots) {\n"
    "            float dr = clamp(sp * 0.16f, 0.75f, 2.0f);\n"
    "            float2 cell = float2(fmod_pos(lp.x, sp), fmod_pos(lp.y, sp)) - float2(0.5f * sp);\n"
    "            pat_d = length(cell) - dr;\n"
    "        } else if (inst.paint_kind == kBloodPatternCrosshatch) {\n"
    "            float d1 = abs(fmod_centered(lp.x + lp.y, sp)) * kInvSq2 - 0.5f * lw;\n"
    "            float d2 = abs(fmod_centered(lp.x - lp.y, sp)) * kInvSq2 - 0.5f * lw;\n"
    "            pat_d = min(d1, d2);\n"
    "        }\n"
    "\n"
    "        float pat_cov = saturate(0.5f - pat_d * px_scale);\n"
    "        float4 bg_pm = float4(bg.rgb * bg.a, bg.a);\n"
    "        float fg_a = fg.a * pat_cov;\n"
    "        float4 fg_pm = float4(fg.rgb * fg_a, fg_a);\n"
    "        float4 comp = fg_pm + bg_pm * (1.0f - fg_pm.a);\n"
    "        float4 out_c = comp * (shape_cov * clip_cov * inst.opacity);\n"
    "        if (out_c.a <= 0.0005f) discard_fragment();\n"
    "        return out_c;\n"
    "    }\n"
    "\n"
    "    // 4. Analytical Shadows\n"
    "    if (kind == kPrimShadowRRect) {\n"
    "        float2 b = inst.geom.zw * 0.5f;\n"
    "        float2 c = inst.geom.xy + b;\n"
    "        float cov = shadow_rrect_gauss(\n"
    "            in.local_pos - c, b, inst.style.x,\n"
    "            (inst.flags & kBloodRRectBottomOnly) != 0u,\n"
    "            inst.style.y, px_scale\n"
    "        );\n"
    "        float4 col = unpack_rgba8(inst.color0);\n"
    "        float a = col.a * cov * clip_cov * inst.opacity;\n"
    "        if (a <= 0.0005f) discard_fragment();\n"
    "        return float4(col.rgb * a, a);\n"
    "    }\n"
    "\n"
    "    if (kind == kPrimShadowCircle) {\n"
    "        float cov = shadow_circle_gauss(in.local_pos - inst.geom.xy, inst.geom.z, inst.style.y, px_scale);\n"
    "        float4 col = unpack_rgba8(inst.color0);\n"
    "        float a = col.a * cov * clip_cov * inst.opacity;\n"
    "        if (a <= 0.0005f) discard_fragment();\n"
    "        return float4(col.rgb * a, a);\n"
    "    }\n"
    "\n"
    "    if (kind >= kPrimShadowStrokeRRect && kind <= kPrimShadowArc) {\n"
    "        float sd = 1e6f;\n"
    "        float half_w = 0.5f * max(inst.style.z, 0.25f);\n"
    "        if (kind == kPrimShadowStrokeRRect) {\n"
    "            float2 b = inst.geom.zw * 0.5f;\n"
    "            float2 c = inst.geom.xy + b;\n"
    "            sd = sd_rrect_stroke(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u, half_w);\n"
    "        } else if (kind == kPrimShadowStrokeCircle) {\n"
    "            sd = abs(length(in.local_pos - inst.geom.xy) - inst.geom.z) - half_w;\n"
    "        } else if (kind == kPrimShadowLine) {\n"
    "            sd = sd_line_full(in.local_pos, inst.geom.xy, inst.geom.zw, half_w, inst.flags, inst.grad);\n"
    "        } else {\n"
    "            sd = sd_arc_full(in.local_pos - inst.geom.xy, inst.geom.z, inst.geom.w, inst.style.x, half_w, inst.flags, inst.grad);\n"
    "        }\n"
    "        float blur = inst.style.y;\n"
    "        float cov = (blur <= 0.25f)\n"
    "            ? saturate(0.5f - sd * px_scale)\n"
    "            : saturate(0.5f * (1.0f - erf_approx(sd / (max(blur * 0.5f, 0.5f) * kSqrt2))));\n"
    "        float4 col = unpack_rgba8(inst.color0);\n"
    "        float a = col.a * cov * clip_cov * inst.opacity;\n"
    "        if (a <= 0.0005f) discard_fragment();\n"
    "        return float4(col.rgb * a, a);\n"
    "    }\n"
    "\n"
    "    // 5. Core Analytical Vector Primitives\n"
    "    float sd = 1e6f;\n"
    "    if (kind == kPrimFillRRect) {\n"
    "        float2 b = inst.geom.zw * 0.5f;\n"
    "        float2 c = inst.geom.xy + b;\n"
    "        sd = sd_rrect(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u);\n"
    "    } else if (kind == kPrimStrokeRRect) {\n"
    "        float2 b = inst.geom.zw * 0.5f;\n"
    "        float2 c = inst.geom.xy + b;\n"
    "        float2 p = in.local_pos - c;\n"
    "        bool bottom_only = (inst.flags & kBloodRRectBottomOnly) != 0u;\n"
    "        sd = sd_rrect_stroke(p, b, inst.style.x, bottom_only, 0.5f * inst.style.y);\n"
    "        if (((inst.flags & kBloodStrokeDashed) != 0u) && inst.grad.x > 0.0f) {\n"
    "            float s = rrect_perimeter_pos(p, b, inst.style.x, bottom_only);\n"
    "            float dash = inst.grad.x;\n"
    "            float gap = (inst.grad.y > 0.0f) ? inst.grad.y : dash;\n"
    "            float period = dash + gap;\n"
    "            float u_pos = fmod_pos(s + inst.grad.z, period);\n"
    "            float d_dash = (u_pos <= dash) ? -min(u_pos, dash - u_pos) : min(u_pos - dash, period - u_pos);\n"
    "            sd = max(sd, d_dash);\n"
    "        }\n"
    "    } else if (kind == kPrimFillCircle) {\n"
    "        sd = length(in.local_pos - inst.geom.xy) - inst.geom.z;\n"
    "    } else if (kind == kPrimStrokeCircle) {\n"
    "        float2 p = in.local_pos - inst.geom.xy;\n"
    "        float r = inst.geom.z;\n"
    "        float half_w = 0.5f * inst.style.y;\n"
    "        if (((inst.flags & kBloodStrokeDashed) != 0u) && inst.grad.x > 0.0f) {\n"
    "            sd = sd_arc_full(p, r, 0.0f, kTwoPi, half_w, inst.flags, inst.grad);\n"
    "        } else {\n"
    "            sd = abs(length(p) - r) - half_w;\n"
    "        }\n"
    "    } else if (kind == kPrimLine) {\n"
    "        sd = sd_line_full(in.local_pos, inst.geom.xy, inst.geom.zw, 0.5f * inst.style.y, inst.flags, inst.grad);\n"
    "    } else if (kind == kPrimArc) {\n"
    "        sd = sd_arc_full(\n"
    "            in.local_pos - inst.geom.xy,\n"
    "            inst.geom.z,\n"
    "            inst.geom.w,\n"
    "            inst.style.x,\n"
    "            0.5f * inst.style.y,\n"
    "            inst.flags,\n"
    "            inst.grad\n"
    "        );\n"
    "    }\n"
    "\n"
    "    float shape_cov = saturate(0.5f - sd * px_scale);\n"
    "    if (shape_cov <= 0.0005f) {\n"
    "        discard_fragment();\n"
    "    }\n"
    "\n"
    "    float4 col = eval_paint(inst.paint_kind, inst.color0, inst.color1, inst.grad, in.local_pos);\n"
    "    float a = col.a * shape_cov * clip_cov * inst.opacity;\n"
    "    if (a <= 0.0005f) {\n"
    "        discard_fragment();\n"
    "    }\n"
    "    return float4(col.rgb * a, a);\n"
    "}\n"
    "\n"
    "// ============================================================================\n"
    "// Zero-Copy Fullscreen Blit Pass (for live CAMetalLayer presentation)\n"
    "// ============================================================================\n"
    "\n"
    "struct BlitVertexOut {\n"
    "    float4 position [[position]];\n"
    "    float2 uv;\n"
    "};\n"
    "\n"
    "vertex BlitVertexOut blood_ui_blit_vs(uint vid [[vertex_id]]) {\n"
    "    // Fullscreen triangle covering NDC [-1, 1] x [-1, 1]\n"
    "    float2 pos = float2((vid == 1u) ? 3.0f : -1.0f, (vid == 2u) ? -3.0f : 1.0f);\n"
    "    BlitVertexOut out;\n"
    "    out.position = float4(pos, 0.0f, 1.0f);\n"
    "    out.uv = float2((pos.x + 1.0f) * 0.5f, (1.0f - pos.y) * 0.5f);\n"
    "    return out;\n"
    "}\n"
    "\n"
    "fragment float4 blood_ui_blit_fs(\n"
    "    BlitVertexOut in [[stage_in]],\n"
    "    texture2d<float, access::sample> src_tex [[texture(0)]],\n"
    "    sampler lin_sampler [[sampler(0)]]\n"
    ") {\n"
    "    return src_tex.sample(lin_sampler, in.uv);\n"
    "}\n";

/* ========================================================================= */
/* Internal Cache & State Structures                                         */
/* ========================================================================= */

typedef struct MetalCtFontEntry {
    uint32_t  slot;
    uint32_t  size_q;
    uint32_t  uid;
    CTFontRef font;
} MetalCtFontEntry;

typedef struct MetalFallbackFontEntry {
    CTFontRef font;
    uint32_t  uid;
} MetalFallbackFontEntry;

typedef struct MetalGradEntry {
    uint32_t      c0;
    uint32_t      c1;
    CGGradientRef grad;
} MetalGradEntry;

typedef struct MetalCtLineEntry {
    uint64_t  key_hash;
    uint32_t  slot;
    uint32_t  size_q;
    int32_t   track_q;
    uint32_t  str_len;
    char      str_copy[64];
    CTLineRef line;
    double    width;
    CGFloat   ascent;
    CGFloat   descent;
    CGFloat   cap_h;
} MetalCtLineEntry;

typedef struct MetalGlyphEntry {
    bool     occupied;
    bool     empty;
    uint32_t font_uid;
    uint32_t size_q;
    uint16_t glyph_id;
    uint16_t atlas_x;
    uint16_t atlas_y;
    uint16_t gw;
    uint16_t gh;
    int16_t  min_x;
    int16_t  max_y;
} MetalGlyphEntry;

typedef struct MetalPathEntry {
    bool     occupied;
    uint64_t hash1;
    uint64_t hash2;
    uint32_t seg_count;
    uint16_t atlas_x;
    uint16_t atlas_y;
    uint16_t tw;
    uint16_t th;
} MetalPathEntry;

#define BLOOD_METAL_MAX_SHELVES 128u

typedef struct MetalShelfRow {
    uint16_t y;
    uint16_t h;
    uint16_t cur_x;
} MetalShelfRow;

typedef struct MetalShelfAlloc {
    uint32_t      w;
    uint32_t      h;
    uint32_t      next_y;
    uint32_t      row_count;
    MetalShelfRow rows[BLOOD_METAL_MAX_SHELVES];
} MetalShelfAlloc;

/* Consecutive instances that sample the same registered image texture (texture slot 3).
 * A pass slice is drawn as one call per run, so images never need their own render pass. */
typedef struct MetalImageRun {
    uint32_t first_inst;
    uint32_t slot;
} MetalImageRun;

typedef struct MetalShadowState {
    bool     active;
    uint32_t color0;
    float    dx;
    float    dy;
    float    blur;
} MetalShadowState;

typedef struct MetalGState {
    CGAffineTransform ctm;
    int32_t           clip_idx;
    MetalShadowState  shadow;
    float             opacity;
    int32_t           layer_slot; /* -1 if drawing on parent target, 0..3 if layer active */
    float             layer_alpha;
} MetalGState;

typedef struct MetalPassTarget {
    int32_t  layer_slot; /* -1 = main color_tex, 0..3 = layer_tex[slot] */
    bool     cleared;
    uint32_t start_inst;
} MetalPassTarget;

struct BloodUiMetal {
    uint32_t logical_w;
    uint32_t logical_h;
    uint32_t phys_w;
    uint32_t phys_h;
    float    scale;
    char     device_name[128];

    /* Metal objects stored as CFTypeRef via CFBridgingRetain/CFRelease (ARC-safe, zero ObjC classes) */
    CFTypeRef device;
    CFTypeRef queue;
    CFTypeRef prim_pso;
    CFTypeRef blit_pso;
    CFTypeRef sampler;
    CFTypeRef color_tex;
    CFTypeRef glyph_tex;
    CFTypeRef path_tex;
    CFTypeRef layer_tex[BLOOD_METAL_LAYER_POOL_MAX];
    CFTypeRef mip_sampler;
    CFTypeRef near_sampler;
    CFTypeRef image_tex[BLOOD_IMAGE_MAX_SLOTS];
    uint64_t  image_hash[BLOOD_IMAGE_MAX_SLOTS];
    MetalImageRun *image_runs;
    uint32_t       image_run_count;
    uint32_t       image_run_cap;
    CFTypeRef inst_buf;
    CFTypeRef clip_buf;
    uint32_t  inst_buf_cap;
    uint32_t  clip_buf_cap;

    /* Per-frame CPU staging buffers (copied or written directly into Shared MTLBuffers) */
    BloodMetalInstance *instances;
    uint32_t            inst_count;
    uint32_t            inst_cap;
    BloodMetalClip     *clips;
    uint32_t            clip_count;
    uint32_t            clip_cap;

    /* CoreGraphics / CoreText resources */
    CGColorSpaceRef        srgb_cs;
    CGColorSpaceRef        gray_cs;
    CGFontRef              cg_fonts[BLOOD_METAL_FONT_SLOTS];
    uint64_t               user_font_hash[BLOOD_METAL_FONT_SLOTS];
    MetalCtFontEntry       font_cache[BLOOD_METAL_CTFONT_CAP];
    uint32_t               font_cache_count;
    MetalFallbackFontEntry fallback_fonts[BLOOD_METAL_FALLBACK_CAP];
    uint32_t               fallback_count;
    uint32_t               next_font_uid;
    MetalGradEntry         grad_cache[BLOOD_METAL_GRAD_CACHE_CAP];
    uint32_t               grad_cache_count;
    MetalCtLineEntry       line_cache[BLOOD_METAL_LINE_CACHE_SIZE];

    /* Shelf-allocated GPU atlases */
    MetalShelfAlloc  glyph_shelf;
    MetalGlyphEntry *glyph_cache;
    uint8_t         *glyph_scratch;
    size_t           glyph_scratch_cap;

    MetalShelfAlloc  path_shelf;
    MetalPathEntry  *path_cache;
    uint8_t         *path_scratch;
    size_t           path_scratch_cap;

    /* PNG readback scratch */
    uint8_t         *readback_buf;
    size_t           readback_cap;

    /* Active render-pass state during blood_ui_metal_render */
    CFTypeRef        active_cmd_buf;
    MetalPassTarget  pass_stack[BLOOD_METAL_LAYER_POOL_MAX + 1u];
    int32_t          pass_depth;
    bool             layer_used[BLOOD_METAL_LAYER_POOL_MAX];

    BloodUiMetalStats stats;
};

/* ========================================================================= */
/* Hashing & Small Utilities                                                 */
/* ========================================================================= */

static inline uint64_t fnv1a_bytes(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint64_t)b[i];
        h *= 0x100000001B3ull;
    }
    return h ? h : 1ull;
}

static inline uint64_t fnv1a_u32(uint64_t h, uint32_t v) {
    h ^= (uint64_t)(v & 0xFFu);         h *= 0x100000001B3ull;
    h ^= (uint64_t)((v >> 8u) & 0xFFu); h *= 0x100000001B3ull;
    h ^= (uint64_t)((v >> 16u) & 0xFFu);h *= 0x100000001B3ull;
    h ^= (uint64_t)((v >> 24u) & 0xFFu);h *= 0x100000001B3ull;
    return h;
}

static inline uint64_t fnv1a_i32_2(uint64_t h, int32_t v) {
    uint64_t x = (uint64_t)(uint32_t)v;
    h ^= x + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

static inline void unpack_rgba_cg(uint32_t packed, CGFloat out[4]) {
    out[0] = (CGFloat)(packed & 0xFFu) / 255.0;
    out[1] = (CGFloat)((packed >> 8u) & 0xFFu) / 255.0;
    out[2] = (CGFloat)((packed >> 16u) & 0xFFu) / 255.0;
    out[3] = (CGFloat)((packed >> 24u) & 0xFFu) / 255.0;
}

static CGFontRef load_cgfont_from_bytes(const uint8_t *bytes, uint32_t len) {
    CGDataProviderRef dp = CGDataProviderCreateWithData(NULL, bytes, (size_t)len, NULL);
    if (!dp) return NULL;
    CGFontRef font = CGFontCreateWithDataProvider(dp);
    CGDataProviderRelease(dp);
    return font;
}

static inline float ctm_avg_scale(CGAffineTransform t) {
    double sx = hypot((double)t.a, (double)t.b);
    double sy = hypot((double)t.c, (double)t.d);
    double avg = 0.5 * (sx + sy);
    return (avg > 1e-4) ? (float)avg : 1.0f;
}

static inline bool ctm_is_axis_aligned_translate_only(CGAffineTransform t) {
    return fabs((double)t.a - 1.0) < 1e-5
        && fabs((double)t.b) < 1e-5
        && fabs((double)t.c) < 1e-5
        && fabs((double)t.d - 1.0) < 1e-5;
}

static inline void shelf_reset(MetalShelfAlloc *s, uint32_t w, uint32_t h) {
    s->w = w;
    s->h = h;
    s->next_y = 1u;
    s->row_count = 0u;
}

static inline bool shelf_alloc(MetalShelfAlloc *s, uint32_t rw, uint32_t rh, uint16_t *out_x, uint16_t *out_y) {
    if (rw + 2u > s->w || rh + 2u > s->h) return false;

    /* 1. Best-fit existing shelf whose height tightly bounds rh. */
    int32_t best_idx = -1;
    uint32_t best_waste = UINT32_MAX;
    uint32_t max_accept_h = rh + (rh >> 1u) + 24u;
    for (uint32_t i = 0u; i < s->row_count; ++i) {
        MetalShelfRow *r = &s->rows[i];
        if ((uint32_t)r->cur_x + rw + 1u > s->w) continue;
        if (rh <= (uint32_t)r->h && (uint32_t)r->h <= max_accept_h) {
            uint32_t waste = (uint32_t)r->h - rh;
            if (waste < best_waste) {
                best_waste = waste;
                best_idx = (int32_t)i;
            }
        }
    }
    if (best_idx >= 0) {
        MetalShelfRow *r = &s->rows[best_idx];
        *out_x = r->cur_x;
        *out_y = r->y;
        r->cur_x = (uint16_t)((uint32_t)r->cur_x + rw + 1u);
        return true;
    }

    /* 2. Open a new quantized-height shelf if vertical space remains. */
    if (s->row_count < BLOOD_METAL_MAX_SHELVES && s->next_y + rh + 1u <= s->h) {
        uint32_t sh = rh;
        if (rh <= 32u)       sh = (rh + 7u)  & ~7u;
        else if (rh <= 128u) sh = (rh + 15u) & ~15u;
        else if (rh <= 512u) sh = (rh + 31u) & ~31u;
        else                 sh = (rh + 63u) & ~63u;
        if (s->next_y + sh + 1u > s->h) {
            sh = s->h - s->next_y - 1u;
        }
        MetalShelfRow *r = &s->rows[s->row_count++];
        r->y = (uint16_t)s->next_y;
        r->h = (uint16_t)sh;
        r->cur_x = (uint16_t)(1u + rw + 1u);
        s->next_y += sh + 1u;
        *out_x = 1u;
        *out_y = r->y;
        return true;
    }

    /* 3. Fallback: any existing shelf that still fits (rw, rh). */
    best_idx = -1;
    best_waste = UINT32_MAX;
    for (uint32_t i = 0u; i < s->row_count; ++i) {
        MetalShelfRow *r = &s->rows[i];
        if ((uint32_t)r->cur_x + rw + 1u > s->w) continue;
        if (rh <= (uint32_t)r->h) {
            uint32_t waste = (uint32_t)r->h - rh;
            if (waste < best_waste) {
                best_waste = waste;
                best_idx = (int32_t)i;
            }
        }
    }
    if (best_idx >= 0) {
        MetalShelfRow *r = &s->rows[best_idx];
        *out_x = r->cur_x;
        *out_y = r->y;
        r->cur_x = (uint16_t)((uint32_t)r->cur_x + rw + 1u);
        return true;
    }

    return false;
}

/* ========================================================================= */
/* Font & Gradient Management                                                */
/* ========================================================================= */

static void metal_register_user_font(
    BloodUiMetal *m,
    uint32_t slot,
    const uint8_t *bytes,
    uint32_t len
) {
    if (!m || !bytes || len == 0u) return;
    if (slot < BLOOD_FONT_USER_0 || slot >= BLOOD_METAL_FONT_SLOTS) return;

    uint64_t h = fnv1a_bytes(bytes, (size_t)len);
    if (m->user_font_hash[slot] == h) return;

    char path_buf[1024];
    size_t n = (len < sizeof(path_buf) - 1u) ? (size_t)len : (sizeof(path_buf) - 1u);
    memcpy(path_buf, bytes, n);
    path_buf[n] = '\0';

    CGFontRef gf = NULL;

    /* 0. Plugin-embedded font asset (`plugin.json` "assets") */
    BloodUiAssetBytes emb;
    if (blood_ui_asset_embedded(bytes, len, &emb)) {
        gf = load_cgfont_from_bytes(emb.data, emb.len);
    }

    /* 1. Try filesystem URL via CoreText */
    CFURLRef url = NULL;
    if (!gf) url = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, (const UInt8 *)path_buf, (CFIndex)n, false
    );
    if (url) {
        CFArrayRef descs = CTFontManagerCreateFontDescriptorsFromURL(url);
        if (descs) {
            if (CFArrayGetCount(descs) > 0) {
                CTFontDescriptorRef desc = (CTFontDescriptorRef)CFArrayGetValueAtIndex(descs, 0);
                if (desc) {
                    CTFontRef tf = CTFontCreateWithFontDescriptor(desc, 12.0, NULL);
                    if (tf) {
                        gf = CTFontCopyGraphicsFont(tf, NULL);
                        CFRelease(tf);
                    }
                }
            }
            CFRelease(descs);
        }
        CFRelease(url);
    }

    /* 2. Raw font file data provider */
    if (!gf) {
        CGDataProviderRef dp = CGDataProviderCreateWithFilename(path_buf);
        if (dp) {
            gf = CGFontCreateWithDataProvider(dp);
            CGDataProviderRelease(dp);
        }
    }

    /* 3. Installed PostScript / family name */
    if (!gf) {
        CFStringRef fname = CFStringCreateWithBytes(
            kCFAllocatorDefault, bytes, (CFIndex)n, kCFStringEncodingUTF8, false
        );
        if (fname) {
            CTFontRef tf = CTFontCreateWithName(fname, 12.0, NULL);
            if (tf) {
                gf = CTFontCopyGraphicsFont(tf, NULL);
                CFRelease(tf);
            }
            CFRelease(fname);
        }
    }

    if (m->cg_fonts[slot]) {
        CGFontRelease(m->cg_fonts[slot]);
        m->cg_fonts[slot] = NULL;
    }
    m->cg_fonts[slot] = gf;
    m->user_font_hash[slot] = h;

    /* Evict cached CTFonts & CTLines for this slot */
    uint32_t out_fc = 0u;
    for (uint32_t i = 0u; i < m->font_cache_count; ++i) {
        if (m->font_cache[i].slot == slot) {
            if (m->font_cache[i].font) CFRelease(m->font_cache[i].font);
        } else {
            if (out_fc != i) m->font_cache[out_fc] = m->font_cache[i];
            out_fc++;
        }
    }
    m->font_cache_count = out_fc;

    for (uint32_t i = 0u; i < BLOOD_METAL_LINE_CACHE_SIZE; ++i) {
        if (m->line_cache[i].line && m->line_cache[i].slot == slot) {
            CFRelease(m->line_cache[i].line);
            memset(&m->line_cache[i], 0, sizeof(m->line_cache[i]));
        }
    }
}

static CTFontRef metal_get_ctfont(BloodUiMetal *m, uint32_t slot, float size, uint32_t *out_uid) {
    if (slot >= BLOOD_METAL_FONT_SLOTS) slot = BLOOD_FONT_REGULAR;
    if (size < 4.0f) size = 4.0f;
    if (size > 160.0f) size = 160.0f;
    uint32_t sq = (uint32_t)(size * 4.0f + 0.5f);
    for (uint32_t i = 0u; i < m->font_cache_count; ++i) {
        if (m->font_cache[i].slot == slot && m->font_cache[i].size_q == sq) {
            if (out_uid) *out_uid = m->font_cache[i].uid;
            return m->font_cache[i].font;
        }
    }
    float pt = (float)sq * 0.25f;
    CTFontRef f = NULL;
    if (m->cg_fonts[slot]) {
        f = CTFontCreateWithGraphicsFont(m->cg_fonts[slot], (CGFloat)pt, NULL, NULL);
    } else if (slot == BLOOD_FONT_MONO) {
        f = CTFontCreateWithName(CFSTR("Menlo-Bold"), (CGFloat)pt, NULL);
    } else {
        f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, (CGFloat)pt, NULL);
    }
    uint32_t uid = ++m->next_font_uid;
    if (f && m->font_cache_count < BLOOD_METAL_CTFONT_CAP) {
        m->font_cache[m->font_cache_count].slot   = slot;
        m->font_cache[m->font_cache_count].size_q = sq;
        m->font_cache[m->font_cache_count].uid    = uid;
        m->font_cache[m->font_cache_count].font   = f;
        m->font_cache_count++;
    }
    if (out_uid) *out_uid = uid;
    return f;
}

static uint32_t metal_intern_fallback_font(BloodUiMetal *m, CTFontRef run_font, CTFontRef primary_font, uint32_t primary_uid) {
    if (!run_font || run_font == primary_font) return primary_uid;
    if (CFEqual(run_font, primary_font)) return primary_uid;
    for (uint32_t i = 0u; i < m->fallback_count; ++i) {
        if (m->fallback_fonts[i].font == run_font || CFEqual(m->fallback_fonts[i].font, run_font)) {
            return m->fallback_fonts[i].uid;
        }
    }
    if (m->fallback_count < BLOOD_METAL_FALLBACK_CAP) {
        uint32_t uid = ++m->next_font_uid;
        CFRetain(run_font);
        m->fallback_fonts[m->fallback_count].font = run_font;
        m->fallback_fonts[m->fallback_count].uid  = uid;
        m->fallback_count++;
        return uid;
    }
    return 0xFFFFFFFFu;
}

static CGGradientRef metal_get_gradient(BloodUiMetal *m, uint32_t c0, uint32_t c1) {
    for (uint32_t i = 0u; i < m->grad_cache_count; ++i) {
        if (m->grad_cache[i].c0 == c0 && m->grad_cache[i].c1 == c1) {
            return m->grad_cache[i].grad;
        }
    }
    CGFloat a[4], b[4];
    unpack_rgba_cg(c0, a);
    unpack_rgba_cg(c1, b);
    CGFloat comps[8] = { a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3] };
    CGFloat locs[2]  = { 0.0, 1.0 };
    CGGradientRef g = CGGradientCreateWithColorComponents(m->srgb_cs, comps, locs, 2);
    if (g && m->grad_cache_count < BLOOD_METAL_GRAD_CACHE_CAP) {
        m->grad_cache[m->grad_cache_count].c0   = c0;
        m->grad_cache[m->grad_cache_count].c1   = c1;
        m->grad_cache[m->grad_cache_count].grad = g;
        m->grad_cache_count++;
    }
    return g;
}

/* ========================================================================= */
/* Metal Buffers & Pass Encoding                                             */
/* ========================================================================= */

static bool metal_ensure_inst_capacity(BloodUiMetal *m, uint32_t needed) {
    if (needed <= m->inst_cap) return true;
    uint32_t new_cap = m->inst_cap ? m->inst_cap : BLOOD_METAL_INIT_INST_CAP;
    while (new_cap < needed) new_cap *= 2u;
    BloodMetalInstance *p = (BloodMetalInstance *)realloc(m->instances, (size_t)new_cap * sizeof(BloodMetalInstance));
    if (!p) return false;
    m->instances = p;
    m->inst_cap = new_cap;
    return true;
}

static bool metal_ensure_clip_capacity(BloodUiMetal *m, uint32_t needed) {
    if (needed <= m->clip_cap) return true;
    uint32_t new_cap = m->clip_cap ? m->clip_cap : BLOOD_METAL_INIT_CLIP_CAP;
    while (new_cap < needed) new_cap *= 2u;
    BloodMetalClip *p = (BloodMetalClip *)realloc(m->clips, (size_t)new_cap * sizeof(BloodMetalClip));
    if (!p) return false;
    m->clips = p;
    m->clip_cap = new_cap;
    return true;
}

static id<MTLTexture> metal_get_layer_tex(BloodUiMetal *m, int32_t slot) {
    if (slot < 0 || slot >= (int32_t)BLOOD_METAL_LAYER_POOL_MAX) {
        return (__bridge id<MTLTexture>)m->color_tex;
    }
    if (!m->layer_tex[slot]) {
        id<MTLDevice> dev = (__bridge id<MTLDevice>)m->device;
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                        width:m->phys_w
                                                                                       height:m->phys_h
                                                                                    mipmapped:NO];
        desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        desc.storageMode = MTLStorageModePrivate;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:desc];
        if (!tex) return nil;
        m->layer_tex[slot] = CFBridgingRetain(tex);
    }
    return (__bridge id<MTLTexture>)m->layer_tex[slot];
}

static void metal_sync_gpu_buffers(BloodUiMetal *m) {
    id<MTLDevice> dev = (__bridge id<MTLDevice>)m->device;
    if (m->inst_count > m->inst_buf_cap) {
        uint32_t nc = m->inst_buf_cap ? m->inst_buf_cap : BLOOD_METAL_INIT_INST_CAP;
        while (nc < m->inst_count) nc *= 2u;
        id<MTLBuffer> nb = [dev newBufferWithLength:(NSUInteger)nc * sizeof(BloodMetalInstance)
                                            options:MTLResourceStorageModeShared];
        if (m->inst_buf) CFRelease(m->inst_buf);
        m->inst_buf = CFBridgingRetain(nb);
        m->inst_buf_cap = nc;
    }
    uint32_t clip_need = m->clip_count > 0u ? m->clip_count : 1u;
    if (clip_need > m->clip_buf_cap) {
        uint32_t nc = m->clip_buf_cap ? m->clip_buf_cap : BLOOD_METAL_INIT_CLIP_CAP;
        while (nc < clip_need) nc *= 2u;
        id<MTLBuffer> nb = [dev newBufferWithLength:(NSUInteger)nc * sizeof(BloodMetalClip)
                                            options:MTLResourceStorageModeShared];
        if (m->clip_buf) CFRelease(m->clip_buf);
        m->clip_buf = CFBridgingRetain(nb);
        m->clip_buf_cap = nc;
    }
    if (m->inst_count > 0u && m->inst_buf) {
        id<MTLBuffer> ib = (__bridge id<MTLBuffer>)m->inst_buf;
        memcpy(ib.contents, m->instances, (size_t)m->inst_count * sizeof(BloodMetalInstance));
    }
    if (m->clip_count > 0u && m->clip_buf) {
        id<MTLBuffer> cb = (__bridge id<MTLBuffer>)m->clip_buf;
        memcpy(cb.contents, m->clips, (size_t)m->clip_count * sizeof(BloodMetalClip));
    }
}

/* Encodes queued instances [start_inst .. inst_count) into the target texture of the current pass. */
static void metal_encode_pass_slice(
    BloodUiMetal *m,
    id<MTLCommandBuffer> cmd_buf,
    int32_t target_layer_slot,
    bool force_clear,
    bool *io_cleared,
    uint32_t start_inst,
    uint32_t count,
    id<MTLTexture> bound_layer_tex
) {
    if (count == 0u && !force_clear) return;

    metal_sync_gpu_buffers(m);

    id<MTLTexture> target = metal_get_layer_tex(m, target_layer_slot);
    if (!target) return;

    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = (!(*io_cleared)) ? MTLLoadActionClear : MTLLoadActionLoad;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 0.0);
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    *io_cleared = true;

    id<MTLRenderCommandEncoder> enc = [cmd_buf renderCommandEncoderWithDescriptor:rp];
    if (!enc) return;

    if (count > 0u) {
        MTLViewport vp = { 0.0, 0.0, (double)m->phys_w, (double)m->phys_h, 0.0, 1.0 };
        [enc setViewport:vp];
        [enc setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)m->prim_pso];

        BloodMetalUniforms u;
        u.viewport_logical[0] = (float)m->logical_w;
        u.viewport_logical[1] = (float)m->logical_h;
        u.scale               = m->scale;
        u.inv_scale           = 1.0f / m->scale;
        u.glyph_atlas_inv[0]  = 1.0f / (float)BLOOD_METAL_GLYPH_ATLAS_W;
        u.glyph_atlas_inv[1]  = 1.0f / (float)BLOOD_METAL_GLYPH_ATLAS_H;
        u.path_atlas_inv[0]   = 1.0f / (float)BLOOD_METAL_PATH_ATLAS_W;
        u.path_atlas_inv[1]   = 1.0f / (float)BLOOD_METAL_PATH_ATLAS_H;

        [enc setVertexBytes:&u length:sizeof(u) atIndex:0];
        [enc setVertexBuffer:(__bridge id<MTLBuffer>)m->inst_buf
                      offset:(NSUInteger)start_inst * sizeof(BloodMetalInstance)
                     atIndex:1];

        [enc setFragmentBytes:&u length:sizeof(u) atIndex:0];
        [enc setFragmentBuffer:(__bridge id<MTLBuffer>)m->inst_buf
                        offset:(NSUInteger)start_inst * sizeof(BloodMetalInstance)
                       atIndex:1];
        [enc setFragmentBuffer:(__bridge id<MTLBuffer>)m->clip_buf offset:0 atIndex:2];

        [enc setFragmentTexture:(__bridge id<MTLTexture>)m->glyph_tex atIndex:0];
        [enc setFragmentTexture:(__bridge id<MTLTexture>)m->path_tex  atIndex:1];
        [enc setFragmentTexture:(bound_layer_tex ? bound_layer_tex : (__bridge id<MTLTexture>)m->path_tex) atIndex:2];
        [enc setFragmentSamplerState:(__bridge id<MTLSamplerState>)m->sampler atIndex:0];
        [enc setFragmentSamplerState:(__bridge id<MTLSamplerState>)m->mip_sampler atIndex:1];
        [enc setFragmentSamplerState:(__bridge id<MTLSamplerState>)m->near_sampler atIndex:2];

        /* Split the slice at image-texture changes: one draw call per run of instances
         * that share the texture bound to slot 3. */
        uint32_t end_inst = start_inst + count;
        uint32_t run_i = 0u;
        while (run_i < m->image_run_count && m->image_runs[run_i].first_inst <= start_inst) run_i++;
        uint32_t cur = start_inst;
        while (cur < end_inst) {
            uint32_t next = end_inst;
            if (run_i < m->image_run_count && m->image_runs[run_i].first_inst < end_inst) {
                next = m->image_runs[run_i].first_inst;
            }
            if (next > cur) {
                id<MTLTexture> itex = (__bridge id<MTLTexture>)m->path_tex;
                if (run_i > 0u) {
                    CFTypeRef bound = m->image_tex[m->image_runs[run_i - 1u].slot];
                    if (bound) itex = (__bridge id<MTLTexture>)bound;
                }
                [enc setFragmentTexture:itex atIndex:3];
                NSUInteger off = (NSUInteger)cur * sizeof(BloodMetalInstance);
                [enc setVertexBufferOffset:off atIndex:1];
                [enc setFragmentBufferOffset:off atIndex:1];
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip
                        vertexStart:0
                        vertexCount:4
                      instanceCount:(next - cur)];
                m->stats.draw_calls += 1u;
            }
            cur = next;
            if (run_i < m->image_run_count && m->image_runs[run_i].first_inst == cur) run_i++;
        }

        m->stats.instances_drawn += count;
    }

    [enc endEncoding];
}

/* Flush and synchronize mid-frame if an atlas fills up and must be reset safely. */
static void metal_flush_and_wait_midframe(BloodUiMetal *m) {
    if (!m->active_cmd_buf) return;
    id<MTLCommandBuffer> cmd_buf = (__bridge id<MTLCommandBuffer>)m->active_cmd_buf;
    MetalPassTarget *pt = &m->pass_stack[m->pass_depth];
    uint32_t pending = m->inst_count - pt->start_inst;
    if (pending > 0u) {
        metal_encode_pass_slice(m, cmd_buf, pt->layer_slot, false, &pt->cleared, pt->start_inst, pending, nil);
    }
    [cmd_buf commit];
    [cmd_buf waitUntilCompleted];
    CFRelease(m->active_cmd_buf);

    id<MTLCommandQueue> q = (__bridge id<MTLCommandQueue>)m->queue;
    id<MTLCommandBuffer> next_cb = [q commandBuffer];
    m->active_cmd_buf = CFBridgingRetain(next_cb);
    m->inst_count = 0u;
    m->image_run_count = 0u;
    for (int32_t d = 0; d <= m->pass_depth; ++d) {
        m->pass_stack[d].start_inst = 0u;
    }
}

static inline BloodMetalInstance *metal_push_inst(BloodUiMetal *m, const MetalGState *st) {
    if (!metal_ensure_inst_capacity(m, m->inst_count + 1u)) return NULL;
    BloodMetalInstance *inst = &m->instances[m->inst_count++];
    memset(inst, 0, sizeof(*inst));
    inst->clip_idx = st->clip_idx;
    inst->opacity  = 1.0f; /* opacity layers composite the group at end */
    inst->px_scale = m->scale * ctm_avg_scale(st->ctm);
    inst->m0[0] = (float)st->ctm.a;
    inst->m0[1] = (float)st->ctm.c;
    inst->m0[2] = (float)st->ctm.tx;
    inst->m0[3] = 0.0f;
    inst->m1[0] = (float)st->ctm.b;
    inst->m1[1] = (float)st->ctm.d;
    inst->m1[2] = (float)st->ctm.ty;
    inst->m1[3] = 0.0f;
    return inst;
}

static int32_t metal_push_clip(BloodUiMetal *m, const MetalGState *st, const BloodDrawCmdV1 *c) {
    if (!metal_ensure_clip_capacity(m, m->clip_count + 1u)) return st->clip_idx;
    int32_t idx = (int32_t)m->clip_count++;
    BloodMetalClip *cl = &m->clips[idx];
    CGAffineTransform inv = CGAffineTransformInvert(st->ctm);
    cl->rect[0] = c->x;
    cl->rect[1] = c->y;
    cl->rect[2] = c->w;
    cl->rect[3] = c->h;
    cl->inv_m0[0] = (float)inv.a;
    cl->inv_m0[1] = (float)inv.c;
    cl->inv_m0[2] = (float)inv.tx;
    cl->inv_m0[3] = c->radius;
    cl->inv_m1[0] = (float)inv.b;
    cl->inv_m1[1] = (float)inv.d;
    cl->inv_m1[2] = (float)inv.ty;
    cl->inv_m1[3] = m->scale * ctm_avg_scale(st->ctm);
    cl->parent_idx = st->clip_idx;
    cl->flags = c->flags & BLOOD_RRECT_BOTTOM_ONLY;
    cl->_pad0 = 0u;
    cl->_pad1 = 0u;
    return idx;
}

/* ========================================================================= */
/* CoreText Glyph Atlas Lookup & Rasterization                               */
/* ========================================================================= */

static void metal_reset_glyph_atlas(BloodUiMetal *m) {
    metal_flush_and_wait_midframe(m);
    memset(m->glyph_cache, 0, (size_t)BLOOD_METAL_GLYPH_CACHE_SIZE * sizeof(MetalGlyphEntry));
    shelf_reset(&m->glyph_shelf, BLOOD_METAL_GLYPH_ATLAS_W, BLOOD_METAL_GLYPH_ATLAS_H);
}

static MetalGlyphEntry *metal_get_or_raster_glyph(
    BloodUiMetal *m,
    CTFontRef font,
    uint32_t font_uid,
    uint32_t size_q,
    CGGlyph glyph
) {
    uint64_t h = fnv1a_u32(0xCBF29CE484222325ull, font_uid);
    h = fnv1a_u32(h, size_q);
    h = fnv1a_u32(h, (uint32_t)glyph);
    uint32_t slot = (uint32_t)(h & BLOOD_METAL_GLYPH_CACHE_MASK);

    /* Linear probing up to 16 steps */
    uint32_t free_slot = slot;
    bool found_free = false;
    for (uint32_t probe = 0u; probe < 16u; ++probe) {
        uint32_t idx = (slot + probe) & BLOOD_METAL_GLYPH_CACHE_MASK;
        MetalGlyphEntry *e = &m->glyph_cache[idx];
        if (!e->occupied) {
            if (!found_free) { free_slot = idx; found_free = true; }
            break;
        }
        if (e->font_uid == font_uid && e->size_q == size_q && e->glyph_id == glyph) {
            m->stats.glyph_atlas_hits++;
            return e;
        }
    }

    m->stats.glyph_atlas_misses++;

    CGRect bbox = CGRectZero;
    CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationDefault, &glyph, &bbox, 1);

    MetalGlyphEntry *dst = &m->glyph_cache[free_slot];
    dst->occupied = true;
    dst->font_uid = font_uid;
    dst->size_q   = size_q;
    dst->glyph_id = glyph;

    if (bbox.size.width <= 1e-4 || bbox.size.height <= 1e-4) {
        dst->empty = true;
        return dst;
    }

    const int32_t pad = 2;
    float sc = m->scale;
    int32_t px_min_x = (int32_t)floor(bbox.origin.x * (double)sc) - pad;
    int32_t px_min_y = (int32_t)floor(bbox.origin.y * (double)sc) - pad;
    int32_t px_max_x = (int32_t)ceil((bbox.origin.x + bbox.size.width) * (double)sc) + pad;
    int32_t px_max_y = (int32_t)ceil((bbox.origin.y + bbox.size.height) * (double)sc) + pad;
    uint32_t gw = (uint32_t)(px_max_x - px_min_x);
    uint32_t gh = (uint32_t)(px_max_y - px_min_y);
    if (gw == 0u || gh == 0u || gw > 1024u || gh > 1024u) {
        dst->empty = true;
        return dst;
    }

    uint16_t ax = 0u, ay = 0u;
    if (!shelf_alloc(&m->glyph_shelf, gw, gh, &ax, &ay)) {
        metal_reset_glyph_atlas(m);
        dst = &m->glyph_cache[slot];
        dst->occupied = true;
        dst->font_uid = font_uid;
        dst->size_q   = size_q;
        dst->glyph_id = glyph;
        if (!shelf_alloc(&m->glyph_shelf, gw, gh, &ax, &ay)) {
            dst->empty = true;
            return dst;
        }
    }

    size_t need = (size_t)gw * (size_t)gh;
    if (need > m->glyph_scratch_cap) {
        uint8_t *nb = (uint8_t *)realloc(m->glyph_scratch, need);
        if (!nb) {
            dst->empty = true;
            return dst;
        }
        m->glyph_scratch = nb;
        m->glyph_scratch_cap = need;
    }
    memset(m->glyph_scratch, 0, need);

    CGContextRef gctx = CGBitmapContextCreate(
        m->glyph_scratch, gw, gh, 8, (size_t)gw, m->gray_cs, (CGBitmapInfo)kCGImageAlphaNone
    );
    if (!gctx) {
        dst->empty = true;
        return dst;
    }

    CGContextSetAllowsAntialiasing(gctx, true);
    CGContextSetShouldAntialias(gctx, true);
    CGContextSetAllowsFontSmoothing(gctx, true);
    CGContextSetShouldSmoothFonts(gctx, true);
    CGContextSetAllowsFontSubpixelPositioning(gctx, true);
    CGContextSetShouldSubpixelPositionFonts(gctx, true);
    CGContextSetGrayFillColor(gctx, 1.0, 1.0);
    CGContextScaleCTM(gctx, (CGFloat)sc, (CGFloat)sc);

    CGPoint origin = CGPointMake(-(CGFloat)px_min_x / (CGFloat)sc, -(CGFloat)px_min_y / (CGFloat)sc);
    CTFontDrawGlyphs(font, &glyph, &origin, 1, gctx);
    CGContextRelease(gctx);

    id<MTLTexture> gtex = (__bridge id<MTLTexture>)m->glyph_tex;
    [gtex replaceRegion:MTLRegionMake2D(ax, ay, gw, gh)
            mipmapLevel:0
              withBytes:m->glyph_scratch
            bytesPerRow:gw];

    dst->empty   = false;
    dst->atlas_x = ax;
    dst->atlas_y = ay;
    dst->gw      = (uint16_t)gw;
    dst->gh      = (uint16_t)gh;
    dst->min_x   = (int16_t)px_min_x;
    dst->max_y   = (int16_t)px_max_y;
    return dst;
}

static void metal_emit_text(
    BloodUiMetal *m,
    const MetalGState *st,
    const BloodDrawCmdV1 *cmd,
    const uint8_t *text,
    uint32_t text_len
) {
    if (!text || cmd->u1 == 0u || cmd->u0 >= text_len) return;
    uint32_t len = cmd->u1;
    if (cmd->u0 + len > text_len) len = text_len - cmd->u0;

    uint32_t slot    = cmd->flags & 0x0Fu;
    uint32_t align_h = (cmd->flags >> 4u) & 0x0Fu;
    uint32_t align_v = (cmd->flags >> 8u) & 0x0Fu;
    float    fsize   = cmd->w;
    if (fsize < 4.0f) fsize = 4.0f;
    if (fsize > 160.0f) fsize = 160.0f;
    uint32_t size_q  = (uint32_t)(fsize * 4.0f + 0.5f);
    int32_t  track_q = (int32_t)(cmd->h * 100.0f + (cmd->h >= 0.0f ? 0.5f : -0.5f));

    uint32_t primary_uid = 0u;
    CTFontRef primary_font = metal_get_ctfont(m, slot, fsize, &primary_uid);
    if (!primary_font) return;

    CTLineRef line = NULL;
    double width = 0.0;
    CGFloat ascent = 0.0, descent = 0.0, cap_h = 0.0;
    bool owned_temp = false;

    if (len < 64u) {
        uint64_t kh = fnv1a_bytes(text + cmd->u0, len);
        kh ^= ((uint64_t)slot << 56) ^ ((uint64_t)size_q << 40) ^ (uint64_t)(uint32_t)track_q;
        uint32_t bucket = (uint32_t)(kh & BLOOD_METAL_LINE_CACHE_MASK);
        MetalCtLineEntry *e = &m->line_cache[bucket];
        if (e->line && e->key_hash == kh && e->slot == slot && e->size_q == size_q
            && e->track_q == track_q && e->str_len == len
            && memcmp(e->str_copy, text + cmd->u0, len) == 0) {
            line    = e->line;
            width   = e->width;
            ascent  = e->ascent;
            descent = e->descent;
            cap_h   = e->cap_h;
        } else {
            NSString *str = [[NSString alloc] initWithBytes:(text + cmd->u0)
                                                     length:(NSUInteger)len
                                                   encoding:NSUTF8StringEncoding];
            if (!str || str.length == 0) return;
            NSDictionary *attrs = @{
                (id)kCTFontAttributeName: (__bridge id)primary_font,
                (id)kCTKernAttributeName: @(cmd->h),
            };
            NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:str attributes:attrs];
            line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
            if (!line) return;
            CGFloat leading = 0.0;
            width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
            cap_h = CTFontGetCapHeight(primary_font);
            if (e->line) CFRelease(e->line);
            e->key_hash = kh;
            e->slot     = slot;
            e->size_q   = size_q;
            e->track_q  = track_q;
            e->str_len  = len;
            memcpy(e->str_copy, text + cmd->u0, len);
            e->line     = line;
            e->width    = width;
            e->ascent   = ascent;
            e->descent  = descent;
            e->cap_h    = cap_h;
        }
    } else {
        NSString *str = [[NSString alloc] initWithBytes:(text + cmd->u0)
                                                 length:(NSUInteger)len
                                               encoding:NSUTF8StringEncoding];
        if (!str || str.length == 0) return;
        NSDictionary *attrs = @{
            (id)kCTFontAttributeName: (__bridge id)primary_font,
            (id)kCTKernAttributeName: @(cmd->h),
        };
        NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:str attributes:attrs];
        line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
        if (!line) return;
        CGFloat leading = 0.0;
        width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
        cap_h = CTFontGetCapHeight(primary_font);
        owned_temp = true;
    }

    double tx = (double)cmd->x;
    if (align_h == BLOOD_ALIGN_CENTER)     tx -= width * 0.5;
    else if (align_h == BLOOD_ALIGN_RIGHT) tx -= width;

    double ty = (double)cmd->y;
    if (align_v == BLOOD_VALIGN_MIDDLE)      ty += (double)cap_h * 0.48;
    else if (align_v == BLOOD_VALIGN_TOP)    ty += (double)ascent;
    else if (align_v == BLOOD_VALIGN_BOTTOM) ty -= (double)descent;

    bool snap_px = ctm_is_axis_aligned_translate_only(st->ctm);
    float sc = m->scale;
    float inv_sc = 1.0f / sc;
    float inv_aw = 1.0f / (float)BLOOD_METAL_GLYPH_ATLAS_W;
    float inv_ah = 1.0f / (float)BLOOD_METAL_GLYPH_ATLAS_H;

    CFArrayRef runs = CTLineGetGlyphRuns(line);
    CFIndex run_count = CFArrayGetCount(runs);

    /* Two passes when shadowed: emit all shadow glow quads first so shadows sit behind all glyphs */
    int pass_start = st->shadow.active ? 0 : 1;
    for (int pass = pass_start; pass < 2; ++pass) {
        bool is_shadow = (pass == 0);
        float sh_pad = is_shadow ? ceilf(st->shadow.blur * 1.6f + 2.0f) : 0.0f;

        for (CFIndex ri = 0; ri < run_count; ++ri) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, ri);
            CFIndex gc = CTRunGetGlyphCount(run);
            if (gc <= 0) continue;

            CFDictionaryRef rattrs = CTRunGetAttributes(run);
            CTFontRef run_font = rattrs ? (CTFontRef)CFDictionaryGetValue(rattrs, kCTFontAttributeName) : primary_font;
            if (!run_font) run_font = primary_font;
            uint32_t run_uid = metal_intern_fallback_font(m, run_font, primary_font, primary_uid);
            uint32_t run_sq = (run_font == primary_font)
                ? size_q
                : (uint32_t)(CTFontGetSize(run_font) * 4.0 + 0.5);

            CGGlyph stack_glyphs[128];
            CGPoint stack_pos[128];
            CGGlyph *glyphs = stack_glyphs;
            CGPoint *positions = stack_pos;
            if (gc > 128) {
                glyphs = (CGGlyph *)malloc((size_t)gc * sizeof(CGGlyph));
                positions = (CGPoint *)malloc((size_t)gc * sizeof(CGPoint));
                if (!glyphs || !positions) {
                    free(glyphs);
                    free(positions);
                    continue;
                }
            }

            CTRunGetGlyphs(run, CFRangeMake(0, gc), glyphs);
            CTRunGetPositions(run, CFRangeMake(0, gc), positions);

            for (CFIndex gi = 0; gi < gc; ++gi) {
                MetalGlyphEntry *ge = metal_get_or_raster_glyph(m, run_font, run_uid, run_sq, glyphs[gi]);
                if (!ge || ge->empty) continue;

                double gx = tx + (double)positions[gi].x;
                double gy = ty - (double)positions[gi].y;
                if (snap_px) {
                    /* Match CoreGraphics flipped-CTM vertical baseline snap: floor(ph - y_down) == ceil(y_down),
                     * while keeping exact subpixel horizontal positioning (`ShouldSubpixelPositionFonts=true`). */
                    gy = ceil(gy * (double)sc - 1e-4) * (double)inv_sc;
                }
                float qx = (float)gx + (float)ge->min_x * inv_sc;
                float qy = (float)gy - (float)ge->max_y * inv_sc;
                float qw = (float)ge->gw * inv_sc;
                float qh = (float)ge->gh * inv_sc;

                BloodMetalInstance *inst = metal_push_inst(m, st);
                if (!inst) break;

                if (is_shadow) {
                    inst->kind     = BLOOD_METAL_SHADOW_GLYPH;
                    inst->color0   = st->shadow.color0;
                    inst->geom[0]  = qx + st->shadow.dx;
                    inst->geom[1]  = qy + st->shadow.dy;
                    inst->geom[2]  = qw;
                    inst->geom[3]  = qh;
                    inst->style[1] = st->shadow.blur;
                    inst->bbox[0]  = inst->geom[0] - sh_pad;
                    inst->bbox[1]  = inst->geom[1] - sh_pad;
                    inst->bbox[2]  = inst->geom[0] + qw + sh_pad;
                    inst->bbox[3]  = inst->geom[1] + qh + sh_pad;
                } else {
                    inst->kind    = BLOOD_METAL_GLYPH_QUAD;
                    inst->color0  = cmd->color0;
                    inst->geom[0] = qx;
                    inst->geom[1] = qy;
                    inst->geom[2] = qw;
                    inst->geom[3] = qh;
                    inst->bbox[0] = qx;
                    inst->bbox[1] = qy;
                    inst->bbox[2] = qx + qw;
                    inst->bbox[3] = qy + qh;
                }
                inst->grad[0] = (float)ge->atlas_x * inv_aw;
                inst->grad[1] = (float)ge->atlas_y * inv_ah;
                inst->grad[2] = (float)(ge->atlas_x + ge->gw) * inv_aw;
                inst->grad[3] = (float)(ge->atlas_y + ge->gh) * inv_ah;
            }

            if (gc > 128) {
                free(glyphs);
                free(positions);
            }
        }
    }

    if (owned_temp) CFRelease(line);
}

/* ========================================================================= */
/* Cached CoreGraphics Complex Bezier Path Atlas                             */
/* ========================================================================= */

static void metal_reset_path_atlas(BloodUiMetal *m) {
    metal_flush_and_wait_midframe(m);
    memset(m->path_cache, 0, (size_t)BLOOD_METAL_PATH_CACHE_SIZE * sizeof(MetalPathEntry));
    shelf_reset(&m->path_shelf, BLOOD_METAL_PATH_ATLAS_W, BLOOD_METAL_PATH_ATLAS_H);
}

static void metal_emit_path(
    BloodUiMetal *m,
    const MetalGState *st,
    const BloodDrawCmdV1 *cmd,
    const BloodPathSegV1 *segs,
    uint32_t segs_len
) {
    if (!segs || cmd->u0 >= segs_len || cmd->u1 == 0u) return;
    uint32_t end = cmd->u0 + cmd->u1;
    if (end > segs_len) end = segs_len;
    uint32_t count = end - cmd->u0;

    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (uint32_t i = cmd->u0; i < end; ++i) {
        const BloodPathSegV1 *s = &segs[i];
        if (s->verb == BLOOD_PATH_MOVE || s->verb == BLOOD_PATH_LINE) {
            if (s->x0 < minx) minx = s->x0;
            if (s->x0 > maxx) maxx = s->x0;
            if (s->y0 < miny) miny = s->y0;
            if (s->y0 > maxy) maxy = s->y0;
        } else if (s->verb == BLOOD_PATH_CUBIC) {
            float xs[3] = { s->x0, s->x1, s->x2 };
            float ys[3] = { s->y0, s->y1, s->y2 };
            for (int k = 0; k < 3; ++k) {
                if (xs[k] < minx) minx = xs[k];
                if (xs[k] > maxx) maxx = xs[k];
                if (ys[k] < miny) miny = ys[k];
                if (ys[k] > maxy) maxy = ys[k];
            }
        }
    }
    if (maxx < minx || maxy < miny) return;

    bool is_stroke = (cmd->op == BLOOD_DRAW_STROKE_PATH);
    /* The anti-aliasing margin is a device-pixel quantity: under a magnifying transform it
     * shrinks in local units, so paths authored in unit space do not get oversized tiles. */
    float ctm_mag = fmaxf(ctm_avg_scale(st->ctm), 1.0f);
    float base_pad = is_stroke ? (cmd->stroke_w * 2.0f + 3.0f / ctm_mag) : (2.0f / ctm_mag);
    float pad_l = base_pad;
    float pad_r = base_pad;
    float pad_t = base_pad;
    float pad_b = base_pad;
    if (st->shadow.active) {
        float sb = st->shadow.blur * 2.0f + 4.0f;
        float sl = -st->shadow.dx + sb;
        float sr =  st->shadow.dx + sb;
        float st_p = -st->shadow.dy + sb;
        float sb_p =  st->shadow.dy + sb;
        if (sl > 0.0f) pad_l += sl;
        if (sr > 0.0f) pad_r += sr;
        if (st_p > 0.0f) pad_t += st_p;
        if (sb_p > 0.0f) pad_b += sb_p;
    }

    float ctm_sc = ctm_avg_scale(st->ctm);
    float eff_scale = m->scale * ctm_sc;
    if (eff_scale < m->scale) eff_scale = m->scale;
    /* Rasterize at the transformed resolution so magnified paths stay sharp. The atlas
     * dimension clamp below bounds the tile size. */
    if (eff_scale > m->scale * 64.0f) eff_scale = m->scale * 64.0f;

    float raw_w = (maxx + pad_r) - (minx - pad_l);
    float raw_h = (maxy + pad_b) - (miny - pad_t);
    float max_atlas_dim = (float)(BLOOD_METAL_PATH_ATLAS_W - 4u);
    if (raw_w * eff_scale > max_atlas_dim) eff_scale = max_atlas_dim / raw_w;
    if (raw_h * eff_scale > max_atlas_dim) eff_scale = max_atlas_dim / raw_h;
    if (eff_scale < 0.25f) eff_scale = 0.25f;

    float ox = floorf((minx - pad_l) * eff_scale) / eff_scale;
    float oy = floorf((miny - pad_t) * eff_scale) / eff_scale;
    uint32_t tw = (uint32_t)ceilf(((maxx + pad_r) - ox) * eff_scale);
    uint32_t th = (uint32_t)ceilf(((maxy + pad_b) - oy) * eff_scale);
    if (tw < 2u) tw = 2u;
    if (th < 2u) th = 2u;
    if (tw > BLOOD_METAL_PATH_ATLAS_W - 2u) tw = BLOOD_METAL_PATH_ATLAS_W - 2u;
    if (th > BLOOD_METAL_PATH_ATLAS_H - 2u) th = BLOOD_METAL_PATH_ATLAS_H - 2u;

    /* 128-bit content hash relative to tile origin (ox, oy) so translated identical icons share 1 tile! */
    uint64_t h1 = 0xCBF29CE484222325ull;
    uint64_t h2 = 0x84222325CBF29CE4ull;
    uint32_t sc_q = (uint32_t)(eff_scale * 64.0f + 0.5f);
    h1 = fnv1a_u32(h1, cmd->op);
    h1 = fnv1a_u32(h1, cmd->paint_kind);
    h1 = fnv1a_u32(h1, cmd->flags);
    h1 = fnv1a_u32(h1, cmd->color0);
    h1 = fnv1a_u32(h1, cmd->color1);
    h1 = fnv1a_u32(h1, sc_q);
    h1 = fnv1a_u32(h1, tw);
    h1 = fnv1a_u32(h1, th);
    h1 = fnv1a_i32_2(h1, (int32_t)lrintf(cmd->stroke_w * 256.0f));
    h2 = fnv1a_u32(h2, cmd->color0 ^ (cmd->color1 << 1u));
    h2 = fnv1a_u32(h2, (tw << 16u) | th);
    h2 = fnv1a_u32(h2, count);

    if (cmd->paint_kind == BLOOD_PAINT_LINEAR) {
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf((cmd->gx0 - ox) * 256.0f));
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf((cmd->gy0 - oy) * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf((cmd->gx1 - ox) * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf((cmd->gy1 - oy) * 256.0f));
    } else if (cmd->paint_kind == BLOOD_PAINT_RADIAL) {
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf((cmd->gx0 - ox) * 256.0f));
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf((cmd->gy0 - oy) * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf(cmd->gx1 * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf(cmd->gy1 * 256.0f));
    } else if (is_stroke && (cmd->flags & BLOOD_STROKE_DASHED)) {
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf(cmd->gx0 * 256.0f));
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf(cmd->gy0 * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf(cmd->gx1 * 256.0f));
    }
    if (st->shadow.active) {
        h1 = fnv1a_u32(h1, st->shadow.color0);
        h1 = fnv1a_i32_2(h1, (int32_t)lrintf(st->shadow.dx * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf(st->shadow.dy * 256.0f));
        h2 = fnv1a_i32_2(h2, (int32_t)lrintf(st->shadow.blur * 256.0f));
    }

    for (uint32_t i = cmd->u0; i < end; ++i) {
        const BloodPathSegV1 *s = &segs[i];
        h1 = fnv1a_u32(h1, s->verb);
        h2 = fnv1a_i32_2(h2, (int32_t)s->verb);
        if (s->verb == BLOOD_PATH_MOVE || s->verb == BLOOD_PATH_LINE) {
            int32_t qx0 = (int32_t)lrintf((s->x0 - ox) * 256.0f);
            int32_t qy0 = (int32_t)lrintf((s->y0 - oy) * 256.0f);
            h1 = fnv1a_u32(h1, (uint32_t)qx0);
            h1 = fnv1a_u32(h1, (uint32_t)qy0);
            h2 = fnv1a_i32_2(h2, qx0 ^ (qy0 << 1));
        } else if (s->verb == BLOOD_PATH_CUBIC) {
            int32_t qx0 = (int32_t)lrintf((s->x0 - ox) * 256.0f);
            int32_t qy0 = (int32_t)lrintf((s->y0 - oy) * 256.0f);
            int32_t qx1 = (int32_t)lrintf((s->x1 - ox) * 256.0f);
            int32_t qy1 = (int32_t)lrintf((s->y1 - oy) * 256.0f);
            int32_t qx2 = (int32_t)lrintf((s->x2 - ox) * 256.0f);
            int32_t qy2 = (int32_t)lrintf((s->y2 - oy) * 256.0f);
            h1 = fnv1a_u32(h1, (uint32_t)qx0);
            h1 = fnv1a_u32(h1, (uint32_t)qy0);
            h1 = fnv1a_u32(h1, (uint32_t)qx1);
            h1 = fnv1a_u32(h1, (uint32_t)qy1);
            h1 = fnv1a_u32(h1, (uint32_t)qx2);
            h1 = fnv1a_u32(h1, (uint32_t)qy2);
            h2 = fnv1a_i32_2(h2, qx0 + qx1 + qx2);
            h2 = fnv1a_i32_2(h2, qy0 + qy1 + qy2);
        }
    }

    uint32_t slot = (uint32_t)(h1 & BLOOD_METAL_PATH_CACHE_MASK);
    uint32_t free_slot = slot;
    bool found_free = false;
    MetalPathEntry *hit = NULL;
    for (uint32_t probe = 0u; probe < 16u; ++probe) {
        uint32_t idx = (slot + probe) & BLOOD_METAL_PATH_CACHE_MASK;
        MetalPathEntry *e = &m->path_cache[idx];
        if (!e->occupied) {
            if (!found_free) { free_slot = idx; found_free = true; }
            break;
        }
        if (e->hash1 == h1 && e->hash2 == h2 && e->seg_count == count && e->tw == tw && e->th == th) {
            hit = e;
            break;
        }
    }

    if (hit) {
        m->stats.path_atlas_hits++;
    } else {
        m->stats.path_atlas_misses++;

        uint16_t ax = 0u, ay = 0u;
        if (!shelf_alloc(&m->path_shelf, tw, th, &ax, &ay)) {
            metal_reset_path_atlas(m);
            free_slot = slot;
            if (!shelf_alloc(&m->path_shelf, tw, th, &ax, &ay)) return;
        }

        size_t bytes_need = (size_t)tw * (size_t)th * 4u;
        if (bytes_need > m->path_scratch_cap) {
            uint8_t *nb = (uint8_t *)realloc(m->path_scratch, bytes_need);
            if (!nb) return;
            m->path_scratch = nb;
            m->path_scratch_cap = bytes_need;
        }
        memset(m->path_scratch, 0, bytes_need);

        CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
        CGContextRef pctx = CGBitmapContextCreate(
            m->path_scratch, tw, th, 8, (size_t)tw * 4u, m->srgb_cs, bmi
        );
        if (!pctx) return;

        CGContextSetAllowsAntialiasing(pctx, true);
        CGContextSetShouldAntialias(pctx, true);
        CGContextTranslateCTM(pctx, 0.0, (CGFloat)th);
        CGContextScaleCTM(pctx, (CGFloat)eff_scale, -(CGFloat)eff_scale);
        CGContextTranslateCTM(pctx, -(CGFloat)ox, -(CGFloat)oy);

        if (st->shadow.active) {
            CGFloat srgba[4];
            unpack_rgba_cg(st->shadow.color0, srgba);
            CGColorRef scCol = CGColorCreate(m->srgb_cs, srgba);
            if (scCol) {
                CGSize off = CGSizeMake(
                    (CGFloat)eff_scale * (CGFloat)st->shadow.dx,
                    -(CGFloat)eff_scale * (CGFloat)st->shadow.dy
                );
                CGFloat blur = (CGFloat)(st->shadow.blur > 0.0f ? st->shadow.blur : 0.0f) * (CGFloat)eff_scale;
                CGContextSetShadowWithColor(pctx, off, blur, scCol);
                CGColorRelease(scCol);
            }
        }

        CGContextBeginPath(pctx);
        for (uint32_t i = cmd->u0; i < end; ++i) {
            const BloodPathSegV1 *s = &segs[i];
            switch (s->verb) {
                case BLOOD_PATH_MOVE:  CGContextMoveToPoint(pctx, s->x0, s->y0); break;
                case BLOOD_PATH_LINE:  CGContextAddLineToPoint(pctx, s->x0, s->y0); break;
                case BLOOD_PATH_CUBIC: CGContextAddCurveToPoint(pctx, s->x0, s->y0, s->x1, s->y1, s->x2, s->y2); break;
                case BLOOD_PATH_CLOSE: CGContextClosePath(pctx); break;
                default: break;
            }
        }

        if (!is_stroke) {
            if (cmd->paint_kind == BLOOD_PAINT_SOLID) {
                CGFloat rgba[4];
                unpack_rgba_cg(cmd->color0, rgba);
                CGContextSetRGBFillColor(pctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextFillPath(pctx);
            } else {
                CGGradientRef grad = metal_get_gradient(m, cmd->color0, cmd->color1);
                if (grad) {
                    CGContextSaveGState(pctx);
                    CGContextClip(pctx);
                    if (cmd->paint_kind == BLOOD_PAINT_LINEAR) {
                        CGContextDrawLinearGradient(
                            pctx, grad,
                            CGPointMake(cmd->gx0, cmd->gy0),
                            CGPointMake(cmd->gx1, cmd->gy1),
                            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation
                        );
                    } else if (cmd->paint_kind == BLOOD_PAINT_RADIAL) {
                        CGPoint ctr = CGPointMake(cmd->gx0, cmd->gy0);
                        CGContextDrawRadialGradient(
                            pctx, grad,
                            ctr, (CGFloat)(cmd->gx1 > 0.0f ? cmd->gx1 : 0.0f),
                            ctr, (CGFloat)(cmd->gy1 > 0.0f ? cmd->gy1 : 0.0f),
                            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation
                        );
                    }
                    CGContextRestoreGState(pctx);
                }
            }
        } else {
            CGFloat rgba[4];
            unpack_rgba_cg(cmd->color0, rgba);
            CGContextSetRGBStrokeColor(pctx, rgba[0], rgba[1], rgba[2], rgba[3]);
            CGContextSetLineWidth(pctx, (CGFloat)cmd->stroke_w);
            CGContextSetLineCap(pctx, (cmd->flags & BLOOD_STROKE_CAP_ROUND) ? kCGLineCapRound : kCGLineCapButt);
            CGContextSetLineJoin(pctx, (cmd->flags & BLOOD_STROKE_JOIN_ROUND) ? kCGLineJoinRound : kCGLineJoinMiter);
            if ((cmd->flags & BLOOD_STROKE_DASHED) && cmd->gx0 > 0.0f) {
                CGFloat dash = (CGFloat)cmd->gx0;
                CGFloat gap  = (CGFloat)(cmd->gy0 > 0.0f ? cmd->gy0 : cmd->gx0);
                CGFloat lengths[2] = { dash, gap };
                CGContextSetLineDash(pctx, (CGFloat)cmd->gx1, lengths, 2);
            }
            CGContextStrokePath(pctx);
        }

        CGContextRelease(pctx);

        id<MTLTexture> ptex = (__bridge id<MTLTexture>)m->path_tex;
        [ptex replaceRegion:MTLRegionMake2D(ax, ay, tw, th)
                mipmapLevel:0
                  withBytes:m->path_scratch
                bytesPerRow:(NSUInteger)tw * 4u];

        hit = &m->path_cache[free_slot];
        hit->occupied  = true;
        hit->hash1     = h1;
        hit->hash2     = h2;
        hit->seg_count = count;
        hit->atlas_x   = ax;
        hit->atlas_y   = ay;
        hit->tw        = (uint16_t)tw;
        hit->th        = (uint16_t)th;
    }

    BloodMetalInstance *inst = metal_push_inst(m, st);
    if (!inst) return;
    float qw = (float)hit->tw / eff_scale;
    float qh = (float)hit->th / eff_scale;
    float inv_aw = 1.0f / (float)BLOOD_METAL_PATH_ATLAS_W;
    float inv_ah = 1.0f / (float)BLOOD_METAL_PATH_ATLAS_H;

    inst->kind    = BLOOD_METAL_PATH_QUAD;
    inst->geom[0] = ox;
    inst->geom[1] = oy;
    inst->geom[2] = qw;
    inst->geom[3] = qh;
    inst->grad[0] = (float)hit->atlas_x * inv_aw;
    inst->grad[1] = (float)hit->atlas_y * inv_ah;
    inst->grad[2] = (float)(hit->atlas_x + hit->tw) * inv_aw;
    inst->grad[3] = (float)(hit->atlas_y + hit->th) * inv_ah;
    inst->bbox[0] = ox;
    inst->bbox[1] = oy;
    inst->bbox[2] = ox + qw;
    inst->bbox[3] = oy + qh;
}

/* ========================================================================= */
/* Registered Bitmap Images (BLOOD_DRAW_REGISTER_IMAGE / BLOOD_DRAW_IMAGE)   */
/* ========================================================================= */

/* Decodes the named asset once into a mipmapped premultiplied RGBA8 texture for `slot`. */
static void metal_register_image(BloodUiMetal *m, uint32_t slot, const uint8_t *name, uint32_t name_len) {
    if (!m || !name || name_len == 0u || slot >= BLOOD_IMAGE_MAX_SLOTS) return;
    uint64_t h = blood_ui_asset_name_hash(name, name_len);
    if (m->image_hash[slot] == h) return;
    m->image_hash[slot] = h;

    /* Instances already queued for this slot must be drawn with the old texture first. */
    if (m->image_tex[slot]) {
        if (m->active_cmd_buf && m->inst_count > 0u) metal_flush_and_wait_midframe(m);
        CFRelease(m->image_tex[slot]);
        m->image_tex[slot] = NULL;
    }

    CGImageRef img = blood_mac_decode_image_asset(name, name_len);
    if (!img) {
        fprintf(stderr, "[blood_ui_metal] image asset not found or not PNG/JPEG: %.*s\n", (int)name_len, (const char *)name);
        return;
    }
    size_t w = CGImageGetWidth(img), h_px = CGImageGetHeight(img);
    if (w == 0u || h_px == 0u || w > 16384u || h_px > 16384u) {
        CGImageRelease(img);
        return;
    }
    uint8_t *pixels = (uint8_t *)calloc(w * h_px, 4u);
    if (!pixels) {
        CGImageRelease(img);
        return;
    }
    CGContextRef bctx = CGBitmapContextCreate(
        pixels, w, h_px, 8, w * 4u, m->srgb_cs,
        (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big
    );
    if (bctx) {
        CGContextSetBlendMode(bctx, kCGBlendModeCopy);
        CGContextDrawImage(bctx, CGRectMake(0.0, 0.0, (CGFloat)w, (CGFloat)h_px), img);
        CGContextRelease(bctx);

        id<MTLDevice> dev = (__bridge id<MTLDevice>)m->device;
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                        width:w
                                                                                       height:h_px
                                                                                    mipmapped:YES];
        desc.usage = MTLTextureUsageShaderRead;
        desc.storageMode = MTLStorageModePrivate;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:desc];

        /* Upload through a shared staging texture, then build the mip chain on the GPU. */
        MTLTextureDescriptor *sdesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                         width:w
                                                                                        height:h_px
                                                                                     mipmapped:NO];
        sdesc.usage = MTLTextureUsageShaderRead;
        sdesc.storageMode = MTLStorageModeShared;
        id<MTLTexture> staging = [dev newTextureWithDescriptor:sdesc];
        if (tex && staging) {
            [staging replaceRegion:MTLRegionMake2D(0, 0, w, h_px)
                       mipmapLevel:0
                         withBytes:pixels
                       bytesPerRow:w * 4u];
            id<MTLCommandQueue> q = (__bridge id<MTLCommandQueue>)m->queue;
            id<MTLCommandBuffer> cb = [q commandBuffer];
            id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
            [blit copyFromTexture:staging
                      sourceSlice:0
                      sourceLevel:0
                     sourceOrigin:MTLOriginMake(0, 0, 0)
                       sourceSize:MTLSizeMake(w, h_px, 1)
                        toTexture:tex
                 destinationSlice:0
                 destinationLevel:0
                destinationOrigin:MTLOriginMake(0, 0, 0)];
            if (tex.mipmapLevelCount > 1u) [blit generateMipmapsForTexture:tex];
            [blit endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            m->image_tex[slot] = CFBridgingRetain(tex);
        }
    }
    free(pixels);
    CGImageRelease(img);
}

static void metal_emit_image(BloodUiMetal *m, const MetalGState *st, const BloodDrawCmdV1 *c, float aa_pad) {
    uint32_t slot = c->flags & BLOOD_IMAGE_SLOT_MASK;
    if (!m->image_tex[slot] || c->w == 0.0f || c->h == 0.0f) return;

    /* Normalize negative sizes into a positive rect with flipped source coordinates */
    float x = c->x, y = c->y, w = c->w, h = c->h;
    float u0 = c->gx0, v0 = c->gy0, u1 = c->gx1, v1 = c->gy1;
    if (w < 0.0f) { x += w; w = -w; float t = u0; u0 = u1; u1 = t; }
    if (h < 0.0f) { y += h; h = -h; float t = v0; v0 = v1; v1 = t; }

    /* Start a new texture run when this image differs from the one bound to slot 3 */
    bool new_run = (m->image_run_count == 0u) || (m->image_runs[m->image_run_count - 1u].slot != slot);
    if (new_run) {
        if (m->image_run_count + 1u > m->image_run_cap) {
            uint32_t nc = m->image_run_cap ? m->image_run_cap * 2u : 64u;
            MetalImageRun *p = (MetalImageRun *)realloc(m->image_runs, (size_t)nc * sizeof(MetalImageRun));
            if (!p) return;
            m->image_runs = p;
            m->image_run_cap = nc;
        }
    }
    BloodMetalInstance *inst = metal_push_inst(m, st);
    if (!inst) return;
    if (new_run) {
        MetalImageRun *run = &m->image_runs[m->image_run_count++];
        run->first_inst = m->inst_count - 1u;
        run->slot = slot;
    }

    inst->kind    = BLOOD_METAL_IMAGE_QUAD;
    inst->flags   = c->flags & BLOOD_IMAGE_NEAREST;
    inst->color0  = c->color0;
    inst->geom[0] = x;
    inst->geom[1] = y;
    inst->geom[2] = w;
    inst->geom[3] = h;
    inst->grad[0] = u0;
    inst->grad[1] = v0;
    inst->grad[2] = u1;
    inst->grad[3] = v1;
    /* Pad by the anti-aliasing margin in local units so the feathered edge is not cut off */
    float pad = aa_pad / fmaxf(ctm_avg_scale(st->ctm), 1e-4f);
    inst->bbox[0] = x - pad;
    inst->bbox[1] = y - pad;
    inst->bbox[2] = x + w + pad;
    inst->bbox[3] = y + h + pad;
}

/* ========================================================================= */
/* Opacity Transparency Layer Push / Pop                                     */
/* ========================================================================= */

static void metal_begin_opacity_layer(BloodUiMetal *m, MetalGState *st, float alpha) {
    if (m->pass_depth + 1 >= (int32_t)(BLOOD_METAL_LAYER_POOL_MAX + 1u)) {
        return;
    }
    int32_t free_slot = -1;
    for (uint32_t i = 0u; i < BLOOD_METAL_LAYER_POOL_MAX; ++i) {
        if (!m->layer_used[i]) { free_slot = (int32_t)i; break; }
    }
    if (free_slot < 0) return;

    /* Flush current parent pass before switching target to transparency layer */
    id<MTLCommandBuffer> cmd_buf = (__bridge id<MTLCommandBuffer>)m->active_cmd_buf;
    MetalPassTarget *parent_pt = &m->pass_stack[m->pass_depth];
    uint32_t pending = m->inst_count - parent_pt->start_inst;
    if (pending > 0u || !parent_pt->cleared) {
        metal_encode_pass_slice(m, cmd_buf, parent_pt->layer_slot, !parent_pt->cleared, &parent_pt->cleared,
                                parent_pt->start_inst, pending, nil);
        parent_pt->start_inst = m->inst_count;
    }

    m->layer_used[free_slot] = true;
    m->pass_depth++;
    m->pass_stack[m->pass_depth].layer_slot = free_slot;
    m->pass_stack[m->pass_depth].cleared    = false;
    m->pass_stack[m->pass_depth].start_inst = m->inst_count;

    st->layer_slot  = free_slot;
    st->layer_alpha = alpha;
    m->stats.opacity_layers++;
}

static void metal_end_opacity_layer(BloodUiMetal *m, MetalGState *st) {
    if (st->layer_slot < 0 || m->pass_depth <= 0) return;

    int32_t lslot = st->layer_slot;
    float lalpha = st->layer_alpha;
    st->layer_slot = -1;
    st->layer_alpha = 1.0f;

    id<MTLCommandBuffer> cmd_buf = (__bridge id<MTLCommandBuffer>)m->active_cmd_buf;
    MetalPassTarget *layer_pt = &m->pass_stack[m->pass_depth];
    uint32_t pending = m->inst_count - layer_pt->start_inst;
    metal_encode_pass_slice(m, cmd_buf, lslot, !layer_pt->cleared, &layer_pt->cleared,
                            layer_pt->start_inst, pending, nil);

    m->pass_depth--;
    MetalPassTarget *parent_pt = &m->pass_stack[m->pass_depth];
    parent_pt->start_inst = m->inst_count;

    /* Emit 1 fullscreen composite quad onto parent and flush it immediately so lslot can be reused */
    if (metal_ensure_inst_capacity(m, m->inst_count + 1u)) {
        uint32_t qidx = m->inst_count++;
        BloodMetalInstance *q = &m->instances[qidx];
        memset(q, 0, sizeof(*q));
        q->kind     = BLOOD_METAL_LAYER_QUAD;
        q->clip_idx = -1;
        q->opacity  = lalpha;
        q->px_scale = m->scale;
        q->geom[0]  = 0.0f;
        q->geom[1]  = 0.0f;
        q->geom[2]  = (float)m->logical_w;
        q->geom[3]  = (float)m->logical_h;
        q->grad[0]  = 0.0f;
        q->grad[1]  = 0.0f;
        q->grad[2]  = 1.0f;
        q->grad[3]  = 1.0f;
        q->bbox[0]  = 0.0f;
        q->bbox[1]  = 0.0f;
        q->bbox[2]  = (float)m->logical_w;
        q->bbox[3]  = (float)m->logical_h;
        q->m0[0]    = 1.0f;
        q->m1[1]    = 1.0f;

        id<MTLTexture> ltex = metal_get_layer_tex(m, lslot);
        metal_encode_pass_slice(m, cmd_buf, parent_pt->layer_slot, false, &parent_pt->cleared,
                                qidx, 1u, ltex);
        parent_pt->start_inst = m->inst_count;
    }

    m->layer_used[lslot] = false;
}

/* ========================================================================= */
/* Public Lifecycle API                                                      */
/* ========================================================================= */

BloodUiMetal *blood_ui_metal_create(uint32_t logical_w, uint32_t logical_h, float scale) {
    if (logical_w == 0u || logical_h == 0u) return NULL;
    if (scale < 1.0f) scale = 1.0f;

    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            fprintf(stderr, "[blood_ui_metal] MTLCreateSystemDefaultDevice returned nil\n");
            return NULL;
        }
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        if (!queue) return NULL;

        NSError *err = nil;
        NSString *src = [NSString stringWithUTF8String:kBloodUiMetalShaderSource];
        MTLCompileOptions *opts = [[MTLCompileOptions alloc] init];
        id<MTLLibrary> lib = [dev newLibraryWithSource:src options:opts error:&err];
        if (!lib) {
            fprintf(stderr, "[blood_ui_metal] Shader compilation failed: %s\n",
                    err ? err.localizedDescription.UTF8String : "unknown");
            return NULL;
        }

        id<MTLFunction> prim_vs = [lib newFunctionWithName:@"blood_ui_prim_vs"];
        id<MTLFunction> prim_fs = [lib newFunctionWithName:@"blood_ui_prim_fs"];
        id<MTLFunction> blit_vs = [lib newFunctionWithName:@"blood_ui_blit_vs"];
        id<MTLFunction> blit_fs = [lib newFunctionWithName:@"blood_ui_blit_fs"];
        if (!prim_vs || !prim_fs || !blit_vs || !blit_fs) {
            fprintf(stderr, "[blood_ui_metal] Missing shader entrypoints\n");
            return NULL;
        }

        MTLRenderPipelineDescriptor *pdesc = [[MTLRenderPipelineDescriptor alloc] init];
        pdesc.vertexFunction = prim_vs;
        pdesc.fragmentFunction = prim_fs;
        pdesc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        pdesc.colorAttachments[0].blendingEnabled = YES;
        pdesc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
        pdesc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
        pdesc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorOne;
        pdesc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        pdesc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
        pdesc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;

        id<MTLRenderPipelineState> prim_pso = [dev newRenderPipelineStateWithDescriptor:pdesc error:&err];
        if (!prim_pso) {
            fprintf(stderr, "[blood_ui_metal] prim PSO failed: %s\n",
                    err ? err.localizedDescription.UTF8String : "unknown");
            return NULL;
        }

        MTLRenderPipelineDescriptor *bdesc = [[MTLRenderPipelineDescriptor alloc] init];
        bdesc.vertexFunction = blit_vs;
        bdesc.fragmentFunction = blit_fs;
        bdesc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        bdesc.colorAttachments[0].blendingEnabled = NO;

        id<MTLRenderPipelineState> blit_pso = [dev newRenderPipelineStateWithDescriptor:bdesc error:&err];
        if (!blit_pso) {
            fprintf(stderr, "[blood_ui_metal] blit PSO failed: %s\n",
                    err ? err.localizedDescription.UTF8String : "unknown");
            return NULL;
        }

        MTLSamplerDescriptor *sdesc = [[MTLSamplerDescriptor alloc] init];
        sdesc.minFilter = MTLSamplerMinMagFilterLinear;
        sdesc.magFilter = MTLSamplerMinMagFilterLinear;
        sdesc.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sdesc.tAddressMode = MTLSamplerAddressModeClampToEdge;
        id<MTLSamplerState> sampler = [dev newSamplerStateWithDescriptor:sdesc];
        if (!sampler) return NULL;

        /* Registered images: trilinear for scaled artwork, nearest for pixel art */
        sdesc.mipFilter = MTLSamplerMipFilterLinear;
        id<MTLSamplerState> mip_sampler = [dev newSamplerStateWithDescriptor:sdesc];
        sdesc.mipFilter = MTLSamplerMipFilterNotMipmapped;
        sdesc.minFilter = MTLSamplerMinMagFilterNearest;
        sdesc.magFilter = MTLSamplerMinMagFilterNearest;
        id<MTLSamplerState> near_sampler = [dev newSamplerStateWithDescriptor:sdesc];
        if (!mip_sampler || !near_sampler) return NULL;

        uint32_t pw = (uint32_t)((float)logical_w * scale + 0.5f);
        uint32_t ph = (uint32_t)((float)logical_h * scale + 0.5f);

        MTLTextureDescriptor *cdesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                         width:pw
                                                                                        height:ph
                                                                                     mipmapped:NO];
        cdesc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        cdesc.storageMode = MTLStorageModeShared;
        id<MTLTexture> color_tex = [dev newTextureWithDescriptor:cdesc];
        if (!color_tex) return NULL;

        MTLTextureDescriptor *gdesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                         width:BLOOD_METAL_GLYPH_ATLAS_W
                                                                                        height:BLOOD_METAL_GLYPH_ATLAS_H
                                                                                     mipmapped:NO];
        gdesc.usage = MTLTextureUsageShaderRead;
        gdesc.storageMode = MTLStorageModeShared;
        id<MTLTexture> glyph_tex = [dev newTextureWithDescriptor:gdesc];
        if (!glyph_tex) return NULL;

        MTLTextureDescriptor *tdesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                         width:BLOOD_METAL_PATH_ATLAS_W
                                                                                        height:BLOOD_METAL_PATH_ATLAS_H
                                                                                     mipmapped:NO];
        tdesc.usage = MTLTextureUsageShaderRead;
        tdesc.storageMode = MTLStorageModeShared;
        id<MTLTexture> path_tex = [dev newTextureWithDescriptor:tdesc];
        if (!path_tex) return NULL;

        BloodUiMetal *m = (BloodUiMetal *)calloc(1, sizeof(BloodUiMetal));
        if (!m) return NULL;

        m->logical_w = logical_w;
        m->logical_h = logical_h;
        m->phys_w    = pw;
        m->phys_h    = ph;
        m->scale     = scale;

        const char *dname = dev.name ? dev.name.UTF8String : "Apple Metal GPU";
        snprintf(m->device_name, sizeof(m->device_name), "%s", dname);

        m->device    = CFBridgingRetain(dev);
        m->queue     = CFBridgingRetain(queue);
        m->prim_pso  = CFBridgingRetain(prim_pso);
        m->blit_pso  = CFBridgingRetain(blit_pso);
        m->sampler   = CFBridgingRetain(sampler);
        m->mip_sampler  = CFBridgingRetain(mip_sampler);
        m->near_sampler = CFBridgingRetain(near_sampler);
        m->color_tex = CFBridgingRetain(color_tex);
        m->glyph_tex = CFBridgingRetain(glyph_tex);
        m->path_tex  = CFBridgingRetain(path_tex);

        m->srgb_cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!m->srgb_cs) m->srgb_cs = CGColorSpaceCreateDeviceRGB();
        m->gray_cs = CGColorSpaceCreateDeviceGray();

        m->cg_fonts[BLOOD_FONT_REGULAR]         = load_cgfont_from_bytes(kBloodFontRegular,          kBloodFontRegular_len);
        m->cg_fonts[BLOOD_FONT_BOLD]            = load_cgfont_from_bytes(kBloodFontBold,             kBloodFontBold_len);
        m->cg_fonts[BLOOD_FONT_WORDMARK]        = load_cgfont_from_bytes(kBloodFontWordmark,         kBloodFontWordmark_len);
        m->cg_fonts[BLOOD_FONT_MONO]            = NULL;
        m->cg_fonts[BLOOD_FONT_CHAKRA_MEDIUM]   = load_cgfont_from_bytes(kBloodFontChakraMedium,     kBloodFontChakraMedium_len);
        m->cg_fonts[BLOOD_FONT_CHAKRA_SEMIBOLD] = load_cgfont_from_bytes(kBloodFontChakraSemiBold,   kBloodFontChakraSemiBold_len);
        m->cg_fonts[BLOOD_FONT_CHAKRA_BOLD]     = load_cgfont_from_bytes(kBloodFontChakraBold,       kBloodFontChakraBold_len);
        m->cg_fonts[BLOOD_FONT_CHAKRA_ITALIC]   = load_cgfont_from_bytes(kBloodFontChakraBoldItalic, kBloodFontChakraBoldItalic_len);
        m->cg_fonts[BLOOD_FONT_JBMONO_MEDIUM]   = load_cgfont_from_bytes(kBloodFontJBMonoMedium,     kBloodFontJBMonoMedium_len);
        m->cg_fonts[BLOOD_FONT_JBMONO_BOLD]     = load_cgfont_from_bytes(kBloodFontJBMonoBold,       kBloodFontJBMonoBold_len);
        m->cg_fonts[BLOOD_FONT_VT323]           = load_cgfont_from_bytes(kBloodFontVT323,            kBloodFontVT323_len);

        m->glyph_cache = (MetalGlyphEntry *)calloc(BLOOD_METAL_GLYPH_CACHE_SIZE, sizeof(MetalGlyphEntry));
        m->path_cache  = (MetalPathEntry *)calloc(BLOOD_METAL_PATH_CACHE_SIZE, sizeof(MetalPathEntry));
        if (!m->glyph_cache || !m->path_cache) {
            blood_ui_metal_destroy(m);
            return NULL;
        }
        shelf_reset(&m->glyph_shelf, BLOOD_METAL_GLYPH_ATLAS_W, BLOOD_METAL_GLYPH_ATLAS_H);
        shelf_reset(&m->path_shelf,  BLOOD_METAL_PATH_ATLAS_W,  BLOOD_METAL_PATH_ATLAS_H);

        metal_ensure_inst_capacity(m, BLOOD_METAL_INIT_INST_CAP);
        metal_ensure_clip_capacity(m, BLOOD_METAL_INIT_CLIP_CAP);

        return m;
    }
}

void blood_ui_metal_destroy(BloodUiMetal *m) {
    if (!m) return;
    for (uint32_t i = 0u; i < BLOOD_METAL_LINE_CACHE_SIZE; ++i) {
        if (m->line_cache[i].line) CFRelease(m->line_cache[i].line);
    }
    for (uint32_t i = 0u; i < m->grad_cache_count; ++i) {
        if (m->grad_cache[i].grad) CGGradientRelease(m->grad_cache[i].grad);
    }
    for (uint32_t i = 0u; i < m->font_cache_count; ++i) {
        if (m->font_cache[i].font) CFRelease(m->font_cache[i].font);
    }
    for (uint32_t i = 0u; i < m->fallback_count; ++i) {
        if (m->fallback_fonts[i].font) CFRelease(m->fallback_fonts[i].font);
    }
    for (uint32_t i = 0u; i < BLOOD_METAL_FONT_SLOTS; ++i) {
        if (m->cg_fonts[i]) CGFontRelease(m->cg_fonts[i]);
    }
    if (m->srgb_cs) CGColorSpaceRelease(m->srgb_cs);
    if (m->gray_cs) CGColorSpaceRelease(m->gray_cs);

    if (m->active_cmd_buf) CFRelease(m->active_cmd_buf);
    for (uint32_t i = 0u; i < BLOOD_METAL_LAYER_POOL_MAX; ++i) {
        if (m->layer_tex[i]) CFRelease(m->layer_tex[i]);
    }
    for (uint32_t i = 0u; i < BLOOD_IMAGE_MAX_SLOTS; ++i) {
        if (m->image_tex[i]) CFRelease(m->image_tex[i]);
    }
    if (m->mip_sampler)  CFRelease(m->mip_sampler);
    if (m->near_sampler) CFRelease(m->near_sampler);
    free(m->image_runs);
    if (m->inst_buf)  CFRelease(m->inst_buf);
    if (m->clip_buf)  CFRelease(m->clip_buf);
    if (m->path_tex)  CFRelease(m->path_tex);
    if (m->glyph_tex) CFRelease(m->glyph_tex);
    if (m->color_tex) CFRelease(m->color_tex);
    if (m->sampler)   CFRelease(m->sampler);
    if (m->blit_pso)  CFRelease(m->blit_pso);
    if (m->prim_pso)  CFRelease(m->prim_pso);
    if (m->queue)     CFRelease(m->queue);
    if (m->device)    CFRelease(m->device);

    free(m->readback_buf);
    free(m->path_scratch);
    free(m->path_cache);
    free(m->glyph_scratch);
    free(m->glyph_cache);
    free(m->clips);
    free(m->instances);
    free(m);
}

/* ========================================================================= */
/* Frame Rendering — All 20 BloodDrawOpV1 Opcodes (0..19)                    */
/* ========================================================================= */

int32_t blood_ui_metal_render(
    BloodUiMetal         *m,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!m || (!cmds && cmds_len > 0u)) return -1;

    @autoreleasepool {
        CFTimeInterval t0 = CACurrentMediaTime();

        memset(&m->stats, 0, sizeof(m->stats));
        m->inst_count = 0u;
        m->image_run_count = 0u;
        m->clip_count = 0u;
        m->pass_depth = 0;
        memset(m->layer_used, 0, sizeof(m->layer_used));
        m->pass_stack[0].layer_slot = -1;
        m->pass_stack[0].cleared    = false;
        m->pass_stack[0].start_inst = 0u;

        id<MTLCommandQueue> q = (__bridge id<MTLCommandQueue>)m->queue;
        id<MTLCommandBuffer> cmd_buf = [q commandBuffer];
        if (!cmd_buf) return -1;
        m->active_cmd_buf = CFBridgingRetain(cmd_buf);

        MetalGState gstack[BLOOD_METAL_GSTATE_MAX];
        memset(gstack, 0, sizeof(gstack));
        gstack[0].ctm        = CGAffineTransformIdentity;
        gstack[0].clip_idx   = -1;
        gstack[0].opacity    = 1.0f;
        gstack[0].layer_slot = -1;
        gstack[0].layer_alpha = 1.0f;
        int32_t depth = 0;

        float aa_pad = 1.5f / m->scale + 0.75f;

        for (uint32_t i = 0u; i < cmds_len; ++i) {
            const BloodDrawCmdV1 *c = &cmds[i];
            MetalGState *st = &gstack[depth];

            switch (c->op) {
                case BLOOD_DRAW_SAVE:
                    if (depth + 1 < (int32_t)BLOOD_METAL_GSTATE_MAX) {
                        gstack[depth + 1] = gstack[depth];
                        gstack[depth + 1].layer_slot  = -1;
                        gstack[depth + 1].layer_alpha = 1.0f;
                        depth++;
                    }
                    break;

                case BLOOD_DRAW_RESTORE:
                    if (st->layer_slot >= 0) {
                        metal_end_opacity_layer(m, st);
                    }
                    if (depth > 0) {
                        depth--;
                    }
                    break;

                case BLOOD_DRAW_TRANSLATE:
                    st->ctm = CGAffineTransformTranslate(st->ctm, (CGFloat)c->x, (CGFloat)c->y);
                    break;

                case BLOOD_DRAW_ROTATE:
                    st->ctm = CGAffineTransformRotate(st->ctm, (CGFloat)c->x);
                    break;

                case BLOOD_DRAW_SCALE:
                    st->ctm = CGAffineTransformScale(st->ctm, (CGFloat)c->x, (CGFloat)c->y);
                    break;

                case BLOOD_DRAW_SET_OPACITY: {
                    if (st->layer_slot >= 0) {
                        metal_end_opacity_layer(m, st);
                    }
                    float a = c->x;
                    if (a < 0.0f) a = 0.0f;
                    if (a > 1.0f) a = 1.0f;
                    st->opacity = a;
                    if (a < 0.999f) {
                        metal_begin_opacity_layer(m, st, a);
                    }
                    break;
                }

                case BLOOD_DRAW_SET_SHADOW:
                    st->shadow.active = ((c->color0 >> 24u) & 0xFFu) > 0u;
                    st->shadow.color0 = c->color0;
                    st->shadow.dx     = c->gx0;
                    st->shadow.dy     = c->gy0;
                    st->shadow.blur   = (c->radius > 0.0f) ? c->radius : 0.0f;
                    break;

                case BLOOD_DRAW_CLEAR_SHADOW:
                    memset(&st->shadow, 0, sizeof(st->shadow));
                    break;

                case BLOOD_DRAW_CLIP_RRECT:
                    st->clip_idx = metal_push_clip(m, st, c);
                    break;

                case BLOOD_DRAW_REGISTER_FONT:
                    if (text && c->u1 > 0u && c->u0 < text_len) {
                        uint32_t flen = c->u1;
                        if (c->u0 + flen > text_len) flen = text_len - c->u0;
                        metal_register_user_font(m, c->flags & 0x0Fu, text + c->u0, flen);
                    }
                    break;

                case BLOOD_DRAW_REGISTER_IMAGE:
                    if (text && c->u1 > 0u && c->u0 < text_len) {
                        uint32_t nlen = c->u1;
                        if (c->u0 + nlen > text_len) nlen = text_len - c->u0;
                        metal_register_image(m, c->flags & BLOOD_IMAGE_SLOT_MASK, text + c->u0, nlen);
                    }
                    break;

                case BLOOD_DRAW_IMAGE:
                    metal_emit_image(m, st, c, aa_pad);
                    break;

                case BLOOD_DRAW_FILL_RRECT: {
                    if (c->w <= 0.0f || c->h <= 0.0f) break;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = st->shadow.blur * 1.8f + aa_pad + 1.0f;
                            sh->kind     = BLOOD_METAL_SHADOW_RRECT;
                            sh->flags    = c->flags;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = c->w;
                            sh->geom[3]  = c->h;
                            sh->style[0] = c->radius;
                            sh->style[1] = st->shadow.blur;
                            sh->bbox[0]  = sh->geom[0] - sp;
                            sh->bbox[1]  = sh->geom[1] - sp;
                            sh->bbox[2]  = sh->geom[0] + c->w + sp;
                            sh->bbox[3]  = sh->geom[1] + c->h + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_FILL_RRECT;
                    inst->paint_kind = c->paint_kind;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->color1     = c->color1;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = c->w;
                    inst->geom[3]    = c->h;
                    inst->style[0]   = c->radius;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->grad[3]    = c->gy1;
                    inst->bbox[0]    = c->x - aa_pad;
                    inst->bbox[1]    = c->y - aa_pad;
                    inst->bbox[2]    = c->x + c->w + aa_pad;
                    inst->bbox[3]    = c->y + c->h + aa_pad;
                    break;
                }

                case BLOOD_DRAW_STROKE_RRECT: {
                    if (c->w <= 0.0f || c->h <= 0.0f || c->stroke_w <= 0.0f) break;
                    float pad = c->stroke_w * 0.5f + aa_pad + 1.0f;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = pad + st->shadow.blur * 1.8f;
                            sh->kind     = BLOOD_METAL_SHADOW_STROKE_RRECT;
                            sh->flags    = c->flags;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = c->w;
                            sh->geom[3]  = c->h;
                            sh->style[0] = c->radius;
                            sh->style[1] = st->shadow.blur;
                            sh->style[2] = c->stroke_w;
                            sh->grad[0]  = c->gx0;
                            sh->grad[1]  = c->gy0;
                            sh->grad[2]  = c->gx1;
                            sh->bbox[0]  = sh->geom[0] - sp;
                            sh->bbox[1]  = sh->geom[1] - sp;
                            sh->bbox[2]  = sh->geom[0] + c->w + sp;
                            sh->bbox[3]  = sh->geom[1] + c->h + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_STROKE_RRECT;
                    inst->paint_kind = BLOOD_PAINT_SOLID;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = c->w;
                    inst->geom[3]    = c->h;
                    inst->style[0]   = c->radius;
                    inst->style[1]   = c->stroke_w;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->bbox[0]    = c->x - pad;
                    inst->bbox[1]    = c->y - pad;
                    inst->bbox[2]    = c->x + c->w + pad;
                    inst->bbox[3]    = c->y + c->h + pad;
                    break;
                }

                case BLOOD_DRAW_FILL_CIRCLE: {
                    if (c->w <= 0.0f) break;
                    float rad = c->w;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = rad + st->shadow.blur * 1.8f + aa_pad + 1.0f;
                            sh->kind     = BLOOD_METAL_SHADOW_CIRCLE;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = rad;
                            sh->style[1] = st->shadow.blur;
                            sh->bbox[0]  = sh->geom[0] - sp;
                            sh->bbox[1]  = sh->geom[1] - sp;
                            sh->bbox[2]  = sh->geom[0] + sp;
                            sh->bbox[3]  = sh->geom[1] + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    float pad = rad + aa_pad;
                    inst->kind       = BLOOD_METAL_FILL_CIRCLE;
                    inst->paint_kind = c->paint_kind;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->color1     = c->color1;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = rad;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->grad[3]    = c->gy1;
                    inst->bbox[0]    = c->x - pad;
                    inst->bbox[1]    = c->y - pad;
                    inst->bbox[2]    = c->x + pad;
                    inst->bbox[3]    = c->y + pad;
                    break;
                }

                case BLOOD_DRAW_STROKE_CIRCLE: {
                    if (c->w <= 0.0f || c->stroke_w <= 0.0f) break;
                    float rad = c->w;
                    float pad = rad + c->stroke_w * 0.5f + aa_pad + 1.0f;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = pad + st->shadow.blur * 1.8f;
                            sh->kind     = BLOOD_METAL_SHADOW_STROKE_CIRCLE;
                            sh->flags    = c->flags;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = rad;
                            sh->style[1] = st->shadow.blur;
                            sh->style[2] = c->stroke_w;
                            sh->grad[0]  = c->gx0;
                            sh->grad[1]  = c->gy0;
                            sh->grad[2]  = c->gx1;
                            sh->bbox[0]  = sh->geom[0] - sp;
                            sh->bbox[1]  = sh->geom[1] - sp;
                            sh->bbox[2]  = sh->geom[0] + sp;
                            sh->bbox[3]  = sh->geom[1] + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_STROKE_CIRCLE;
                    inst->paint_kind = BLOOD_PAINT_SOLID;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = rad;
                    inst->style[1]   = c->stroke_w;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->bbox[0]    = c->x - pad;
                    inst->bbox[1]    = c->y - pad;
                    inst->bbox[2]    = c->x + pad;
                    inst->bbox[3]    = c->y + pad;
                    break;
                }

                case BLOOD_DRAW_LINE: {
                    if (c->stroke_w <= 0.0f) break;
                    float x0 = c->x < c->w ? c->x : c->w;
                    float x1 = c->x > c->w ? c->x : c->w;
                    float y0 = c->y < c->h ? c->y : c->h;
                    float y1 = c->y > c->h ? c->y : c->h;
                    float pad = c->stroke_w * 0.5f + aa_pad + 1.0f;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = pad + st->shadow.blur * 1.8f;
                            sh->kind     = BLOOD_METAL_SHADOW_LINE;
                            sh->flags    = c->flags;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = c->w + st->shadow.dx;
                            sh->geom[3]  = c->h + st->shadow.dy;
                            sh->style[1] = st->shadow.blur;
                            sh->style[2] = c->stroke_w;
                            sh->grad[0]  = c->gx0;
                            sh->grad[1]  = c->gy0;
                            sh->grad[2]  = c->gx1;
                            sh->bbox[0]  = x0 + st->shadow.dx - sp;
                            sh->bbox[1]  = y0 + st->shadow.dy - sp;
                            sh->bbox[2]  = x1 + st->shadow.dx + sp;
                            sh->bbox[3]  = y1 + st->shadow.dy + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_LINE;
                    inst->paint_kind = BLOOD_PAINT_SOLID;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = c->w;
                    inst->geom[3]    = c->h;
                    inst->style[1]   = c->stroke_w;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->bbox[0]    = x0 - pad;
                    inst->bbox[1]    = y0 - pad;
                    inst->bbox[2]    = x1 + pad;
                    inst->bbox[3]    = y1 + pad;
                    break;
                }

                case BLOOD_DRAW_ARC: {
                    if (c->w <= 0.0f || c->stroke_w <= 0.0f) break;
                    float rad = c->w;
                    float pad = rad + c->stroke_w * 0.5f + aa_pad + 1.0f;
                    if (st->shadow.active) {
                        BloodMetalInstance *sh = metal_push_inst(m, st);
                        if (sh) {
                            float sp = pad + st->shadow.blur * 1.8f;
                            sh->kind     = BLOOD_METAL_SHADOW_ARC;
                            sh->flags    = c->flags;
                            sh->color0   = st->shadow.color0;
                            sh->geom[0]  = c->x + st->shadow.dx;
                            sh->geom[1]  = c->y + st->shadow.dy;
                            sh->geom[2]  = rad;
                            sh->geom[3]  = c->h;      /* a0 */
                            sh->style[0] = c->radius; /* a1 */
                            sh->style[1] = st->shadow.blur;
                            sh->style[2] = c->stroke_w;
                            sh->grad[0]  = c->gx0;
                            sh->grad[1]  = c->gy0;
                            sh->grad[2]  = c->gx1;
                            sh->bbox[0]  = sh->geom[0] - sp;
                            sh->bbox[1]  = sh->geom[1] - sp;
                            sh->bbox[2]  = sh->geom[0] + sp;
                            sh->bbox[3]  = sh->geom[1] + sp;
                        }
                    }
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_ARC;
                    inst->paint_kind = BLOOD_PAINT_SOLID;
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = rad;
                    inst->geom[3]    = c->h;      /* a0 */
                    inst->style[0]   = c->radius; /* a1 */
                    inst->style[1]   = c->stroke_w;
                    inst->grad[0]    = c->gx0;
                    inst->grad[1]    = c->gy0;
                    inst->grad[2]    = c->gx1;
                    inst->bbox[0]    = c->x - pad;
                    inst->bbox[1]    = c->y - pad;
                    inst->bbox[2]    = c->x + pad;
                    inst->bbox[3]    = c->y + pad;
                    break;
                }

                case BLOOD_DRAW_FILL_PATTERN: {
                    if (c->w <= 0.0f || c->h <= 0.0f) break;
                    BloodMetalInstance *inst = metal_push_inst(m, st);
                    if (!inst) break;
                    inst->kind       = BLOOD_METAL_FILL_PATTERN;
                    inst->paint_kind = c->u0; /* BloodPatternKindV1 */
                    inst->flags      = c->flags;
                    inst->color0     = c->color0;
                    inst->color1     = c->color1;
                    inst->geom[0]    = c->x;
                    inst->geom[1]    = c->y;
                    inst->geom[2]    = c->w;
                    inst->geom[3]    = c->h;
                    inst->style[0]   = c->radius;
                    inst->style[1]   = (c->stroke_w > 0.05f) ? c->stroke_w : 1.0f;
                    inst->grad[0]    = (c->gx0 >= 2.0f) ? c->gx0 : 4.0f;
                    inst->bbox[0]    = c->x - aa_pad;
                    inst->bbox[1]    = c->y - aa_pad;
                    inst->bbox[2]    = c->x + c->w + aa_pad;
                    inst->bbox[3]    = c->y + c->h + aa_pad;
                    break;
                }

                case BLOOD_DRAW_FILL_PATH:
                case BLOOD_DRAW_STROKE_PATH:
                    metal_emit_path(m, st, c, segs, segs_len);
                    break;

                case BLOOD_DRAW_TEXT:
                    metal_emit_text(m, st, c, text, text_len);
                    break;

                default:
                    break;
            }
        }

        /* Safely close any unbalanced opacity layers */
        while (depth >= 0) {
            if (gstack[depth].layer_slot >= 0) {
                metal_end_opacity_layer(m, &gstack[depth]);
            }
            depth--;
        }

        /* Encode final main-target pass */
        id<MTLCommandBuffer> final_cb = (__bridge id<MTLCommandBuffer>)m->active_cmd_buf;
        MetalPassTarget *root_pt = &m->pass_stack[0];
        uint32_t remaining = m->inst_count - root_pt->start_inst;
        metal_encode_pass_slice(m, final_cb, -1, !root_pt->cleared, &root_pt->cleared,
                                root_pt->start_inst, remaining, nil);

        CFTimeInterval t_enc = CACurrentMediaTime();
        m->stats.encode_ms = (t_enc - t0) * 1000.0;

        [final_cb commit];
        [final_cb waitUntilCompleted];

        if (final_cb.GPUStartTime > 0.0 && final_cb.GPUEndTime >= final_cb.GPUStartTime) {
            m->stats.gpu_ms = (final_cb.GPUEndTime - final_cb.GPUStartTime) * 1000.0;
        } else {
            m->stats.gpu_ms = (CACurrentMediaTime() - t_enc) * 1000.0;
        }

        MTLCommandBufferStatus status = final_cb.status;
        CFRelease(m->active_cmd_buf);
        m->active_cmd_buf = NULL;

        return (status == MTLCommandBufferStatusCompleted) ? 0 : -2;
    }
}

/* ========================================================================= */
/* Live Zero-Copy CAMetalLayer Presentation                                  */
/* ========================================================================= */

int32_t blood_ui_metal_present_layer(BloodUiMetal *m, CAMetalLayer *layer) {
    if (!m || !layer) return -1;

    @autoreleasepool {
        CGSize dsz = layer.drawableSize;
        if (!isfinite(dsz.width) || !isfinite(dsz.height) || dsz.width < 1.0 || dsz.height < 1.0) {
            return -2;
        }

        id<MTLDevice> dev = (__bridge id<MTLDevice>)m->device;
        if (layer.device != dev) {
            layer.device = dev;
        }
        if (layer.pixelFormat != MTLPixelFormatBGRA8Unorm) {
            layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        }
        if (m->srgb_cs && layer.colorspace != m->srgb_cs) {
            layer.colorspace = m->srgb_cs;
        }

        id<CAMetalDrawable> drawable = [layer nextDrawable];
        if (!drawable || !drawable.texture
            || drawable.texture.width == 0u || drawable.texture.height == 0u) {
            return -2;
        }

        id<MTLCommandQueue> q = (__bridge id<MTLCommandQueue>)m->queue;
        id<MTLCommandBuffer> cb = [q commandBuffer];
        if (!cb) return -3;

        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = drawable.texture;
        rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;

        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (!enc) return -4;

        [enc setRenderPipelineState:(__bridge id<MTLRenderPipelineState>)m->blit_pso];
        [enc setFragmentTexture:(__bridge id<MTLTexture>)m->color_tex atIndex:0];
        [enc setFragmentSamplerState:(__bridge id<MTLSamplerState>)m->sampler atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [enc endEncoding];

        [cb presentDrawable:drawable];
        [cb commit];
        return 0;
    }
}

/* ========================================================================= */
/* Headless Offscreen MTLTexture Readback -> PNG (ImageIO)                   */
/* ========================================================================= */

int32_t blood_ui_metal_write_png(BloodUiMetal *m, const char *path) {
    if (!m || !path || m->phys_w == 0u || m->phys_h == 0u) return -1;

    @autoreleasepool {
        size_t row_bytes = (size_t)m->phys_w * 4u;
        size_t total = row_bytes * (size_t)m->phys_h;
        if (total > m->readback_cap) {
            uint8_t *nb = (uint8_t *)realloc(m->readback_buf, total);
            if (!nb) return -2;
            m->readback_buf = nb;
            m->readback_cap = total;
        }

        id<MTLTexture> ctex = (__bridge id<MTLTexture>)m->color_tex;
        [ctex getBytes:m->readback_buf
           bytesPerRow:row_bytes
            fromRegion:MTLRegionMake2D(0, 0, m->phys_w, m->phys_h)
           mipmapLevel:0];

        CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, m->readback_buf, total, NULL);
        if (!prov) return -3;

        CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
        CGImageRef img = CGImageCreate(
            m->phys_w, m->phys_h, 8, 32, row_bytes,
            m->srgb_cs, bmi, prov, NULL, false, kCGRenderingIntentDefault
        );
        CGDataProviderRelease(prov);
        if (!img) return -4;

        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, (const UInt8 *)path, (CFIndex)strlen(path), false
        );
        if (!url) {
            CGImageRelease(img);
            return -5;
        }

        CGImageDestinationRef dest = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
        CFRelease(url);
        if (!dest) {
            CGImageRelease(img);
            return -6;
        }

        CGImageDestinationAddImage(dest, img, NULL);
        bool ok = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        CGImageRelease(img);

        return ok ? 0 : -7;
    }
}

const char *blood_ui_metal_device_name(const BloodUiMetal *m) {
    return m ? m->device_name : "";
}

void blood_ui_metal_get_stats(const BloodUiMetal *m, BloodUiMetalStats *out_stats) {
    if (!m || !out_stats) return;
    *out_stats = m->stats;
}

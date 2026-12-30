// Blood DSP — Tier-2 Hardware-Accelerated Metal GPU UI Shaders (MSL 2.4+)
//
// Canonical Metal Shading Language implementation for the BloodDrawCmdV1 command stream:
//   - Analytical SDF anti-aliased filled & stroked rounded rects (solid, linear, radial,
//     BLOOD_RRECT_BOTTOM_ONLY, dashed strokes with phase)
//   - Analytical SDF anti-aliased filled & stroked circles (solid, linear, radial, dashed)
//   - Analytical SDF anti-aliased lines (flat & round caps, solid & dashed with phase)
//   - Analytical SDF anti-aliased circular arcs (0 = +X / 3 o'clock, CW in Y-down, radians,
//     flat & round caps, solid & dashed with phase)
//   - Analytical procedural tiled patterns (SCANLINES, DIAGONAL, DOTS, CROSSHATCH)
//   - Exact 2D Gaussian analytical shadows for rounded rects & circles + SDF glow shadows
//     for strokes + clamped GPU Gaussian glow for shadowed CoreText glyphs
//   - Textured quads for CoreText glyph atlas (R8Unorm) & cached Bezier path tiles (BGRA8Unorm)
//   - Nested arbitrary transformed rounded-rect SDF clipping + 2D affine transforms + group opacity
//   - Zero-copy fullscreen blit pass for live CAMetalLayer presentation

#include <metal_stdlib>
using namespace metal;

// Must match BloodPaintKindV1 / BloodPatternKindV1 / flags in blood_dsp_ui_v1.h
constant uint kBloodPaintSolid  = 0u;
constant uint kBloodPaintLinear = 1u;
constant uint kBloodPaintRadial = 2u;

constant uint kBloodPatternScanlines  = 0u;
constant uint kBloodPatternDiagonal   = 1u;
constant uint kBloodPatternDots       = 2u;
constant uint kBloodPatternCrosshatch = 3u;

constant uint kBloodStrokeCapRound   = (1u << 0u);
constant uint kBloodStrokeDashed     = (1u << 2u);
constant uint kBloodRRectBottomOnly  = (1u << 4u);

// Primitive kinds matching BloodMetalPrimKind in blood_ui_metal.m
constant uint kPrimFillRRect          = 0u;
constant uint kPrimStrokeRRect        = 1u;
constant uint kPrimFillCircle         = 2u;
constant uint kPrimStrokeCircle       = 3u;
constant uint kPrimLine               = 4u;
constant uint kPrimArc                = 5u;
constant uint kPrimFillPattern        = 6u;
constant uint kPrimGlyphQuad          = 7u;
constant uint kPrimPathQuad           = 8u;
constant uint kPrimLayerQuad          = 9u;
constant uint kPrimShadowRRect        = 10u;
constant uint kPrimShadowCircle       = 11u;
constant uint kPrimShadowStrokeRRect  = 12u;
constant uint kPrimShadowStrokeCircle = 13u;
constant uint kPrimShadowLine         = 14u;
constant uint kPrimShadowArc          = 15u;
constant uint kPrimShadowGlyph        = 16u;
constant uint kPrimImageQuad          = 17u;

// Must match BLOOD_IMAGE_NEAREST in blood_dsp_ui_v1.h
constant uint kBloodImageNearest = (1u << 8u);

constant float kTwoPi  = 6.28318530718f;
constant float kPi     = 3.14159265359f;
constant float kHalfPi = 1.57079632679f;
constant float kSqrt2  = 1.41421356237f;
constant float kInvSq2 = 0.70710678118f;

struct BloodMetalUniforms {
    float2 viewport_logical;
    float  scale;
    float  inv_scale;
    float2 glyph_atlas_inv;
    float2 path_atlas_inv;
};

struct BloodMetalClip {
    float4 rect;       // (x, y, w, h) in clip-local space
    float4 inv_m0;     // (inv_a, inv_c, inv_tx, radius)
    float4 inv_m1;     // (inv_b, inv_d, inv_ty, inv_aa)
    int    parent_idx; // -1 if root
    uint   flags;      // kBloodRRectBottomOnly
    uint   _pad0;
    uint   _pad1;
};

struct BloodMetalInstance {
    uint   kind;
    uint   paint_kind;
    uint   flags;
    int    clip_idx;

    uint   color0;
    uint   color1;
    float  opacity;
    float  px_scale;

    float4 geom;
    float4 style;
    float4 grad;
    float4 bbox;
    float4 m0;
    float4 m1;
};

struct PrimVertexOut {
    float4 position   [[position]];
    float2 local_pos;
    float2 canvas_pos;
    uint   iid        [[flat]];
};

// ============================================================================
// Helpers: Color, Math, Affine, Analytical SDFs
// ============================================================================

static inline float4 unpack_rgba8(uint packed) {
    return float4(
        float(packed & 0xFFu),
        float((packed >> 8u) & 0xFFu),
        float((packed >> 16u) & 0xFFu),
        float((packed >> 24u) & 0xFFu)
    ) * (1.0f / 255.0f);
}

static inline float fmod_pos(float x, float period) {
    return x - period * floor(x / period);
}

static inline float fmod_centered(float x, float period) {
    float r = fmod_pos(x + 0.5f * period, period) - 0.5f * period;
    return r;
}

static inline float erf_approx(float x) {
    float s = (x < 0.0f) ? -1.0f : 1.0f;
    float a = abs(x);
    float t = 1.0f + (0.278393f + (0.230389f + (0.000972f + 0.078108f * a) * a) * a) * a;
    float t2 = t * t;
    return s - s / (t2 * t2);
}

static inline float gauss_box_1d(float x0, float x1, float sigma) {
    float inv = 1.0f / (max(sigma, 1e-4f) * kSqrt2);
    return 0.5f * (erf_approx(x1 * inv) - erf_approx(x0 * inv));
}

static inline float4 eval_paint(
    uint paint_kind,
    uint color0,
    uint color1,
    float4 grad,
    float2 local_pos
) {
    float4 c0 = unpack_rgba8(color0);
    if (paint_kind == kBloodPaintSolid) {
        return c0;
    }
    float4 c1 = unpack_rgba8(color1);
    if (paint_kind == kBloodPaintLinear) {
        float2 a = grad.xy;
        float2 ab = grad.zw - a;
        float denom = dot(ab, ab);
        float t = (denom > 1e-8f) ? saturate(dot(local_pos - a, ab) / denom) : 0.0f;
        return mix(c0, c1, t);
    }
    if (paint_kind == kBloodPaintRadial) {
        float2 ctr = grad.xy;
        float r0 = max(grad.z, 0.0f);
        float r1 = max(grad.w, 0.0f);
        float d = length(local_pos - ctr);
        float denom = r1 - r0;
        float t = (abs(denom) > 1e-6f) ? saturate((d - r0) / denom) : ((d >= r1) ? 1.0f : 0.0f);
        return mix(c0, c1, t);
    }
    return c0;
}

// Signed distance to a rounded rectangle in Y-down coordinates.
// `p` is relative to box center, `b` is half-size (w*0.5, h*0.5).
// Supports `bottom_only` (sharp top corners, rounded bottom-left/bottom-right, even when rad > h/2).
static inline float sd_rrect(float2 p, float2 b, float rad, bool bottom_only) {
    if (rad <= 0.15f) {
        float2 q = abs(p) - b;
        return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f);
    }
    if (bottom_only) {
        float r_bot = clamp(rad, 0.0f, min(b.x, b.y * 2.0f));
        float d_top = -b.y - p.y;
        float ax = abs(p.x);
        if (d_top > 0.0f && ax > b.x) {
            return length(float2(ax - b.x, d_top));
        }
        float2 qc = float2(ax - (b.x - r_bot), p.y - (b.y - r_bot));
        float d_bot = (qc.x > 0.0f && qc.y > 0.0f)
            ? (length(qc) - r_bot)
            : max(ax - b.x, p.y - b.y);
        return max(d_bot, d_top);
    }
    float r = clamp(rad, 0.0f, min(b.x, b.y));
    float2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0f) + length(max(q, 0.0f)) - r;
}

// Miter-aware signed distance for stroked rounded rectangles so sharp corners stay crisp 90 deg.
static inline float sd_rrect_stroke(float2 p, float2 b, float rad, bool bottom_only, float half_w) {
    if (rad <= 0.15f) {
        float2 q = abs(p) - b;
        return abs(max(q.x, q.y)) - half_w;
    }
    if (bottom_only) {
        float r_bot = clamp(rad, 0.0f, min(b.x, b.y * 2.0f));
        if (p.y < (b.y - r_bot)) {
            float2 q = float2(abs(p.x) - b.x, -b.y - p.y);
            return abs(max(q.x, q.y)) - half_w;
        }
    }
    float sd = sd_rrect(p, b, rad, bottom_only);
    return abs(sd) - half_w;
}

// Clockwise arc-length perimeter coordinate along a rounded rectangle starting at top-left.
static inline float rrect_perimeter_pos(float2 p, float2 b, float rad, bool bottom_only) {
    float r_bot = (rad <= 0.15f) ? 0.0f
        : (bottom_only ? clamp(rad, 0.0f, min(b.x, b.y * 2.0f)) : clamp(rad, 0.0f, min(b.x, b.y)));
    float r_top = bottom_only ? 0.0f : r_bot;

    float l_top   = max(2.0f * b.x - 2.0f * r_top, 0.0f);
    float a_tr    = kHalfPi * r_top;
    float l_right = max(2.0f * b.y - r_top - r_bot, 0.0f);
    float a_br    = kHalfPi * r_bot;
    float l_bot   = max(2.0f * b.x - 2.0f * r_bot, 0.0f);
    float a_bl    = kHalfPi * r_bot;
    float l_left  = l_right;

    // Corner arc checks
    if (r_top > 0.0f && p.x > (b.x - r_top) && p.y < -(b.y - r_top)) {
        float dx = p.x - (b.x - r_top);
        float dy = -(p.y + (b.y - r_top));
        float ang = clamp(atan2(dx, dy), 0.0f, kHalfPi);
        return l_top + ang * r_top;
    }
    if (r_bot > 0.0f && p.x > (b.x - r_bot) && p.y > (b.y - r_bot)) {
        float dx = p.x - (b.x - r_bot);
        float dy = p.y - (b.y - r_bot);
        float ang = clamp(atan2(dy, dx), 0.0f, kHalfPi);
        return l_top + a_tr + l_right + ang * r_bot;
    }
    if (r_bot > 0.0f && p.x < -(b.x - r_bot) && p.y > (b.y - r_bot)) {
        float dx = -(p.x + (b.x - r_bot));
        float dy = p.y - (b.y - r_bot);
        float ang = clamp(atan2(dx, dy), 0.0f, kHalfPi);
        return l_top + a_tr + l_right + a_br + l_bot + ang * r_bot;
    }
    if (r_top > 0.0f && p.x < -(b.x - r_top) && p.y < -(b.y - r_top)) {
        float dx = -(p.x + (b.x - r_top));
        float dy = -(p.y + (b.y - r_top));
        float ang = clamp(atan2(dy, dx), 0.0f, kHalfPi);
        return l_top + a_tr + l_right + a_br + l_bot + a_bl + l_left + ang * r_top;
    }

    // Straight edges: pick nearest face
    float dx_edge = abs(p.x) - b.x;
    float dy_edge = abs(p.y) - b.y;
    if (dy_edge >= dx_edge) {
        if (p.y <= 0.0f) {
            return clamp(p.x + (b.x - r_top), 0.0f, l_top);
        } else {
            return l_top + a_tr + l_right + a_br + clamp((b.x - r_bot) - p.x, 0.0f, l_bot);
        }
    } else {
        if (p.x >= 0.0f) {
            return l_top + a_tr + clamp(p.y + (b.y - r_top), 0.0f, l_right);
        } else {
            return l_top + a_tr + l_right + a_br + l_bot + a_bl + clamp((b.y - r_bot) - p.y, 0.0f, l_left);
        }
    }
}

static inline float sd_line_subseg(
    float s,
    float d_perp,
    float d0,
    float d1,
    float half_w,
    bool round_cap
) {
    if (round_cap) {
        float tc = clamp(s, d0, d1);
        return length(float2(s - tc, d_perp)) - half_w;
    }
    float mid = 0.5f * (d0 + d1);
    float hlen = 0.5f * (d1 - d0);
    float2 q = float2(abs(s - mid) - hlen, d_perp - half_w);
    return length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f);
}

static inline float sd_line_full(
    float2 p,
    float2 a,
    float2 b,
    float half_w,
    uint flags,
    float4 dash_params
) {
    float2 ba = b - a;
    float seg_len = length(ba);
    bool round_cap = (flags & kBloodStrokeCapRound) != 0u;
    if (seg_len < 1e-5f) {
        return round_cap ? (length(p - a) - half_w) : 1e6f;
    }
    float2 dir = ba / seg_len;
    float2 rel = p - a;
    float s = dot(rel, dir);
    float d_perp = abs(rel.x * (-dir.y) + rel.y * dir.x);

    bool dashed = ((flags & kBloodStrokeDashed) != 0u) && (dash_params.x > 0.0f);
    if (!dashed) {
        return sd_line_subseg(s, d_perp, 0.0f, seg_len, half_w, round_cap);
    }

    float dash = dash_params.x;
    float gap = (dash_params.y > 0.0f) ? dash_params.y : dash;
    float phase = dash_params.z;
    float period = dash + gap;
    float k0 = floor((s + phase) / period);

    float best = 1e6f;
    for (int dk = -1; dk <= 1; ++dk) {
        float k = k0 + float(dk);
        float d0 = max(0.0f, k * period - phase);
        float d1 = min(seg_len, k * period + dash - phase);
        if (d1 > d0) {
            best = min(best, sd_line_subseg(s, d_perp, d0, d1, half_w, round_cap));
        }
    }
    return best;
}

static inline float sd_solid_arc_sector(
    float2 p,
    float r,
    float a0,
    float sweep,
    float half_w,
    bool round_cap
) {
    float dist_c = length(p);
    float d_ring = abs(dist_c - r) - half_w;
    if (sweep >= kTwoPi - 1e-4f) {
        return d_ring;
    }
    if (sweep <= 1e-5f) {
        return 1e6f;
    }

    float hsw = 0.5f * sweep;
    float amid = a0 + hsw;
    float ca = cos(amid);
    float sa = sin(amid);
    float2 q = float2(ca * p.x + sa * p.y, abs(-sa * p.x + ca * p.y));
    float aq = atan2(q.y, q.x);

    float ch = cos(hsw);
    float sh = sin(hsw);
    if (round_cap) {
        if (aq <= hsw) {
            return d_ring;
        }
        float2 ep = float2(ch, sh) * r;
        return length(q - ep) - half_w;
    }

    // Flat/butt caps
    float2 n_end = float2(ch, sh);
    float2 t_end = float2(-sh, ch);
    if (aq <= hsw) {
        float d_cap = ((hsw - aq) < kHalfPi) ? dot(q, t_end) : -1e6f;
        return max(d_ring, d_cap);
    }
    float proj = clamp(dot(q, n_end), max(r - half_w, 0.0f), r + half_w);
    return length(q - n_end * proj);
}

static inline float sd_arc_full(
    float2 p,
    float r,
    float a0,
    float a1,
    float half_w,
    uint flags,
    float4 dash_params
) {
    if (r <= 1e-4f) return 1e6f;
    float sweep = a1 - a0;
    if (sweep < 0.0f) {
        sweep = fmod_pos(sweep, kTwoPi);
        if (sweep <= 1e-5f) sweep = kTwoPi;
    }
    bool round_cap = (flags & kBloodStrokeCapRound) != 0u;
    bool dashed = ((flags & kBloodStrokeDashed) != 0u) && (dash_params.x > 0.0f);
    if (!dashed) {
        return sd_solid_arc_sector(p, r, a0, sweep, half_w, round_cap);
    }

    float total_len = min(sweep, kTwoPi) * r;
    float dash = dash_params.x;
    float gap = (dash_params.y > 0.0f) ? dash_params.y : dash;
    float phase = dash_params.z;
    float period = dash + gap;

    float ang = atan2(p.y, p.x);
    float rel = fmod_pos(ang - a0, kTwoPi);
    float s = rel * r;
    float k0 = floor((s + phase) / period);

    float best = 1e6f;
    for (int dk = -1; dk <= 1; ++dk) {
        float k = k0 + float(dk);
        float d0 = max(0.0f, k * period - phase);
        float d1 = min(total_len, k * period + dash - phase);
        if (d1 > d0) {
            float sa0 = a0 + d0 / r;
            float ssw = (d1 - d0) / r;
            best = min(best, sd_solid_arc_sector(p, r, sa0, ssw, half_w, round_cap));
        }
    }
    // Check wrap-around near start of full circle
    if (sweep >= kTwoPi - 1e-3f && rel > kPi) {
        float d0 = max(0.0f, -phase);
        float d1 = min(total_len, dash - phase);
        if (d1 > d0) {
            best = min(best, sd_solid_arc_sector(p, r, a0 + d0 / r, (d1 - d0) / r, half_w, round_cap));
        }
    }
    return best;
}

// Exact 2D Gaussian blur of a rounded rectangle (including bottom-only) via 5-slice vertical
// integration with telescoped erf evaluations.
static inline float shadow_rrect_gauss(float2 p, float2 b, float rad, bool bottom_only, float blur, float px_scale) {
    if (blur <= 0.25f) {
        float sd = sd_rrect(p, b, rad, bottom_only);
        return saturate(0.5f - sd * px_scale);
    }
    float sigma = max(blur * 0.5f, 0.5f);
    if (rad <= 0.15f) {
        float gx = gauss_box_1d(p.x - b.x, p.x + b.x, sigma);
        float gy = gauss_box_1d(p.y - b.y, p.y + b.y, sigma);
        return saturate(gx * gy);
    }
    float r_bot = bottom_only
        ? clamp(rad, 0.0f, min(b.x, b.y * 2.0f))
        : clamp(rad, 0.0f, min(b.x, b.y));
    float r_top = bottom_only ? 0.0f : r_bot;

    float y_lo = max(-b.y, p.y - 2.8f * sigma);
    float y_hi = min(b.y, p.y + 2.8f * sigma);
    if (y_hi <= y_lo) return 0.0f;

    float inv = 1.0f / (sigma * kSqrt2);
    float step = (y_hi - y_lo) * 0.2f; // 1/5
    float prev_erf = erf_approx((y_lo - p.y) * inv);
    float acc = 0.0f;
    for (int i = 0; i < 5; ++i) {
        float y0 = y_lo + float(i) * step;
        float y1 = y0 + step;
        float next_erf = erf_approx((y1 - p.y) * inv);
        float wy = 0.5f * (next_erf - prev_erf);
        prev_erf = next_erf;

        float ym = 0.5f * (y0 + y1);
        float hw = b.x;
        if (bottom_only) {
            if (r_bot > 0.0f && ym > (b.y - r_bot)) {
                float dy = ym - (b.y - r_bot);
                hw = (b.x - r_bot) + sqrt(max(r_bot * r_bot - dy * dy, 0.0f));
            }
        } else {
            float ay = abs(ym);
            if (r_top > 0.0f && ay > (b.y - r_top)) {
                float dy = ay - (b.y - r_top);
                hw = (b.x - r_top) + sqrt(max(r_top * r_top - dy * dy, 0.0f));
            }
        }
        float gx = 0.5f * (erf_approx((p.x + hw) * inv) - erf_approx((p.x - hw) * inv));
        acc += wy * gx;
    }
    return saturate(acc);
}

// Exact 2D Gaussian blur of a filled circle exploiting radial symmetry (4 half-slices == 8 full slices).
static inline float shadow_circle_gauss(float2 p, float r, float blur, float px_scale) {
    float dist = length(p);
    if (blur <= 0.25f) {
        return saturate(0.5f - (dist - r) * px_scale);
    }
    float sigma = max(blur * 0.5f, 0.5f);
    if (dist > r + 3.0f * sigma) return 0.0f;

    float y_hi = min(r, 2.8f * sigma);
    if (y_hi <= 1e-5f) return 0.0f;

    float inv = 1.0f / (sigma * kSqrt2);
    float step = y_hi * 0.25f; // 4 slices on [0, y_hi], mirrored via radial symmetry
    float prev_erf = 0.0f;
    float acc = 0.0f;
    for (int i = 0; i < 4; ++i) {
        float y0 = float(i) * step;
        float y1 = y0 + step;
        float next_erf = erf_approx(y1 * inv);
        float wy = next_erf - prev_erf; // 2 * 0.5 * (next - prev)
        prev_erf = next_erf;

        float ym = 0.5f * (y0 + y1);
        float hw = sqrt(max(r * r - ym * ym, 0.0f));
        float gx = 0.5f * (erf_approx((dist + hw) * inv) - erf_approx((dist - hw) * inv));
        acc += wy * gx;
    }
    return saturate(acc);
}

// ============================================================================
// Instanced Primitive Vertex & Fragment Shaders
// ============================================================================

vertex PrimVertexOut blood_ui_prim_vs(
    uint vid [[vertex_id]],
    uint iid [[instance_id]],
    constant BloodMetalUniforms &u [[buffer(0)]],
    device const BloodMetalInstance *instances [[buffer(1)]]
) {
    device const BloodMetalInstance &inst = instances[iid];

    // Triangle strip corners: 0=(minX,minY), 1=(maxX,minY), 2=(minX,maxY), 3=(maxX,maxY)
    float2 local_pos = float2(
        ((vid & 1u) != 0u) ? inst.bbox.z : inst.bbox.x,
        ((vid & 2u) != 0u) ? inst.bbox.w : inst.bbox.y
    );

    float2 canvas_pos = float2(
        inst.m0.x * local_pos.x + inst.m0.y * local_pos.y + inst.m0.z,
        inst.m1.x * local_pos.x + inst.m1.y * local_pos.y + inst.m1.z
    );

    float2 ndc = float2(
        (canvas_pos.x / u.viewport_logical.x) * 2.0f - 1.0f,
        1.0f - (canvas_pos.y / u.viewport_logical.y) * 2.0f
    );

    PrimVertexOut out;
    out.position = float4(ndc, 0.0f, 1.0f);
    out.local_pos = local_pos;
    out.canvas_pos = canvas_pos;
    out.iid = iid;
    return out;
}

fragment float4 blood_ui_prim_fs(
    PrimVertexOut in [[stage_in]],
    constant BloodMetalUniforms &u [[buffer(0)]],
    device const BloodMetalInstance *instances [[buffer(1)]],
    device const BloodMetalClip *clips [[buffer(2)]],
    texture2d<float, access::sample> glyph_tex [[texture(0)]],
    texture2d<float, access::sample> path_tex  [[texture(1)]],
    texture2d<float, access::sample> layer_tex [[texture(2)]],
    texture2d<float, access::sample> image_tex [[texture(3)]],
    sampler lin_sampler [[sampler(0)]],
    sampler mip_sampler [[sampler(1)]],
    sampler near_sampler [[sampler(2)]]
) {
    (void)u;
    device const BloodMetalInstance &inst = instances[in.iid];

    // 1. Evaluate nested arbitrary transformed rounded-rect SDF clips
    float clip_cov = 1.0f;
    int cidx = inst.clip_idx;
    int clip_guard = 0;
    while (cidx >= 0 && clip_guard < 32) {
        device const BloodMetalClip &cl = clips[cidx];
        float2 cp = float2(
            cl.inv_m0.x * in.canvas_pos.x + cl.inv_m0.y * in.canvas_pos.y + cl.inv_m0.z,
            cl.inv_m1.x * in.canvas_pos.x + cl.inv_m1.y * in.canvas_pos.y + cl.inv_m1.z
        );
        float2 cb = cl.rect.zw * 0.5f;
        float2 cc = cl.rect.xy + cb;
        float cd = sd_rrect(cp - cc, cb, cl.inv_m0.w, (cl.flags & kBloodRRectBottomOnly) != 0u);
        clip_cov *= saturate(0.5f - cd * cl.inv_m1.w);
        if (clip_cov <= 0.001f) {
            discard_fragment();
        }
        cidx = cl.parent_idx;
        clip_guard++;
    }

    float px_scale = max(inst.px_scale, 0.25f);
    uint kind = inst.kind;

    // 2. Textured quads (glyph atlas, cached Bezier path tile, opacity transparency layer)
    if (kind == kPrimGlyphQuad) {
        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));
        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);
        float cov = glyph_tex.sample(lin_sampler, uv).r;
        float4 col = unpack_rgba8(inst.color0);
        float a = col.a * cov * clip_cov * inst.opacity;
        if (a <= 0.0005f) discard_fragment();
        return float4(col.rgb * a, a);
    }

    if (kind == kPrimShadowGlyph) {
        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));
        float2 uv_min = inst.grad.xy;
        float2 uv_max = inst.grad.zw;
        float2 base_uv = mix(uv_min, uv_max, t);
        float blur = inst.style.y;
        float cov = 0.0f;
        if (blur <= 0.4f) {
            if (base_uv.x >= uv_min.x && base_uv.x <= uv_max.x
                && base_uv.y >= uv_min.y && base_uv.y <= uv_max.y) {
                cov = glyph_tex.sample(lin_sampler, base_uv).r;
            }
        } else {
            float sigma = max(blur * 0.5f, 0.5f);
            float step_l = sigma * 0.85f;
            float2 uv_per_local = (uv_max - uv_min) / max(inst.geom.zw, float2(1e-5f));
            float2 step_uv = uv_per_local * step_l;
            float w_sum = 0.0f;
            float inv_2s2 = 0.5f / (sigma * sigma);
            for (int iy = -2; iy <= 2; ++iy) {
                float dy = float(iy) * step_l;
                for (int ix = -2; ix <= 2; ++ix) {
                    float dx = float(ix) * step_l;
                    float w = exp(-(dx * dx + dy * dy) * inv_2s2);
                    float2 suv = base_uv + float2(float(ix), float(iy)) * step_uv;
                    float s = 0.0f;
                    if (suv.x >= uv_min.x && suv.x <= uv_max.x
                        && suv.y >= uv_min.y && suv.y <= uv_max.y) {
                        s = glyph_tex.sample(lin_sampler, suv).r;
                    }
                    cov += w * s;
                    w_sum += w;
                }
            }
            cov = (w_sum > 0.0f) ? (cov / w_sum) : 0.0f;
        }
        float4 col = unpack_rgba8(inst.color0);
        float a = col.a * cov * clip_cov * inst.opacity;
        if (a <= 0.0005f) discard_fragment();
        return float4(col.rgb * a, a);
    }

    if (kind == kPrimPathQuad) {
        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));
        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);
        float4 texel = path_tex.sample(lin_sampler, uv); // premultiplied RGBA
        float mult = clip_cov * inst.opacity;
        float4 out_c = texel * mult;
        if (out_c.a <= 0.0005f) discard_fragment();
        return out_c;
    }

    if (kind == kPrimLayerQuad) {
        float2 t = (in.local_pos - inst.geom.xy) / max(inst.geom.zw, float2(1e-5f));
        float2 uv = mix(inst.grad.xy, inst.grad.zw, t);
        float4 texel = layer_tex.sample(lin_sampler, uv); // premultiplied RGBA
        float mult = clip_cov * inst.opacity;
        float4 out_c = texel * mult;
        if (out_c.a <= 0.0005f) discard_fragment();
        return out_c;
    }

    // Registered bitmap image (BLOOD_DRAW_IMAGE): premultiplied RGBA texel x multiply tint,
    // with a 1 px analytical edge so rotated sprites do not alias along the quad border.
    if (kind == kPrimImageQuad) {
        float2 rel = in.local_pos - inst.geom.xy;
        float2 t = rel / max(inst.geom.zw, float2(1e-5f));
        float2 uv = mix(inst.grad.xy, inst.grad.zw, saturate(t));
        float4 texel = ((inst.flags & kBloodImageNearest) != 0u)
            ? image_tex.sample(near_sampler, uv)
            : image_tex.sample(mip_sampler, uv);
        float2 edge_d = min(rel, inst.geom.zw - rel);
        float edge_cov = saturate(min(edge_d.x, edge_d.y) * px_scale + 0.5f);
        float4 tint = unpack_rgba8(inst.color0);
        float4 out_c = texel * float4(tint.rgb * tint.a, tint.a) * (clip_cov * inst.opacity * edge_cov);
        if (out_c.a <= 0.0005f) discard_fragment();
        return out_c;
    }

    // 3. Procedural tiled pattern fill (SCANLINES, DIAGONAL, DOTS, CROSSHATCH)
    if (kind == kPrimFillPattern) {
        float2 b = inst.geom.zw * 0.5f;
        float2 c = inst.geom.xy + b;
        float sd = sd_rrect(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u);
        float shape_cov = saturate(0.5f - sd * px_scale);
        if (shape_cov <= 0.0005f) discard_fragment();

        float4 bg = unpack_rgba8(inst.color1);
        float4 fg = unpack_rgba8(inst.color0);

        float2 lp = in.local_pos - inst.geom.xy;
        float sp = max(inst.grad.x, 2.0f);
        float lw = max(inst.style.y, 0.25f);
        float pat_d = 1e6f;

        if (inst.paint_kind == kBloodPatternScanlines) {
            float ry = fmod_pos(lp.y, sp);
            pat_d = abs(ry - 0.5f * sp) - 0.5f * lw;
        } else if (inst.paint_kind == kBloodPatternDiagonal) {
            pat_d = abs(fmod_centered(lp.x + lp.y, sp)) * kInvSq2 - 0.5f * lw;
        } else if (inst.paint_kind == kBloodPatternDots) {
            float dr = clamp(sp * 0.16f, 0.75f, 2.0f);
            float2 cell = float2(fmod_pos(lp.x, sp), fmod_pos(lp.y, sp)) - float2(0.5f * sp);
            pat_d = length(cell) - dr;
        } else if (inst.paint_kind == kBloodPatternCrosshatch) {
            float d1 = abs(fmod_centered(lp.x + lp.y, sp)) * kInvSq2 - 0.5f * lw;
            float d2 = abs(fmod_centered(lp.x - lp.y, sp)) * kInvSq2 - 0.5f * lw;
            pat_d = min(d1, d2);
        }

        float pat_cov = saturate(0.5f - pat_d * px_scale);
        float4 bg_pm = float4(bg.rgb * bg.a, bg.a);
        float fg_a = fg.a * pat_cov;
        float4 fg_pm = float4(fg.rgb * fg_a, fg_a);
        float4 comp = fg_pm + bg_pm * (1.0f - fg_pm.a);
        float4 out_c = comp * (shape_cov * clip_cov * inst.opacity);
        if (out_c.a <= 0.0005f) discard_fragment();
        return out_c;
    }

    // 4. Analytical Shadows
    if (kind == kPrimShadowRRect) {
        float2 b = inst.geom.zw * 0.5f;
        float2 c = inst.geom.xy + b;
        float cov = shadow_rrect_gauss(
            in.local_pos - c, b, inst.style.x,
            (inst.flags & kBloodRRectBottomOnly) != 0u,
            inst.style.y, px_scale
        );
        float4 col = unpack_rgba8(inst.color0);
        float a = col.a * cov * clip_cov * inst.opacity;
        if (a <= 0.0005f) discard_fragment();
        return float4(col.rgb * a, a);
    }

    if (kind == kPrimShadowCircle) {
        float cov = shadow_circle_gauss(in.local_pos - inst.geom.xy, inst.geom.z, inst.style.y, px_scale);
        float4 col = unpack_rgba8(inst.color0);
        float a = col.a * cov * clip_cov * inst.opacity;
        if (a <= 0.0005f) discard_fragment();
        return float4(col.rgb * a, a);
    }

    if (kind >= kPrimShadowStrokeRRect && kind <= kPrimShadowArc) {
        float sd = 1e6f;
        float half_w = 0.5f * max(inst.style.z, 0.25f);
        if (kind == kPrimShadowStrokeRRect) {
            float2 b = inst.geom.zw * 0.5f;
            float2 c = inst.geom.xy + b;
            sd = sd_rrect_stroke(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u, half_w);
        } else if (kind == kPrimShadowStrokeCircle) {
            sd = abs(length(in.local_pos - inst.geom.xy) - inst.geom.z) - half_w;
        } else if (kind == kPrimShadowLine) {
            sd = sd_line_full(in.local_pos, inst.geom.xy, inst.geom.zw, half_w, inst.flags, inst.grad);
        } else {
            sd = sd_arc_full(in.local_pos - inst.geom.xy, inst.geom.z, inst.geom.w, inst.style.x, half_w, inst.flags, inst.grad);
        }
        float blur = inst.style.y;
        float cov = (blur <= 0.25f)
            ? saturate(0.5f - sd * px_scale)
            : saturate(0.5f * (1.0f - erf_approx(sd / (max(blur * 0.5f, 0.5f) * kSqrt2))));
        float4 col = unpack_rgba8(inst.color0);
        float a = col.a * cov * clip_cov * inst.opacity;
        if (a <= 0.0005f) discard_fragment();
        return float4(col.rgb * a, a);
    }

    // 5. Core Analytical Vector Primitives
    float sd = 1e6f;
    if (kind == kPrimFillRRect) {
        float2 b = inst.geom.zw * 0.5f;
        float2 c = inst.geom.xy + b;
        sd = sd_rrect(in.local_pos - c, b, inst.style.x, (inst.flags & kBloodRRectBottomOnly) != 0u);
    } else if (kind == kPrimStrokeRRect) {
        float2 b = inst.geom.zw * 0.5f;
        float2 c = inst.geom.xy + b;
        float2 p = in.local_pos - c;
        bool bottom_only = (inst.flags & kBloodRRectBottomOnly) != 0u;
        sd = sd_rrect_stroke(p, b, inst.style.x, bottom_only, 0.5f * inst.style.y);
        if (((inst.flags & kBloodStrokeDashed) != 0u) && inst.grad.x > 0.0f) {
            float s = rrect_perimeter_pos(p, b, inst.style.x, bottom_only);
            float dash = inst.grad.x;
            float gap = (inst.grad.y > 0.0f) ? inst.grad.y : dash;
            float period = dash + gap;
            float u_pos = fmod_pos(s + inst.grad.z, period);
            float d_dash = (u_pos <= dash) ? -min(u_pos, dash - u_pos) : min(u_pos - dash, period - u_pos);
            sd = max(sd, d_dash);
        }
    } else if (kind == kPrimFillCircle) {
        sd = length(in.local_pos - inst.geom.xy) - inst.geom.z;
    } else if (kind == kPrimStrokeCircle) {
        float2 p = in.local_pos - inst.geom.xy;
        float r = inst.geom.z;
        float half_w = 0.5f * inst.style.y;
        if (((inst.flags & kBloodStrokeDashed) != 0u) && inst.grad.x > 0.0f) {
            sd = sd_arc_full(p, r, 0.0f, kTwoPi, half_w, inst.flags, inst.grad);
        } else {
            sd = abs(length(p) - r) - half_w;
        }
    } else if (kind == kPrimLine) {
        sd = sd_line_full(in.local_pos, inst.geom.xy, inst.geom.zw, 0.5f * inst.style.y, inst.flags, inst.grad);
    } else if (kind == kPrimArc) {
        sd = sd_arc_full(
            in.local_pos - inst.geom.xy,
            inst.geom.z,
            inst.geom.w,
            inst.style.x,
            0.5f * inst.style.y,
            inst.flags,
            inst.grad
        );
    }

    float shape_cov = saturate(0.5f - sd * px_scale);
    if (shape_cov <= 0.0005f) {
        discard_fragment();
    }

    float4 col = eval_paint(inst.paint_kind, inst.color0, inst.color1, inst.grad, in.local_pos);
    float a = col.a * shape_cov * clip_cov * inst.opacity;
    if (a <= 0.0005f) {
        discard_fragment();
    }
    return float4(col.rgb * a, a);
}

// ============================================================================
// Zero-Copy Fullscreen Blit Pass (for live CAMetalLayer presentation)
// ============================================================================

struct BlitVertexOut {
    float4 position [[position]];
    float2 uv;
};

vertex BlitVertexOut blood_ui_blit_vs(uint vid [[vertex_id]]) {
    // Fullscreen triangle covering NDC [-1, 1] x [-1, 1]
    float2 pos = float2((vid == 1u) ? 3.0f : -1.0f, (vid == 2u) ? -3.0f : 1.0f);
    BlitVertexOut out;
    out.position = float4(pos, 0.0f, 1.0f);
    out.uv = float2((pos.x + 1.0f) * 0.5f, (1.0f - pos.y) * 0.5f);
    return out;
}

fragment float4 blood_ui_blit_fs(
    BlitVertexOut in [[stage_in]],
    texture2d<float, access::sample> src_tex [[texture(0)]],
    sampler lin_sampler [[sampler(0)]]
) {
    return src_tex.sample(lin_sampler, in.uv);
}

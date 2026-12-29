/*
 * Blood DSP — macOS Tier-2 Native Retina 2D Vector + CoreText Renderer
 *
 * High-performance CoreGraphics + CoreText backend executing Blood's plugin-agnostic
 * `BloodDrawCmdV1` + `BloodPathSegV1` vector command stream at native 2x Retina:
 *   - Embedded SIL OFL 1.1 TrueType fonts (Inter, Audiowide, Chakra Petch, JetBrains Mono, VT323)
 *   - Shadows/glows (`SET_SHADOW`/`CLEAR_SHADOW`), dashed strokes (`BLOOD_STROKE_DASHED`),
 *     and bottom-only rounded rects (`BLOOD_RRECT_BOTTOM_ONLY`)
 *   - Cached `CTFontRef`, `CTLineRef` (1024-slot hash cache), and `CGGradientRef` (64-slot cache)
 *   - Persistent 2x Retina backing surface with shadow-aware prefix/suffix command-list diffing
 *     so knob drags, hover highlights, key presses, and meter ticks only re-rasterize
 *     the tiny changed bounding rectangle (< 1 ms at full Retina!).
 */

#import "blood_ui_macos.h"
#import <CoreText/CoreText.h>
#include "blood_default_fonts.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_FONT_SLOTS       11
#define BLOOD_CTFONT_CACHE_CAP 256
#define BLOOD_GRAD_CACHE_CAP   64
#define BLOOD_LINE_CACHE_SIZE  1024 /* power of 2 */
#define BLOOD_LINE_CACHE_MASK  (BLOOD_LINE_CACHE_SIZE - 1u)
#define BLOOD_GSTATE_STACK_MAX 32

typedef struct CtFontCacheEntry {
    uint32_t  slot;
    uint32_t  size_q;
    CTFontRef font;
} CtFontCacheEntry;

typedef struct GradCacheEntry {
    uint32_t      c0;
    uint32_t      c1;
    CGGradientRef grad;
} GradCacheEntry;

typedef struct CtLineCacheEntry {
    uint64_t  key_hash;
    uint32_t  slot;
    uint32_t  size_q;
    int32_t   track_q;
    uint32_t  color0;
    uint32_t  str_len;
    char      str_copy[64];
    CTLineRef line;
    double    width;
    CGFloat   ascent;
    CGFloat   descent;
    CGFloat   cap_h;
} CtLineCacheEntry;

struct BloodMacCanvasCtx {
    CGColorSpaceRef  cs;
    CGFontRef        cg_fonts[BLOOD_FONT_SLOTS];
    CtFontCacheEntry font_cache[BLOOD_CTFONT_CACHE_CAP];
    uint32_t         font_cache_count;
    GradCacheEntry   grad_cache[BLOOD_GRAD_CACHE_CAP];
    uint32_t         grad_cache_count;
    CtLineCacheEntry line_cache[BLOOD_LINE_CACHE_SIZE];
};

static uint64_t fnv1a_bytes(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint64_t)b[i];
        h *= 0x100000001B3ull;
    }
    return h ? h : 1ull;
}

static CGFontRef load_cgfont_from_bytes(const uint8_t *bytes, uint32_t len) {
    CGDataProviderRef dp = CGDataProviderCreateWithData(NULL, bytes, (size_t)len, NULL);
    if (!dp) return NULL;
    CGFontRef font = CGFontCreateWithDataProvider(dp);
    CGDataProviderRelease(dp);
    return font;
}

BloodMacCanvasCtx *blood_mac_canvas_create(void) {
    BloodMacCanvasCtx *r = (BloodMacCanvasCtx *)calloc(1, sizeof(BloodMacCanvasCtx));
    if (!r) return NULL;
    r->cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!r->cs) r->cs = CGColorSpaceCreateDeviceRGB();
    r->cg_fonts[BLOOD_FONT_REGULAR]         = load_cgfont_from_bytes(kBloodFontRegular,          kBloodFontRegular_len);
    r->cg_fonts[BLOOD_FONT_BOLD]            = load_cgfont_from_bytes(kBloodFontBold,             kBloodFontBold_len);
    r->cg_fonts[BLOOD_FONT_WORDMARK]        = load_cgfont_from_bytes(kBloodFontWordmark,         kBloodFontWordmark_len);
    r->cg_fonts[BLOOD_FONT_MONO]            = NULL;
    r->cg_fonts[BLOOD_FONT_CHAKRA_MEDIUM]   = load_cgfont_from_bytes(kBloodFontChakraMedium,     kBloodFontChakraMedium_len);
    r->cg_fonts[BLOOD_FONT_CHAKRA_SEMIBOLD] = load_cgfont_from_bytes(kBloodFontChakraSemiBold,   kBloodFontChakraSemiBold_len);
    r->cg_fonts[BLOOD_FONT_CHAKRA_BOLD]     = load_cgfont_from_bytes(kBloodFontChakraBold,       kBloodFontChakraBold_len);
    r->cg_fonts[BLOOD_FONT_CHAKRA_ITALIC]   = load_cgfont_from_bytes(kBloodFontChakraBoldItalic, kBloodFontChakraBoldItalic_len);
    r->cg_fonts[BLOOD_FONT_JBMONO_MEDIUM]   = load_cgfont_from_bytes(kBloodFontJBMonoMedium,     kBloodFontJBMonoMedium_len);
    r->cg_fonts[BLOOD_FONT_JBMONO_BOLD]     = load_cgfont_from_bytes(kBloodFontJBMonoBold,       kBloodFontJBMonoBold_len);
    r->cg_fonts[BLOOD_FONT_VT323]           = load_cgfont_from_bytes(kBloodFontVT323,            kBloodFontVT323_len);
    return r;
}

void blood_mac_canvas_destroy(BloodMacCanvasCtx *r) {
    if (!r) return;
    for (uint32_t i = 0; i < BLOOD_LINE_CACHE_SIZE; ++i) {
        if (r->line_cache[i].line) CFRelease(r->line_cache[i].line);
    }
    for (uint32_t i = 0; i < r->grad_cache_count; ++i) {
        if (r->grad_cache[i].grad) CGGradientRelease(r->grad_cache[i].grad);
    }
    for (uint32_t i = 0; i < r->font_cache_count; ++i) {
        if (r->font_cache[i].font) CFRelease(r->font_cache[i].font);
    }
    for (int i = 0; i < BLOOD_FONT_SLOTS; ++i) {
        if (r->cg_fonts[i]) CGFontRelease(r->cg_fonts[i]);
    }
    if (r->cs) CGColorSpaceRelease(r->cs);
    free(r);
}

static inline void unpack_rgba(uint32_t packed, CGFloat out[4]) {
    out[0] = (CGFloat)(packed & 0xFFu) / 255.0;
    out[1] = (CGFloat)((packed >> 8u) & 0xFFu) / 255.0;
    out[2] = (CGFloat)((packed >> 16u) & 0xFFu) / 255.0;
    out[3] = (CGFloat)((packed >> 24u) & 0xFFu) / 255.0;
}

static CTFontRef get_cached_ctfont(BloodMacCanvasCtx *r, uint32_t slot, float size) {
    if (slot >= BLOOD_FONT_SLOTS) slot = BLOOD_FONT_REGULAR;
    if (size < 4.0f) size = 4.0f;
    if (size > 160.0f) size = 160.0f;
    uint32_t sq = (uint32_t)(size * 4.0f + 0.5f);
    for (uint32_t i = 0; i < r->font_cache_count; ++i) {
        if (r->font_cache[i].slot == slot && r->font_cache[i].size_q == sq) {
            return r->font_cache[i].font;
        }
    }
    float pt = (float)sq * 0.25f;
    CTFontRef f = NULL;
    if (r->cg_fonts[slot]) {
        f = CTFontCreateWithGraphicsFont(r->cg_fonts[slot], (CGFloat)pt, NULL, NULL);
    } else if (slot == BLOOD_FONT_MONO) {
        f = CTFontCreateWithName(CFSTR("Menlo-Bold"), (CGFloat)pt, NULL);
    } else {
        f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, (CGFloat)pt, NULL);
    }
    if (f && r->font_cache_count < BLOOD_CTFONT_CACHE_CAP) {
        r->font_cache[r->font_cache_count].slot   = slot;
        r->font_cache[r->font_cache_count].size_q = sq;
        r->font_cache[r->font_cache_count].font   = f;
        r->font_cache_count++;
    }
    return f;
}

static CGGradientRef get_cached_gradient(BloodMacCanvasCtx *r, uint32_t c0, uint32_t c1) {
    for (uint32_t i = 0; i < r->grad_cache_count; ++i) {
        if (r->grad_cache[i].c0 == c0 && r->grad_cache[i].c1 == c1) {
            return r->grad_cache[i].grad;
        }
    }
    CGFloat a[4], b[4];
    unpack_rgba(c0, a);
    unpack_rgba(c1, b);
    CGFloat comps[8] = { a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3] };
    CGFloat locs[2]  = { 0.0, 1.0 };
    CGGradientRef g = CGGradientCreateWithColorComponents(r->cs, comps, locs, 2);
    if (g && r->grad_cache_count < BLOOD_GRAD_CACHE_CAP) {
        r->grad_cache[r->grad_cache_count].c0   = c0;
        r->grad_cache[r->grad_cache_count].c1   = c1;
        r->grad_cache[r->grad_cache_count].grad = g;
        r->grad_cache_count++;
    }
    return g;
}

static void add_rrect_path(CGContextRef ctx, float x, float y, float w, float h, float rad, bool bottom_only) {
    if (w <= 0.0f || h <= 0.0f) return;
    if (rad <= 0.15f) {
        CGContextAddRect(ctx, CGRectMake(x, y, w, h));
        return;
    }
    if (bottom_only) {
        float max_r = (w * 0.5f < h) ? (w * 0.5f) : h;
        if (rad > max_r) rad = max_r;
        CGContextMoveToPoint(ctx, x, y);
        CGContextAddLineToPoint(ctx, x + w, y);
        CGContextAddArcToPoint(ctx, x + w, y + h, x, y + h, rad);
        CGContextAddArcToPoint(ctx, x, y + h, x, y, rad);
        CGContextClosePath(ctx);
        return;
    }
    float max_r = (w < h ? w : h) * 0.5f;
    if (rad > max_r) rad = max_r;
    CGPathRef path = CGPathCreateWithRoundedRect(CGRectMake(x, y, w, h), rad, rad, NULL);
    CGContextAddPath(ctx, path);
    CGPathRelease(path);
}

static inline void apply_stroke_dash(CGContextRef ctx, const BloodDrawCmdV1 *c) {
    if ((c->flags & BLOOD_STROKE_DASHED) && c->gx0 > 0.0f) {
        CGFloat dash = (CGFloat)c->gx0;
        CGFloat gap  = (CGFloat)(c->gy0 > 0.0f ? c->gy0 : c->gx0);
        CGFloat lengths[2] = { dash, gap };
        CGContextSetLineDash(ctx, (CGFloat)c->gx1, lengths, 2);
    }
}

static inline void reset_stroke_dash(CGContextRef ctx, const BloodDrawCmdV1 *c) {
    if (c->flags & BLOOD_STROKE_DASHED) {
        CGContextSetLineDash(ctx, 0.0, NULL, 0);
    }
}

static void add_segments_path(
    CGContextRef ctx,
    const BloodPathSegV1 *segs,
    uint32_t segs_len,
    uint32_t start,
    uint32_t count
) {
    if (start >= segs_len) return;
    uint32_t end = start + count;
    if (end > segs_len) end = segs_len;
    CGContextBeginPath(ctx);
    for (uint32_t i = start; i < end; ++i) {
        const BloodPathSegV1 *s = &segs[i];
        switch (s->verb) {
            case BLOOD_PATH_MOVE:  CGContextMoveToPoint(ctx, s->x0, s->y0); break;
            case BLOOD_PATH_LINE:  CGContextAddLineToPoint(ctx, s->x0, s->y0); break;
            case BLOOD_PATH_CUBIC: CGContextAddCurveToPoint(ctx, s->x0, s->y0, s->x1, s->y1, s->x2, s->y2); break;
            case BLOOD_PATH_CLOSE: CGContextClosePath(ctx); break;
            default: break;
        }
    }
}

static void fill_current_path_with_paint(
    BloodMacCanvasCtx *r,
    CGContextRef ctx,
    const BloodDrawCmdV1 *cmd
) {
    if (cmd->paint_kind == BLOOD_PAINT_SOLID) {
        CGFloat c[4];
        unpack_rgba(cmd->color0, c);
        CGContextSetRGBFillColor(ctx, c[0], c[1], c[2], c[3]);
        CGContextFillPath(ctx);
        return;
    }
    CGGradientRef grad = get_cached_gradient(r, cmd->color0, cmd->color1);
    if (!grad) return;

    CGContextSaveGState(ctx);
    CGContextClip(ctx);
    if (cmd->paint_kind == BLOOD_PAINT_LINEAR) {
        CGContextDrawLinearGradient(
            ctx, grad,
            CGPointMake(cmd->gx0, cmd->gy0),
            CGPointMake(cmd->gx1, cmd->gy1),
            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation
        );
    } else if (cmd->paint_kind == BLOOD_PAINT_RADIAL) {
        CGPoint center = CGPointMake(cmd->gx0, cmd->gy0);
        CGContextDrawRadialGradient(
            ctx, grad,
            center, (CGFloat)(cmd->gx1 > 0.0f ? cmd->gx1 : 0.0f),
            center, (CGFloat)(cmd->gy1 > 0.0f ? cmd->gy1 : 0.0f),
            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation
        );
    }
    CGContextRestoreGState(ctx);
}

static void draw_text_cmd(
    BloodMacCanvasCtx *r,
    CGContextRef ctx,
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
    uint32_t size_q  = (uint32_t)(cmd->w * 4.0f + 0.5f);
    int32_t  track_q = (int32_t)(cmd->h * 100.0f + (cmd->h >= 0.0f ? 0.5f : -0.5f));

    CTLineRef line = NULL;
    double width = 0.0;
    CGFloat ascent = 0.0, descent = 0.0, cap_h = 0.0;
    bool owned_temp = false;

    if (len < 64u) {
        uint64_t kh = fnv1a_bytes(text + cmd->u0, len);
        kh ^= ((uint64_t)slot << 56) ^ ((uint64_t)size_q << 40) ^ ((uint64_t)cmd->color0 << 8) ^ (uint64_t)(uint32_t)track_q;
        uint32_t bucket = (uint32_t)(kh & BLOOD_LINE_CACHE_MASK);
        CtLineCacheEntry *e = &r->line_cache[bucket];
        if (e->line && e->key_hash == kh && e->slot == slot && e->size_q == size_q
            && e->track_q == track_q && e->color0 == cmd->color0 && e->str_len == len
            && memcmp(e->str_copy, text + cmd->u0, len) == 0) {
            line    = e->line;
            width   = e->width;
            ascent  = e->ascent;
            descent = e->descent;
            cap_h   = e->cap_h;
        } else {
            CTFontRef font = get_cached_ctfont(r, slot, cmd->w);
            if (!font) return;
            NSString *str = [[NSString alloc] initWithBytes:(text + cmd->u0)
                                                     length:(NSUInteger)len
                                                   encoding:NSUTF8StringEncoding];
            if (!str || str.length == 0) return;
            CGFloat rgba[4];
            unpack_rgba(cmd->color0, rgba);
            CGColorRef cgCol = CGColorCreate(r->cs, rgba);
            NSDictionary *attrs = @{
                (id)kCTFontAttributeName: (__bridge id)font,
                (id)kCTForegroundColorAttributeName: (__bridge id)cgCol,
                (id)kCTKernAttributeName: @(cmd->h),
            };
            NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:str attributes:attrs];
            line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
            if (cgCol) CGColorRelease(cgCol);
            if (!line) return;
            CGFloat leading = 0.0;
            width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
            cap_h = CTFontGetCapHeight(font);
            if (e->line) CFRelease(e->line);
            e->key_hash = kh;
            e->slot     = slot;
            e->size_q   = size_q;
            e->track_q  = track_q;
            e->color0   = cmd->color0;
            e->str_len  = len;
            memcpy(e->str_copy, text + cmd->u0, len);
            e->line     = line;
            e->width    = width;
            e->ascent   = ascent;
            e->descent  = descent;
            e->cap_h    = cap_h;
        }
    } else {
        CTFontRef font = get_cached_ctfont(r, slot, cmd->w);
        if (!font) return;
        NSString *str = [[NSString alloc] initWithBytes:(text + cmd->u0)
                                                 length:(NSUInteger)len
                                               encoding:NSUTF8StringEncoding];
        if (!str || str.length == 0) return;
        CGFloat rgba[4];
        unpack_rgba(cmd->color0, rgba);
        CGColorRef cgCol = CGColorCreate(r->cs, rgba);
        NSDictionary *attrs = @{
            (id)kCTFontAttributeName: (__bridge id)font,
            (id)kCTForegroundColorAttributeName: (__bridge id)cgCol,
            (id)kCTKernAttributeName: @(cmd->h),
        };
        NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:str attributes:attrs];
        line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
        if (cgCol) CGColorRelease(cgCol);
        if (!line) return;
        CGFloat leading = 0.0;
        width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
        cap_h = CTFontGetCapHeight(font);
        owned_temp = true;
    }

    CGFloat tx = (CGFloat)cmd->x;
    if (align_h == BLOOD_ALIGN_CENTER)     tx -= width * 0.5;
    else if (align_h == BLOOD_ALIGN_RIGHT) tx -= width;

    CGFloat ty = (CGFloat)cmd->y;
    if (align_v == BLOOD_VALIGN_MIDDLE)      ty += cap_h * 0.48;
    else if (align_v == BLOOD_VALIGN_TOP)    ty += ascent;
    else if (align_v == BLOOD_VALIGN_BOTTOM) ty -= descent;

    CGContextSetTextDrawingMode(ctx, kCGTextFill);
    CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1.0, -1.0));
    CGContextSetTextPosition(ctx, tx, ty);
    CTLineDraw(line, ctx);
    if (owned_temp) CFRelease(line);
}

/* Conservative logical bounding box of a single DrawCmd for fast clipped dirty-rect replay. */
static CGRect cmd_bounds(
    const BloodDrawCmdV1 *c,
    const BloodPathSegV1 *segs,
    uint32_t segs_len
) {
    switch (c->op) {
        case BLOOD_DRAW_FILL_RRECT:
            return CGRectMake(c->x - 1.0f, c->y - 1.0f, c->w + 2.0f, c->h + 2.0f);
        case BLOOD_DRAW_STROKE_RRECT: {
            float p = c->stroke_w + 2.0f;
            return CGRectMake(c->x - p, c->y - p, c->w + 2.0f * p, c->h + 2.0f * p);
        }
        case BLOOD_DRAW_FILL_CIRCLE: {
            float r = c->w + 1.5f;
            return CGRectMake(c->x - r, c->y - r, r * 2.0f, r * 2.0f);
        }
        case BLOOD_DRAW_STROKE_CIRCLE:
        case BLOOD_DRAW_ARC: {
            float r = c->w + c->stroke_w + 2.0f;
            return CGRectMake(c->x - r, c->y - r, r * 2.0f, r * 2.0f);
        }
        case BLOOD_DRAW_LINE: {
            float x0 = c->x < c->w ? c->x : c->w;
            float x1 = c->x > c->w ? c->x : c->w;
            float y0 = c->y < c->h ? c->y : c->h;
            float y1 = c->y > c->h ? c->y : c->h;
            float p  = c->stroke_w + 2.0f;
            return CGRectMake(x0 - p, y0 - p, (x1 - x0) + 2.0f * p, (y1 - y0) + 2.0f * p);
        }
        case BLOOD_DRAW_FILL_PATH:
        case BLOOD_DRAW_STROKE_PATH: {
            if (c->u0 >= segs_len || c->u1 == 0u) return CGRectZero;
            uint32_t end = c->u0 + c->u1;
            if (end > segs_len) end = segs_len;
            float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
            for (uint32_t i = c->u0; i < end; ++i) {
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
            if (maxx < minx) return CGRectZero;
            float p = c->stroke_w + 2.5f;
            return CGRectMake(minx - p, miny - p, (maxx - minx) + 2.0f * p, (maxy - miny) + 2.0f * p);
        }
        case BLOOD_DRAW_TEXT: {
            float est_w = (float)c->u1 * (c->w * 0.78f + (c->h > 0.0f ? c->h : 0.0f)) + c->w * 1.5f;
            float est_h = c->w * 2.2f;
            uint32_t align_h = (c->flags >> 4u) & 0x0Fu;
            float x0 = c->x;
            if (align_h == BLOOD_ALIGN_CENTER)     x0 -= est_w * 0.5f;
            else if (align_h == BLOOD_ALIGN_RIGHT) x0 -= est_w;
            return CGRectMake(x0 - 4.0f, c->y - est_h * 0.65f, est_w + 8.0f, est_h * 1.3f);
        }
        default:
            return CGRectMake(-1e6f, -1e6f, 2e6f, 2e6f);
    }
}

typedef struct ShadowState {
    bool     active;
    uint32_t color0;
    float    dx;
    float    dy;
    float    blur;
} ShadowState;

typedef struct ShadowStack {
    ShadowState items[BLOOD_GSTATE_STACK_MAX];
    int         depth;
} ShadowStack;

static inline void shadow_stack_init(ShadowStack *st) {
    memset(st, 0, sizeof(*st));
}

static inline ShadowState shadow_stack_top(const ShadowStack *st) {
    return st->items[st->depth];
}

static inline bool shadow_state_equal(ShadowState a, ShadowState b) {
    if (!a.active && !b.active) return true;
    return a.active == b.active && a.color0 == b.color0
        && a.dx == b.dx && a.dy == b.dy && a.blur == b.blur;
}

static inline void shadow_stack_step(ShadowStack *st, const BloodDrawCmdV1 *c) {
    switch (c->op) {
        case BLOOD_DRAW_SAVE:
            if (st->depth + 1 < BLOOD_GSTATE_STACK_MAX) {
                st->items[st->depth + 1] = st->items[st->depth];
                st->depth++;
            }
            break;
        case BLOOD_DRAW_RESTORE:
            if (st->depth > 0) {
                st->depth--;
            }
            break;
        case BLOOD_DRAW_SET_SHADOW:
            st->items[st->depth].active = ((c->color0 >> 24u) & 0xFFu) > 0u;
            st->items[st->depth].color0 = c->color0;
            st->items[st->depth].dx     = c->gx0;
            st->items[st->depth].dy     = c->gy0;
            st->items[st->depth].blur   = c->radius > 0.0f ? c->radius : 0.0f;
            break;
        case BLOOD_DRAW_CLEAR_SHADOW:
            st->items[st->depth].active = false;
            st->items[st->depth].color0 = 0u;
            st->items[st->depth].dx     = 0.0f;
            st->items[st->depth].dy     = 0.0f;
            st->items[st->depth].blur   = 0.0f;
            break;
        default:
            break;
    }
}

static inline bool is_draw_op(uint32_t op) {
    return op >= BLOOD_DRAW_FILL_RRECT && op <= BLOOD_DRAW_TEXT;
}

static inline CGRect expand_bounds_for_shadow(CGRect b, ShadowState sh) {
    if (!sh.active || CGRectIsNull(b) || CGRectIsEmpty(b)) return b;
    CGFloat pad = (CGFloat)(sh.blur * 1.6f + 4.0f);
    CGRect sb = CGRectOffset(b, (CGFloat)sh.dx, (CGFloat)sh.dy);
    sb = CGRectInset(sb, -pad, -pad);
    return CGRectUnion(b, sb);
}

void blood_mac_canvas_draw(
    BloodMacCanvasCtx    *r,
    CGContextRef          ctx,
    const CGRect         *clip_rect,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!r || !ctx || !cmds || cmds_len == 0u) return;

    CGContextSaveGState(ctx);
    CGContextSetAllowsAntialiasing(ctx, true);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetAllowsFontSmoothing(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, true);
    CGContextSetAllowsFontSubpixelPositioning(ctx, true);
    CGContextSetShouldSubpixelPositionFonts(ctx, true);

    ShadowStack sh_stack;
    shadow_stack_init(&sh_stack);

    for (uint32_t i = 0; i < cmds_len; ++i) {
        const BloodDrawCmdV1 *c = &cmds[i];
        if (clip_rect && is_draw_op(c->op)) {
            CGRect b = expand_bounds_for_shadow(cmd_bounds(c, segs, segs_len), shadow_stack_top(&sh_stack));
            if (!CGRectIntersectsRect(*clip_rect, b)) continue;
        }
        shadow_stack_step(&sh_stack, c);
        switch (c->op) {
            case BLOOD_DRAW_SAVE:
                CGContextSaveGState(ctx);
                break;
            case BLOOD_DRAW_RESTORE:
                CGContextRestoreGState(ctx);
                break;
            case BLOOD_DRAW_SET_SHADOW: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                if (rgba[3] <= 0.0) {
                    CGContextSetShadowWithColor(ctx, CGSizeZero, 0.0, NULL);
                } else {
                    CGAffineTransform ctm = CGContextGetCTM(ctx);
                    CGFloat sx = hypot(ctm.a, ctm.b);
                    CGFloat sy = hypot(ctm.c, ctm.d);
                    CGFloat sc = (sx + sy) * 0.5;
                    if (sc < 0.5) sc = 1.0;
                    CGSize off = CGSizeMake(
                        ctm.a * (CGFloat)c->gx0 + ctm.c * (CGFloat)c->gy0,
                        ctm.b * (CGFloat)c->gx0 + ctm.d * (CGFloat)c->gy0
                    );
                    CGFloat blur = (CGFloat)(c->radius > 0.0f ? c->radius : 0.0f) * sc;
                    CGColorRef scCol = CGColorCreate(r->cs, rgba);
                    if (scCol) {
                        CGContextSetShadowWithColor(ctx, off, blur, scCol);
                        CGColorRelease(scCol);
                    }
                }
                break;
            }
            case BLOOD_DRAW_CLEAR_SHADOW:
                CGContextSetShadowWithColor(ctx, CGSizeZero, 0.0, NULL);
                break;
            case BLOOD_DRAW_CLIP_RRECT:
                CGContextBeginPath(ctx);
                add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
                CGContextClip(ctx);
                break;
            case BLOOD_DRAW_FILL_RRECT:
                CGContextBeginPath(ctx);
                add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
                fill_current_path_with_paint(r, ctx, c);
                break;
            case BLOOD_DRAW_STROKE_RRECT: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                CGContextSetRGBStrokeColor(ctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextSetLineWidth(ctx, c->stroke_w);
                CGContextSetLineCap(ctx, kCGLineCapButt);
                CGContextSetLineJoin(ctx, kCGLineJoinMiter);
                apply_stroke_dash(ctx, c);
                CGContextBeginPath(ctx);
                add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
                CGContextStrokePath(ctx);
                reset_stroke_dash(ctx, c);
                break;
            }
            case BLOOD_DRAW_FILL_CIRCLE:
                CGContextBeginPath(ctx);
                CGContextAddEllipseInRect(ctx, CGRectMake(c->x - c->w, c->y - c->w, c->w * 2.0f, c->w * 2.0f));
                fill_current_path_with_paint(r, ctx, c);
                break;
            case BLOOD_DRAW_STROKE_CIRCLE: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                CGContextSetRGBStrokeColor(ctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextSetLineWidth(ctx, c->stroke_w);
                CGContextSetLineCap(ctx, (c->flags & BLOOD_STROKE_CAP_ROUND) ? kCGLineCapRound : kCGLineCapButt);
                apply_stroke_dash(ctx, c);
                CGContextBeginPath(ctx);
                CGContextAddEllipseInRect(ctx, CGRectMake(c->x - c->w, c->y - c->w, c->w * 2.0f, c->w * 2.0f));
                CGContextStrokePath(ctx);
                reset_stroke_dash(ctx, c);
                break;
            }
            case BLOOD_DRAW_LINE: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                CGContextSetRGBStrokeColor(ctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextSetLineWidth(ctx, c->stroke_w);
                CGContextSetLineCap(ctx, (c->flags & BLOOD_STROKE_CAP_ROUND) ? kCGLineCapRound : kCGLineCapButt);
                CGContextSetLineJoin(ctx, (c->flags & BLOOD_STROKE_JOIN_ROUND) ? kCGLineJoinRound : kCGLineJoinMiter);
                apply_stroke_dash(ctx, c);
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, c->x, c->y);
                CGContextAddLineToPoint(ctx, c->w, c->h);
                CGContextStrokePath(ctx);
                reset_stroke_dash(ctx, c);
                break;
            }
            case BLOOD_DRAW_ARC: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                CGContextSetRGBStrokeColor(ctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextSetLineWidth(ctx, c->stroke_w);
                CGContextSetLineCap(ctx, (c->flags & BLOOD_STROKE_CAP_ROUND) ? kCGLineCapRound : kCGLineCapButt);
                apply_stroke_dash(ctx, c);
                CGContextBeginPath(ctx);
                CGContextAddArc(ctx, c->x, c->y, c->w, c->h, c->radius, 0);
                CGContextStrokePath(ctx);
                reset_stroke_dash(ctx, c);
                break;
            }
            case BLOOD_DRAW_FILL_PATH:
                add_segments_path(ctx, segs, segs_len, c->u0, c->u1);
                fill_current_path_with_paint(r, ctx, c);
                break;
            case BLOOD_DRAW_STROKE_PATH: {
                CGFloat rgba[4];
                unpack_rgba(c->color0, rgba);
                CGContextSetRGBStrokeColor(ctx, rgba[0], rgba[1], rgba[2], rgba[3]);
                CGContextSetLineWidth(ctx, c->stroke_w);
                CGContextSetLineCap(ctx, (c->flags & BLOOD_STROKE_CAP_ROUND) ? kCGLineCapRound : kCGLineCapButt);
                CGContextSetLineJoin(ctx, (c->flags & BLOOD_STROKE_JOIN_ROUND) ? kCGLineJoinRound : kCGLineJoinMiter);
                apply_stroke_dash(ctx, c);
                add_segments_path(ctx, segs, segs_len, c->u0, c->u1);
                CGContextStrokePath(ctx);
                reset_stroke_dash(ctx, c);
                break;
            }
            case BLOOD_DRAW_TEXT:
                draw_text_cmd(r, ctx, c, text, text_len);
                break;
            default:
                break;
        }
    }
    CGContextRestoreGState(ctx);
}

/* ========================================================================= */
/* Persistent 2x Retina Backing Surface + Prefix/Suffix Command Diffing      */
/* ========================================================================= */

struct BloodMacRetinaSurface {
    uint32_t         logical_w;
    uint32_t         logical_h;
    uint32_t         phys_w;
    uint32_t         phys_h;
    float            scale;
    CGColorSpaceRef  cs;
    CGContextRef     ctx;
    void            *pixels;
    size_t           pixels_bytes;

    bool             has_prev;
    BloodDrawCmdV1  *prev_cmds;
    uint32_t         prev_cmds_len;
    uint32_t         prev_cmds_cap;
    BloodPathSegV1  *prev_segs;
    uint32_t         prev_segs_len;
    uint32_t         prev_segs_cap;
    uint8_t         *prev_text;
    uint32_t         prev_text_len;
    uint32_t         prev_text_cap;
};

static bool cmd_equal_deep(
    const BloodDrawCmdV1 *a, const BloodPathSegV1 *sa, uint32_t sal, const uint8_t *ta, uint32_t tal,
    const BloodDrawCmdV1 *b, const BloodPathSegV1 *sb, uint32_t sbl, const uint8_t *tb, uint32_t tbl
) {
    if (a->op != b->op || a->paint_kind != b->paint_kind || a->flags != b->flags
        || a->color0 != b->color0 || a->color1 != b->color1
        || a->u1 != b->u1
        || a->x != b->x || a->y != b->y || a->w != b->w || a->h != b->h
        || a->radius != b->radius || a->stroke_w != b->stroke_w
        || a->gx0 != b->gx0 || a->gy0 != b->gy0 || a->gx1 != b->gx1 || a->gy1 != b->gy1) {
        return false;
    }
    if (a->op == BLOOD_DRAW_TEXT) {
        if (a->u0 + a->u1 > tal || b->u0 + b->u1 > tbl) return false;
        return memcmp(ta + a->u0, tb + b->u0, a->u1) == 0;
    }
    if (a->op == BLOOD_DRAW_FILL_PATH || a->op == BLOOD_DRAW_STROKE_PATH) {
        if (a->u0 + a->u1 > sal || b->u0 + b->u1 > sbl) return false;
        return memcmp(sa + a->u0, sb + b->u0, (size_t)a->u1 * sizeof(BloodPathSegV1)) == 0;
    }
    return a->u0 == b->u0;
}

BloodMacRetinaSurface *blood_mac_surface_create(uint32_t logical_w, uint32_t logical_h, float scale) {
    if (scale < 1.0f) scale = 1.0f;
    BloodMacRetinaSurface *s = (BloodMacRetinaSurface *)calloc(1, sizeof(BloodMacRetinaSurface));
    if (!s) return NULL;
    s->logical_w = logical_w;
    s->logical_h = logical_h;
    s->scale     = scale;
    s->phys_w    = (uint32_t)((float)logical_w * scale + 0.5f);
    s->phys_h    = (uint32_t)((float)logical_h * scale + 0.5f);
    s->pixels_bytes = (size_t)s->phys_w * (size_t)s->phys_h * 4u;
    s->pixels    = calloc(1, s->pixels_bytes);
    s->cs        = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!s->cs) s->cs = CGColorSpaceCreateDeviceRGB();
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    s->ctx = CGBitmapContextCreate(s->pixels, s->phys_w, s->phys_h, 8, (size_t)s->phys_w * 4u, s->cs, bmi);
    if (!s->ctx) {
        blood_mac_surface_destroy(s);
        return NULL;
    }
    CGContextTranslateCTM(s->ctx, 0.0, (CGFloat)s->phys_h);
    CGContextScaleCTM(s->ctx, (CGFloat)scale, -(CGFloat)scale);
    return s;
}

void blood_mac_surface_destroy(BloodMacRetinaSurface *s) {
    if (!s) return;
    if (s->ctx) CGContextRelease(s->ctx);
    if (s->cs) CGColorSpaceRelease(s->cs);
    if (s->pixels) free(s->pixels);
    if (s->prev_cmds) free(s->prev_cmds);
    if (s->prev_segs) free(s->prev_segs);
    if (s->prev_text) free(s->prev_text);
    free(s);
}

static void save_prev_stream(
    BloodMacRetinaSurface *s,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
) {
    if (cmds_len > s->prev_cmds_cap) {
        s->prev_cmds = (BloodDrawCmdV1 *)realloc(s->prev_cmds, (size_t)cmds_len * sizeof(BloodDrawCmdV1));
        s->prev_cmds_cap = cmds_len;
    }
    if (segs_len > s->prev_segs_cap) {
        s->prev_segs = (BloodPathSegV1 *)realloc(s->prev_segs, (size_t)segs_len * sizeof(BloodPathSegV1));
        s->prev_segs_cap = segs_len;
    }
    if (text_len > s->prev_text_cap) {
        s->prev_text = (uint8_t *)realloc(s->prev_text, (size_t)text_len);
        s->prev_text_cap = text_len;
    }
    if (cmds_len) memcpy(s->prev_cmds, cmds, (size_t)cmds_len * sizeof(BloodDrawCmdV1));
    if (segs_len) memcpy(s->prev_segs, segs, (size_t)segs_len * sizeof(BloodPathSegV1));
    if (text_len) memcpy(s->prev_text, text, (size_t)text_len);
    s->prev_cmds_len = cmds_len;
    s->prev_segs_len = segs_len;
    s->prev_text_len = text_len;
    s->has_prev      = true;
}

float blood_mac_surface_update(
    BloodMacRetinaSurface *s,
    BloodMacCanvasCtx     *r,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
) {
    if (!s || !r || !s->ctx) return 0.0f;
    CGRect full = CGRectMake(0.0, 0.0, s->logical_w, s->logical_h);
    CGRect dirty = CGRectNull;

    if (!s->has_prev) {
        dirty = full;
    } else if (cmds_len == s->prev_cmds_len) {
        ShadowStack cur_sh, prev_sh;
        shadow_stack_init(&cur_sh);
        shadow_stack_init(&prev_sh);
        for (uint32_t i = 0; i < cmds_len; ++i) {
            shadow_stack_step(&cur_sh, &cmds[i]);
            shadow_stack_step(&prev_sh, &s->prev_cmds[i]);
            ShadowState sa = shadow_stack_top(&cur_sh);
            ShadowState sb = shadow_stack_top(&prev_sh);
            bool cmd_diff = !cmd_equal_deep(&cmds[i], segs, segs_len, text, text_len,
                                            &s->prev_cmds[i], s->prev_segs, s->prev_segs_len, s->prev_text, s->prev_text_len);
            bool sh_diff = !shadow_state_equal(sa, sb);
            if (cmd_diff || (sh_diff && (is_draw_op(cmds[i].op) || is_draw_op(s->prev_cmds[i].op)))) {
                if (is_draw_op(cmds[i].op)) {
                    CGRect ba = expand_bounds_for_shadow(cmd_bounds(&cmds[i], segs, segs_len), sa);
                    dirty = CGRectUnion(dirty, ba);
                } else if (cmds[i].op == BLOOD_DRAW_CLIP_RRECT || cmds[i].op == BLOOD_DRAW_SAVE || cmds[i].op == BLOOD_DRAW_RESTORE) {
                    dirty = full;
                    break;
                }
                if (is_draw_op(s->prev_cmds[i].op)) {
                    CGRect bb = expand_bounds_for_shadow(cmd_bounds(&s->prev_cmds[i], s->prev_segs, s->prev_segs_len), sb);
                    dirty = CGRectUnion(dirty, bb);
                } else if (s->prev_cmds[i].op == BLOOD_DRAW_CLIP_RRECT || s->prev_cmds[i].op == BLOOD_DRAW_SAVE || s->prev_cmds[i].op == BLOOD_DRAW_RESTORE) {
                    dirty = full;
                    break;
                }
            }
        }
    } else {
        /* Shadow-aware prefix + suffix diff so inserting/removing a hover outline or LED glow
         * only repaints that widget and its shadow halo! */
        uint32_t min_len = cmds_len < s->prev_cmds_len ? cmds_len : s->prev_cmds_len;
        uint32_t pref = 0u;
        while (pref < min_len && cmd_equal_deep(
            &cmds[pref], segs, segs_len, text, text_len,
            &s->prev_cmds[pref], s->prev_segs, s->prev_segs_len, s->prev_text, s->prev_text_len)) {
            pref++;
        }
        uint32_t suff = 0u;
        while (suff < (min_len - pref) && cmd_equal_deep(
            &cmds[cmds_len - 1u - suff], segs, segs_len, text, text_len,
            &s->prev_cmds[s->prev_cmds_len - 1u - suff], s->prev_segs, s->prev_segs_len, s->prev_text, s->prev_text_len)) {
            suff++;
        }
        ShadowStack cur_sh, prev_sh;
        shadow_stack_init(&cur_sh);
        shadow_stack_init(&prev_sh);
        for (uint32_t i = 0; i < pref; ++i) {
            shadow_stack_step(&cur_sh, &cmds[i]);
            shadow_stack_step(&prev_sh, &s->prev_cmds[i]);
        }
        for (uint32_t i = pref; i < cmds_len - suff; ++i) {
            shadow_stack_step(&cur_sh, &cmds[i]);
            if (is_draw_op(cmds[i].op)) {
                CGRect b = expand_bounds_for_shadow(cmd_bounds(&cmds[i], segs, segs_len), shadow_stack_top(&cur_sh));
                dirty = CGRectUnion(dirty, b);
            } else if (cmds[i].op == BLOOD_DRAW_CLIP_RRECT) {
                dirty = CGRectUnion(dirty, CGRectMake(cmds[i].x, cmds[i].y, cmds[i].w, cmds[i].h));
            }
        }
        for (uint32_t i = pref; i < s->prev_cmds_len - suff; ++i) {
            shadow_stack_step(&prev_sh, &s->prev_cmds[i]);
            if (is_draw_op(s->prev_cmds[i].op)) {
                CGRect b = expand_bounds_for_shadow(cmd_bounds(&s->prev_cmds[i], s->prev_segs, s->prev_segs_len), shadow_stack_top(&prev_sh));
                dirty = CGRectUnion(dirty, b);
            } else if (s->prev_cmds[i].op == BLOOD_DRAW_CLIP_RRECT) {
                dirty = CGRectUnion(dirty, CGRectMake(s->prev_cmds[i].x, s->prev_cmds[i].y, s->prev_cmds[i].w, s->prev_cmds[i].h));
            }
        }
        /* If an active shadow or gstate stack depth differs entering the shared suffix, repaint full. */
        if (cur_sh.depth != prev_sh.depth || !shadow_state_equal(shadow_stack_top(&cur_sh), shadow_stack_top(&prev_sh))) {
            dirty = full;
        }
    }

    if (CGRectIsNull(dirty) || CGRectIsEmpty(dirty)) {
        save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
        return 0.0f;
    }

    dirty = CGRectIntersection(CGRectIntegral(CGRectInset(dirty, -4.0, -4.0)), full);
    if (CGRectIsEmpty(dirty)) {
        save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
        return 0.0f;
    }

    CGContextSaveGState(s->ctx);
    CGContextClipToRect(s->ctx, dirty);
    blood_mac_canvas_draw(r, s->ctx, &dirty, cmds, cmds_len, segs, segs_len, text, text_len);
    CGContextRestoreGState(s->ctx);

    save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
    return (float)(dirty.size.width * dirty.size.height);
}

CGImageRef blood_mac_surface_create_image(BloodMacRetinaSurface *s) {
    if (!s || !s->pixels) return NULL;
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, s->pixels, s->pixels_bytes, NULL);
    if (!prov) return NULL;
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef img = CGImageCreate(
        s->phys_w, s->phys_h, 8, 32, (size_t)s->phys_w * 4u,
        s->cs, bmi, prov, NULL, false, kCGRenderingIntentDefault
    );
    CGDataProviderRelease(prov);
    return img;
}

int blood_mac_canvas_write_png(
    BloodMacCanvasCtx    *r,
    const char           *path,
    uint32_t              logical_w,
    uint32_t              logical_h,
    float                 scale,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!r || !path || logical_w == 0u || logical_h == 0u) return 1;
    if (scale < 1.0f) scale = 1.0f;
    uint32_t pw = (uint32_t)((float)logical_w * scale + 0.5f);
    uint32_t ph = (uint32_t)((float)logical_h * scale + 0.5f);

    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGContextRef ctx = CGBitmapContextCreate(NULL, pw, ph, 8, (size_t)pw * 4u, r->cs, bmi);
    if (!ctx) return 1;

    CGContextTranslateCTM(ctx, 0.0, (CGFloat)ph);
    CGContextScaleCTM(ctx, (CGFloat)scale, -(CGFloat)scale);

    blood_mac_canvas_draw(r, ctx, NULL, cmds, cmds_len, segs, segs_len, text, text_len);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (!img) return 1;

    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    BOOL ok = [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
    CGImageRelease(img);
    if (!ok) return 1;
    fprintf(stderr, "[OK] Wrote Retina Canvas2D PNG snapshot -> %s (%ux%u @ %.1fx)\n",
            path, pw, ph, scale);
    return 0;
}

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
#define BLOOD_PLUGIN_ASSETS_IMPLEMENTATION 1
#include "blood_ui_cg_image.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_FONT_SLOTS       BLOOD_FONT_MAX_SLOTS
#define BLOOD_CTFONT_CACHE_CAP 256
#define BLOOD_GRAD_CACHE_CAP   64
#define BLOOD_LINE_CACHE_SIZE  1024 /* power of 2 */
#define BLOOD_LINE_CACHE_MASK  (BLOOD_LINE_CACHE_SIZE - 1u)
#define BLOOD_GSTATE_STACK_MAX 32
#define BLOOD_DIFF_RESYNC_WIN  32u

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
    CGColorSpaceRef  pat_cs;
    CGFontRef        cg_fonts[BLOOD_FONT_SLOTS];
    uint64_t         user_font_hash[BLOOD_FONT_SLOTS];
    CtFontCacheEntry font_cache[BLOOD_CTFONT_CACHE_CAP];
    uint32_t         font_cache_count;
    GradCacheEntry   grad_cache[BLOOD_GRAD_CACHE_CAP];
    uint32_t         grad_cache_count;
    CtLineCacheEntry line_cache[BLOOD_LINE_CACHE_SIZE];
    BloodCgImageSet  images;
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
    r->pat_cs = CGColorSpaceCreatePattern(r->cs);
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
    for (uint32_t i = 0; i < BLOOD_FONT_SLOTS; ++i) {
        if (r->cg_fonts[i]) CGFontRelease(r->cg_fonts[i]);
    }
    blood_cg_image_set_release(&r->images);
    if (r->pat_cs) CGColorSpaceRelease(r->pat_cs);
    if (r->cs) CGColorSpaceRelease(r->cs);
    free(r);
}

static void register_user_font(
    BloodMacCanvasCtx *r,
    uint32_t slot,
    const uint8_t *bytes,
    uint32_t len
) {
    if (!r || !bytes || len == 0u) return;
    if (slot < BLOOD_FONT_USER_0 || slot >= BLOOD_FONT_SLOTS) return;

    uint64_t h = fnv1a_bytes(bytes, (size_t)len);
    if (r->user_font_hash[slot] == h) return;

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

    /* 1. Try loading from filesystem URL via CoreText font manager */
    if (!gf) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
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
    }

    /* 2. Fallback: raw font file data provider */
    if (!gf) {
        CGDataProviderRef dp = CGDataProviderCreateWithFilename(path_buf);
        if (dp) {
            gf = CGFontCreateWithDataProvider(dp);
            CGDataProviderRelease(dp);
        }
    }

    /* 3. Fallback: installed PostScript / family name via CoreText */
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

    if (r->cg_fonts[slot]) {
        CGFontRelease(r->cg_fonts[slot]);
        r->cg_fonts[slot] = NULL;
    }
    r->cg_fonts[slot] = gf;
    r->user_font_hash[slot] = h;

    /* Evict cached CTFont / CTLine entries for this slot */
    uint32_t out_fc = 0u;
    for (uint32_t i = 0u; i < r->font_cache_count; ++i) {
        if (r->font_cache[i].slot == slot) {
            if (r->font_cache[i].font) CFRelease(r->font_cache[i].font);
        } else {
            if (out_fc != i) r->font_cache[out_fc] = r->font_cache[i];
            out_fc++;
        }
    }
    r->font_cache_count = out_fc;

    for (uint32_t i = 0u; i < BLOOD_LINE_CACHE_SIZE; ++i) {
        if (r->line_cache[i].line && r->line_cache[i].slot == slot) {
            CFRelease(r->line_cache[i].line);
            memset(&r->line_cache[i], 0, sizeof(r->line_cache[i]));
        }
    }
}

/* Exported for the Metal backend, which uploads the decoded bitmap as a texture. */
CGImageRef blood_mac_decode_image_asset(const uint8_t *name, uint32_t name_len) {
    return blood_cg_decode_image_asset(name, name_len);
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

typedef struct BloodPatternTileInfo {
    uint32_t kind;
    CGFloat  spacing;
    CGFloat  line_w;
} BloodPatternTileInfo;

static void blood_pattern_draw_cb(void *info, CGContextRef ctx) {
    const BloodPatternTileInfo *p = (const BloodPatternTileInfo *)info;
    CGFloat sp = p->spacing;
    CGFloat lw = p->line_w;
    switch (p->kind) {
        case BLOOD_PATTERN_SCANLINES:
            CGContextFillRect(ctx, CGRectMake(0.0, sp * 0.5 - lw * 0.5, sp, lw));
            break;
        case BLOOD_PATTERN_DIAGONAL:
            CGContextSetLineWidth(ctx, lw);
            CGContextSetLineCap(ctx, kCGLineCapSquare);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, 0.0, sp);
            CGContextAddLineToPoint(ctx, sp, 0.0);
            CGContextMoveToPoint(ctx, -sp * 0.5, sp * 0.5);
            CGContextAddLineToPoint(ctx, sp * 0.5, -sp * 0.5);
            CGContextMoveToPoint(ctx, sp * 0.5, sp * 1.5);
            CGContextAddLineToPoint(ctx, sp * 1.5, sp * 0.5);
            CGContextStrokePath(ctx);
            break;
        case BLOOD_PATTERN_DOTS: {
            CGFloat dr = sp * 0.16;
            if (dr < 0.75) dr = 0.75;
            if (dr > 2.0)  dr = 2.0;
            CGContextFillEllipseInRect(ctx, CGRectMake(sp * 0.5 - dr, sp * 0.5 - dr, dr * 2.0, dr * 2.0));
            break;
        }
        case BLOOD_PATTERN_CROSSHATCH:
            CGContextSetLineWidth(ctx, lw);
            CGContextSetLineCap(ctx, kCGLineCapSquare);
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, 0.0, sp);
            CGContextAddLineToPoint(ctx, sp, 0.0);
            CGContextMoveToPoint(ctx, -sp * 0.5, sp * 0.5);
            CGContextAddLineToPoint(ctx, sp * 0.5, -sp * 0.5);
            CGContextMoveToPoint(ctx, sp * 0.5, sp * 1.5);
            CGContextAddLineToPoint(ctx, sp * 1.5, sp * 0.5);
            CGContextMoveToPoint(ctx, 0.0, 0.0);
            CGContextAddLineToPoint(ctx, sp, sp);
            CGContextMoveToPoint(ctx, -sp * 0.5, sp * 0.5);
            CGContextAddLineToPoint(ctx, sp * 0.5, sp * 1.5);
            CGContextMoveToPoint(ctx, sp * 0.5, -sp * 0.5);
            CGContextAddLineToPoint(ctx, sp * 1.5, sp * 0.5);
            CGContextStrokePath(ctx);
            break;
        default:
            break;
    }
}

static void blood_pattern_release_cb(void *info) {
    free(info);
}

static void draw_fill_pattern_cmd(
    BloodMacCanvasCtx *r,
    CGContextRef ctx,
    const BloodDrawCmdV1 *c
) {
    if (c->w <= 0.0f || c->h <= 0.0f) return;
    CGContextSaveGState(ctx);
    CGContextBeginPath(ctx);
    add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
    CGContextClip(ctx);

    CGRect bounds = CGRectMake(c->x, c->y, c->w, c->h);
    if (((c->color1 >> 24u) & 0xFFu) > 0u) {
        CGFloat bg[4];
        unpack_rgba(c->color1, bg);
        CGContextSetRGBFillColor(ctx, bg[0], bg[1], bg[2], bg[3]);
        CGContextFillRect(ctx, bounds);
    }

    if (((c->color0 >> 24u) & 0xFFu) > 0u && r->pat_cs) {
        CGFloat sp = (CGFloat)(c->gx0 >= 2.0f ? c->gx0 : 4.0f);
        CGFloat lw = (CGFloat)(c->stroke_w > 0.05f ? c->stroke_w : 1.0f);
        BloodPatternTileInfo *tile = (BloodPatternTileInfo *)malloc(sizeof(BloodPatternTileInfo));
        if (tile) {
            tile->kind    = c->u0;
            tile->spacing = sp;
            tile->line_w  = lw;
            CGPatternCallbacks cbs = { 0u, blood_pattern_draw_cb, blood_pattern_release_cb };
            CGAffineTransform mat = CGAffineTransformTranslate(CGContextGetCTM(ctx), (CGFloat)c->x, (CGFloat)c->y);
            CGPatternRef pat = CGPatternCreate(
                tile,
                CGRectMake(0.0, 0.0, sp, sp),
                mat,
                sp, sp,
                kCGPatternTilingConstantSpacingMinimalDistortion,
                false,
                &cbs
            );
            if (pat) {
                CGFloat fg[4];
                unpack_rgba(c->color0, fg);
                CGContextSetFillColorSpace(ctx, r->pat_cs);
                CGContextSetFillPattern(ctx, pat, fg);
                CGContextFillRect(ctx, bounds);
                CGPatternRelease(pat);
            } else {
                free(tile);
            }
        }
    }
    CGContextRestoreGState(ctx);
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
        case BLOOD_DRAW_FILL_PATTERN:
            return CGRectMake(c->x - 1.0f, c->y - 1.0f, c->w + 2.0f, c->h + 2.0f);
        case BLOOD_DRAW_IMAGE:
            return CGRectInset(CGRectStandardize(CGRectMake(c->x, c->y, c->w, c->h)), -1.0, -1.0);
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

typedef struct GStateEntry {
    ShadowState       shadow;
    CGAffineTransform ctm;
    bool              has_transform;
    bool              has_layer;
    float             opacity;
    uint64_t          clip_hash;
} GStateEntry;

typedef struct GStateStack {
    GStateEntry items[BLOOD_GSTATE_STACK_MAX];
    int         depth;
} GStateStack;

static inline void gstate_stack_init(GStateStack *st) {
    memset(st, 0, sizeof(*st));
    st->items[0].ctm = CGAffineTransformIdentity;
    st->items[0].opacity = 1.0f;
}

static inline const GStateEntry *gstate_stack_top(const GStateStack *st) {
    return &st->items[st->depth];
}

static inline bool shadow_state_equal(ShadowState a, ShadowState b) {
    if (!a.active && !b.active) return true;
    return a.active == b.active && a.color0 == b.color0
        && a.dx == b.dx && a.dy == b.dy && a.blur == b.blur;
}

static inline bool gstate_visual_equal(const GStateEntry *a, const GStateEntry *b) {
    if (!shadow_state_equal(a->shadow, b->shadow)) return false;
    if (a->opacity != b->opacity) return false;
    if (a->clip_hash != b->clip_hash) return false;
    if (!a->has_transform && !b->has_transform) return true;
    return CGAffineTransformEqualToTransform(a->ctm, b->ctm);
}

static inline uint64_t hash_clip_cmd(uint64_t prev, const BloodDrawCmdV1 *c) {
    uint32_t words[6];
    memcpy(&words[0], &c->x, sizeof(float));
    memcpy(&words[1], &c->y, sizeof(float));
    memcpy(&words[2], &c->w, sizeof(float));
    memcpy(&words[3], &c->h, sizeof(float));
    memcpy(&words[4], &c->radius, sizeof(float));
    words[5] = c->flags;
    uint64_t h = prev ? prev : 0xCBF29CE484222325ull;
    const uint8_t *b = (const uint8_t *)words;
    for (size_t i = 0; i < sizeof(words); ++i) {
        h ^= (uint64_t)b[i];
        h *= 0x100000001B3ull;
    }
    return h ? h : 1ull;
}

static inline void gstate_stack_step(GStateStack *st, const BloodDrawCmdV1 *c) {
    switch (c->op) {
        case BLOOD_DRAW_SAVE:
            if (st->depth + 1 < BLOOD_GSTATE_STACK_MAX) {
                st->items[st->depth + 1] = st->items[st->depth];
                st->items[st->depth + 1].has_layer = false;
                st->depth++;
            }
            break;
        case BLOOD_DRAW_RESTORE:
            if (st->depth > 0) {
                st->depth--;
            }
            break;
        case BLOOD_DRAW_SET_SHADOW:
            st->items[st->depth].shadow.active = ((c->color0 >> 24u) & 0xFFu) > 0u;
            st->items[st->depth].shadow.color0 = c->color0;
            st->items[st->depth].shadow.dx     = c->gx0;
            st->items[st->depth].shadow.dy     = c->gy0;
            st->items[st->depth].shadow.blur   = c->radius > 0.0f ? c->radius : 0.0f;
            break;
        case BLOOD_DRAW_CLEAR_SHADOW:
            st->items[st->depth].shadow.active = false;
            st->items[st->depth].shadow.color0 = 0u;
            st->items[st->depth].shadow.dx     = 0.0f;
            st->items[st->depth].shadow.dy     = 0.0f;
            st->items[st->depth].shadow.blur   = 0.0f;
            break;
        case BLOOD_DRAW_TRANSLATE:
            st->items[st->depth].ctm = CGAffineTransformTranslate(
                st->items[st->depth].ctm, (CGFloat)c->x, (CGFloat)c->y
            );
            st->items[st->depth].has_transform = true;
            break;
        case BLOOD_DRAW_ROTATE:
            st->items[st->depth].ctm = CGAffineTransformRotate(
                st->items[st->depth].ctm, (CGFloat)c->x
            );
            st->items[st->depth].has_transform = true;
            break;
        case BLOOD_DRAW_SCALE:
            st->items[st->depth].ctm = CGAffineTransformScale(
                st->items[st->depth].ctm, (CGFloat)c->x, (CGFloat)c->y
            );
            st->items[st->depth].has_transform = true;
            break;
        case BLOOD_DRAW_SET_OPACITY: {
            float a = c->x;
            if (a < 0.0f) a = 0.0f;
            if (a > 1.0f) a = 1.0f;
            st->items[st->depth].opacity = a;
            break;
        }
        case BLOOD_DRAW_CLIP_RRECT:
            st->items[st->depth].clip_hash = hash_clip_cmd(st->items[st->depth].clip_hash, c);
            break;
        default:
            break;
    }
}

static inline bool is_draw_op(uint32_t op) {
    return (op >= BLOOD_DRAW_FILL_RRECT && op <= BLOOD_DRAW_TEXT)
        || op == BLOOD_DRAW_FILL_PATTERN
        || op == BLOOD_DRAW_IMAGE;
}

static inline CGRect expand_bounds_for_shadow(CGRect b, ShadowState sh) {
    if (!sh.active || CGRectIsNull(b) || CGRectIsEmpty(b)) return b;
    CGFloat pad = (CGFloat)(sh.blur * 1.6f + 4.0f);
    CGRect sb = CGRectOffset(b, (CGFloat)sh.dx, (CGFloat)sh.dy);
    sb = CGRectInset(sb, -pad, -pad);
    return CGRectUnion(b, sb);
}

static inline CGRect cmd_bounds_in_state(
    const BloodDrawCmdV1 *c,
    const BloodPathSegV1 *segs,
    uint32_t segs_len,
    const GStateEntry *st
) {
    CGRect b = cmd_bounds(c, segs, segs_len);
    if (st->has_transform && !CGRectIsNull(b) && !CGRectIsEmpty(b)) {
        b = CGRectApplyAffineTransform(b, st->ctm);
    }
    return expand_bounds_for_shadow(b, st->shadow);
}

static inline bool rect_intersects_any(CGRect b, const CGRect *clips, uint32_t clip_count) {
    for (uint32_t i = 0u; i < clip_count; ++i) {
        if (CGRectIntersectsRect(clips[i], b)) return true;
    }
    return false;
}

static void blood_mac_canvas_draw_rects(
    BloodMacCanvasCtx    *r,
    CGContextRef          ctx,
    const CGRect         *clip_rects,
    uint32_t              clip_count,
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

    GStateStack gstack;
    gstate_stack_init(&gstack);

    for (uint32_t i = 0; i < cmds_len; ++i) {
        const BloodDrawCmdV1 *c = &cmds[i];
        if (clip_rects && clip_count > 0u && is_draw_op(c->op)) {
            CGRect b = cmd_bounds_in_state(c, segs, segs_len, gstate_stack_top(&gstack));
            if (!rect_intersects_any(b, clip_rects, clip_count)) continue;
        }

        switch (c->op) {
            case BLOOD_DRAW_SAVE:
                gstate_stack_step(&gstack, c);
                CGContextSaveGState(ctx);
                break;
            case BLOOD_DRAW_RESTORE:
                if (gstack.items[gstack.depth].has_layer) {
                    CGContextEndTransparencyLayer(ctx);
                    gstack.items[gstack.depth].has_layer = false;
                }
                if (gstack.depth > 0) {
                    gstate_stack_step(&gstack, c);
                    CGContextRestoreGState(ctx);
                }
                break;
            case BLOOD_DRAW_TRANSLATE:
                gstate_stack_step(&gstack, c);
                CGContextTranslateCTM(ctx, (CGFloat)c->x, (CGFloat)c->y);
                break;
            case BLOOD_DRAW_ROTATE:
                gstate_stack_step(&gstack, c);
                CGContextRotateCTM(ctx, (CGFloat)c->x);
                break;
            case BLOOD_DRAW_SCALE:
                gstate_stack_step(&gstack, c);
                CGContextScaleCTM(ctx, (CGFloat)c->x, (CGFloat)c->y);
                break;
            case BLOOD_DRAW_SET_OPACITY: {
                if (gstack.items[gstack.depth].has_layer) {
                    CGContextEndTransparencyLayer(ctx);
                    CGContextSetAlpha(ctx, 1.0);
                    gstack.items[gstack.depth].has_layer = false;
                }
                gstate_stack_step(&gstack, c);
                float alpha = gstack.items[gstack.depth].opacity;
                if (alpha < 0.999f) {
                    CGContextSetAlpha(ctx, (CGFloat)alpha);
                    CGContextBeginTransparencyLayer(ctx, NULL);
                    gstack.items[gstack.depth].has_layer = true;
                } else {
                    CGContextSetAlpha(ctx, 1.0);
                }
                break;
            }
            case BLOOD_DRAW_REGISTER_FONT:
                if (text && c->u1 > 0u && c->u0 < text_len) {
                    uint32_t len = c->u1;
                    if (c->u0 + len > text_len) len = text_len - c->u0;
                    register_user_font(r, c->flags & 0x0Fu, text + c->u0, len);
                }
                break;
            case BLOOD_DRAW_SET_SHADOW: {
                gstate_stack_step(&gstack, c);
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
                gstate_stack_step(&gstack, c);
                CGContextSetShadowWithColor(ctx, CGSizeZero, 0.0, NULL);
                break;
            case BLOOD_DRAW_CLIP_RRECT:
                gstate_stack_step(&gstack, c);
                CGContextBeginPath(ctx);
                add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
                CGContextClip(ctx);
                break;
            case BLOOD_DRAW_FILL_RRECT:
                CGContextBeginPath(ctx);
                add_rrect_path(ctx, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0u);
                fill_current_path_with_paint(r, ctx, c);
                break;
            case BLOOD_DRAW_FILL_PATTERN:
                draw_fill_pattern_cmd(r, ctx, c);
                break;
            case BLOOD_DRAW_REGISTER_IMAGE:
                if (text && c->u1 > 0u && c->u0 < text_len) {
                    uint32_t len = c->u1;
                    if (c->u0 + len > text_len) len = text_len - c->u0;
                    blood_cg_image_register(&r->images, c->flags & BLOOD_IMAGE_SLOT_MASK, text + c->u0, len);
                }
                break;
            case BLOOD_DRAW_IMAGE:
                blood_cg_image_draw(&r->images, ctx, c);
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

    /* Safely close any unbalanced opacity layers / save states */
    while (gstack.depth >= 0) {
        if (gstack.items[gstack.depth].has_layer) {
            CGContextEndTransparencyLayer(ctx);
            gstack.items[gstack.depth].has_layer = false;
        }
        if (gstack.depth > 0) {
            CGContextRestoreGState(ctx);
        }
        gstack.depth--;
    }
    CGContextRestoreGState(ctx);
}

void blood_mac_canvas_draw(
    BloodMacCanvasCtx    *r,
    CGContextRef          ctx,
    const CGRect         *clip_rect,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    blood_mac_canvas_draw_rects(
        r, ctx, clip_rect, clip_rect ? 1u : 0u,
        cmds, cmds_len, segs, segs_len, text, text_len
    );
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
    if (a->op == BLOOD_DRAW_TEXT || a->op == BLOOD_DRAW_REGISTER_FONT || a->op == BLOOD_DRAW_REGISTER_IMAGE) {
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

static inline void dirty_list_set_full(BloodDirtyRectList *list, CGRect full) {
    list->rects[0]     = full;
    list->count        = CGRectIsEmpty(full) ? 0u : 1u;
    list->full_repaint = true;
}

/* Inserts an already-padded rect, coalescing transitively with any overlapping/adjacent rect. */
static void dirty_list_merge_into(BloodDirtyRectList *list, CGRect r) {
    bool merged = true;
    while (merged) {
        merged = false;
        CGRect probe = CGRectInset(r, -4.0, -4.0);
        for (uint32_t i = 0u; i < list->count; ++i) {
            if (CGRectIntersectsRect(probe, list->rects[i])) {
                r = CGRectUnion(r, list->rects[i]);
                list->rects[i] = list->rects[list->count - 1u];
                list->count--;
                merged = true;
                break;
            }
        }
    }
    list->rects[list->count++] = r;
}

/* Inserts a dirty rect, padding by 4pt and coalescing overlapping/adjacent rects into a disjoint list.
 * Falls back to full bounds if > BLOOD_DIRTY_RECT_MAX (16) truly disjoint regions would be required. */
static void dirty_list_add(BloodDirtyRectList *list, CGRect raw, CGRect full) {
    if (list->full_repaint || CGRectIsNull(raw) || CGRectIsEmpty(raw)) return;
    CGRect r = CGRectIntersection(CGRectIntegral(CGRectInset(raw, -4.0, -4.0)), full);
    if (CGRectIsEmpty(r)) return;

    /* Coalesce transitively with any overlapping or adjacent (<= 4pt) existing rect. */
    bool merged = true;
    while (merged) {
        merged = false;
        CGRect probe = CGRectInset(r, -4.0, -4.0);
        for (uint32_t i = 0u; i < list->count; ++i) {
            if (CGRectIntersectsRect(probe, list->rects[i])) {
                r = CGRectUnion(r, list->rects[i]);
                list->rects[i] = list->rects[list->count - 1u];
                list->count--;
                merged = true;
                break;
            }
        }
    }

    if (list->count >= BLOOD_DIRTY_RECT_MAX) {
        /* Before giving up to a full-canvas repaint, try coalescing the tightest nearby pair
         * (e.g. small animated particles along a thin meter/tube band) if doing so wastes <= 2048 px^2. */
        double best_waste = 1e18;
        int best_i = -1;
        int best_j = -1; /* -1 means merge `r` with `list->rects[best_i]` */
        for (uint32_t i = 0u; i < list->count; ++i) {
            CGRect ri = list->rects[i];
            double ai = (double)ri.size.width * (double)ri.size.height;
            double ar = (double)r.size.width * (double)r.size.height;
            CGRect ur = CGRectUnion(ri, r);
            double wr = (double)ur.size.width * (double)ur.size.height - ai - ar;
            if (wr < best_waste) {
                best_waste = wr;
                best_i = (int)i;
                best_j = -1;
            }
            for (uint32_t j = i + 1u; j < list->count; ++j) {
                CGRect rj = list->rects[j];
                double aj = (double)rj.size.width * (double)rj.size.height;
                CGRect uij = CGRectUnion(ri, rj);
                double wij = (double)uij.size.width * (double)uij.size.height - ai - aj;
                if (wij < best_waste) {
                    best_waste = wij;
                    best_i = (int)i;
                    best_j = (int)j;
                }
            }
        }
        if (best_i >= 0 && best_waste <= 2048.0) {
            if (best_j < 0) {
                CGRect merged_ir = CGRectUnion(list->rects[best_i], r);
                list->rects[best_i] = list->rects[list->count - 1u];
                list->count--;
                dirty_list_merge_into(list, merged_ir);
                return;
            } else {
                CGRect merged_ij = CGRectUnion(list->rects[best_i], list->rects[best_j]);
                /* Remove higher index first so indices stay valid */
                list->rects[best_j] = list->rects[list->count - 1u];
                list->count--;
                list->rects[best_i] = list->rects[list->count - 1u];
                list->count--;
                dirty_list_merge_into(list, merged_ij);
                dirty_list_merge_into(list, r);
                return;
            }
        }
        dirty_list_set_full(list, full);
        return;
    }
    list->rects[list->count++] = r;
}

static void dirty_list_add_cmd(
    BloodDirtyRectList   *list,
    const BloodDrawCmdV1 *c,
    const BloodPathSegV1 *segs,
    uint32_t              segs_len,
    const GStateEntry    *st,
    CGRect                full
) {
    if (list->full_repaint) return;
    if (is_draw_op(c->op)) {
        dirty_list_add(list, cmd_bounds_in_state(c, segs, segs_len, st), full);
    } else if (c->op == BLOOD_DRAW_CLIP_RRECT) {
        CGRect cr = CGRectMake(c->x, c->y, c->w, c->h);
        if (st->has_transform) cr = CGRectApplyAffineTransform(cr, st->ctm);
        dirty_list_add(list, cr, full);
    } else if (c->op == BLOOD_DRAW_REGISTER_FONT || c->op == BLOOD_DRAW_REGISTER_IMAGE) {
        dirty_list_set_full(list, full);
    }
}

static void dirty_list_finalize(BloodDirtyRectList *list, CGRect full) {
    if (list->full_repaint || list->count == 0u) return;
    double full_area = (double)full.size.width * (double)full.size.height;
    if (full_area <= 0.0) return;
    double dirty_area = 0.0;
    for (uint32_t i = 0u; i < list->count; ++i) {
        dirty_area += (double)list->rects[i].size.width * (double)list->rects[i].size.height;
    }
    if (dirty_area > full_area * 0.55) {
        dirty_list_set_full(list, full);
    }
}

void blood_mac_compute_dirty_rects(
    const BloodDrawCmdV1 *prev_cmds, uint32_t prev_cmds_len,
    const BloodPathSegV1 *prev_segs, uint32_t prev_segs_len,
    const uint8_t        *prev_text, uint32_t prev_text_len,
    const BloodDrawCmdV1 *cmds,      uint32_t cmds_len,
    const BloodPathSegV1 *segs,      uint32_t segs_len,
    const uint8_t        *text,      uint32_t text_len,
    uint32_t              logical_w, uint32_t logical_h,
    BloodDirtyRectList   *out_list
) {
    if (!out_list) return;
    memset(out_list, 0, sizeof(*out_list));
    CGRect full = CGRectMake(0.0, 0.0, (CGFloat)logical_w, (CGFloat)logical_h);

    if (!prev_cmds || !cmds || logical_w == 0u || logical_h == 0u) {
        dirty_list_set_full(out_list, full);
        return;
    }

    if (cmds_len == prev_cmds_len) {
        GStateStack cur_st, prev_st;
        gstate_stack_init(&cur_st);
        gstate_stack_init(&prev_st);
        for (uint32_t i = 0u; i < cmds_len && !out_list->full_repaint; ++i) {
            const GStateEntry *ta_pre = gstate_stack_top(&cur_st);
            const GStateEntry *tb_pre = gstate_stack_top(&prev_st);
            bool cmd_diff = !cmd_equal_deep(
                &cmds[i], segs, segs_len, text, text_len,
                &prev_cmds[i], prev_segs, prev_segs_len, prev_text, prev_text_len
            );
            bool st_diff = (cur_st.depth != prev_st.depth) || !gstate_visual_equal(ta_pre, tb_pre);

            if (cmd_diff || (st_diff && (is_draw_op(cmds[i].op) || is_draw_op(prev_cmds[i].op)))) {
                if (cmd_diff && (cmds[i].op == BLOOD_DRAW_SAVE || cmds[i].op == BLOOD_DRAW_RESTORE
                                 || prev_cmds[i].op == BLOOD_DRAW_SAVE || prev_cmds[i].op == BLOOD_DRAW_RESTORE)) {
                    dirty_list_set_full(out_list, full);
                    break;
                }
                dirty_list_add_cmd(out_list, &cmds[i], segs, segs_len, ta_pre, full);
                dirty_list_add_cmd(out_list, &prev_cmds[i], prev_segs, prev_segs_len, tb_pre, full);
            }
            gstate_stack_step(&cur_st, &cmds[i]);
            gstate_stack_step(&prev_st, &prev_cmds[i]);
        }
        dirty_list_finalize(out_list, full);
        return;
    }

    /* Different command counts: prefix + suffix skip with bounded lookahead resync
     * so simultaneous disjoint edits + insertions (e.g. hover outline + header badge)
     * produce disjoint tight dirty rects instead of a single giant union! */
    uint32_t min_len = cmds_len < prev_cmds_len ? cmds_len : prev_cmds_len;
    uint32_t pref = 0u;
    while (pref < min_len && cmd_equal_deep(
        &cmds[pref], segs, segs_len, text, text_len,
        &prev_cmds[pref], prev_segs, prev_segs_len, prev_text, prev_text_len)) {
        pref++;
    }
    uint32_t suff = 0u;
    while (suff < (min_len - pref) && cmd_equal_deep(
        &cmds[cmds_len - 1u - suff], segs, segs_len, text, text_len,
        &prev_cmds[prev_cmds_len - 1u - suff], prev_segs, prev_segs_len, prev_text, prev_text_len)) {
        suff++;
    }

    GStateStack cur_st, prev_st;
    gstate_stack_init(&cur_st);
    gstate_stack_init(&prev_st);
    for (uint32_t i = 0u; i < pref; ++i) {
        gstate_stack_step(&cur_st, &cmds[i]);
        gstate_stack_step(&prev_st, &prev_cmds[i]);
    }

    uint32_t end_a = cmds_len - suff;
    uint32_t end_b = prev_cmds_len - suff;
    uint32_t ia = pref;
    uint32_t ib = pref;

    while ((ia < end_a || ib < end_b) && !out_list->full_repaint) {
        if (ia < end_a && ib < end_b
            && cur_st.depth == prev_st.depth
            && gstate_visual_equal(gstate_stack_top(&cur_st), gstate_stack_top(&prev_st))
            && cmd_equal_deep(
                &cmds[ia], segs, segs_len, text, text_len,
                &prev_cmds[ib], prev_segs, prev_segs_len, prev_text, prev_text_len)) {
            gstate_stack_step(&cur_st, &cmds[ia]);
            gstate_stack_step(&prev_st, &prev_cmds[ib]);
            ia++;
            ib++;
            continue;
        }

        /* Try small lookahead resync for localized insertion in `cmds` or deletion from `prev_cmds`. */
        uint32_t found_a = 0u;
        uint32_t found_b = 0u;
        if (ia < end_a && ib < end_b) {
            uint32_t max_k = BLOOD_DIFF_RESYNC_WIN;
            for (uint32_t k = 1u; k <= max_k; ++k) {
                if (ia + k < end_a && cmd_equal_deep(
                        &cmds[ia + k], segs, segs_len, text, text_len,
                        &prev_cmds[ib], prev_segs, prev_segs_len, prev_text, prev_text_len)) {
                    found_a = k;
                    break;
                }
                if (ib + k < end_b && cmd_equal_deep(
                        &cmds[ia], segs, segs_len, text, text_len,
                        &prev_cmds[ib + k], prev_segs, prev_segs_len, prev_text, prev_text_len)) {
                    found_b = k;
                    break;
                }
            }
        }

        if (found_a > 0u) {
            for (uint32_t k = 0u; k < found_a && !out_list->full_repaint; ++k) {
                dirty_list_add_cmd(out_list, &cmds[ia], segs, segs_len, gstate_stack_top(&cur_st), full);
                gstate_stack_step(&cur_st, &cmds[ia]);
                ia++;
            }
        } else if (found_b > 0u) {
            for (uint32_t k = 0u; k < found_b && !out_list->full_repaint; ++k) {
                dirty_list_add_cmd(out_list, &prev_cmds[ib], prev_segs, prev_segs_len, gstate_stack_top(&prev_st), full);
                gstate_stack_step(&prev_st, &prev_cmds[ib]);
                ib++;
            }
        } else if (ia < end_a && ib < end_b) {
            dirty_list_add_cmd(out_list, &cmds[ia], segs, segs_len, gstate_stack_top(&cur_st), full);
            dirty_list_add_cmd(out_list, &prev_cmds[ib], prev_segs, prev_segs_len, gstate_stack_top(&prev_st), full);
            gstate_stack_step(&cur_st, &cmds[ia]);
            gstate_stack_step(&prev_st, &prev_cmds[ib]);
            ia++;
            ib++;
        } else if (ia < end_a) {
            dirty_list_add_cmd(out_list, &cmds[ia], segs, segs_len, gstate_stack_top(&cur_st), full);
            gstate_stack_step(&cur_st, &cmds[ia]);
            ia++;
        } else {
            dirty_list_add_cmd(out_list, &prev_cmds[ib], prev_segs, prev_segs_len, gstate_stack_top(&prev_st), full);
            gstate_stack_step(&prev_st, &prev_cmds[ib]);
            ib++;
        }
    }

    if (!out_list->full_repaint
        && (cur_st.depth != prev_st.depth
            || !gstate_visual_equal(gstate_stack_top(&cur_st), gstate_stack_top(&prev_st)))) {
        dirty_list_set_full(out_list, full);
    }
    dirty_list_finalize(out_list, full);
}

float blood_mac_surface_update(
    BloodMacRetinaSurface *s,
    BloodMacCanvasCtx     *r,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
) {
    if (!s || !r || !s->ctx) return 0.0f;

    BloodDirtyRectList dirty;
    blood_mac_compute_dirty_rects(
        s->has_prev ? s->prev_cmds : NULL, s->has_prev ? s->prev_cmds_len : 0u,
        s->has_prev ? s->prev_segs : NULL, s->has_prev ? s->prev_segs_len : 0u,
        s->has_prev ? s->prev_text : NULL, s->has_prev ? s->prev_text_len : 0u,
        cmds, cmds_len,
        segs, segs_len,
        text, text_len,
        s->logical_w, s->logical_h,
        &dirty
    );

    if (dirty.count == 0u) {
        save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
        return 0.0f;
    }

    CGContextSaveGState(s->ctx);
    CGContextClipToRects(s->ctx, dirty.rects, (size_t)dirty.count);
    blood_mac_canvas_draw_rects(
        r, s->ctx,
        dirty.full_repaint ? NULL : dirty.rects,
        dirty.full_repaint ? 0u : dirty.count,
        cmds, cmds_len, segs, segs_len, text, text_len
    );
    CGContextRestoreGState(s->ctx);

    double total_area = 0.0;
    for (uint32_t i = 0u; i < dirty.count; ++i) {
        total_area += (double)dirty.rects[i].size.width * (double)dirty.rects[i].size.height;
    }
    save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
    return (float)total_area;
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

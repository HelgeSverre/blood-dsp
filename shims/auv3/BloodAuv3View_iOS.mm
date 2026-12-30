/*
 * Blood DSP — iOS / iPadOS UIKit Native Retina 2D Vector + CoreText Renderer
 *
 * Self-contained UIKit + CoreGraphics + CoreText + QuartzCore backend executing
 * Blood's plugin-agnostic `BloodDrawCmdV1` + `BloodPathSegV1` vector command
 * stream (opcodes 0..19) at native `UIScreen.mainScreen.scale` Retina sharpness:
 *   - Embedded SIL OFL 1.1 TrueType fonts (Inter, Audiowide, Chakra Petch,
 *     JetBrains Mono, VT323) plus per-plugin user font slots (`BLOOD_FONT_USER_0..3`)
 *   - Full v1.1 opcode coverage: save/restore, clip rrect, fill/stroke rrect
 *     (including `BLOOD_RRECT_BOTTOM_ONLY`), fill/stroke circle, line, arc,
 *     fill/stroke cubic paths, CoreText text with kerning & alignment,
 *     shadows/glows, affine transforms (translate/rotate/scale), group opacity
 *     transparency layers, and procedural tiled patterns (`SCANLINES`, `DIAGONAL`,
 *     `DOTS`, `CROSSHATCH`)
 *   - Persistent Retina backing surface with multi-rect command-list diffing
 *     for sub-millisecond 60/120 Hz ProMotion knob & meter updates
 *   - Direct touch handling (`touchesBegan`/`Moved`/`Ended`/`Cancelled`),
 *     double-tap reset (`tapCount >= 2` -> `BLOOD_PTR_DOUBLE_CLICK`),
 *     proportional view-bounds coordinate scaling, GUI MIDI forwarding, and
 *     live `AUParameterTree` automation gestures (`Touch`/`Value`/`Release`)
 */

#import <TargetConditionals.h>

#if TARGET_OS_IPHONE

#import "BloodAuv3View_iOS.h"
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>

#include "blood_default_fonts.h"
#define BLOOD_PLUGIN_ASSETS_IMPLEMENTATION 1
#include "blood_ui_cg_image.h"
#include "blood_dsp_ui_v1.h"
#include "blood_dsp_v1.h"

#include <mach/mach_time.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_IOS_GUI_MAX_CMDS   16384u
#define BLOOD_IOS_GUI_MAX_SEGS   65536u
#define BLOOD_IOS_GUI_MAX_TEXT   65536u
#define BLOOD_IOS_FONT_SLOTS     BLOOD_FONT_MAX_SLOTS
#define BLOOD_IOS_CTFONT_CAP     256u
#define BLOOD_IOS_GRAD_CAP       64u
#define BLOOD_IOS_LINE_CACHE_SZ  1024u /* power of 2 */
#define BLOOD_IOS_LINE_MASK      (BLOOD_IOS_LINE_CACHE_SZ - 1u)
#define BLOOD_IOS_GSTATE_MAX     32
#define BLOOD_IOS_DIRTY_RECT_MAX 16u
#define BLOOD_IOS_DIFF_RESYNC    32u

namespace {

struct CtFontCacheEntry {
    uint32_t  slot;
    uint32_t  size_q;
    CTFontRef font;
};

struct GradCacheEntry {
    uint32_t      c0;
    uint32_t      c1;
    CGGradientRef grad;
};

struct CtLineCacheEntry {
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
};

struct BloodIosCanvasCtx {
    CGColorSpaceRef  cs;
    CGColorSpaceRef  pat_cs;
    CGFontRef        cg_fonts[BLOOD_IOS_FONT_SLOTS];
    uint64_t         user_font_hash[BLOOD_IOS_FONT_SLOTS];
    CtFontCacheEntry font_cache[BLOOD_IOS_CTFONT_CAP];
    uint32_t         font_cache_count;
    GradCacheEntry   grad_cache[BLOOD_IOS_GRAD_CAP];
    uint32_t         grad_cache_count;
    CtLineCacheEntry line_cache[BLOOD_IOS_LINE_CACHE_SZ];
    BloodCgImageSet  images;
};

struct BloodIosDirtyRectList {
    CGRect   rects[BLOOD_IOS_DIRTY_RECT_MAX];
    uint32_t count;
    bool     full_repaint;
};

struct BloodIosRetinaSurface {
    uint32_t        logical_w;
    uint32_t        logical_h;
    uint32_t        phys_w;
    uint32_t        phys_h;
    float           scale;
    CGColorSpaceRef cs;
    CGContextRef    ctx;
    void           *pixels;
    size_t          pixels_bytes;

    bool            has_prev;
    BloodDrawCmdV1 *prev_cmds;
    uint32_t        prev_cmds_len;
    uint32_t        prev_cmds_cap;
    BloodPathSegV1 *prev_segs;
    uint32_t        prev_segs_len;
    uint32_t        prev_segs_cap;
    uint8_t        *prev_text;
    uint32_t        prev_text_len;
    uint32_t        prev_text_cap;
};

struct BloodIosPatternTileInfo {
    uint32_t kind;
    CGFloat  spacing;
    CGFloat  line_w;
};

struct ShadowState {
    bool     active;
    uint32_t color0;
    float    dx;
    float    dy;
    float    blur;
};

struct GStateEntry {
    ShadowState       shadow;
    CGAffineTransform ctm;
    bool              has_transform;
    bool              has_layer;
    float             opacity;
    uint64_t          clip_hash;
};

struct GStateStack {
    GStateEntry items[BLOOD_IOS_GSTATE_MAX];
    int         depth;
};

static uint64_t fnv1a_bytes(const void *p, size_t n) {
    const uint8_t *b = static_cast<const uint8_t *>(p);
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint64_t>(b[i]);
        h *= 0x100000001B3ull;
    }
    return h ? h : 1ull;
}

static CGFontRef load_cgfont_from_bytes(const uint8_t *bytes, uint32_t len) {
    CGDataProviderRef dp = CGDataProviderCreateWithData(NULL, bytes, static_cast<size_t>(len), NULL);
    if (!dp) return NULL;
    CGFontRef font = CGFontCreateWithDataProvider(dp);
    CGDataProviderRelease(dp);
    return font;
}

static BloodIosCanvasCtx *ios_canvas_create(void) {
    BloodIosCanvasCtx *r = static_cast<BloodIosCanvasCtx *>(calloc(1, sizeof(BloodIosCanvasCtx)));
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

static void ios_canvas_destroy(BloodIosCanvasCtx *r) {
    if (!r) return;
    for (uint32_t i = 0u; i < BLOOD_IOS_LINE_CACHE_SZ; ++i) {
        if (r->line_cache[i].line) CFRelease(r->line_cache[i].line);
    }
    for (uint32_t i = 0u; i < r->grad_cache_count; ++i) {
        if (r->grad_cache[i].grad) CGGradientRelease(r->grad_cache[i].grad);
    }
    for (uint32_t i = 0u; i < r->font_cache_count; ++i) {
        if (r->font_cache[i].font) CFRelease(r->font_cache[i].font);
    }
    for (uint32_t i = 0u; i < BLOOD_IOS_FONT_SLOTS; ++i) {
        if (r->cg_fonts[i]) CGFontRelease(r->cg_fonts[i]);
    }
    blood_cg_image_set_release(&r->images);
    if (r->pat_cs) CGColorSpaceRelease(r->pat_cs);
    if (r->cs) CGColorSpaceRelease(r->cs);
    free(r);
}

static void register_user_font(
    BloodIosCanvasCtx *r,
    uint32_t slot,
    const uint8_t *bytes,
    uint32_t len
) {
    if (!r || !bytes || len == 0u) return;
    if (slot < BLOOD_FONT_USER_0 || slot >= BLOOD_IOS_FONT_SLOTS) return;

    uint64_t h = fnv1a_bytes(bytes, static_cast<size_t>(len));
    if (r->user_font_hash[slot] == h) return;

    char path_buf[1024];
    size_t n = (len < sizeof(path_buf) - 1u) ? static_cast<size_t>(len) : (sizeof(path_buf) - 1u);
    memcpy(path_buf, bytes, n);
    path_buf[n] = '\0';

    CGFontRef gf = NULL;

    /* 0. Plugin-embedded font asset (`plugin.json` "assets") */
    BloodUiAssetBytes emb;
    if (blood_ui_asset_embedded(bytes, len, &emb)) {
        gf = load_cgfont_from_bytes(emb.data, emb.len);
    }

    /* 1. Try loading from filesystem URL via CoreText font manager */
    CFURLRef url = gf ? NULL : CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(path_buf), static_cast<CFIndex>(n), false
    );
    if (url) {
        CFArrayRef descs = CTFontManagerCreateFontDescriptorsFromURL(url);
        if (descs) {
            if (CFArrayGetCount(descs) > 0) {
                CTFontDescriptorRef desc = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(descs, 0));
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
            kCFAllocatorDefault, bytes, static_cast<CFIndex>(n), kCFStringEncodingUTF8, false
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

    for (uint32_t i = 0u; i < BLOOD_IOS_LINE_CACHE_SZ; ++i) {
        if (r->line_cache[i].line && r->line_cache[i].slot == slot) {
            CFRelease(r->line_cache[i].line);
            memset(&r->line_cache[i], 0, sizeof(r->line_cache[i]));
        }
    }
}

static inline void unpack_rgba(uint32_t packed, CGFloat out[4]) {
    out[0] = static_cast<CGFloat>(packed & 0xFFu) / 255.0;
    out[1] = static_cast<CGFloat>((packed >> 8u) & 0xFFu) / 255.0;
    out[2] = static_cast<CGFloat>((packed >> 16u) & 0xFFu) / 255.0;
    out[3] = static_cast<CGFloat>((packed >> 24u) & 0xFFu) / 255.0;
}

static CTFontRef get_cached_ctfont(BloodIosCanvasCtx *r, uint32_t slot, float size) {
    if (slot >= BLOOD_IOS_FONT_SLOTS) slot = BLOOD_FONT_REGULAR;
    if (size < 4.0f) size = 4.0f;
    if (size > 160.0f) size = 160.0f;
    uint32_t sq = static_cast<uint32_t>(size * 4.0f + 0.5f);
    for (uint32_t i = 0u; i < r->font_cache_count; ++i) {
        if (r->font_cache[i].slot == slot && r->font_cache[i].size_q == sq) {
            return r->font_cache[i].font;
        }
    }
    float pt = static_cast<float>(sq) * 0.25f;
    CTFontRef f = NULL;
    if (r->cg_fonts[slot]) {
        f = CTFontCreateWithGraphicsFont(r->cg_fonts[slot], static_cast<CGFloat>(pt), NULL, NULL);
    } else if (slot == BLOOD_FONT_MONO) {
        f = CTFontCreateWithName(CFSTR("Menlo-Bold"), static_cast<CGFloat>(pt), NULL);
        if (!f && r->cg_fonts[BLOOD_FONT_JBMONO_BOLD]) {
            f = CTFontCreateWithGraphicsFont(r->cg_fonts[BLOOD_FONT_JBMONO_BOLD], static_cast<CGFloat>(pt), NULL, NULL);
        }
    }
    if (!f) {
        f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, static_cast<CGFloat>(pt), NULL);
    }
    if (f && r->font_cache_count < BLOOD_IOS_CTFONT_CAP) {
        r->font_cache[r->font_cache_count].slot   = slot;
        r->font_cache[r->font_cache_count].size_q = sq;
        r->font_cache[r->font_cache_count].font   = f;
        r->font_cache_count++;
    }
    return f;
}

static CGGradientRef get_cached_gradient(BloodIosCanvasCtx *r, uint32_t c0, uint32_t c1) {
    for (uint32_t i = 0u; i < r->grad_cache_count; ++i) {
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
    if (g && r->grad_cache_count < BLOOD_IOS_GRAD_CAP) {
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

static void ios_pattern_draw_cb(void *info, CGContextRef ctx) {
    const BloodIosPatternTileInfo *p = static_cast<const BloodIosPatternTileInfo *>(info);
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

static void ios_pattern_release_cb(void *info) {
    free(info);
}

static void draw_fill_pattern_cmd(
    BloodIosCanvasCtx *r,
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
        CGFloat sp = static_cast<CGFloat>(c->gx0 >= 2.0f ? c->gx0 : 4.0f);
        CGFloat lw = static_cast<CGFloat>(c->stroke_w > 0.05f ? c->stroke_w : 1.0f);
        BloodIosPatternTileInfo *tile = static_cast<BloodIosPatternTileInfo *>(malloc(sizeof(BloodIosPatternTileInfo)));
        if (tile) {
            tile->kind    = c->u0;
            tile->spacing = sp;
            tile->line_w  = lw;
            CGPatternCallbacks cbs = { 0u, ios_pattern_draw_cb, ios_pattern_release_cb };
            CGAffineTransform mat = CGAffineTransformTranslate(CGContextGetCTM(ctx), static_cast<CGFloat>(c->x), static_cast<CGFloat>(c->y));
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
        CGFloat dash = static_cast<CGFloat>(c->gx0);
        CGFloat gap  = static_cast<CGFloat>(c->gy0 > 0.0f ? c->gy0 : c->gx0);
        CGFloat lengths[2] = { dash, gap };
        CGContextSetLineDash(ctx, static_cast<CGFloat>(c->gx1), lengths, 2);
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
    BloodIosCanvasCtx *r,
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
            center, static_cast<CGFloat>(cmd->gx1 > 0.0f ? cmd->gx1 : 0.0f),
            center, static_cast<CGFloat>(cmd->gy1 > 0.0f ? cmd->gy1 : 0.0f),
            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation
        );
    }
    CGContextRestoreGState(ctx);
}

static CTLineRef create_ctline_cf(
    BloodIosCanvasCtx *r,
    CTFontRef font,
    const uint8_t *bytes,
    uint32_t len,
    uint32_t color0,
    float kern
) {
    CFStringRef str = CFStringCreateWithBytes(
        kCFAllocatorDefault, bytes, static_cast<CFIndex>(len), kCFStringEncodingUTF8, false
    );
    if (!str || CFStringGetLength(str) == 0) {
        if (str) CFRelease(str);
        return NULL;
    }
    CGFloat rgba[4];
    unpack_rgba(color0, rgba);
    CGColorRef cgCol = CGColorCreate(r->cs, rgba);
    CFNumberRef kernNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &kern);

    const void *keys[3] = { kCTFontAttributeName, kCTForegroundColorAttributeName, kCTKernAttributeName };
    const void *vals[3] = { font, cgCol, kernNum };
    CFDictionaryRef attrs = CFDictionaryCreate(
        kCFAllocatorDefault, keys, vals, 3,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFAttributedStringRef attrStr = CFAttributedStringCreate(kCFAllocatorDefault, str, attrs);
    CTLineRef line = attrStr ? CTLineCreateWithAttributedString(attrStr) : NULL;

    if (attrStr) CFRelease(attrStr);
    if (attrs) CFRelease(attrs);
    if (kernNum) CFRelease(kernNum);
    if (cgCol) CGColorRelease(cgCol);
    CFRelease(str);
    return line;
}

static void draw_text_cmd(
    BloodIosCanvasCtx *r,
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
    uint32_t size_q  = static_cast<uint32_t>(cmd->w * 4.0f + 0.5f);
    int32_t  track_q = static_cast<int32_t>(cmd->h * 100.0f + (cmd->h >= 0.0f ? 0.5f : -0.5f));

    CTLineRef line = NULL;
    double width = 0.0;
    CGFloat ascent = 0.0, descent = 0.0, cap_h = 0.0;
    bool owned_temp = false;

    if (len < 64u) {
        uint64_t kh = fnv1a_bytes(text + cmd->u0, len);
        kh ^= (static_cast<uint64_t>(slot) << 56)
            ^ (static_cast<uint64_t>(size_q) << 40)
            ^ (static_cast<uint64_t>(cmd->color0) << 8)
            ^ static_cast<uint64_t>(static_cast<uint32_t>(track_q));
        uint32_t bucket = static_cast<uint32_t>(kh & BLOOD_IOS_LINE_MASK);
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
            line = create_ctline_cf(r, font, text + cmd->u0, len, cmd->color0, cmd->h);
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
        line = create_ctline_cf(r, font, text + cmd->u0, len, cmd->color0, cmd->h);
        if (!line) return;
        CGFloat leading = 0.0;
        width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
        cap_h = CTFontGetCapHeight(font);
        owned_temp = true;
    }

    CGFloat tx = static_cast<CGFloat>(cmd->x);
    if (align_h == BLOOD_ALIGN_CENTER)     tx -= width * 0.5;
    else if (align_h == BLOOD_ALIGN_RIGHT) tx -= width;

    CGFloat ty = static_cast<CGFloat>(cmd->y);
    if (align_v == BLOOD_VALIGN_MIDDLE)      ty += cap_h * 0.48;
    else if (align_v == BLOOD_VALIGN_TOP)    ty += ascent;
    else if (align_v == BLOOD_VALIGN_BOTTOM) ty -= descent;

    CGContextSetTextDrawingMode(ctx, kCGTextFill);
    CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1.0, -1.0));
    CGContextSetTextPosition(ctx, tx, ty);
    CTLineDraw(line, ctx);
    if (owned_temp) CFRelease(line);
}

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
            float rad = c->w + 1.5f;
            return CGRectMake(c->x - rad, c->y - rad, rad * 2.0f, rad * 2.0f);
        }
        case BLOOD_DRAW_STROKE_CIRCLE:
        case BLOOD_DRAW_ARC: {
            float rad = c->w + c->stroke_w + 2.0f;
            return CGRectMake(c->x - rad, c->y - rad, rad * 2.0f, rad * 2.0f);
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
            float est_w = static_cast<float>(c->u1) * (c->w * 0.78f + (c->h > 0.0f ? c->h : 0.0f)) + c->w * 1.5f;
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
    const uint8_t *b = reinterpret_cast<const uint8_t *>(words);
    for (size_t i = 0; i < sizeof(words); ++i) {
        h ^= static_cast<uint64_t>(b[i]);
        h *= 0x100000001B3ull;
    }
    return h ? h : 1ull;
}

static inline void gstate_stack_step(GStateStack *st, const BloodDrawCmdV1 *c) {
    switch (c->op) {
        case BLOOD_DRAW_SAVE:
            if (st->depth + 1 < BLOOD_IOS_GSTATE_MAX) {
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
                st->items[st->depth].ctm, static_cast<CGFloat>(c->x), static_cast<CGFloat>(c->y)
            );
            st->items[st->depth].has_transform = true;
            break;
        case BLOOD_DRAW_ROTATE:
            st->items[st->depth].ctm = CGAffineTransformRotate(
                st->items[st->depth].ctm, static_cast<CGFloat>(c->x)
            );
            st->items[st->depth].has_transform = true;
            break;
        case BLOOD_DRAW_SCALE:
            st->items[st->depth].ctm = CGAffineTransformScale(
                st->items[st->depth].ctm, static_cast<CGFloat>(c->x), static_cast<CGFloat>(c->y)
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
    CGFloat pad = static_cast<CGFloat>(sh.blur * 1.6f + 4.0f);
    CGRect sb = CGRectOffset(b, static_cast<CGFloat>(sh.dx), static_cast<CGFloat>(sh.dy));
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

static void ios_canvas_draw_rects(
    BloodIosCanvasCtx    *r,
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

    for (uint32_t i = 0u; i < cmds_len; ++i) {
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
                CGContextTranslateCTM(ctx, static_cast<CGFloat>(c->x), static_cast<CGFloat>(c->y));
                break;
            case BLOOD_DRAW_ROTATE:
                gstate_stack_step(&gstack, c);
                CGContextRotateCTM(ctx, static_cast<CGFloat>(c->x));
                break;
            case BLOOD_DRAW_SCALE:
                gstate_stack_step(&gstack, c);
                CGContextScaleCTM(ctx, static_cast<CGFloat>(c->x), static_cast<CGFloat>(c->y));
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
                    CGContextSetAlpha(ctx, static_cast<CGFloat>(alpha));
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
                        ctm.a * static_cast<CGFloat>(c->gx0) + ctm.c * static_cast<CGFloat>(c->gy0),
                        ctm.b * static_cast<CGFloat>(c->gx0) + ctm.d * static_cast<CGFloat>(c->gy0)
                    );
                    CGFloat blur = static_cast<CGFloat>(c->radius > 0.0f ? c->radius : 0.0f) * sc;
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
        return memcmp(sa + a->u0, sb + b->u0, static_cast<size_t>(a->u1) * sizeof(BloodPathSegV1)) == 0;
    }
    return a->u0 == b->u0;
}

static void ios_surface_destroy(BloodIosRetinaSurface *s) {
    if (!s) return;
    if (s->ctx) CGContextRelease(s->ctx);
    if (s->cs) CGColorSpaceRelease(s->cs);
    free(s->pixels);
    free(s->prev_cmds);
    free(s->prev_segs);
    free(s->prev_text);
    free(s);
}

static BloodIosRetinaSurface *ios_surface_create(uint32_t logical_w, uint32_t logical_h, float scale) {
    if (logical_w == 0u || logical_h == 0u) return NULL;
    if (scale < 1.0f) scale = 1.0f;
    if (scale > 3.0f) scale = 3.0f;

    BloodIosRetinaSurface *s = static_cast<BloodIosRetinaSurface *>(calloc(1, sizeof(BloodIosRetinaSurface)));
    if (!s) return NULL;
    s->logical_w    = logical_w;
    s->logical_h    = logical_h;
    s->scale        = scale;
    s->phys_w       = static_cast<uint32_t>(static_cast<float>(logical_w) * scale + 0.5f);
    s->phys_h       = static_cast<uint32_t>(static_cast<float>(logical_h) * scale + 0.5f);
    s->pixels_bytes = static_cast<size_t>(s->phys_w) * static_cast<size_t>(s->phys_h) * 4u;
    s->pixels       = calloc(1, s->pixels_bytes);
    if (!s->pixels) {
        ios_surface_destroy(s);
        return NULL;
    }
    s->cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!s->cs) s->cs = CGColorSpaceCreateDeviceRGB();
    CGBitmapInfo bmi = static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    s->ctx = CGBitmapContextCreate(
        s->pixels, s->phys_w, s->phys_h, 8, static_cast<size_t>(s->phys_w) * 4u, s->cs, bmi
    );
    if (!s->ctx) {
        ios_surface_destroy(s);
        return NULL;
    }
    CGContextTranslateCTM(s->ctx, 0.0, static_cast<CGFloat>(s->phys_h));
    CGContextScaleCTM(s->ctx, static_cast<CGFloat>(scale), -static_cast<CGFloat>(scale));
    return s;
}

static void save_prev_stream(
    BloodIosRetinaSurface *s,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
) {
    if (cmds_len > s->prev_cmds_cap) {
        s->prev_cmds = static_cast<BloodDrawCmdV1 *>(realloc(s->prev_cmds, static_cast<size_t>(cmds_len) * sizeof(BloodDrawCmdV1)));
        s->prev_cmds_cap = cmds_len;
    }
    if (segs_len > s->prev_segs_cap) {
        s->prev_segs = static_cast<BloodPathSegV1 *>(realloc(s->prev_segs, static_cast<size_t>(segs_len) * sizeof(BloodPathSegV1)));
        s->prev_segs_cap = segs_len;
    }
    if (text_len > s->prev_text_cap) {
        s->prev_text = static_cast<uint8_t *>(realloc(s->prev_text, static_cast<size_t>(text_len)));
        s->prev_text_cap = text_len;
    }
    if (cmds_len) memcpy(s->prev_cmds, cmds, static_cast<size_t>(cmds_len) * sizeof(BloodDrawCmdV1));
    if (segs_len) memcpy(s->prev_segs, segs, static_cast<size_t>(segs_len) * sizeof(BloodPathSegV1));
    if (text_len) memcpy(s->prev_text, text, static_cast<size_t>(text_len));
    s->prev_cmds_len = cmds_len;
    s->prev_segs_len = segs_len;
    s->prev_text_len = text_len;
    s->has_prev      = true;
}

static inline void dirty_list_set_full(BloodIosDirtyRectList *list, CGRect full) {
    list->rects[0]     = full;
    list->count        = CGRectIsEmpty(full) ? 0u : 1u;
    list->full_repaint = true;
}

static void dirty_list_merge_into(BloodIosDirtyRectList *list, CGRect r) {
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

static void dirty_list_add(BloodIosDirtyRectList *list, CGRect raw, CGRect full) {
    if (list->full_repaint || CGRectIsNull(raw) || CGRectIsEmpty(raw)) return;
    CGRect r = CGRectIntersection(CGRectIntegral(CGRectInset(raw, -4.0, -4.0)), full);
    if (CGRectIsEmpty(r)) return;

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

    if (list->count >= BLOOD_IOS_DIRTY_RECT_MAX) {
        double best_waste = 1e18;
        int best_i = -1;
        int best_j = -1;
        for (uint32_t i = 0u; i < list->count; ++i) {
            CGRect ri = list->rects[i];
            double ai = static_cast<double>(ri.size.width) * static_cast<double>(ri.size.height);
            double ar = static_cast<double>(r.size.width) * static_cast<double>(r.size.height);
            CGRect ur = CGRectUnion(ri, r);
            double wr = static_cast<double>(ur.size.width) * static_cast<double>(ur.size.height) - ai - ar;
            if (wr < best_waste) {
                best_waste = wr;
                best_i = static_cast<int>(i);
                best_j = -1;
            }
            for (uint32_t j = i + 1u; j < list->count; ++j) {
                CGRect rj = list->rects[j];
                double aj = static_cast<double>(rj.size.width) * static_cast<double>(rj.size.height);
                CGRect uij = CGRectUnion(ri, rj);
                double wij = static_cast<double>(uij.size.width) * static_cast<double>(uij.size.height) - ai - aj;
                if (wij < best_waste) {
                    best_waste = wij;
                    best_i = static_cast<int>(i);
                    best_j = static_cast<int>(j);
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
    BloodIosDirtyRectList *list,
    const BloodDrawCmdV1  *c,
    const BloodPathSegV1  *segs,
    uint32_t               segs_len,
    const GStateEntry     *st,
    CGRect                 full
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

static void dirty_list_finalize(BloodIosDirtyRectList *list, CGRect full) {
    if (list->full_repaint || list->count == 0u) return;
    double full_area = static_cast<double>(full.size.width) * static_cast<double>(full.size.height);
    if (full_area <= 0.0) return;
    double dirty_area = 0.0;
    for (uint32_t i = 0u; i < list->count; ++i) {
        dirty_area += static_cast<double>(list->rects[i].size.width) * static_cast<double>(list->rects[i].size.height);
    }
    if (dirty_area > full_area * 0.55) {
        dirty_list_set_full(list, full);
    }
}

static void ios_compute_dirty_rects(
    const BloodDrawCmdV1  *prev_cmds, uint32_t prev_cmds_len,
    const BloodPathSegV1  *prev_segs, uint32_t prev_segs_len,
    const uint8_t         *prev_text, uint32_t prev_text_len,
    const BloodDrawCmdV1  *cmds,      uint32_t cmds_len,
    const BloodPathSegV1  *segs,      uint32_t segs_len,
    const uint8_t         *text,      uint32_t text_len,
    uint32_t               logical_w, uint32_t logical_h,
    BloodIosDirtyRectList *out_list
) {
    if (!out_list) return;
    memset(out_list, 0, sizeof(*out_list));
    CGRect full = CGRectMake(0.0, 0.0, static_cast<CGFloat>(logical_w), static_cast<CGFloat>(logical_h));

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

        uint32_t found_a = 0u;
        uint32_t found_b = 0u;
        if (ia < end_a && ib < end_b) {
            for (uint32_t k = 1u; k <= BLOOD_IOS_DIFF_RESYNC; ++k) {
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

static float ios_surface_update(
    BloodIosRetinaSurface *s,
    BloodIosCanvasCtx     *r,
    const BloodDrawCmdV1  *cmds, uint32_t cmds_len,
    const BloodPathSegV1  *segs, uint32_t segs_len,
    const uint8_t         *text, uint32_t text_len
) {
    if (!s || !r || !s->ctx) return 0.0f;

    BloodIosDirtyRectList dirty;
    ios_compute_dirty_rects(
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
    CGContextClipToRects(s->ctx, dirty.rects, static_cast<size_t>(dirty.count));
    ios_canvas_draw_rects(
        r, s->ctx,
        dirty.full_repaint ? NULL : dirty.rects,
        dirty.full_repaint ? 0u : dirty.count,
        cmds, cmds_len, segs, segs_len, text, text_len
    );
    CGContextRestoreGState(s->ctx);

    double total_area = 0.0;
    for (uint32_t i = 0u; i < dirty.count; ++i) {
        total_area += static_cast<double>(dirty.rects[i].size.width) * static_cast<double>(dirty.rects[i].size.height);
    }
    save_prev_stream(s, cmds, cmds_len, segs, segs_len, text, text_len);
    return static_cast<float>(total_area);
}

static CGImageRef ios_surface_create_image(BloodIosRetinaSurface *s) {
    if (!s || !s->ctx) return NULL;
    /* Copy-on-write snapshot safe for CoreAnimation compositing across frames. */
    return CGBitmapContextCreateImage(s->ctx);
}

static CGFloat ios_native_display_scale(UIView *view) {
    CGFloat scale = 0.0;
    if (view) {
        scale = view.traitCollection.displayScale;
        if (scale < 1.0 && view.window && view.window.screen) {
            scale = view.window.screen.scale;
        }
    }
    if (scale < 1.0) {
        scale = UIScreen.mainScreen.scale;
    }
    if (scale < 1.0) scale = 2.0;
    if (scale > 3.0) scale = 3.0;
    return scale;
}

} /* anonymous namespace */

@implementation BloodAuv3View_iOS {
    __weak BloodAuv3AudioUnit *_audioUnit;
    __weak AUParameterTree    *_boundParameterTree;
    AUParameterObserverToken   _paramObserverToken;
    NSArray<AUParameter *>    *_params;
    uint32_t                   _paramCount;
    double                    *_preParamVals;
    double                    *_postParamVals;
    double                    *_lastParamVals;
    uint8_t                   *_activeGestures;

    uint32_t                   _logicalW;
    uint32_t                   _logicalH;
    float                      _surfaceScale;
    BloodIosCanvasCtx         *_canvasCtx;
    BloodIosRetinaSurface     *_surface;
    BloodDrawCmdV1            *_cmds;
    BloodPathSegV1            *_segs;
    uint8_t                   *_text;
    uint32_t                   _cmdsLen;
    uint32_t                   _segsLen;
    uint32_t                   _textLen;
    BOOL                       _hasRenderedOnce;
    BOOL                       _hasPresentedOnce;
    BOOL                       _forceRepaint;

    __weak UITouch            *_activeTouch;
}

- (instancetype)initWithFrame:(CGRect)frame
                 logicalWidth:(uint32_t)logicalW
                logicalHeight:(uint32_t)logicalH {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    _logicalW = (logicalW > 0u) ? logicalW : 1040u;
    _logicalH = (logicalH > 0u) ? logicalH : 600u;
    _cmds = static_cast<BloodDrawCmdV1 *>(calloc(BLOOD_IOS_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1)));
    _segs = static_cast<BloodPathSegV1 *>(calloc(BLOOD_IOS_GUI_MAX_SEGS, sizeof(BloodPathSegV1)));
    _text = static_cast<uint8_t *>(calloc(BLOOD_IOS_GUI_MAX_TEXT, 1u));
    _canvasCtx = ios_canvas_create();

    self.opaque = YES;
    self.backgroundColor = [UIColor blackColor];
    self.userInteractionEnabled = YES;
    self.multipleTouchEnabled = NO;
    self.clipsToBounds = YES;
    self.layer.contentsGravity = kCAGravityResize;
    self.layer.magnificationFilter = kCAFilterLinear;
    self.layer.minificationFilter = kCAFilterTrilinear;

    [self ensureSurfaceForCurrentScale];
    if (@available(iOS 17.0, *)) {
        [self registerForTraitChanges:@[UITraitDisplayScale.class]
                           withTarget:self
                               action:@selector(ensureSurfaceForCurrentScale)];
    }
    return self;
}

- (void)dealloc {
    [self detachAudioUnit];
    if (_surface) {
        ios_surface_destroy(_surface);
        _surface = NULL;
    }
    if (_canvasCtx) {
        ios_canvas_destroy(_canvasCtx);
        _canvasCtx = NULL;
    }
    free(_cmds);
    free(_segs);
    free(_text);
}

- (BloodAuv3AudioUnit *)audioUnit { return _audioUnit; }
- (uint32_t)logicalWidth          { return _logicalW; }
- (uint32_t)logicalHeight         { return _logicalH; }

- (void)ensureSurfaceForCurrentScale {
    float scale = static_cast<float>(ios_native_display_scale(self));
    self.contentScaleFactor = static_cast<CGFloat>(scale);
    if (_surface
        && _surface->logical_w == _logicalW
        && _surface->logical_h == _logicalH
        && fabsf(_surfaceScale - scale) < 0.05f) {
        return;
    }
    if (_surface) {
        ios_surface_destroy(_surface);
        _surface = NULL;
    }
    _surfaceScale = scale;
    _surface = ios_surface_create(_logicalW, _logicalH, scale);
    _hasPresentedOnce = NO;
    _forceRepaint = YES;
}

- (void)configureLogicalWidth:(uint32_t)logicalW logicalHeight:(uint32_t)logicalH {
    if (logicalW == 0u || logicalH == 0u) return;
    if (_logicalW == logicalW && _logicalH == logicalH && _surface != NULL) return;
    _logicalW = logicalW;
    _logicalH = logicalH;
    _hasRenderedOnce = NO;
    [self ensureSurfaceForCurrentScale];
}

- (void)didMoveToWindow {
    [super didMoveToWindow];
    if (self.window) {
        [self ensureSurfaceForCurrentScale];
        [self pumpFrame];
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    [self ensureSurfaceForCurrentScale];
}

- (void)freeParamBuffers {
    free(_preParamVals);   _preParamVals = NULL;
    free(_postParamVals);  _postParamVals = NULL;
    free(_lastParamVals);  _lastParamVals = NULL;
    free(_activeGestures); _activeGestures = NULL;
    _paramCount = 0u;
    _params = nil;
}

- (void)detachAudioUnit {
    [self endAllParameterGestures];
    AUParameterTree *oldTree = _boundParameterTree;
    if (oldTree && _paramObserverToken != NULL) {
        [oldTree removeParameterObserver:_paramObserverToken];
    }
    _paramObserverToken = NULL;
    _boundParameterTree = nil;
    _audioUnit = nil;
    _activeTouch = nil;
    [self freeParamBuffers];
}

- (void)attachAudioUnit:(nullable BloodAuv3AudioUnit *)audioUnit {
    if (_audioUnit == audioUnit && (audioUnit == nil || _boundParameterTree != nil)) {
        return;
    }
    [self detachAudioUnit];
    _audioUnit = audioUnit;
    if (!audioUnit) return;

    AUParameterTree *tree = audioUnit.parameterTree;
    _boundParameterTree = tree;
    if (tree) {
        NSArray<AUParameter *> *allParams = tree.allParameters;
        _params = allParams;
        _paramCount = static_cast<uint32_t>(allParams.count);
        if (_paramCount > 0u) {
            _preParamVals   = static_cast<double *>(calloc(_paramCount, sizeof(double)));
            _postParamVals  = static_cast<double *>(calloc(_paramCount, sizeof(double)));
            _lastParamVals  = static_cast<double *>(calloc(_paramCount, sizeof(double)));
            _activeGestures = static_cast<uint8_t *>(calloc(_paramCount, sizeof(uint8_t)));
        }
        __weak BloodAuv3View_iOS *weakSelf = self;
        _paramObserverToken = [tree tokenByAddingParameterObserver:^(__unused AUParameterAddress address, __unused AUValue value) {
            BloodAuv3View_iOS *strongSelf = weakSelf;
            if (strongSelf) {
                strongSelf->_forceRepaint = YES;
            }
        }];
    }

    uint32_t gw = _logicalW;
    uint32_t gh = _logicalH;
    [audioUnit lockBloodShared];
    blood_dsp_v1_gui_size(audioUnit.bloodSharedHandle, &gw, &gh);
    [self snapshotParamsLockedTo:_lastParamVals audioUnit:audioUnit];
    [audioUnit unlockBloodShared];

    if (gw > 0u && gh > 0u) {
        [self configureLogicalWidth:gw logicalHeight:gh];
    }
    _hasRenderedOnce = NO;
    _forceRepaint = YES;
    [self pumpFrame];
}

- (void)snapshotParamsLockedTo:(double *)dst audioUnit:(BloodAuv3AudioUnit *)au {
    if (!dst || !au || !_params || _paramCount == 0u) return;
    uint64_t h = au.bloodSharedHandle;
    for (uint32_t i = 0u; i < _paramCount; ++i) {
        AUParameter *p = _params[i];
        double v = _lastParamVals ? _lastParamVals[i] : static_cast<double>(p.value);
        if (blood_dsp_v1_param_get(h, static_cast<uint32_t>(p.address), &v) == BLOOD_OK && isfinite(v)) {
            dst[i] = v;
        } else {
            dst[i] = _lastParamVals ? _lastParamVals[i] : static_cast<double>(p.value);
        }
    }
}

/* Must be called with `[au lockBloodShared]` UNLOCKED so AUParameter observers never deadlock. */
- (void)emitParamDiffsWithHoldGesture:(BOOL)holdGesture maxHoldParams:(uint32_t)maxHoldParams {
    if (!_params || !_preParamVals || !_postParamVals || !_lastParamVals || !_activeGestures || _paramCount == 0u) {
        return;
    }
    uint32_t changedCount = 0u;
    for (uint32_t i = 0u; i < _paramCount; ++i) {
        if (fabs(_postParamVals[i] - _preParamVals[i]) > 1.0e-6) {
            changedCount++;
        }
    }
    if (changedCount == 0u) {
        for (uint32_t i = 0u; i < _paramCount; ++i) {
            _lastParamVals[i] = _postParamVals[i];
        }
        return;
    }

    BOOL keepOpen = holdGesture && (changedCount <= maxHoldParams);
    uint64_t hostTime = mach_absolute_time();

    for (uint32_t i = 0u; i < _paramCount; ++i) {
        double nv = _postParamVals[i];
        double ov = _preParamVals[i];
        _lastParamVals[i] = nv;
        if (fabs(nv - ov) <= 1.0e-6) continue;

        AUParameter *p = _params[i];
        AUValue auVal = static_cast<AUValue>(nv);
        if (_activeGestures[i]) {
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeValue];
        } else if (keepOpen) {
            _activeGestures[i] = 1u;
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeTouch];
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeValue];
        } else {
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeTouch];
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeValue];
            [p setValue:auVal
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeRelease];
        }
    }
}

/* Must be called with `[au lockBloodShared]` UNLOCKED. */
- (void)endAllParameterGestures {
    if (!_params || !_activeGestures || !_lastParamVals || _paramCount == 0u) return;
    uint64_t hostTime = mach_absolute_time();
    for (uint32_t i = 0u; i < _paramCount; ++i) {
        if (_activeGestures[i]) {
            _activeGestures[i] = 0u;
            AUParameter *p = _params[i];
            [p setValue:static_cast<AUValue>(_lastParamVals[i])
             originator:_paramObserverToken
             atHostTime:hostTime
              eventType:AUParameterAutomationEventTypeRelease];
        }
    }
}

- (void)drainGuiMidiForAudioUnit:(BloodAuv3AudioUnit *)au {
    if (!au) return;
    uint8_t batch[64][3];
    uint32_t count = 0u;
    uint8_t st = 0u, d1 = 0u, d2 = 0u;
    [au lockBloodShared];
    while (count < 64u && blood_dsp_v1_gui_pop_midi(au.bloodSharedHandle, &st, &d1, &d2) > 0) {
        batch[count][0] = st;
        batch[count][1] = d1;
        batch[count][2] = d2;
        count++;
    }
    [au unlockBloodShared];

    for (uint32_t i = 0u; i < count; ++i) {
        [au enqueueGuiMidiStatus:batch[i][0] data1:batch[i][1] data2:batch[i][2]];
    }
}

- (void)pumpFrame {
    BloodAuv3AudioUnit *au = _audioUnit;
    if (!au || !_canvasCtx || !_surface || !_cmds) return;

    [self drainGuiMidiForAudioUnit:au];

    uint32_t cl = 0u, sl = 0u, tl = 0u, cur = BLOOD_CURSOR_ARROW;
    [au lockBloodShared];
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        au.bloodSharedHandle,
        _cmds, BLOOD_IOS_GUI_MAX_CMDS, &cl,
        _segs, BLOOD_IOS_GUI_MAX_SEGS, &sl,
        _text, BLOOD_IOS_GUI_MAX_TEXT, &tl,
        &cur
    );
    [au unlockBloodShared];

    if (rc > 0 || !_hasRenderedOnce || _forceRepaint) {
        if (rc > 0) {
            _cmdsLen = cl;
            _segsLen = sl;
            _textLen = tl;
        }
        _hasRenderedOnce = YES;
        _forceRepaint = NO;
        if (_cmdsLen > 0u) {
            float area = ios_surface_update(
                _surface, _canvasCtx,
                _cmds, _cmdsLen,
                _segs, _segsLen,
                _text, _textLen
            );
            if (area > 0.0f || !_hasPresentedOnce) {
                CGImageRef img = ios_surface_create_image(_surface);
                if (img) {
                    [CATransaction begin];
                    [CATransaction setDisableActions:YES];
                    self.layer.contents = (__bridge id)img;
                    self.layer.contentsScale = static_cast<CGFloat>(_surfaceScale);
                    self.layer.contentsGravity = kCAGravityResize;
                    [CATransaction commit];
                    CGImageRelease(img);
                    _hasPresentedOnce = YES;
                }
            }
        }
    }
}

- (CGPoint)mapTouchPointToLogical:(UITouch *)touch {
    CGPoint p = [touch locationInView:self];
    CGRect b = self.bounds;
    if (b.size.width > 0.0 && b.size.height > 0.0 && _logicalW > 0u && _logicalH > 0u) {
        p.x = p.x * (static_cast<CGFloat>(_logicalW) / b.size.width);
        p.y = p.y * (static_cast<CGFloat>(_logicalH) / b.size.height);
    }
    return p;
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    BloodAuv3AudioUnit *au = _audioUnit;
    if (!au) return;

    if (_activeTouch != nil) {
        return;
    }
    UITouch *touch = [touches anyObject];
    if (!touch) return;
    _activeTouch = touch;

    CGPoint p = [self mapTouchPointToLogical:touch];
    BOOL isDoubleTap = (touch.tapCount >= 2);
    uint32_t kind = isDoubleTap ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;

    [au lockBloodShared];
    [self snapshotParamsLockedTo:_preParamVals audioUnit:au];
    blood_dsp_v1_gui_pointer(au.bloodSharedHandle, kind, static_cast<float>(p.x), static_cast<float>(p.y), 0.0f, 0u);
    [self snapshotParamsLockedTo:_postParamVals audioUnit:au];
    [au unlockBloodShared];

    if (isDoubleTap) {
        [self emitParamDiffsWithHoldGesture:NO maxHoldParams:0u];
    } else {
        [self emitParamDiffsWithHoldGesture:YES maxHoldParams:2u];
    }
    [self pumpFrame];
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    BloodAuv3AudioUnit *au = _audioUnit;
    UITouch *active = _activeTouch;
    if (!au || !active || ![touches containsObject:active]) return;

    CGPoint p = [self mapTouchPointToLogical:active];

    [au lockBloodShared];
    [self snapshotParamsLockedTo:_preParamVals audioUnit:au];
    blood_dsp_v1_gui_pointer(au.bloodSharedHandle, BLOOD_PTR_DRAG, static_cast<float>(p.x), static_cast<float>(p.y), 0.0f, 0u);
    [self snapshotParamsLockedTo:_postParamVals audioUnit:au];
    [au unlockBloodShared];

    [self emitParamDiffsWithHoldGesture:YES maxHoldParams:UINT32_MAX];
    [self pumpFrame];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    BloodAuv3AudioUnit *au = _audioUnit;
    UITouch *active = _activeTouch;
    if (!au || !active || ![touches containsObject:active]) return;

    CGPoint p = [self mapTouchPointToLogical:active];
    _activeTouch = nil;

    [au lockBloodShared];
    [self snapshotParamsLockedTo:_preParamVals audioUnit:au];
    blood_dsp_v1_gui_pointer(au.bloodSharedHandle, BLOOD_PTR_UP, static_cast<float>(p.x), static_cast<float>(p.y), 0.0f, 0u);
    [self snapshotParamsLockedTo:_postParamVals audioUnit:au];
    [au unlockBloodShared];

    [self emitParamDiffsWithHoldGesture:YES maxHoldParams:UINT32_MAX];
    [self endAllParameterGestures];
    [self pumpFrame];
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    (void)event;
    BloodAuv3AudioUnit *au = _audioUnit;
    UITouch *active = _activeTouch;
    if (!au || !active || ![touches containsObject:active]) return;

    CGPoint p = [self mapTouchPointToLogical:active];
    _activeTouch = nil;

    [au lockBloodShared];
    [self snapshotParamsLockedTo:_preParamVals audioUnit:au];
    blood_dsp_v1_gui_pointer(au.bloodSharedHandle, BLOOD_PTR_UP, static_cast<float>(p.x), static_cast<float>(p.y), 0.0f, 0u);
    blood_dsp_v1_gui_pointer(au.bloodSharedHandle, BLOOD_PTR_LEAVE, -1.0f, -1.0f, 0.0f, 0u);
    [self snapshotParamsLockedTo:_postParamVals audioUnit:au];
    [au unlockBloodShared];

    [self emitParamDiffsWithHoldGesture:YES maxHoldParams:UINT32_MAX];
    [self endAllParameterGestures];
    [self pumpFrame];
}

@end

#endif /* TARGET_OS_IPHONE */

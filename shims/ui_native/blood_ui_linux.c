#if defined(__linux__)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* memfd_create */
#endif

#include "blood_ui_linux.h"
#define BLOOD_PLUGIN_ASSETS_IMPLEMENTATION 1
#include "blood_ui_assets.h"

#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define BLOOD_LINUX_GSTATE_MAX 32

struct BloodLinuxCanvasCtx {
    char user_fonts[BLOOD_FONT_MAX_SLOTS][256];
    uint64_t         user_font_hash[BLOOD_FONT_MAX_SLOTS];
    PangoFontDescription *user_font_desc[BLOOD_FONT_MAX_SLOTS]; /* set for font file bytes: look it up in `font_map` */
    PangoFontMap    *font_map; /* made after the last font file was added, so it can see it */
    cairo_surface_t *images[BLOOD_IMAGE_MAX_SLOTS];
    uint64_t         image_hash[BLOOD_IMAGE_MAX_SLOTS];
};

static inline void unpack_rgba(uint32_t c, double *r, double *g, double *b, double *a) {
    *r = (double)(c & 0xFFu) / 255.0;
    *g = (double)((c >> 8u) & 0xFFu) / 255.0;
    *b = (double)((c >> 16u) & 0xFFu) / 255.0;
    *a = (double)((c >> 24u) & 0xFFu) / 255.0;
}

BloodLinuxCanvasCtx *blood_linux_canvas_create(void) {
    return (BloodLinuxCanvasCtx *)calloc(1, sizeof(BloodLinuxCanvasCtx));
}

void blood_linux_canvas_destroy(BloodLinuxCanvasCtx *ctx) {
    if (!ctx) return;
    for (uint32_t i = 0u; i < BLOOD_IMAGE_MAX_SLOTS; ++i) {
        if (ctx->images[i]) cairo_surface_destroy(ctx->images[i]);
    }
    for (uint32_t i = 0u; i < BLOOD_FONT_MAX_SLOTS; ++i) {
        if (ctx->user_font_desc[i]) pango_font_description_free(ctx->user_font_desc[i]);
    }
    if (ctx->font_map) g_object_unref(ctx->font_map);
    free(ctx);
}

/* ---- Registered font files (BLOOD_DRAW_REGISTER_FONT) ---- */

/* Fontconfig reads fonts by path and only when they are used, so the bytes live in an anonymous
 * file that stays open. Each font is added to the process once, however many editors use it. */
#define BLOOD_LINUX_FONT_FILES 32
typedef struct BloodFontFile {
    uint64_t hash;
    char     family[200];
    int      weight, slant, width; /* Fontconfig's scales */
} BloodFontFile;
static BloodFontFile   g_font_files[BLOOD_LINUX_FONT_FILES];
static uint32_t        g_font_file_count = 0u;
static pthread_mutex_t g_font_files_lock = PTHREAD_MUTEX_INITIALIZER;

/* A family can hold several faces, so the description names the face's weight, slant and width too. */
static PangoFontDescription *linux_font_desc(const BloodFontFile *f) {
    static const struct { int fc; PangoStretch pango; } widths[] = {
        { 50, PANGO_STRETCH_ULTRA_CONDENSED }, { 63, PANGO_STRETCH_EXTRA_CONDENSED }, { 75, PANGO_STRETCH_CONDENSED },
        { 87, PANGO_STRETCH_SEMI_CONDENSED }, { 100, PANGO_STRETCH_NORMAL }, { 113, PANGO_STRETCH_SEMI_EXPANDED },
        { 125, PANGO_STRETCH_EXPANDED }, { 150, PANGO_STRETCH_EXTRA_EXPANDED },
    };
    PangoStretch stretch = PANGO_STRETCH_ULTRA_EXPANDED;
    for (size_t i = sizeof(widths) / sizeof(widths[0]); i-- > 0u;) {
        if (f->width <= widths[i].fc) stretch = widths[i].pango;
    }
    PangoFontDescription *d = pango_font_description_new();
    pango_font_description_set_family(d, f->family);
    pango_font_description_set_weight(d, (PangoWeight)FcWeightToOpenType(f->weight));
    pango_font_description_set_style(d, f->slant >= FC_SLANT_OBLIQUE ? PANGO_STYLE_OBLIQUE
        : f->slant >= FC_SLANT_ITALIC ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    pango_font_description_set_stretch(d, stretch);
    return d;
}

static PangoFontDescription *linux_add_font_bytes(const uint8_t *data, uint32_t len) {
    PangoFontDescription *desc = NULL;
    uint64_t h = blood_ui_asset_name_hash(data, len);
    pthread_mutex_lock(&g_font_files_lock);
    for (uint32_t i = 0u; i < g_font_file_count && !desc; ++i) {
        if (g_font_files[i].hash == h) desc = linux_font_desc(&g_font_files[i]);
    }
    if (!desc && g_font_file_count < BLOOD_LINUX_FONT_FILES) {
        int fd = memfd_create("blood-font", MFD_CLOEXEC);
        size_t done = 0u;
        while (fd >= 0 && done < len) {
            ssize_t n = write(fd, data + done, len - done);
            if (n <= 0) break;
            done += (size_t)n;
        }
        if (fd >= 0 && done == len) {
            char file[64];
            snprintf(file, sizeof(file), "/proc/%ld/fd/%d", (long)getpid(), fd);
            int faces = 0;
            FcPattern *pat = FcFreeTypeQuery((const FcChar8 *)file, 0, NULL, &faces);
            FcChar8 *name = NULL;
            if (pat && FcPatternGetString(pat, FC_FAMILY, 0, &name) == FcResultMatch && name
                && FcConfigAppFontAddFile(NULL, (const FcChar8 *)file)) {
                BloodFontFile *f = &g_font_files[g_font_file_count++];
                f->hash = h;
                snprintf(f->family, sizeof(f->family), "%s", (const char *)name);
                if (FcPatternGetInteger(pat, FC_WEIGHT, 0, &f->weight) != FcResultMatch) f->weight = FC_WEIGHT_REGULAR;
                if (FcPatternGetInteger(pat, FC_SLANT, 0, &f->slant) != FcResultMatch) f->slant = FC_SLANT_ROMAN;
                if (FcPatternGetInteger(pat, FC_WIDTH, 0, &f->width) != FcResultMatch) f->width = FC_WIDTH_NORMAL;
                desc = linux_font_desc(f);
            }
            if (pat) FcPatternDestroy(pat);
        }
        if (fd >= 0 && !desc) close(fd);
    }
    pthread_mutex_unlock(&g_font_files_lock);
    return desc;
}

/* Resolves the name as an asset or font file first, then as an installed family name. */
static void linux_register_font(BloodLinuxCanvasCtx *ctx, uint32_t slot, const uint8_t *name, uint32_t name_len) {
    if (slot < BLOOD_FONT_USER_0 || slot >= BLOOD_FONT_MAX_SLOTS) return;
    uint64_t h = blood_ui_asset_name_hash(name, name_len);
    if (ctx->user_font_hash[slot] == h) return;
    ctx->user_font_hash[slot] = h;
    if (ctx->user_font_desc[slot]) pango_font_description_free(ctx->user_font_desc[slot]);
    ctx->user_font_desc[slot] = NULL;

    BloodUiAssetBytes a;
    if (blood_ui_asset_load(name, name_len, &a)) {
        ctx->user_font_desc[slot] = linux_add_font_bytes(a.data, a.len);
        blood_ui_asset_free(&a);
    }
    if (ctx->user_font_desc[slot]) {
        if (ctx->font_map) g_object_unref(ctx->font_map);
        ctx->font_map = pango_cairo_font_map_new_for_font_type(CAIRO_FONT_TYPE_FT);
    }
    uint32_t n = name_len < 255u ? name_len : 255u;
    memcpy(ctx->user_fonts[slot], name, n);
    ctx->user_fonts[slot][n] = '\0';
}

/* ---- Registered bitmap images (BLOOD_DRAW_REGISTER_IMAGE / BLOOD_DRAW_IMAGE) ---- */

typedef struct BloodPngReader {
    const uint8_t *data;
    uint32_t       len;
    uint32_t       pos;
} BloodPngReader;

#ifdef CAIRO_HAS_PNG_FUNCTIONS
static cairo_status_t blood_png_read_cb(void *closure, unsigned char *out, unsigned int length) {
    BloodPngReader *rd = (BloodPngReader *)closure;
    if (rd->pos + length > rd->len) return CAIRO_STATUS_READ_ERROR;
    memcpy(out, rd->data + rd->pos, length);
    rd->pos += length;
    return CAIRO_STATUS_SUCCESS;
}
#endif

/* Decodes the named PNG asset once per slot. Cairo only reads PNG, so JPEG assets are skipped. */
static void linux_register_image(BloodLinuxCanvasCtx *ctx, uint32_t slot, const uint8_t *name, uint32_t name_len) {
    if (!ctx || !name || name_len == 0u || slot >= BLOOD_IMAGE_MAX_SLOTS) return;
    uint64_t h = blood_ui_asset_name_hash(name, name_len);
    if (ctx->image_hash[slot] == h) return;
    ctx->image_hash[slot] = h;
    if (ctx->images[slot]) {
        cairo_surface_destroy(ctx->images[slot]);
        ctx->images[slot] = NULL;
    }
#ifdef CAIRO_HAS_PNG_FUNCTIONS
    BloodUiAssetBytes a;
    if (!blood_ui_asset_load(name, name_len, &a)) return;
    if (blood_ui_asset_is_png(a.data, a.len)) {
        BloodPngReader rd = { a.data, a.len, 0u };
        cairo_surface_t *surf = cairo_image_surface_create_from_png_stream(blood_png_read_cb, &rd);
        if (surf && cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS) {
            ctx->images[slot] = surf;
        } else if (surf) {
            cairo_surface_destroy(surf);
        }
    }
    blood_ui_asset_free(&a);
#endif
}

static void linux_draw_image(const BloodLinuxCanvasCtx *ctx, cairo_t *cr, const BloodDrawCmdV1 *c) {
    uint32_t slot = c->flags & BLOOD_IMAGE_SLOT_MASK;
    cairo_surface_t *img = ctx ? ctx->images[slot] : NULL;
    if (!img || c->w == 0.0f || c->h == 0.0f) return;

    /* Normalize negative sizes into a positive rect with flipped source coordinates */
    double x = c->x, y = c->y, w = c->w, h = c->h;
    double u0 = c->gx0, v0 = c->gy0, u1 = c->gx1, v1 = c->gy1;
    if (w < 0.0) { x += w; w = -w; double t = u0; u0 = u1; u1 = t; }
    if (h < 0.0) { y += h; h = -h; double t = v0; v0 = v1; v1 = t; }
    double iw = (double)cairo_image_surface_get_width(img);
    double ih = (double)cairo_image_surface_get_height(img);

    /* Pattern matrix maps user space onto image pixels: [x, x+w] -> [u0*iw, u1*iw] */
    cairo_pattern_t *pat = cairo_pattern_create_for_surface(img);
    cairo_matrix_t m;
    double sx = (u1 - u0) * iw / w;
    double sy = (v1 - v0) * ih / h;
    cairo_matrix_init(&m, sx, 0.0, 0.0, sy, u0 * iw - x * sx, v0 * ih - y * sy);
    cairo_pattern_set_matrix(pat, &m);
    cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(pat, (c->flags & BLOOD_IMAGE_NEAREST) ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);

    double r, g, b, a;
    unpack_rgba(c->color0, &r, &g, &b, &a);
    bool coloured = (c->color0 & 0x00FFFFFFu) != 0x00FFFFFFu;

    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    if (!coloured) {
        cairo_set_source(cr, pat);
        cairo_paint_with_alpha(cr, a);
    } else {
        /* Multiply tint: image x colour, then restore the image's own alpha */
        cairo_push_group(cr);
        cairo_set_source(cr, pat);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
        cairo_set_source_rgb(cr, r, g, b);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_DEST_IN);
        cairo_set_source(cr, pat);
        cairo_paint(cr);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, a);
    }
    cairo_restore(cr);
    cairo_pattern_destroy(pat);
}

static void add_rrect_path(cairo_t *cr, double x, double y, double w, double h, double radius, bool bottom_only) {
    if (w <= 0.0 || h <= 0.0) return;
    double r = radius > 0.0 ? radius : 0.0;
    double max_r = (w < h ? w : h) * 0.5;
    if (r > max_r) r = max_r;
    cairo_new_sub_path(cr);
    if (r <= 0.01) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    if (bottom_only) {
        cairo_move_to(cr, x, y);
        cairo_line_to(cr, x + w, y);
        cairo_line_to(cr, x + w, y + h - r);
        cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI * 0.5);
        cairo_line_to(cr, x + r, y + h);
        cairo_arc(cr, x + r, y + h - r, r, M_PI * 0.5, M_PI);
        cairo_close_path(cr);
    } else {
        cairo_arc(cr, x + w - r, y + r, r, -M_PI * 0.5, 0.0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI * 0.5);
        cairo_arc(cr, x + r, y + h - r, r, M_PI * 0.5, M_PI);
        cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
        cairo_close_path(cr);
    }
}

static void set_fill_source(cairo_t *cr, const BloodDrawCmdV1 *c) {
    double r0, g0, b0, a0, r1, g1, b1, a1;
    unpack_rgba(c->color0, &r0, &g0, &b0, &a0);
    if (c->paint_kind == BLOOD_PAINT_LINEAR) {
        unpack_rgba(c->color1, &r1, &g1, &b1, &a1);
        cairo_pattern_t *pat = cairo_pattern_create_linear(c->gx0, c->gy0, c->gx1, c->gy1);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, r0, g0, b0, a0);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, r1, g1, b1, a1);
        cairo_set_source(cr, pat);
        cairo_pattern_destroy(pat);
    } else if (c->paint_kind == BLOOD_PAINT_RADIAL) {
        unpack_rgba(c->color1, &r1, &g1, &b1, &a1);
        double rad0 = c->gx1 > 0.0 ? c->gx1 : 0.0;
        double rad1 = c->gy1 > 0.001 ? c->gy1 : 0.001;
        cairo_pattern_t *pat = cairo_pattern_create_radial(c->gx0, c->gy0, rad0, c->gx0, c->gy0, rad1);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, r0, g0, b0, a0);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, r1, g1, b1, a1);
        cairo_set_source(cr, pat);
        cairo_pattern_destroy(pat);
    } else {
        cairo_set_source_rgba(cr, r0, g0, b0, a0);
    }
}

static void apply_stroke(cairo_t *cr, const BloodDrawCmdV1 *c) {
    double r, g, b, a;
    unpack_rgba(c->color0, &r, &g, &b, &a);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_set_line_width(cr, c->stroke_w);
    cairo_set_line_cap(cr, (c->flags & BLOOD_STROKE_CAP_ROUND) ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
    cairo_set_line_join(cr, (c->flags & BLOOD_STROKE_JOIN_ROUND) ? CAIRO_LINE_JOIN_ROUND : CAIRO_LINE_JOIN_MITER);
    if ((c->flags & BLOOD_STROKE_DASHED) && c->gx0 > 0.001f && c->gy0 > 0.001f) {
        double dashes[2] = { (double)c->gx0, (double)c->gy0 };
        cairo_set_dash(cr, dashes, 2, (double)c->gx1);
    } else {
        cairo_set_dash(cr, NULL, 0, 0.0);
    }
}

static const char *pango_family_for_slot(const BloodLinuxCanvasCtx *ctx, uint32_t slot, PangoWeight *wt, PangoStyle *st) {
    *wt = PANGO_WEIGHT_NORMAL;
    *st = PANGO_STYLE_NORMAL;
    if (ctx && slot >= BLOOD_FONT_USER_0 && slot < BLOOD_FONT_MAX_SLOTS && ctx->user_fonts[slot][0] != '\0') {
        return ctx->user_fonts[slot];
    }
    switch (slot) {
        case BLOOD_FONT_REGULAR:         return "Inter, Sans";
        case BLOOD_FONT_BOLD:            *wt = PANGO_WEIGHT_BOLD; return "Inter, Sans";
        case BLOOD_FONT_WORDMARK:        *wt = PANGO_WEIGHT_BOLD; return "Audiowide, Sans";
        case BLOOD_FONT_MONO:
        case BLOOD_FONT_JBMONO_BOLD:     *wt = PANGO_WEIGHT_BOLD; return "JetBrains Mono, Monospace";
        case BLOOD_FONT_JBMONO_MEDIUM:   *wt = PANGO_WEIGHT_MEDIUM; return "JetBrains Mono, Monospace";
        case BLOOD_FONT_CHAKRA_MEDIUM:   *wt = PANGO_WEIGHT_MEDIUM; return "Chakra Petch, Sans";
        case BLOOD_FONT_CHAKRA_SEMIBOLD: *wt = PANGO_WEIGHT_SEMIBOLD; return "Chakra Petch, Sans";
        case BLOOD_FONT_CHAKRA_BOLD:     *wt = PANGO_WEIGHT_BOLD; return "Chakra Petch, Sans";
        case BLOOD_FONT_CHAKRA_ITALIC:   *wt = PANGO_WEIGHT_BOLD; *st = PANGO_STYLE_ITALIC; return "Chakra Petch, Sans";
        case BLOOD_FONT_VT323:           return "VT323, Monospace";
        default:                         return "Sans";
    }
}

static void add_segments(cairo_t *cr, const BloodPathSegV1 *segs, uint32_t segs_len, uint32_t start, uint32_t count) {
    cairo_new_path(cr);
    if (start >= segs_len) return;
    uint32_t avail = segs_len - start;
    uint32_t end = start + (count < avail ? count : avail);
    for (uint32_t i = start; i < end; ++i) {
        const BloodPathSegV1 *s = &segs[i];
        if (s->verb == BLOOD_PATH_MOVE) cairo_move_to(cr, s->x0, s->y0);
        else if (s->verb == BLOOD_PATH_LINE) cairo_line_to(cr, s->x0, s->y0);
        else if (s->verb == BLOOD_PATH_CUBIC) cairo_curve_to(cr, s->x0, s->y0, s->x1, s->y1, s->x2, s->y2);
        else if (s->verb == BLOOD_PATH_CLOSE) cairo_close_path(cr);
    }
}

void blood_linux_canvas_draw(
    BloodLinuxCanvasCtx  *ctx,
    cairo_t              *cr,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!cr || !cmds) return;

    bool shadow_on = false;
    uint32_t shadow_col = 0u;
    double shadow_dx = 0.0, shadow_dy = 0.0, shadow_blur = 0.0;
    bool has_group[BLOOD_LINUX_GSTATE_MAX];
    double group_alpha[BLOOD_LINUX_GSTATE_MAX];
    memset(has_group, 0, sizeof(has_group));
    for (int gi = 0; gi < BLOOD_LINUX_GSTATE_MAX; ++gi) group_alpha[gi] = 1.0;
    int depth = 0;

    cairo_save(cr);
    for (uint32_t i = 0u; i < cmds_len; ++i) {
        const BloodDrawCmdV1 *c = &cmds[i];
        switch (c->op) {
            case BLOOD_DRAW_SAVE:
                if (depth + 1 < BLOOD_LINUX_GSTATE_MAX) {
                    depth++;
                    has_group[depth] = false;
                    group_alpha[depth] = 1.0;
                    cairo_save(cr);
                }
                break;
            case BLOOD_DRAW_RESTORE:
                if (has_group[depth]) {
                    cairo_pop_group_to_source(cr);
                    cairo_paint_with_alpha(cr, group_alpha[depth]);
                    has_group[depth] = false;
                    group_alpha[depth] = 1.0;
                }
                if (depth > 0) {
                    depth--;
                    cairo_restore(cr);
                }
                break;
            case BLOOD_DRAW_TRANSLATE:
                cairo_translate(cr, (double)c->x, (double)c->y);
                break;
            case BLOOD_DRAW_ROTATE:
                cairo_rotate(cr, (double)c->x);
                break;
            case BLOOD_DRAW_SCALE:
                cairo_scale(cr, (double)c->x, (double)c->y);
                break;
            case BLOOD_DRAW_SET_OPACITY: {
                if (has_group[depth]) {
                    cairo_pop_group_to_source(cr);
                    cairo_paint_with_alpha(cr, group_alpha[depth]);
                    has_group[depth] = false;
                    group_alpha[depth] = 1.0;
                }
                double alpha = (double)c->x;
                if (alpha < 0.0) alpha = 0.0;
                if (alpha > 1.0) alpha = 1.0;
                if (alpha < 0.999) {
                    cairo_push_group(cr);
                    has_group[depth] = true;
                    group_alpha[depth] = alpha;
                }
                break;
            }
            case BLOOD_DRAW_REGISTER_FONT:
                if (ctx && text && c->u1 > 0u && c->u0 <= text_len && c->u1 <= text_len - c->u0) {
                    linux_register_font(ctx, c->flags & 0x0Fu, text + c->u0, c->u1);
                }
                break;
            case BLOOD_DRAW_REGISTER_IMAGE:
                if (ctx && text && c->u1 > 0u && c->u0 <= text_len && c->u1 <= text_len - c->u0) {
                    linux_register_image(ctx, c->flags & BLOOD_IMAGE_SLOT_MASK, text + c->u0, c->u1);
                }
                break;
            case BLOOD_DRAW_IMAGE:
                linux_draw_image(ctx, cr, c);
                break;
            case BLOOD_DRAW_FILL_PATTERN:
                if (c->w > 0.0f && c->h > 0.0f) {
                    cairo_save(cr);
                    add_rrect_path(cr, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0);
                    cairo_clip(cr);
                    if (((c->color1 >> 24u) & 0xFFu) > 0u) {
                        double br, bg, bb, ba;
                        unpack_rgba(c->color1, &br, &bg, &bb, &ba);
                        cairo_set_source_rgba(cr, br, bg, bb, ba);
                        cairo_rectangle(cr, c->x, c->y, c->w, c->h);
                        cairo_fill(cr);
                    }
                    if (((c->color0 >> 24u) & 0xFFu) > 0u) {
                        double fr, fg, fb, fa;
                        unpack_rgba(c->color0, &fr, &fg, &fb, &fa);
                        cairo_set_source_rgba(cr, fr, fg, fb, fa);
                        double sp = (c->gx0 >= 2.0f) ? (double)c->gx0 : 4.0;
                        double lw = (c->stroke_w > 0.05f) ? (double)c->stroke_w : 1.0;
                        cairo_set_line_width(cr, lw);
                        cairo_set_dash(cr, NULL, 0, 0.0);
                        if (c->u0 == BLOOD_PATTERN_SCANLINES) {
                            cairo_new_path(cr);
                            for (double py = c->y + sp * 0.5; py < c->y + c->h; py += sp) {
                                cairo_move_to(cr, c->x, py);
                                cairo_line_to(cr, c->x + c->w, py);
                            }
                            cairo_stroke(cr);
                        } else if (c->u0 == BLOOD_PATTERN_DIAGONAL || c->u0 == BLOOD_PATTERN_CROSSHATCH) {
                            cairo_new_path(cr);
                            for (double d = -c->h; d < c->w + c->h; d += sp) {
                                cairo_move_to(cr, c->x + d, c->y + c->h);
                                cairo_line_to(cr, c->x + d + c->h, c->y);
                            }
                            if (c->u0 == BLOOD_PATTERN_CROSSHATCH) {
                                for (double d = -c->h; d < c->w + c->h; d += sp) {
                                    cairo_move_to(cr, c->x + d, c->y);
                                    cairo_line_to(cr, c->x + d + c->h, c->y + c->h);
                                }
                            }
                            cairo_stroke(cr);
                        } else if (c->u0 == BLOOD_PATTERN_DOTS) {
                            double dr = sp * 0.16;
                            if (dr < 0.75) dr = 0.75;
                            if (dr > 2.0)  dr = 2.0;
                            for (double py = c->y + sp * 0.5; py < c->y + c->h; py += sp) {
                                for (double px = c->x + sp * 0.5; px < c->x + c->w; px += sp) {
                                    cairo_new_sub_path(cr);
                                    cairo_arc(cr, px, py, dr, 0.0, M_PI * 2.0);
                                }
                            }
                            cairo_fill(cr);
                        }
                    }
                    cairo_restore(cr);
                }
                break;
            case BLOOD_DRAW_SET_SHADOW:
                shadow_on   = (((c->color0 >> 24u) & 0xFFu) > 0u);
                shadow_col  = c->color0;
                shadow_dx   = c->gx0;
                shadow_dy   = c->gy0;
                shadow_blur = c->radius;
                break;
            case BLOOD_DRAW_CLEAR_SHADOW:
                shadow_on = false;
                break;
            case BLOOD_DRAW_CLIP_RRECT:
                add_rrect_path(cr, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0);
                cairo_clip(cr);
                break;
            case BLOOD_DRAW_FILL_RRECT:
                if (shadow_on) {
                    double sr, sg, sb, sa;
                    unpack_rgba(shadow_col, &sr, &sg, &sb, &sa);
                    double pad = shadow_blur * 0.35;
                    add_rrect_path(cr, c->x + shadow_dx - pad, c->y + shadow_dy - pad,
                                   c->w + pad * 2.0, c->h + pad * 2.0, c->radius + pad,
                                   (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0);
                    cairo_set_source_rgba(cr, sr, sg, sb, sa * 0.45);
                    cairo_fill(cr);
                }
                add_rrect_path(cr, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0);
                set_fill_source(cr, c);
                cairo_fill(cr);
                break;
            case BLOOD_DRAW_STROKE_RRECT:
                add_rrect_path(cr, c->x, c->y, c->w, c->h, c->radius, (c->flags & BLOOD_RRECT_BOTTOM_ONLY) != 0);
                apply_stroke(cr, c);
                cairo_stroke(cr);
                break;
            case BLOOD_DRAW_FILL_CIRCLE:
                if (shadow_on) {
                    double sr, sg, sb, sa;
                    unpack_rgba(shadow_col, &sr, &sg, &sb, &sa);
                    cairo_new_sub_path(cr);
                    cairo_arc(cr, c->x + shadow_dx, c->y + shadow_dy, c->w + shadow_blur * 0.35, 0.0, M_PI * 2.0);
                    cairo_set_source_rgba(cr, sr, sg, sb, sa * 0.45);
                    cairo_fill(cr);
                }
                cairo_new_sub_path(cr);
                cairo_arc(cr, c->x, c->y, c->w > 0.0 ? c->w : 0.0, 0.0, M_PI * 2.0);
                set_fill_source(cr, c);
                cairo_fill(cr);
                break;
            case BLOOD_DRAW_STROKE_CIRCLE:
                cairo_new_sub_path(cr);
                cairo_arc(cr, c->x, c->y, c->w > 0.0 ? c->w : 0.0, 0.0, M_PI * 2.0);
                apply_stroke(cr, c);
                cairo_stroke(cr);
                break;
            case BLOOD_DRAW_LINE:
                cairo_new_path(cr);
                cairo_move_to(cr, c->x, c->y);
                cairo_line_to(cr, c->w, c->h);
                apply_stroke(cr, c);
                cairo_stroke(cr);
                break;
            case BLOOD_DRAW_ARC:
                cairo_new_path(cr);
                cairo_arc(cr, c->x, c->y, c->w > 0.0 ? c->w : 0.0, c->h, c->radius);
                apply_stroke(cr, c);
                cairo_stroke(cr);
                break;
            case BLOOD_DRAW_FILL_PATH:
                if (segs) {
                    add_segments(cr, segs, segs_len, c->u0, c->u1);
                    set_fill_source(cr, c);
                    cairo_fill(cr);
                }
                break;
            case BLOOD_DRAW_STROKE_PATH:
                if (segs) {
                    add_segments(cr, segs, segs_len, c->u0, c->u1);
                    apply_stroke(cr, c);
                    cairo_stroke(cr);
                }
                break;
            case BLOOD_DRAW_TEXT:
                if (text && c->u1 > 0u && c->u0 <= text_len && c->u1 <= text_len - c->u0) {
                    uint32_t slot   = c->flags & 0x0Fu;
                    uint32_t alignH = (c->flags >> 4u) & 0x0Fu;
                    uint32_t alignV = (c->flags >> 8u) & 0x0Fu;
                    PangoWeight wt = PANGO_WEIGHT_NORMAL;
                    PangoStyle st = PANGO_STYLE_NORMAL;
                    const char *fam = pango_family_for_slot(ctx, slot, &wt, &st);

                    PangoLayout *layout = NULL;
                    bool from_file = ctx && ctx->font_map && ctx->user_font_desc[slot];
                    if (from_file) {
                        PangoContext *pc = pango_font_map_create_context(ctx->font_map);
                        pango_cairo_update_context(cr, pc);
                        /* Unrounded advances: texts are as wide as `measure_text` says, also when rotated. */
                        cairo_font_options_t *fo = cairo_font_options_create();
                        cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
                        cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
                        pango_cairo_context_set_font_options(pc, fo);
                        cairo_font_options_destroy(fo);
#if PANGO_VERSION_CHECK(1, 44, 0)
                        pango_context_set_round_glyph_positions(pc, FALSE);
#endif
                        layout = pango_layout_new(pc);
                        g_object_unref(pc);
                    } else {
                        layout = pango_cairo_create_layout(cr);
                    }
                    PangoFontDescription *desc = from_file
                        ? pango_font_description_copy(ctx->user_font_desc[slot]) : pango_font_description_new();
                    if (!from_file) {
                        pango_font_description_set_family(desc, fam);
                        pango_font_description_set_weight(desc, wt);
                        pango_font_description_set_style(desc, st);
                    }
                    pango_font_description_set_absolute_size(desc, (double)(c->w > 1.0f ? c->w : 12.0f) * PANGO_SCALE);
                    pango_layout_set_font_description(layout, desc);
                    pango_layout_set_text(layout, (const char *)(text + c->u0), (int)c->u1);

                    if (c->h > 0.001f) {
                        PangoAttrList *attrs = pango_attr_list_new();
                        pango_attr_list_insert(attrs, pango_attr_letter_spacing_new((int)(c->h * PANGO_SCALE)));
                        pango_layout_set_attributes(layout, attrs);
                        pango_attr_list_unref(attrs);
                    }

                    int lw = 0, lh = 0;
                    pango_layout_get_pixel_size(layout, &lw, &lh);
                    double dx = c->x;
                    double dy = c->y;
                    if (alignH == BLOOD_ALIGN_CENTER) dx -= (double)lw * 0.5;
                    else if (alignH == BLOOD_ALIGN_RIGHT) dx -= (double)lw;
                    if (alignV == BLOOD_VALIGN_MIDDLE) dy -= (double)lh * 0.5;
                    else if (alignV == BLOOD_VALIGN_BOTTOM) dy -= (double)lh;

                    double r, g, b, a;
                    unpack_rgba(c->color0, &r, &g, &b, &a);
                    cairo_set_source_rgba(cr, r, g, b, a);
                    cairo_move_to(cr, dx, dy);
                    pango_cairo_show_layout(cr, layout);

                    pango_font_description_free(desc);
                    g_object_unref(layout);
                }
                break;
            default:
                break;
        }
    }
    while (depth >= 0) {
        if (has_group[depth]) {
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr, group_alpha[depth]);
            has_group[depth] = false;
        }
        if (depth > 0) cairo_restore(cr);
        depth--;
    }
    cairo_restore(cr);
}

int blood_linux_canvas_write_png(
    BloodLinuxCanvasCtx  *ctx,
    const char           *path,
    uint32_t              logical_w,
    uint32_t              logical_h,
    float                 scale,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!path || logical_w == 0u || logical_h == 0u) return 1;
    if (scale < 1.0f) scale = 1.0f;
    int pw = (int)(logical_w * scale + 0.5f);
    int ph = (int)(logical_h * scale + 0.5f);
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) return 1;
    cairo_t *cr = cairo_create(surf);
    cairo_scale(cr, scale, scale);
    blood_linux_canvas_draw(ctx, cr, cmds, cmds_len, segs, segs_len, text, text_len);
    cairo_destroy(cr);
    cairo_status_t st = cairo_surface_write_to_png(surf, path);
    cairo_surface_destroy(surf);
    return (st == CAIRO_STATUS_SUCCESS) ? 0 : 1;
}

#endif /* __linux__ */

#if defined(__linux__)

#include "blood_ui_linux.h"

#include <pango/pangocairo.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

struct BloodLinuxCanvasCtx {
    int dummy;
};

BloodLinuxCanvasCtx *blood_linux_canvas_create(void) {
    return (BloodLinuxCanvasCtx *)calloc(1, sizeof(BloodLinuxCanvasCtx));
}

void blood_linux_canvas_destroy(BloodLinuxCanvasCtx *ctx) {
    free(ctx);
}

static inline void unpack_rgba(uint32_t c, double *r, double *g, double *b, double *a) {
    *r = (double)(c & 0xFFu) / 255.0;
    *g = (double)((c >> 8u) & 0xFFu) / 255.0;
    *b = (double)((c >> 16u) & 0xFFu) / 255.0;
    *a = (double)((c >> 24u) & 0xFFu) / 255.0;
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

static const char *pango_family_for_slot(uint32_t slot, PangoWeight *wt, PangoStyle *st) {
    *wt = PANGO_WEIGHT_NORMAL;
    *st = PANGO_STYLE_NORMAL;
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
    uint32_t end = start + count;
    if (end > segs_len) end = segs_len;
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
    (void)ctx;
    if (!cr || !cmds) return;

    bool shadow_on = false;
    uint32_t shadow_col = 0u;
    double shadow_dx = 0.0, shadow_dy = 0.0, shadow_blur = 0.0;

    cairo_save(cr);
    for (uint32_t i = 0u; i < cmds_len; ++i) {
        const BloodDrawCmdV1 *c = &cmds[i];
        switch (c->op) {
            case BLOOD_DRAW_SAVE:
                cairo_save(cr);
                break;
            case BLOOD_DRAW_RESTORE:
                cairo_restore(cr);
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
                if (text && c->u1 > 0u && c->u0 + c->u1 <= text_len) {
                    uint32_t slot   = c->flags & 0x0Fu;
                    uint32_t alignH = (c->flags >> 4u) & 0x0Fu;
                    uint32_t alignV = (c->flags >> 8u) & 0x0Fu;
                    PangoWeight wt = PANGO_WEIGHT_NORMAL;
                    PangoStyle st = PANGO_STYLE_NORMAL;
                    const char *fam = pango_family_for_slot(slot, &wt, &st);

                    PangoLayout *layout = pango_cairo_create_layout(cr);
                    PangoFontDescription *desc = pango_font_description_new();
                    pango_font_description_set_family(desc, fam);
                    pango_font_description_set_weight(desc, wt);
                    pango_font_description_set_style(desc, st);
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

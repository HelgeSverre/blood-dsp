#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "blood_ui_win32.h"

#include <windows.h>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

struct BloodWinCanvasCtx {
    ID2D1Factory      *d2d_factory;
    IDWriteFactory    *dwrite_factory;
    IDWriteTextFormat *base_formats[BLOOD_FONT_MAX_SLOTS];
    std::wstring       user_fonts[BLOOD_FONT_MAX_SLOTS];
};

static inline D2D1_COLOR_F unpack_d2d_color(uint32_t c) {
    return D2D1::ColorF(
        (float)(c & 0xFFu) / 255.0f,
        (float)((c >> 8u) & 0xFFu) / 255.0f,
        (float)((c >> 16u) & 0xFFu) / 255.0f,
        (float)((c >> 24u) & 0xFFu) / 255.0f
    );
}

static void font_spec_for_slot(
    const BloodWinCanvasCtx *ctx,
    uint32_t slot,
    const wchar_t **out_family,
    DWRITE_FONT_WEIGHT *out_weight,
    DWRITE_FONT_STYLE *out_style
) {
    *out_family = L"Segoe UI";
    *out_weight = DWRITE_FONT_WEIGHT_REGULAR;
    *out_style  = DWRITE_FONT_STYLE_NORMAL;
    if (ctx && slot >= BLOOD_FONT_USER_0 && slot < BLOOD_FONT_MAX_SLOTS && !ctx->user_fonts[slot].empty()) {
        *out_family = ctx->user_fonts[slot].c_str();
        return;
    }
    switch (slot) {
        case BLOOD_FONT_REGULAR:
            *out_family = L"Segoe UI";
            *out_weight = DWRITE_FONT_WEIGHT_REGULAR;
            break;
        case BLOOD_FONT_BOLD:
            *out_family = L"Segoe UI";
            *out_weight = DWRITE_FONT_WEIGHT_BOLD;
            break;
        case BLOOD_FONT_WORDMARK:
            *out_family = L"Audiowide";
            *out_weight = DWRITE_FONT_WEIGHT_BOLD;
            break;
        case BLOOD_FONT_MONO:
        case BLOOD_FONT_JBMONO_BOLD:
            *out_family = L"Consolas";
            *out_weight = DWRITE_FONT_WEIGHT_BOLD;
            break;
        case BLOOD_FONT_JBMONO_MEDIUM:
            *out_family = L"Consolas";
            *out_weight = DWRITE_FONT_WEIGHT_MEDIUM;
            break;
        case BLOOD_FONT_CHAKRA_MEDIUM:
            *out_family = L"Chakra Petch";
            *out_weight = DWRITE_FONT_WEIGHT_MEDIUM;
            break;
        case BLOOD_FONT_CHAKRA_SEMIBOLD:
            *out_family = L"Chakra Petch";
            *out_weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
            break;
        case BLOOD_FONT_CHAKRA_BOLD:
            *out_family = L"Chakra Petch";
            *out_weight = DWRITE_FONT_WEIGHT_BOLD;
            break;
        case BLOOD_FONT_CHAKRA_ITALIC:
            *out_family = L"Chakra Petch";
            *out_weight = DWRITE_FONT_WEIGHT_BOLD;
            *out_style  = DWRITE_FONT_STYLE_ITALIC;
            break;
        case BLOOD_FONT_VT323:
            *out_family = L"Consolas";
            *out_weight = DWRITE_FONT_WEIGHT_REGULAR;
            break;
        default:
            break;
    }
}

BloodWinCanvasCtx *blood_win_canvas_create(void) {
    BloodWinCanvasCtx *ctx = new BloodWinCanvasCtx();
    ctx->d2d_factory = nullptr;
    ctx->dwrite_factory = nullptr;
    for (uint32_t i = 0u; i < BLOOD_FONT_MAX_SLOTS; ++i) {
        ctx->base_formats[i] = nullptr;
    }
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &ctx->d2d_factory);
    DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&ctx->dwrite_factory)
    );
    return ctx;
}

void blood_win_canvas_destroy(BloodWinCanvasCtx *ctx) {
    if (!ctx) return;
    for (uint32_t i = 0u; i < BLOOD_FONT_MAX_SLOTS; ++i) {
        if (ctx->base_formats[i]) {
            ctx->base_formats[i]->Release();
            ctx->base_formats[i] = nullptr;
        }
    }
    if (ctx->dwrite_factory) ctx->dwrite_factory->Release();
    if (ctx->d2d_factory) ctx->d2d_factory->Release();
    delete ctx;
}

ID2D1Factory *blood_win_canvas_d2d_factory(BloodWinCanvasCtx *ctx) {
    return ctx ? ctx->d2d_factory : nullptr;
}

static ID2D1Brush *create_fill_brush(ID2D1RenderTarget *rt, const BloodDrawCmdV1 &c) {
    if (c.paint_kind == BLOOD_PAINT_LINEAR) {
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, unpack_d2d_color(c.color0) },
            { 1.0f, unpack_d2d_color(c.color1) },
        };
        ID2D1GradientStopCollection *col = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &col)) && col) {
            ID2D1LinearGradientBrush *br = nullptr;
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props =
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(c.gx0, c.gy0), D2D1::Point2F(c.gx1, c.gy1));
            rt->CreateLinearGradientBrush(props, col, &br);
            col->Release();
            return br;
        }
    } else if (c.paint_kind == BLOOD_PAINT_RADIAL) {
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, unpack_d2d_color(c.color0) },
            { 1.0f, unpack_d2d_color(c.color1) },
        };
        ID2D1GradientStopCollection *col = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &col)) && col) {
            ID2D1RadialGradientBrush *br = nullptr;
            float r1 = (c.gy1 > 0.001f) ? c.gy1 : 1.0f;
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props =
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(c.gx0, c.gy0), D2D1::Point2F(0.0f, 0.0f), r1, r1);
            rt->CreateRadialGradientBrush(props, col, &br);
            col->Release();
            return br;
        }
    }
    ID2D1SolidColorBrush *solid = nullptr;
    rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &solid);
    return solid;
}

static ID2D1StrokeStyle *create_stroke_style(ID2D1Factory *fac, const BloodDrawCmdV1 &c) {
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties();
    props.startCap = (c.flags & BLOOD_STROKE_CAP_ROUND) ? D2D1_CAP_STYLE_ROUND : D2D1_CAP_STYLE_FLAT;
    props.endCap   = props.startCap;
    props.dashCap  = props.startCap;
    props.lineJoin = (c.flags & BLOOD_STROKE_JOIN_ROUND) ? D2D1_LINE_JOIN_ROUND : D2D1_LINE_JOIN_MITER;
    ID2D1StrokeStyle *style = nullptr;
    if ((c.flags & BLOOD_STROKE_DASHED) && c.gx0 > 0.001f && c.gy0 > 0.001f && c.stroke_w > 0.001f) {
        props.dashStyle = D2D1_DASH_STYLE_CUSTOM;
        props.dashOffset = c.gx1 / c.stroke_w;
        float dashes[2] = { c.gx0 / c.stroke_w, c.gy0 / c.stroke_w };
        fac->CreateStrokeStyle(props, dashes, 2, &style);
    } else {
        fac->CreateStrokeStyle(props, nullptr, 0, &style);
    }
    return style;
}

static ID2D1PathGeometry *build_bottom_rrect_geom(
    ID2D1Factory *fac, float x, float y, float w, float h, float r
) {
    if (w <= 0.0f || h <= 0.0f) return nullptr;
    float mr = (w < h ? w : h) * 0.5f;
    if (r > mr) r = mr;
    if (r < 0.0f) r = 0.0f;
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(x + w, y));
        sink->AddLine(D2D1::Point2F(x + w, y + h - r));
        if (r > 0.01f) {
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(x + w - r, y + h), D2D1::SizeF(r, r), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        }
        sink->AddLine(D2D1::Point2F(x + r, y + h));
        if (r > 0.01f) {
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(x, y + h - r), D2D1::SizeF(r, r), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        sink->Release();
    }
    return geo;
}

static ID2D1PathGeometry *build_segs_geom(
    ID2D1Factory *fac, const BloodPathSegV1 *segs, uint32_t segs_len, uint32_t start, uint32_t count, bool filled
) {
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (FAILED(geo->Open(&sink)) || !sink) {
        geo->Release();
        return nullptr;
    }
    bool in_fig = false;
    uint32_t end = start + count;
    if (end > segs_len) end = segs_len;
    for (uint32_t i = start; i < end; ++i) {
        const BloodPathSegV1 &s = segs[i];
        if (s.verb == BLOOD_PATH_MOVE) {
            if (in_fig) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(
                D2D1::Point2F(s.x0, s.y0),
                filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW
            );
            in_fig = true;
        } else if (s.verb == BLOOD_PATH_LINE && in_fig) {
            sink->AddLine(D2D1::Point2F(s.x0, s.y0));
        } else if (s.verb == BLOOD_PATH_CUBIC && in_fig) {
            sink->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(s.x0, s.y0),
                D2D1::Point2F(s.x1, s.y1),
                D2D1::Point2F(s.x2, s.y2)
            ));
        } else if (s.verb == BLOOD_PATH_CLOSE && in_fig) {
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            in_fig = false;
        }
    }
    if (in_fig) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    return geo;
}

static ID2D1PathGeometry *build_arc_geom(ID2D1Factory *fac, float cx, float cy, float r, float a0, float a1) {
    if (r <= 0.0f) return nullptr;
    float sweep = a1 - a0;
    if (std::fabs(sweep) < 1e-5f) return nullptr;
    if (sweep >= 6.2830f) sweep = 6.2830f;
    if (sweep <= -6.2830f) sweep = -6.2830f;
    float end_a = a0 + sweep;
    ID2D1PathGeometry *geo = nullptr;
    if (FAILED(fac->CreatePathGeometry(&geo)) || !geo) return nullptr;
    ID2D1GeometrySink *sink = nullptr;
    if (SUCCEEDED(geo->Open(&sink)) && sink) {
        D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * r, cy + std::sin(a0) * r);
        D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(end_a) * r, cy + std::sin(end_a) * r);
        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc(D2D1::ArcSegment(
            p1,
            D2D1::SizeF(r, r),
            0.0f,
            sweep >= 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
            std::fabs(sweep) > 3.14159265f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL
        ));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
    }
    return geo;
}

void blood_win_canvas_draw(
    BloodWinCanvasCtx    *ctx,
    ID2D1RenderTarget    *rt,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t        *text, uint32_t text_len
) {
    if (!ctx || !rt || !ctx->d2d_factory) return;

    struct State {
        bool has_clip;
        bool has_opacity;
        bool shadow_on;
        uint32_t shadow_col;
        float shadow_dx;
        float shadow_dy;
        float shadow_blur;
        D2D1::Matrix3x2F transform;
    };
    D2D1_MATRIX_3X2_F base_transform;
    rt->GetTransform(&base_transform);
    std::vector<State> stack;
    State cur = { false, false, false, 0u, 0.0f, 0.0f, 0.0f, D2D1::Matrix3x2F::Identity() };
    cur.transform = *reinterpret_cast<const D2D1::Matrix3x2F *>(&base_transform);

    for (uint32_t i = 0u; i < cmds_len; ++i) {
        const BloodDrawCmdV1 &c = cmds[i];
        switch (c.op) {
            case BLOOD_DRAW_SAVE:
                stack.push_back(cur);
                cur.has_clip = false;
                cur.has_opacity = false;
                break;
            case BLOOD_DRAW_RESTORE:
                if (cur.has_opacity) rt->PopLayer();
                if (cur.has_clip) rt->PopLayer();
                if (!stack.empty()) {
                    cur = stack.back();
                    stack.pop_back();
                    rt->SetTransform(cur.transform);
                }
                break;
            case BLOOD_DRAW_TRANSLATE:
                cur.transform = D2D1::Matrix3x2F::Translation(c.x, c.y) * cur.transform;
                rt->SetTransform(cur.transform);
                break;
            case BLOOD_DRAW_ROTATE:
                cur.transform = D2D1::Matrix3x2F::Rotation(c.x * 57.2957795f) * cur.transform;
                rt->SetTransform(cur.transform);
                break;
            case BLOOD_DRAW_SCALE:
                cur.transform = D2D1::Matrix3x2F::Scale(c.x, c.y) * cur.transform;
                rt->SetTransform(cur.transform);
                break;
            case BLOOD_DRAW_SET_OPACITY: {
                if (cur.has_opacity) {
                    rt->PopLayer();
                    cur.has_opacity = false;
                }
                float alpha = c.x;
                if (alpha < 0.0f) alpha = 0.0f;
                if (alpha > 1.0f) alpha = 1.0f;
                if (alpha < 0.999f) {
                    rt->PushLayer(
                        D2D1::LayerParameters(
                            D2D1::InfiniteRect(),
                            nullptr,
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                            D2D1::IdentityMatrix(),
                            alpha
                        ),
                        nullptr
                    );
                    cur.has_opacity = true;
                }
                break;
            }
            case BLOOD_DRAW_REGISTER_FONT: {
                uint32_t slot = c.flags & 0x0Fu;
                if (slot >= BLOOD_FONT_USER_0 && slot < BLOOD_FONT_MAX_SLOTS
                    && text && c.u1 > 0u && c.u0 + c.u1 <= text_len) {
                    int wlen = MultiByteToWideChar(
                        CP_UTF8, 0, reinterpret_cast<const char *>(text + c.u0), (int)c.u1, nullptr, 0
                    );
                    if (wlen > 0) {
                        std::wstring ws((size_t)wlen, L'\0');
                        MultiByteToWideChar(
                            CP_UTF8, 0, reinterpret_cast<const char *>(text + c.u0), (int)c.u1, &ws[0], wlen
                        );
                        AddFontResourceExW(ws.c_str(), FR_PRIVATE, nullptr);
                        ctx->user_fonts[slot] = ws;
                    }
                }
                break;
            }
            case BLOOD_DRAW_FILL_PATTERN: {
                if (c.w <= 0.0f || c.h <= 0.0f) break;
                ID2D1RoundedRectangleGeometry *rg = nullptr;
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), c.radius, c.radius
                );
                if (SUCCEEDED(ctx->d2d_factory->CreateRoundedRectangleGeometry(rr, &rg)) && rg) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), rg), nullptr);
                    if (((c.color1 >> 24u) & 0xFFu) > 0u) {
                        ID2D1SolidColorBrush *bgbr = nullptr;
                        if (SUCCEEDED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color1), &bgbr)) && bgbr) {
                            rt->FillRectangle(D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), bgbr);
                            bgbr->Release();
                        }
                    }
                    if (((c.color0 >> 24u) & 0xFFu) > 0u) {
                        ID2D1SolidColorBrush *fgbr = nullptr;
                        if (SUCCEEDED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &fgbr)) && fgbr) {
                            float sp = (c.gx0 >= 2.0f) ? c.gx0 : 4.0f;
                            float lw = (c.stroke_w > 0.05f) ? c.stroke_w : 1.0f;
                            if (c.u0 == BLOOD_PATTERN_SCANLINES) {
                                for (float py = c.y + sp * 0.5f; py < c.y + c.h; py += sp) {
                                    rt->DrawLine(D2D1::Point2F(c.x, py), D2D1::Point2F(c.x + c.w, py), fgbr, lw);
                                }
                            } else if (c.u0 == BLOOD_PATTERN_DIAGONAL || c.u0 == BLOOD_PATTERN_CROSSHATCH) {
                                for (float d = -c.h; d < c.w + c.h; d += sp) {
                                    rt->DrawLine(D2D1::Point2F(c.x + d, c.y + c.h),
                                                 D2D1::Point2F(c.x + d + c.h, c.y), fgbr, lw);
                                }
                                if (c.u0 == BLOOD_PATTERN_CROSSHATCH) {
                                    for (float d = -c.h; d < c.w + c.h; d += sp) {
                                        rt->DrawLine(D2D1::Point2F(c.x + d, c.y),
                                                     D2D1::Point2F(c.x + d + c.h, c.y + c.h), fgbr, lw);
                                    }
                                }
                            } else if (c.u0 == BLOOD_PATTERN_DOTS) {
                                float dr = sp * 0.16f;
                                if (dr < 0.75f) dr = 0.75f;
                                if (dr > 2.0f)  dr = 2.0f;
                                for (float py = c.y + sp * 0.5f; py < c.y + c.h; py += sp) {
                                    for (float px = c.x + sp * 0.5f; px < c.x + c.w; px += sp) {
                                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, py), dr, dr), fgbr);
                                    }
                                }
                            }
                            fgbr->Release();
                        }
                    }
                    rt->PopLayer();
                    rg->Release();
                }
                break;
            }
            case BLOOD_DRAW_SET_SHADOW:
                cur.shadow_on   = (((c.color0 >> 24u) & 0xFFu) > 0u);
                cur.shadow_col  = c.color0;
                cur.shadow_dx   = c.gx0;
                cur.shadow_dy   = c.gy0;
                cur.shadow_blur = c.radius;
                break;
            case BLOOD_DRAW_CLEAR_SHADOW:
                cur.shadow_on = false;
                break;
            case BLOOD_DRAW_CLIP_RRECT: {
                ID2D1RoundedRectangleGeometry *rg = nullptr;
                D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), c.radius, c.radius
                );
                if (SUCCEEDED(ctx->d2d_factory->CreateRoundedRectangleGeometry(rr, &rg)) && rg) {
                    if (cur.has_clip) rt->PopLayer();
                    rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), rg), nullptr);
                    cur.has_clip = true;
                    rg->Release();
                }
                break;
            }
            case BLOOD_DRAW_FILL_RRECT: {
                ID2D1Brush *br = create_fill_brush(rt, c);
                if (!br) break;
                if (c.flags & BLOOD_RRECT_BOTTOM_ONLY) {
                    ID2D1PathGeometry *geo = build_bottom_rrect_geom(ctx->d2d_factory, c.x, c.y, c.w, c.h, c.radius);
                    if (geo) {
                        rt->FillGeometry(geo, br);
                        geo->Release();
                    }
                } else {
                    if (cur.shadow_on) {
                        ID2D1SolidColorBrush *sbr = nullptr;
                        D2D1_COLOR_F sc = unpack_d2d_color(cur.shadow_col);
                        sc.a *= 0.45f;
                        if (SUCCEEDED(rt->CreateSolidColorBrush(sc, &sbr)) && sbr) {
                            float pad = cur.shadow_blur * 0.35f;
                            D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(
                                D2D1::RectF(c.x + cur.shadow_dx - pad, c.y + cur.shadow_dy - pad,
                                            c.x + c.w + cur.shadow_dx + pad, c.y + c.h + cur.shadow_dy + pad),
                                c.radius + pad, c.radius + pad
                            );
                            rt->FillRoundedRectangle(srr, sbr);
                            sbr->Release();
                        }
                    }
                    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                        D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), c.radius, c.radius
                    );
                    rt->FillRoundedRectangle(rr, br);
                }
                br->Release();
                break;
            }
            case BLOOD_DRAW_STROKE_RRECT: {
                ID2D1SolidColorBrush *br = nullptr;
                if (FAILED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) || !br) break;
                ID2D1StrokeStyle *st = create_stroke_style(ctx->d2d_factory, c);
                if (c.flags & BLOOD_RRECT_BOTTOM_ONLY) {
                    ID2D1PathGeometry *geo = build_bottom_rrect_geom(ctx->d2d_factory, c.x, c.y, c.w, c.h, c.radius);
                    if (geo) { rt->DrawGeometry(geo, br, c.stroke_w, st); geo->Release(); }
                } else {
                    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                        D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), c.radius, c.radius
                    );
                    rt->DrawRoundedRectangle(rr, br, c.stroke_w, st);
                }
                if (st) st->Release();
                br->Release();
                break;
            }
            case BLOOD_DRAW_FILL_CIRCLE: {
                ID2D1Brush *br = create_fill_brush(rt, c);
                if (!br) break;
                if (cur.shadow_on) {
                    ID2D1SolidColorBrush *sbr = nullptr;
                    D2D1_COLOR_F sc = unpack_d2d_color(cur.shadow_col);
                    sc.a *= 0.45f;
                    if (SUCCEEDED(rt->CreateSolidColorBrush(sc, &sbr)) && sbr) {
                        float sr = c.w + cur.shadow_blur * 0.35f;
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c.x + cur.shadow_dx, c.y + cur.shadow_dy), sr, sr), sbr);
                        sbr->Release();
                    }
                }
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(c.x, c.y), c.w, c.w), br);
                br->Release();
                break;
            }
            case BLOOD_DRAW_STROKE_CIRCLE: {
                ID2D1SolidColorBrush *br = nullptr;
                if (FAILED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) || !br) break;
                ID2D1StrokeStyle *st = create_stroke_style(ctx->d2d_factory, c);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(c.x, c.y), c.w, c.w), br, c.stroke_w, st);
                if (st) st->Release();
                br->Release();
                break;
            }
            case BLOOD_DRAW_LINE: {
                ID2D1SolidColorBrush *br = nullptr;
                if (FAILED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) || !br) break;
                ID2D1StrokeStyle *st = create_stroke_style(ctx->d2d_factory, c);
                rt->DrawLine(D2D1::Point2F(c.x, c.y), D2D1::Point2F(c.w, c.h), br, c.stroke_w, st);
                if (st) st->Release();
                br->Release();
                break;
            }
            case BLOOD_DRAW_ARC: {
                ID2D1PathGeometry *geo = build_arc_geom(ctx->d2d_factory, c.x, c.y, c.w, c.h, c.radius);
                if (!geo) break;
                ID2D1SolidColorBrush *br = nullptr;
                if (SUCCEEDED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) && br) {
                    ID2D1StrokeStyle *st = create_stroke_style(ctx->d2d_factory, c);
                    rt->DrawGeometry(geo, br, c.stroke_w, st);
                    if (st) st->Release();
                    br->Release();
                }
                geo->Release();
                break;
            }
            case BLOOD_DRAW_FILL_PATH:
            case BLOOD_DRAW_STROKE_PATH: {
                bool filled = (c.op == BLOOD_DRAW_FILL_PATH);
                ID2D1PathGeometry *geo = build_segs_geom(ctx->d2d_factory, segs, segs_len, c.u0, c.u1, filled);
                if (!geo) break;
                if (filled) {
                    ID2D1Brush *br = create_fill_brush(rt, c);
                    if (br) { rt->FillGeometry(geo, br); br->Release(); }
                } else {
                    ID2D1SolidColorBrush *br = nullptr;
                    if (SUCCEEDED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) && br) {
                        ID2D1StrokeStyle *st = create_stroke_style(ctx->d2d_factory, c);
                        rt->DrawGeometry(geo, br, c.stroke_w, st);
                        if (st) st->Release();
                        br->Release();
                    }
                }
                geo->Release();
                break;
            }
            case BLOOD_DRAW_TEXT: {
                if (!ctx->dwrite_factory || !text || c.u1 == 0u || c.u0 + c.u1 > text_len) break;
                int wlen = MultiByteToWideChar(
                    CP_UTF8, 0, reinterpret_cast<const char *>(text + c.u0), (int)c.u1, nullptr, 0
                );
                if (wlen <= 0) break;
                std::wstring ws((size_t)wlen, L'\0');
                MultiByteToWideChar(
                    CP_UTF8, 0, reinterpret_cast<const char *>(text + c.u0), (int)c.u1, &ws[0], wlen
                );
                uint32_t slot   = c.flags & 0x0Fu;
                uint32_t alignH = (c.flags >> 4u) & 0x0Fu;
                uint32_t alignV = (c.flags >> 8u) & 0x0Fu;
                const wchar_t *fam = L"Segoe UI";
                DWRITE_FONT_WEIGHT wt = DWRITE_FONT_WEIGHT_REGULAR;
                DWRITE_FONT_STYLE st = DWRITE_FONT_STYLE_NORMAL;
                font_spec_for_slot(ctx, slot, &fam, &wt, &st);

                IDWriteTextFormat *fmt = nullptr;
                float font_sz = (c.w > 1.0f) ? c.w : 12.0f;
                if (SUCCEEDED(ctx->dwrite_factory->CreateTextFormat(
                        fam, nullptr, wt, st, DWRITE_FONT_STRETCH_NORMAL, font_sz, L"en-US", &fmt)) && fmt) {
                    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    IDWriteTextLayout *layout = nullptr;
                    if (SUCCEEDED(ctx->dwrite_factory->CreateTextLayout(
                            ws.c_str(), (UINT32)ws.size(), fmt, 4096.0f, 512.0f, &layout)) && layout) {
                        DWRITE_TEXT_METRICS tm;
                        layout->GetMetrics(&tm);
                        float dx = c.x;
                        float dy = c.y;
                        if (alignH == BLOOD_ALIGN_CENTER) dx -= tm.widthIncludingTrailingWhitespace * 0.5f;
                        else if (alignH == BLOOD_ALIGN_RIGHT) dx -= tm.widthIncludingTrailingWhitespace;
                        if (alignV == BLOOD_VALIGN_MIDDLE) dy -= tm.height * 0.5f;
                        else if (alignV == BLOOD_VALIGN_BOTTOM) dy -= tm.height;

                        ID2D1SolidColorBrush *br = nullptr;
                        if (SUCCEEDED(rt->CreateSolidColorBrush(unpack_d2d_color(c.color0), &br)) && br) {
                            rt->DrawTextLayout(D2D1::Point2F(dx, dy), layout, br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                            br->Release();
                        }
                        layout->Release();
                    }
                    fmt->Release();
                }
                break;
            }
            default:
                break;
        }
    }

    while (!stack.empty()) {
        if (cur.has_opacity) rt->PopLayer();
        if (cur.has_clip) rt->PopLayer();
        cur = stack.back();
        stack.pop_back();
    }
    if (cur.has_opacity) rt->PopLayer();
    if (cur.has_clip) rt->PopLayer();
    rt->SetTransform(base_transform);
}

#endif /* _WIN32 */

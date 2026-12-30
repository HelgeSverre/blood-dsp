#ifndef BLOOD_UI_CG_IMAGE_H
#define BLOOD_UI_CG_IMAGE_H

/*
 * Blood DSP — CoreGraphics implementation of `BLOOD_DRAW_REGISTER_IMAGE` / `BLOOD_DRAW_IMAGE`,
 * shared by the macOS (`blood_ui_macos.m`) and iOS (`BloodAuv3View_iOS.mm`) canvas backends.
 * The including unit defines `BLOOD_PLUGIN_ASSETS_IMPLEMENTATION` first (see blood_ui_assets.h).
 */

#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include "blood_ui_assets.h"

typedef struct BloodCgImageSet {
    CGImageRef images[BLOOD_IMAGE_MAX_SLOTS];
    uint64_t   hashes[BLOOD_IMAGE_MAX_SLOTS];
} BloodCgImageSet;

static inline void blood_cg_image_set_release(BloodCgImageSet *set) {
    for (uint32_t i = 0u; i < BLOOD_IMAGE_MAX_SLOTS; ++i) {
        if (set->images[i]) CGImageRelease(set->images[i]);
        set->images[i] = NULL;
        set->hashes[i] = 0u;
    }
}

static inline void blood_cg_image_bytes_release_cb(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)data);
}

/* Decodes a PNG/JPEG asset (embedded, file path, or `$BLOOD_DSP_ASSET_DIR/<name>`) into a
 * CGImage. Returns NULL when missing or not an image; caller must CGImageRelease. */
static inline CGImageRef blood_cg_decode_image_asset(const uint8_t *name, uint32_t name_len) {
    BloodUiAssetBytes a;
    if (!blood_ui_asset_load(name, name_len, &a)) return NULL;
    bool png = blood_ui_asset_is_png(a.data, a.len);
    bool jpg = blood_ui_asset_is_jpeg(a.data, a.len);
    if (!png && !jpg) {
        blood_ui_asset_free(&a);
        return NULL;
    }
    /* File-backed bytes move into the provider; embedded bytes are static. */
    CGDataProviderRef dp = CGDataProviderCreateWithData(
        NULL, a.data, (size_t)a.len, a.owned ? blood_cg_image_bytes_release_cb : NULL
    );
    if (!dp) {
        blood_ui_asset_free(&a);
        return NULL;
    }
    CGImageRef img = png
        ? CGImageCreateWithPNGDataProvider(dp, NULL, true, kCGRenderingIntentDefault)
        : CGImageCreateWithJPEGDataProvider(dp, NULL, true, kCGRenderingIntentDefault);
    CGDataProviderRelease(dp);
    return img;
}

static inline void blood_cg_image_register(BloodCgImageSet *set, uint32_t slot, const uint8_t *name, uint32_t name_len) {
    if (!set || !name || name_len == 0u || slot >= BLOOD_IMAGE_MAX_SLOTS) return;
    uint64_t h = blood_ui_asset_name_hash(name, name_len);
    if (set->hashes[slot] == h) return;
    if (set->images[slot]) CGImageRelease(set->images[slot]);
    set->images[slot] = blood_cg_decode_image_asset(name, name_len);
    set->hashes[slot] = h;
}

/* Executes one `BLOOD_DRAW_IMAGE` command in a Y-down (flipped) CoreGraphics context. */
static inline void blood_cg_image_draw(const BloodCgImageSet *set, CGContextRef ctx, const BloodDrawCmdV1 *c) {
    uint32_t slot = c->flags & BLOOD_IMAGE_SLOT_MASK;
    CGImageRef img = set->images[slot];
    if (!img || c->w == 0.0f || c->h == 0.0f) return;

    /* Normalize negative sizes into a positive rect with flipped source coordinates */
    float x = c->x, y = c->y, w = c->w, h = c->h;
    float u0 = c->gx0, v0 = c->gy0, u1 = c->gx1, v1 = c->gy1;
    if (w < 0.0f) { x += w; w = -w; float t = u0; u0 = u1; u1 = t; }
    if (h < 0.0f) { y += h; h = -h; float t = v0; v0 = v1; v1 = t; }
    bool flip_x = u1 < u0;
    bool flip_y = v1 < v0;

    /* Optional normalized source sub-rect */
    CGImageRef sub = NULL;
    bool full = (fminf(u0, u1) == 0.0f && fminf(v0, v1) == 0.0f && fmaxf(u0, u1) == 1.0f && fmaxf(v0, v1) == 1.0f);
    if (!full) {
        CGFloat iw = (CGFloat)CGImageGetWidth(img), ih = (CGFloat)CGImageGetHeight(img);
        CGFloat ux0 = fminf(u0, u1), ux1 = fmaxf(u0, u1);
        CGFloat uy0 = fminf(v0, v1), uy1 = fmaxf(v0, v1);
        sub = CGImageCreateWithImageInRect(img, CGRectMake(ux0 * iw, uy0 * ih, (ux1 - ux0) * iw, (uy1 - uy0) * ih));
        if (!sub) return;
        img = sub;
    }

    uint32_t tint = c->color0;
    CGFloat r = (CGFloat)(tint & 0xFFu) / 255.0;
    CGFloat g = (CGFloat)((tint >> 8) & 0xFFu) / 255.0;
    CGFloat b = (CGFloat)((tint >> 16) & 0xFFu) / 255.0;
    CGFloat a = (CGFloat)((tint >> 24) & 0xFFu) / 255.0;
    bool coloured = (tint & 0x00FFFFFFu) != 0x00FFFFFFu;
    CGRect unit = CGRectMake(0.0, 0.0, 1.0, 1.0);

    CGContextSaveGState(ctx);
    /* Map the unit square onto the destination rect. CoreGraphics images are Y-up, so the
     * unflipped case mirrors vertically. */
    CGContextTranslateCTM(ctx, (CGFloat)(flip_x ? x + w : x), (CGFloat)(flip_y ? y : y + h));
    CGContextScaleCTM(ctx, (CGFloat)(flip_x ? -w : w), (CGFloat)(flip_y ? h : -h));
    CGContextSetInterpolationQuality(
        ctx, (c->flags & BLOOD_IMAGE_NEAREST) ? kCGInterpolationNone : kCGInterpolationMedium
    );
    if (a < 0.999) CGContextSetAlpha(ctx, a);
    if (!coloured) {
        CGContextDrawImage(ctx, unit, img);
    } else {
        /* Multiply tint: image x colour, then restore the image's own alpha */
        CGContextBeginTransparencyLayerWithRect(ctx, unit, NULL);
        CGContextSetAlpha(ctx, 1.0);
        CGContextDrawImage(ctx, unit, img);
        CGContextSetBlendMode(ctx, kCGBlendModeMultiply);
        CGContextSetRGBFillColor(ctx, r, g, b, 1.0);
        CGContextFillRect(ctx, unit);
        CGContextSetBlendMode(ctx, kCGBlendModeDestinationIn);
        CGContextDrawImage(ctx, unit, img);
        CGContextEndTransparencyLayer(ctx);
    }
    CGContextRestoreGState(ctx);
    if (sub) CGImageRelease(sub);
}

#endif /* BLOOD_UI_CG_IMAGE_H */

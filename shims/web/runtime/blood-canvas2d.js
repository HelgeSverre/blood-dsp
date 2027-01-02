/**
 * Blood DSP — HTML5 Canvas2D Decoder & Interactive Host for Tier-2 `BloodDrawCmdV1`
 *
 * Executes the exact same pure-Blood (`caps: []`) `Canvas2D` vector stream rendered on
 * macOS by CoreGraphics + CoreText (`shims/ui_native/blood_ui_macos.m`) inside any
 * browser at native `devicePixelRatio` sharpness — zero framework dependencies.
 *
 * Features:
 *   - Pixel-faithful Canvas2D replay of all 14 `BloodDrawOpV1` opcodes (incl. shadows, dashes, paths, gradients)
 *   - Live bidirectional parameter sync (`blood_dsp_v1_param_get` / `blood_dsp_v1_param_set`) -> `AudioWorklet`
 *   - Hardware MIDI / SysEx & `.syx` import/export bridge (`blood_dsp_v1_hw_*`) for WebMIDI editors
 *   - Clean `AbortController` listener lifecycle so hot-switching plugins leaks zero listeners
 *
 * Binary ABI (`shims/include/blood_dsp_ui_v1.h`, little-endian wasm32):
 *   - BloodDrawCmdV1: 72 bytes (18 x 32-bit slots)
 *   - BloodPathSegV1: 28 bytes (7 x 32-bit slots)
 */

export const BLOOD_DRAW_SAVE          = 0;
export const BLOOD_DRAW_RESTORE       = 1;
export const BLOOD_DRAW_CLIP_RRECT    = 2;
export const BLOOD_DRAW_FILL_RRECT    = 3;
export const BLOOD_DRAW_STROKE_RRECT  = 4;
export const BLOOD_DRAW_FILL_CIRCLE   = 5;
export const BLOOD_DRAW_STROKE_CIRCLE = 6;
export const BLOOD_DRAW_LINE          = 7;
export const BLOOD_DRAW_ARC           = 8;
export const BLOOD_DRAW_FILL_PATH     = 9;
export const BLOOD_DRAW_STROKE_PATH   = 10;
export const BLOOD_DRAW_TEXT          = 11;
export const BLOOD_DRAW_SET_SHADOW    = 12;
export const BLOOD_DRAW_CLEAR_SHADOW  = 13;
export const BLOOD_DRAW_TRANSLATE     = 14;
export const BLOOD_DRAW_ROTATE        = 15;
export const BLOOD_DRAW_SCALE         = 16;
export const BLOOD_DRAW_SET_OPACITY   = 17;
export const BLOOD_DRAW_FILL_PATTERN  = 18;
export const BLOOD_DRAW_REGISTER_FONT = 19;
export const BLOOD_DRAW_REGISTER_IMAGE = 20;
export const BLOOD_DRAW_IMAGE          = 21;

export const BLOOD_IMAGE_MAX_SLOTS = 64;
export const BLOOD_IMAGE_SLOT_MASK = 0x3f;
export const BLOOD_IMAGE_NEAREST   = 1 << 8;

export const BLOOD_PATTERN_SCANLINES  = 0;
export const BLOOD_PATTERN_DIAGONAL   = 1;
export const BLOOD_PATTERN_DOTS       = 2;
export const BLOOD_PATTERN_CROSSHATCH = 3;

export const BLOOD_PAINT_SOLID  = 0;
export const BLOOD_PAINT_LINEAR = 1;
export const BLOOD_PAINT_RADIAL = 2;

export const BLOOD_PATH_MOVE  = 0;
export const BLOOD_PATH_LINE  = 1;
export const BLOOD_PATH_CUBIC = 2;
export const BLOOD_PATH_CLOSE = 3;

export const BLOOD_STROKE_CAP_ROUND  = 1 << 0;
export const BLOOD_STROKE_JOIN_ROUND = 1 << 1;
export const BLOOD_STROKE_DASHED     = 1 << 2;
export const BLOOD_RRECT_BOTTOM_ONLY = 1 << 4;

export const BLOOD_PTR_DOWN         = 0;
export const BLOOD_PTR_DRAG         = 1;
export const BLOOD_PTR_UP           = 2;
export const BLOOD_PTR_MOVE         = 3;
export const BLOOD_PTR_SCROLL       = 4;
export const BLOOD_PTR_RIGHT_DOWN   = 5;
export const BLOOD_PTR_DOUBLE_CLICK = 6;
export const BLOOD_PTR_LEAVE        = 7;

export const BLOOD_KEY_CHAR      = 0;
export const BLOOD_KEY_BACKSPACE = 1;
export const BLOOD_KEY_ENTER     = 2;
export const BLOOD_KEY_ESCAPE    = 3;
export const BLOOD_KEY_UP        = 4;
export const BLOOD_KEY_DOWN      = 5;
export const BLOOD_KEY_LEFT      = 6;
export const BLOOD_KEY_RIGHT     = 7;
export const BLOOD_KEY_TAB       = 8;
export const BLOOD_KEY_DELETE    = 9;
export const BLOOD_KEY_HOME      = 10;
export const BLOOD_KEY_END       = 11;

export const BLOOD_FILE_ACTION_NONE        = 0;
export const BLOOD_FILE_ACTION_IMPORT_SYX  = 1;
export const BLOOD_FILE_ACTION_EXPORT_SYX  = 2;
export const BLOOD_FILE_ACTION_BACKUP_BANK = 3;

export const CMD_BYTES = 72;
export const SEG_BYTES = 28;

const CURSOR_CSS = ["default", "pointer", "ns-resize", "ew-resize", "crosshair"];

// 'BloodInter' is only an alias: the pages load ui-regular and ui-bold under it, which are Chakra
// Petch Regular and SemiBold. Inter itself is not shipped.
const FONT_SLOTS = [
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" },
  { weight: "700", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" },
  { weight: "400", style: "",       family: "'BloodWordmark', 'Audiowide', 'Inter', sans-serif" },
  { weight: "700", style: "",       family: "'BloodMono', 'JetBrains Mono', ui-monospace, Menlo, monospace" },
  { weight: "500", style: "",       family: "'BloodChakra', 'Chakra Petch', system-ui, sans-serif" },
  { weight: "600", style: "",       family: "'BloodChakra', 'Chakra Petch', system-ui, sans-serif" },
  { weight: "700", style: "",       family: "'BloodChakra', 'Chakra Petch', system-ui, sans-serif" },
  { weight: "700", style: "italic", family: "'BloodChakra', 'Chakra Petch', system-ui, sans-serif" },
  { weight: "500", style: "",       family: "'BloodMono', 'JetBrains Mono', ui-monospace, monospace" },
  { weight: "700", style: "",       family: "'BloodMono', 'JetBrains Mono', ui-monospace, monospace" },
  { weight: "400", style: "",       family: "'BloodVT323', 'VT323', ui-monospace, monospace" },
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" }, // USER_0 (11)
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" }, // USER_1 (12)
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" }, // USER_2 (13)
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" }, // USER_3 (14)
  { weight: "400", style: "",       family: "'BloodInter', 'Inter', system-ui, sans-serif" }, // slot 15
];

function drawPatternRect(ctx, x, y, w, h, radius, bottomOnly, fgColor, bgColor, patternKind, spacing, lineW) {
  if (w <= 0 || h <= 0) return;
  const sp = Math.max(2, spacing || 4);
  const lw = Math.max(0.5, lineW || 1);
  ctx.save();
  addRoundedRectPath(ctx, x, y, w, h, radius, bottomOnly);
  if (((bgColor >>> 24) & 0xff) > 0) {
    ctx.fillStyle = rgbaCss(bgColor);
    ctx.fill();
  }
  ctx.clip();
  ctx.strokeStyle = rgbaCss(fgColor);
  ctx.fillStyle = rgbaCss(fgColor);
  ctx.lineWidth = lw;
  if (patternKind === BLOOD_PATTERN_SCANLINES) {
    ctx.beginPath();
    for (let py = y + sp * 0.5; py < y + h + sp; py += sp) {
      ctx.moveTo(x, py);
      ctx.lineTo(x + w, py);
    }
    ctx.stroke();
  } else if (patternKind === BLOOD_PATTERN_DIAGONAL || patternKind === BLOOD_PATTERN_CROSSHATCH) {
    ctx.beginPath();
    for (let d = -h; d < w + h; d += sp) {
      ctx.moveTo(x + d, y);
      ctx.lineTo(x + d + h, y + h);
      if (patternKind === BLOOD_PATTERN_CROSSHATCH) {
        ctx.moveTo(x + d + h, y);
        ctx.lineTo(x + d, y + h);
      }
    }
    ctx.stroke();
  } else if (patternKind === BLOOD_PATTERN_DOTS) {
    const r = Math.max(0.5, lw * 0.5);
    for (let py = y + sp * 0.5; py < y + h; py += sp) {
      for (let px = x + sp * 0.5; px < x + w; px += sp) {
        ctx.beginPath();
        ctx.arc(px, py, r, 0, Math.PI * 2);
        ctx.fill();
      }
    }
  }
  ctx.restore();
}

const UTF8_DECODER = new TextDecoder("utf-8");
const UTF8_ENCODER = new TextEncoder();
const RGBA_CACHE = new Map();

function rgbaCss(packed) {
  const key = packed >>> 0;
  let css = RGBA_CACHE.get(key);
  if (css !== undefined) return css;
  const r = key & 0xff;
  const g = (key >>> 8) & 0xff;
  const b = (key >>> 16) & 0xff;
  const a = ((key >>> 24) & 0xff) / 255;
  css = `rgba(${r},${g},${b},${a.toFixed(4)})`;
  if (RGBA_CACHE.size < 1024) RGBA_CACHE.set(key, css);
  return css;
}

function addRoundedRectPath(ctx, x, y, w, h, radius, bottomOnly) {
  if (w <= 0 || h <= 0) return;
  let r = radius > 0 ? radius : 0;
  const maxR = Math.min(w, h) * 0.5;
  if (r > maxR) r = maxR;
  ctx.beginPath();
  if (r <= 0.01) {
    ctx.rect(x, y, w, h);
    return;
  }
  if (bottomOnly) {
    ctx.moveTo(x, y);
    ctx.lineTo(x + w, y);
    ctx.lineTo(x + w, y + h - r);
    ctx.arcTo(x + w, y + h, x + w - r, y + h, r);
    ctx.lineTo(x + r, y + h);
    ctx.arcTo(x, y + h, x, y + h - r, r);
    ctx.closePath();
  } else {
    ctx.moveTo(x + r, y);
    ctx.arcTo(x + w, y, x + w, y + h, r);
    ctx.arcTo(x + w, y + h, x, y + h, r);
    ctx.arcTo(x, y + h, x, y, r);
    ctx.arcTo(x, y, x + w, y, r);
    ctx.closePath();
  }
}

function addSegmentsPath(ctx, segView, segsLen, start, count) {
  ctx.beginPath();
  const end = Math.min(start + count, segsLen);
  for (let i = start; i < end; i++) {
    const off = i * SEG_BYTES;
    const verb = segView.getUint32(off, true);
    const x0 = segView.getFloat32(off + 4, true);
    const y0 = segView.getFloat32(off + 8, true);
    if (verb === BLOOD_PATH_MOVE) {
      ctx.moveTo(x0, y0);
    } else if (verb === BLOOD_PATH_LINE) {
      ctx.lineTo(x0, y0);
    } else if (verb === BLOOD_PATH_CUBIC) {
      const x1 = segView.getFloat32(off + 12, true);
      const y1 = segView.getFloat32(off + 16, true);
      const x2 = segView.getFloat32(off + 20, true);
      const y2 = segView.getFloat32(off + 24, true);
      ctx.bezierCurveTo(x0, y0, x1, y1, x2, y2);
    } else if (verb === BLOOD_PATH_CLOSE) {
      ctx.closePath();
    }
  }
}

function fillStyleForCmd(ctx, paintKind, c0, c1, gx0, gy0, gx1, gy1) {
  if (paintKind === BLOOD_PAINT_SOLID) {
    return rgbaCss(c0);
  }
  if (paintKind === BLOOD_PAINT_LINEAR) {
    const g = ctx.createLinearGradient(gx0, gy0, gx1, gy1);
    g.addColorStop(0, rgbaCss(c0));
    g.addColorStop(1, rgbaCss(c1));
    return g;
  }
  if (paintKind === BLOOD_PAINT_RADIAL) {
    const r0 = gx1 > 0 ? gx1 : 0;
    const r1 = gy1 > 0 ? gy1 : 0.001;
    const g = ctx.createRadialGradient(gx0, gy0, r0, gx0, gy0, r1);
    g.addColorStop(0, rgbaCss(c0));
    g.addColorStop(1, rgbaCss(c1));
    return g;
  }
  return rgbaCss(c0);
}

const NO_DASH = [];

/** Sets the stroke state. Returns true when it set a dash, which the caller clears after stroking. */
function applyStrokeStyle(ctx, flags, c0, strokeW, gx0, gy0, gx1) {
  ctx.strokeStyle = rgbaCss(c0);
  ctx.lineWidth = strokeW;
  ctx.lineCap = (flags & BLOOD_STROKE_CAP_ROUND) ? "round" : "butt";
  ctx.lineJoin = (flags & BLOOD_STROKE_JOIN_ROUND) ? "round" : "miter";
  if ((flags & BLOOD_STROKE_DASHED) && gx0 > 0.001 && gy0 > 0.001) {
    ctx.setLineDash([gx0, gy0]);
    ctx.lineDashOffset = gx1 || 0;
    return true;
  }
  return false;
}

function clearDash(ctx) {
  ctx.setLineDash(NO_DASH);
  ctx.lineDashOffset = 0;
}

/** The CSS font string of a slot at a size, cached on the slot (a re-registered slot is a new object). */
function fontCss(f, size) {
  if (!f.css) f.css = new Map();
  let css = f.css.get(size);
  if (css === undefined) {
    css = `${f.style ? f.style + " " : ""}${f.weight} ${size}px ${f.family}`;
    if (f.css.size < 256) f.css.set(size, css);
  }
  return css;
}

function drawTextCmd(ctx, flags, c0, x, y, size, tracking, str) {
  if (!str) return;
  const slot = flags & 0x0f;
  const alignH = (flags >>> 4) & 0x0f;
  const alignV = (flags >>> 8) & 0x0f;
  const f = FONT_SLOTS[slot < FONT_SLOTS.length ? slot : 0];
  ctx.font = fontCss(f, size);
  ctx.fillStyle = rgbaCss(c0);
  ctx.textBaseline = alignV === 1 ? "top" : (alignV === 2 ? "bottom" : "middle");

  const hasLetterSpacing = typeof ctx.letterSpacing === "string";
  if (hasLetterSpacing) {
    ctx.textAlign = alignH === 1 ? "center" : (alignH === 2 ? "right" : "left");
    if (tracking > 0.001) {
      // Only text draws touch letter spacing, so it is reset here and is "0px" everywhere else.
      ctx.letterSpacing = `${tracking}px`;
      ctx.fillText(str, x, y);
      ctx.letterSpacing = "0px";
    } else {
      ctx.fillText(str, x, y);
    }
    return;
  }

  if (tracking <= 0.001) {
    ctx.textAlign = alignH === 1 ? "center" : (alignH === 2 ? "right" : "left");
    ctx.fillText(str, x, y);
    return;
  }

  const chars = Array.from(str);
  let totalW = 0;
  const widths = chars.map((ch) => {
    const w = ctx.measureText(ch).width;
    totalW += w;
    return w;
  });
  totalW += tracking * Math.max(0, chars.length - 1);
  let cx = x;
  if (alignH === 1) cx -= totalW * 0.5;
  else if (alignH === 2) cx -= totalW;
  ctx.textAlign = "left";
  for (let i = 0; i < chars.length; i++) {
    ctx.fillText(chars[i], cx, y);
    cx += widths[i] + tracking;
  }
}

// ---------------------------------------------------------------------------
// Registered bitmap images (BLOOD_DRAW_REGISTER_IMAGE / BLOOD_DRAW_IMAGE)
// ---------------------------------------------------------------------------

const IMAGE_SLOTS = new Array(BLOOD_IMAGE_MAX_SLOTS).fill(null);
const IMAGE_TINT_CACHE = 4;
let imageAssetBaseUrl = "";
let imagesVersion = 0;

/**
 * Sets the URL that image and font asset names (the `"assets"` paths from `plugin.json`) are resolved
 * against. Absolute and `data:` / `blob:` names are used as they are.
 */
export function setBloodAssetBaseUrl(url) {
  imageAssetBaseUrl = url ? String(url) : "";
}

/** Increments each time an image or a font finishes loading, so hosts know to repaint. */
export function bloodImagesVersion() {
  return imagesVersion;
}

function resolveAssetUrl(name) {
  if (/^(?:[a-z][a-z0-9+.-]*:|\/)/i.test(name) || !imageAssetBaseUrl) return name;
  return imageAssetBaseUrl.replace(/\/?$/, "/") + name;
}

function registerImage(slot, name) {
  const url = resolveAssetUrl(name);
  const cur = IMAGE_SLOTS[slot];
  if (cur && cur.url === url) return;
  const entry = { name, url, img: null, tints: [] };
  IMAGE_SLOTS[slot] = entry;
  if (typeof Image === "undefined") return;
  const img = new Image();
  img.decoding = "async";
  img.onload = () => {
    if (IMAGE_SLOTS[slot] === entry) {
      entry.img = img;
      imagesVersion++;
    }
  };
  img.src = url;
}

const FONT_FILES = new Map();

/**
 * The CSS family of a registered font name. A font file (an asset of the plugin) is loaded once
 * under a family of its own; until it arrives, and if it fails, the fallback families are used.
 */
function registeredFontFamily(name) {
  if (!/\.(?:ttf|otf|woff2?)$/i.test(name) || typeof FontFace === "undefined" || typeof document === "undefined") return name;
  const url = resolveAssetUrl(name);
  let family = FONT_FILES.get(url);
  if (family === undefined) {
    family = `BloodAsset${FONT_FILES.size}`;
    FONT_FILES.set(url, family);
    const face = new FontFace(family, `url(${JSON.stringify(url)})`);
    face.load().then(() => {
      document.fonts.add(face);
      imagesVersion++;
    }, () => console.warn(`[blood-dsp] font not loaded: ${url}`));
  }
  return family;
}

/** Returns the image multiplied by `rgb` (0xBBGGRR), baked into a cached offscreen canvas. */
function tintedImage(entry, rgb) {
  for (const t of entry.tints) {
    if (t.rgb === rgb) return t.canvas;
  }
  const w = entry.img.naturalWidth, h = entry.img.naturalHeight;
  const canvas = typeof OffscreenCanvas !== "undefined"
    ? new OffscreenCanvas(w, h)
    : Object.assign(document.createElement("canvas"), { width: w, height: h });
  const tc = canvas.getContext("2d");
  tc.drawImage(entry.img, 0, 0);
  tc.globalCompositeOperation = "multiply";
  tc.fillStyle = `rgb(${rgb & 0xff}, ${(rgb >>> 8) & 0xff}, ${(rgb >>> 16) & 0xff})`;
  tc.fillRect(0, 0, w, h);
  tc.globalCompositeOperation = "destination-in";
  tc.drawImage(entry.img, 0, 0);
  if (entry.tints.length >= IMAGE_TINT_CACHE) entry.tints.shift();
  entry.tints.push({ rgb, canvas });
  return canvas;
}

function drawImageCmd(ctx, flags, color0, x, y, w, h, u0, v0, u1, v1) {
  const entry = IMAGE_SLOTS[flags & BLOOD_IMAGE_SLOT_MASK];
  if (!entry || !entry.img || w === 0 || h === 0) return;
  const iw = entry.img.naturalWidth, ih = entry.img.naturalHeight;
  if (iw === 0 || ih === 0) return;

  // Normalize negative sizes into a positive rect with flipped source coordinates
  if (w < 0) { x += w; w = -w; [u0, u1] = [u1, u0]; }
  if (h < 0) { y += h; h = -h; [v0, v1] = [v1, v0]; }
  const flipX = u1 < u0, flipY = v1 < v0;
  const su0 = Math.min(u0, u1), su1 = Math.max(u0, u1);
  const sv0 = Math.min(v0, v1), sv1 = Math.max(v0, v1);

  const rgb = color0 & 0x00ffffff;
  const alpha = ((color0 >>> 24) & 0xff) / 255;
  const src = rgb === 0x00ffffff ? entry.img : tintedImage(entry, rgb);

  ctx.save();
  ctx.globalAlpha *= alpha;
  ctx.imageSmoothingEnabled = (flags & BLOOD_IMAGE_NEAREST) === 0;
  ctx.imageSmoothingQuality = "high";
  if (flipX || flipY) {
    ctx.translate(x + w * 0.5, y + h * 0.5);
    ctx.scale(flipX ? -1 : 1, flipY ? -1 : 1);
    ctx.translate(-(x + w * 0.5), -(y + h * 0.5));
  }
  ctx.drawImage(src, su0 * iw, sv0 * ih, (su1 - su0) * iw, (sv1 - sv0) * ih, x, y, w, h);
  ctx.restore();
}

/**
 * Replays a `BloodDrawCmdV1` command stream directly from WASM linear memory onto a 2D context.
 */
export function renderBloodCanvas2D(ctx, memoryBuffer, cmdsPtr, cmdsLen, segsPtr, segsLen, textPtr, textLen) {
  const cmdView = new DataView(memoryBuffer, cmdsPtr, cmdsLen * CMD_BYTES);
  const segView = segsLen > 0 ? new DataView(memoryBuffer, segsPtr, segsLen * SEG_BYTES) : null;
  const textBytes = textLen > 0 ? new Uint8Array(memoryBuffer, textPtr, textLen) : null;

  ctx.save();
  for (let i = 0; i < cmdsLen; i++) {
    const o = i * CMD_BYTES;
    const op        = cmdView.getUint32(o + 0, true);
    const paintKind = cmdView.getUint32(o + 4, true);
    const flags     = cmdView.getUint32(o + 8, true);
    const color0    = cmdView.getUint32(o + 12, true);
    const color1    = cmdView.getUint32(o + 16, true);
    const u0        = cmdView.getUint32(o + 20, true);
    const u1        = cmdView.getUint32(o + 24, true);
    const x         = cmdView.getFloat32(o + 32, true);
    const y         = cmdView.getFloat32(o + 36, true);
    const w         = cmdView.getFloat32(o + 40, true);
    const h         = cmdView.getFloat32(o + 44, true);
    const radius    = cmdView.getFloat32(o + 48, true);
    const strokeW   = cmdView.getFloat32(o + 52, true);
    const gx0       = cmdView.getFloat32(o + 56, true);
    const gy0       = cmdView.getFloat32(o + 60, true);
    const gx1       = cmdView.getFloat32(o + 64, true);
    const gy1       = cmdView.getFloat32(o + 68, true);

    switch (op) {
      case BLOOD_DRAW_SAVE:
        ctx.save();
        break;
      case BLOOD_DRAW_RESTORE:
        ctx.restore();
        break;
      case BLOOD_DRAW_SET_SHADOW: {
        const alpha = (color0 >>> 24) & 0xff;
        if (alpha === 0) {
          ctx.shadowColor = "transparent";
          ctx.shadowBlur = 0;
          ctx.shadowOffsetX = 0;
          ctx.shadowOffsetY = 0;
        } else {
          ctx.shadowColor = rgbaCss(color0);
          ctx.shadowOffsetX = gx0;
          ctx.shadowOffsetY = gy0;
          ctx.shadowBlur = radius > 0 ? radius : 0;
        }
        break;
      }
      case BLOOD_DRAW_CLEAR_SHADOW:
        ctx.shadowColor = "transparent";
        ctx.shadowBlur = 0;
        ctx.shadowOffsetX = 0;
        ctx.shadowOffsetY = 0;
        break;
      case BLOOD_DRAW_CLIP_RRECT:
        addRoundedRectPath(ctx, x, y, w, h, radius, (flags & BLOOD_RRECT_BOTTOM_ONLY) !== 0);
        ctx.clip();
        break;
      case BLOOD_DRAW_FILL_RRECT:
        addRoundedRectPath(ctx, x, y, w, h, radius, (flags & BLOOD_RRECT_BOTTOM_ONLY) !== 0);
        ctx.fillStyle = fillStyleForCmd(ctx, paintKind, color0, color1, gx0, gy0, gx1, gy1);
        ctx.fill();
        break;
      case BLOOD_DRAW_STROKE_RRECT:
        addRoundedRectPath(ctx, x, y, w, h, radius, (flags & BLOOD_RRECT_BOTTOM_ONLY) !== 0);
        if (applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1)) { ctx.stroke(); clearDash(ctx); } else ctx.stroke();
        break;
      case BLOOD_DRAW_FILL_CIRCLE:
        ctx.beginPath();
        ctx.arc(x, y, Math.max(0, w), 0, Math.PI * 2);
        ctx.fillStyle = fillStyleForCmd(ctx, paintKind, color0, color1, gx0, gy0, gx1, gy1);
        ctx.fill();
        break;
      case BLOOD_DRAW_STROKE_CIRCLE:
        ctx.beginPath();
        ctx.arc(x, y, Math.max(0, w), 0, Math.PI * 2);
        if (applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1)) { ctx.stroke(); clearDash(ctx); } else ctx.stroke();
        break;
      case BLOOD_DRAW_LINE:
        ctx.beginPath();
        ctx.moveTo(x, y);
        ctx.lineTo(w, h);
        if (applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1)) { ctx.stroke(); clearDash(ctx); } else ctx.stroke();
        break;
      case BLOOD_DRAW_ARC:
        ctx.beginPath();
        ctx.arc(x, y, Math.max(0, w), h, radius, false);
        if (applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1)) { ctx.stroke(); clearDash(ctx); } else ctx.stroke();
        break;
      case BLOOD_DRAW_FILL_PATH:
        if (segView) {
          addSegmentsPath(ctx, segView, segsLen, u0, u1);
          ctx.fillStyle = fillStyleForCmd(ctx, paintKind, color0, color1, gx0, gy0, gx1, gy1);
          ctx.fill();
        }
        break;
      case BLOOD_DRAW_STROKE_PATH:
        if (segView) {
          addSegmentsPath(ctx, segView, segsLen, u0, u1);
          if (applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1)) { ctx.stroke(); clearDash(ctx); } else ctx.stroke();
        }
        break;
      case BLOOD_DRAW_TEXT:
        if (textBytes && u1 > 0 && u0 + u1 <= textLen) {
          const str = UTF8_DECODER.decode(textBytes.subarray(u0, u0 + u1));
          drawTextCmd(ctx, flags, color0, x, y, w, h, str);
        }
        break;
      case BLOOD_DRAW_TRANSLATE:
        ctx.translate(x, y);
        break;
      case BLOOD_DRAW_ROTATE:
        ctx.rotate(x);
        break;
      case BLOOD_DRAW_SCALE:
        ctx.scale(x, y);
        break;
      case BLOOD_DRAW_SET_OPACITY: {
        const a = Math.max(0, Math.min(1, x));
        ctx.globalAlpha = ctx.globalAlpha * a;
        break;
      }
      case BLOOD_DRAW_FILL_PATTERN:
        drawPatternRect(
          ctx, x, y, w, h, radius, (flags & BLOOD_RRECT_BOTTOM_ONLY) !== 0,
          color0, color1, u0, gx0, strokeW
        );
        break;
      case BLOOD_DRAW_REGISTER_IMAGE:
        if (textBytes && u1 > 0 && u0 + u1 <= textLen) {
          const name = UTF8_DECODER.decode(textBytes.subarray(u0, u0 + u1));
          registerImage(flags & BLOOD_IMAGE_SLOT_MASK, name);
        }
        break;
      case BLOOD_DRAW_IMAGE:
        drawImageCmd(ctx, flags, color0, x, y, w, h, gx0, gy0, gx1, gy1);
        break;
      case BLOOD_DRAW_REGISTER_FONT:
        if (textBytes && u1 > 0 && u0 + u1 <= textLen) {
          const slot = flags & 0x0f;
          const fam = registeredFontFamily(UTF8_DECODER.decode(textBytes.subarray(u0, u0 + u1)).trim());
          if (slot < FONT_SLOTS.length && fam) {
            const family = `'${fam.replace(/'/g, "")}', 'BloodInter', system-ui, sans-serif`;
            // Plugins register their fonts every frame: keep the slot (and its cache) when nothing changed.
            if (FONT_SLOTS[slot].family !== family) FONT_SLOTS[slot] = { weight: "400", style: "", family };
          }
        }
        break;
      default:
        break;
    }
  }
  ctx.restore();
}

/** `blood_dsp_v1_state_serial` returns this when the plugin does not count its state changes. */
const STATE_SERIAL_UNKNOWN = 0xFFFFFFFF;

/** Without a state serial: the largest state compared while the pointer is held, and how often. */
const STATE_DRAG_SYNC_MAX_BYTES = 65536;
const STATE_DRAG_SYNC_MS = 100;

/** Largest file a plugin is handed (matches BLOOD_FILE_MAX_BYTES in blood_dsp_ui_v1.h). */
export const BLOOD_FILE_MAX_BYTES = 268435456;

/** Lowercase extensions without the dot; an empty or missing list means any file. */
export function normalizeFileTypes(types) {
  const list = Array.isArray(types) ? types : [];
  const out = list.map((t) => String(t).trim().toLowerCase().replace(/^\./, "")).filter((t) => t.length > 0);
  return out.length > 0 ? out : ["*"];
}

/** True when `name` ends in one of `types` (as returned by `normalizeFileTypes`). */
export function fileNameAccepted(name, types) {
  if (types.includes("*")) return true;
  const base = String(name || "").split(/[\\/]/).pop();
  const dot = base.lastIndexOf(".");
  if (dot < 0 || dot === base.length - 1) return false;
  return types.includes(base.slice(dot + 1).toLowerCase());
}

// Editor export kinds and limits (shims/include/blood_dsp_ui_v1.h).
export const BLOOD_EXPORT_NONE = 0;
export const BLOOD_EXPORT_CLIPBOARD_TEXT = 1;
export const BLOOD_EXPORT_SAVE_FILE = 2;
const BLOOD_EXPORT_MAX_BYTES = 67108864;
const BLOOD_EXPORT_NAME_MAX = 255;

/** A suggested file name reduced to a plain base name. */
export function exportBaseName(name) {
  const base = String(name || "").split(/[\\/:]/).pop().replace(/[\u0000-\u001f\u007f]/g, "");
  return base.length > 0 && base[0] !== "." ? base : "export";
}

/** Puts text on the clipboard: the async API where the page may use it, else a hidden textarea. */
function copyTextToClipboard(text) {
  const fallback = () => {
    if (typeof document === "undefined") return;
    const ta = document.createElement("textarea");
    ta.value = text;
    ta.setAttribute("readonly", "");
    ta.style.position = "fixed";
    ta.style.opacity = "0";
    document.body.appendChild(ta);
    ta.select();
    try { document.execCommand("copy"); } catch (_) { /* nothing more to try */ }
    ta.remove();
  };
  if (typeof navigator !== "undefined" && navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
    navigator.clipboard.writeText(text).catch(fallback);
  } else {
    fallback();
  }
}

/** Offers bytes as a download named `name`. */
function downloadBytes(name, bytes) {
  if (typeof document === "undefined" || typeof URL === "undefined" || typeof Blob === "undefined") return;
  const url = URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" }));
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  a.hidden = true;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 10000);
}

/**
 * Interactive browser host binding a zero-import Blood `wasm32-unknown` module's Tier-2
 * `Canvas2D` GUI to an HTML `<canvas>` at native DPR resolution.
 */
export class BloodCanvas2DHost {
  constructor(canvas, wasmInstance, opts = {}) {
    this.canvas = canvas;
    this.ctx = canvas ? canvas.getContext("2d") : null;
    this.ex = wasmInstance.exports;
    this.onMidi = opts.onMidi || null;
    this.onParamChange = opts.onParamChange || opts.onParamSync || null;
    this.onStateChange = opts.onStateChange || null;
    this.onTxSysEx = opts.onTxSysEx || null;
    this.onFileAction = opts.onFileAction || null;
    // File input (plugins that export `blood_dsp_v1_gui_file`): called after the editor instance
    // took a file, so the page can forward the same bytes to the audio instance.
    this.onFile = opts.onFile || null;
    this.fileTypes = normalizeFileTypes(opts.fileTypes);
    this._fileInput = null;
    // Editor export (plugins that export `blood_dsp_v1_gui_peek_export`): `onExport(kind, name,
    // bytes)` is called with each export; returning true replaces the default (clipboard, download).
    this.onExport = opts.onExport || null;
    this.maxCmds = opts.maxCmds || 16384;
    this.maxSegs = opts.maxSegs || 65536;
    this.maxText = opts.maxText || 65536;
    this._syxCap = opts.syxCap || 65536;
    this._namesCap = 4096;
    this._ac = typeof AbortController !== "undefined" ? new AbortController() : null;
    // Base URL for `Canvas2D.register_image` asset names (the plugin.json "assets" paths)
    if (opts.assetBaseUrl) setBloodAssetBaseUrl(opts.assetBaseUrl);
    this._imagesVersion = bloodImagesVersion();

    if (typeof this.ex.__wasm_call_ctors === "function") this.ex.__wasm_call_ctors();
    if (this.ex.blood_dsp_v1_module_init() !== 1) {
      throw new Error("blood_dsp_v1_module_init failed");
    }

    this._handlesPtr = this.ex.blood_alloc(16, 8);
    if (this.ex.blood_dsp_v1_create(opts.pluginIndex || 0, this._handlesPtr) !== 1) {
      throw new Error("blood_dsp_v1_create failed");
    }
    const dv = new DataView(this.ex.memory.buffer);
    this.sharedHandle = dv.getBigUint64(this._handlesPtr, true);
    this.audioHandle  = dv.getBigUint64(this._handlesPtr + 8, true);

    this._outW = this.ex.blood_alloc(4, 4);
    this._outH = this.ex.blood_alloc(4, 4);
    this.ex.blood_dsp_v1_gui_size(this.sharedHandle, this._outW, this._outH);
    const szView = new DataView(this.ex.memory.buffer);
    this.logicalW = szView.getUint32(this._outW, true);
    this.logicalH = szView.getUint32(this._outH, true);

    this._cmdsPtr    = this.ex.blood_alloc(this.maxCmds * CMD_BYTES, 4);
    this._cmdsLenPtr = this.ex.blood_alloc(4, 4);
    this._segsPtr    = this.ex.blood_alloc(this.maxSegs * SEG_BYTES, 4);
    this._segsLenPtr = this.ex.blood_alloc(4, 4);
    this._textPtr    = this.ex.blood_alloc(this.maxText, 1);
    this._textLenPtr = this.ex.blood_alloc(4, 4);
    this._cursorPtr  = this.ex.blood_alloc(4, 4);
    this._midiPtr    = this.ex.blood_alloc(4, 1);
    this._paramValPtr = this.ex.blood_alloc(8, 8);
    this.hasRtBlob = typeof this.ex.blood_dsp_v1_gui_set_rt_blob === "function";
    this._rtBlobCap = 8192;
    this._rtBlobInPtr = this.hasRtBlob ? this.ex.blood_alloc(this._rtBlobCap, 8) : 0;
    this.hasStateBytes = typeof this.ex.blood_dsp_v1_state_save_bytes === "function";
    if (this.hasStateBytes) {
      // A plugin that takes files may keep a sample in its state: give it room (8 s stereo at 96 kHz is 3.1 MB).
      this._stateCap = typeof this.ex.blood_dsp_v1_gui_file === "function" ? 4 * 1024 * 1024 : 65536;
      this._statePtr = this.ex.blood_alloc(this._stateCap, 1);
      this._stateLenPtr = this.ex.blood_alloc(4, 4);
      this._lastStateHash = 0;
      // Editor-to-audio state sync (see _syncStateIfDirty): checked once per frame at most.
      // The export answers STATE_SERIAL_UNKNOWN when the plugin does not count its state changes.
      this._lastStateSerial = typeof this.ex.blood_dsp_v1_state_serial === "function"
        ? this.ex.blood_dsp_v1_state_serial(this.sharedHandle) >>> 0
        : STATE_SERIAL_UNKNOWN;
      this._hasStateSerial = this._lastStateSerial !== STATE_SERIAL_UNKNOWN;
      this._stateCheckPending = false;
      this._lastStateLen = 0;
      this._lastStateCheckMs = 0;
    }

    const detectedParams = typeof this.ex.blood_dsp_v1_param_count === "function"
      ? this.ex.blood_dsp_v1_param_count()
      : 0;
    this.paramCount = opts.paramCount != null ? opts.paramCount : detectedParams;
    this._lastParams = new Float64Array(this.paramCount);
    this._lastParamsValid = new Uint8Array(this.paramCount);

    this.hasHwMidi = typeof this.ex.blood_dsp_v1_hw_pop_tx_sysex === "function";
    if (this.hasHwMidi) {
      this._syxBufPtr  = this.ex.blood_alloc(this._syxCap, 1);
      this._syxLenPtr  = this.ex.blood_alloc(4, 4);
      this._portIdxPtr = this.ex.blood_alloc(4, 4);
      this._fileActPtr = this.ex.blood_alloc(4, 4);
      this._namesPtr   = this.ex.blood_alloc(this._namesCap, 1);
    }

    this._dpr = Math.max(1, globalThis.devicePixelRatio || 1);
    this._pointerDown = false;
    this._lastDownTime = 0;
    this._lastDownX = -100;
    this._lastDownY = -100;
    this._wheelDelta = 0;
    this._wheelX = 0;
    this._wheelY = 0;
    this._wheelMods = 0;
    this._hoverPending = false;
    this._hoverX = 0;
    this._hoverY = 0;
    this._hoverMods = 0;
    this._raf = 0;
    this._lastTickMs = typeof performance !== "undefined" ? performance.now() : Date.now();
    this.lastCmdCount = 0;

    // Seed baseline parameter mirror without emitting spurious changes on mount
    this._syncParams(true);

    if (this.canvas) {
      this._resizeCanvas();
      this._bindEvents();
      this.renderNow(true);
    }
  }

  _resizeCanvas() {
    this.canvas.width  = Math.round(this.logicalW * this._dpr);
    this.canvas.height = Math.round(this.logicalH * this._dpr);
    this.canvas.style.width  = `${this.logicalW}px`;
    this.canvas.style.height = `${this.logicalH}px`;
    this.canvas.style.touchAction = "none";
    this.canvas.tabIndex = 0;
  }

  _coords(ev) {
    const r = this.canvas.getBoundingClientRect();
    return {
      x: ((ev.clientX - r.left) / r.width) * this.logicalW,
      y: ((ev.clientY - r.top) / r.height) * this.logicalH,
    };
  }

  _mods(ev) {
    return (ev.shiftKey ? 1 : 0) | (ev.ctrlKey ? 2 : 0) | (ev.altKey ? 4 : 0) | (ev.metaKey ? 8 : 0);
  }

  _syncParams(silent = false) {
    if (this.paramCount <= 0 || typeof this.ex.blood_dsp_v1_param_get !== "function") return 0;
    let changed = 0;
    let dv = new DataView(this.ex.memory.buffer);
    for (let id = 0; id < this.paramCount; id++) {
      if (this.ex.blood_dsp_v1_param_get(this.sharedHandle, id, this._paramValPtr) === 1) {
        if (dv.buffer !== this.ex.memory.buffer) dv = new DataView(this.ex.memory.buffer);
        const v = dv.getFloat64(this._paramValPtr, true);
        const wasValid = this._lastParamsValid[id] === 1;
        const prev = this._lastParams[id];
        if (!wasValid || (v !== prev && !(Number.isNaN(v) && Number.isNaN(prev)))) {
          this._lastParams[id] = v;
          this._lastParamsValid[id] = 1;
          changed++;
          if (!silent && this.onParamChange) {
            this.onParamChange(id, v);
          }
        }
      }
    }
    return changed;
  }

  /**
   * Pushes every current parameter plain value to `onParamChange` (e.g., right after starting AudioWorklet).
   */
  pushAllParams() {
    this._syncParams(true);
    if (!this.onParamChange) return;
    for (let id = 0; id < this.paramCount; id++) {
      if (this._lastParamsValid[id] === 1) {
        this.onParamChange(id, this._lastParams[id]);
      }
    }
  }

  /**
   * Sets a parameter value from the host/MIDI side and updates the cached mirror + GUI.
   */
  setParamFromHost(id, plainVal) {
    if (typeof this.ex.blood_dsp_v1_param_set !== "function") return false;
    const rc = this.ex.blood_dsp_v1_param_set(this.sharedHandle, id, plainVal);
    if (rc === 1) {
      if (id >= 0 && id < this.paramCount) {
        this._lastParams[id] = plainVal;
        this._lastParamsValid[id] = 1;
      }
      if (this.canvas) this.renderNow(false);
      return true;
    }
    return false;
  }

  _drainMidi() {
    if (typeof this.ex.blood_dsp_v1_gui_pop_midi !== "function") return;
    while (
      this.ex.blood_dsp_v1_gui_pop_midi(
        this.sharedHandle,
        this._midiPtr,
        this._midiPtr + 1,
        this._midiPtr + 2
      ) > 0
    ) {
      const m = new Uint8Array(this.ex.memory.buffer, this._midiPtr, 3);
      if (this.onMidi) this.onMidi(m[0], m[1], m[2]);
    }
  }

  _drainHw() {
    if (!this.hasHwMidi) return;
    while (
      this.ex.blood_dsp_v1_hw_pop_tx_sysex(
        this.sharedHandle,
        this._syxBufPtr,
        this._syxCap,
        this._syxLenPtr
      ) > 0
    ) {
      const dv = new DataView(this.ex.memory.buffer);
      const len = dv.getUint32(this._syxLenPtr, true);
      if (len > 0 && this.onTxSysEx) {
        const copy = new Uint8Array(this.ex.memory.buffer, this._syxBufPtr, len).slice();
        this.onTxSysEx(copy);
      }
    }
    if (typeof this.ex.blood_dsp_v1_hw_pop_file_action === "function") {
      while (this.ex.blood_dsp_v1_hw_pop_file_action(this.sharedHandle, this._fileActPtr) > 0) {
        const dv = new DataView(this.ex.memory.buffer);
        const kind = dv.getUint32(this._fileActPtr, true);
        if (kind !== BLOOD_FILE_ACTION_NONE && this.onFileAction) {
          this.onFileAction(kind);
        }
      }
    }
  }

  /**
   * Synchronizes the WebMIDI port list into hardware-editor plugins (`blood_dsp_v1_hw_sync_ports`).
   */
  syncHwPorts(portNames) {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_sync_ports !== "function") return;
    const chunks = [];
    let total = 0;
    for (const raw of portNames) {
      const b = UTF8_ENCODER.encode(String(raw));
      if (total + b.length + 1 > this._namesCap) break;
      chunks.push(b);
      total += b.length + 1;
    }
    const dst = new Uint8Array(this.ex.memory.buffer, this._namesPtr, total);
    let pos = 0;
    for (const b of chunks) {
      dst.set(b, pos);
      pos += b.length;
      dst[pos++] = 0;
    }
    this.ex.blood_dsp_v1_hw_sync_ports(this.sharedHandle, chunks.length, this._namesPtr, total);
    if (this.canvas) this.renderNow(false);
  }

  getSelectedHwPort() {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_get_selected_port !== "function") return 0;
    if (this.ex.blood_dsp_v1_hw_get_selected_port(this.sharedHandle, this._portIdxPtr) > 0) {
      return new DataView(this.ex.memory.buffer).getUint32(this._portIdxPtr, true);
    }
    return 0;
  }

  /**
   * Pushes an incoming WebMIDI SysEx frame into the Blood hardware editor (`blood_dsp_v1_hw_push_rx_sysex`).
   */
  pushRxSysEx(bytes) {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_push_rx_sysex !== "function") return false;
    const src = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    if (src.length === 0 || src.length > this._syxCap) return false;
    new Uint8Array(this.ex.memory.buffer, this._syxBufPtr, src.length).set(src);
    const rc = this.ex.blood_dsp_v1_hw_push_rx_sysex(this.sharedHandle, this._syxBufPtr, src.length);
    this._afterInteraction();
    return rc === 1;
  }

  /**
   * Pushes an incoming WebMIDI 1.0 channel message (Note On/Off, CC, PC) into the Blood
   * hardware editor (`blood_dsp_v1_hw_push_rx_midi`) so RX LED & on-screen keys light up live.
   */
  pushRxMidi(status, d1 = 0, d2 = 0) {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_push_rx_midi !== "function") return false;
    const rc = this.ex.blood_dsp_v1_hw_push_rx_midi(this.sharedHandle, status & 0xff, d1 & 0x7f, d2 & 0x7f);
    this._afterInteraction();
    return rc > 0;
  }

  /**
   * Imports a `.syx` patch or bank file selected via `<input type="file">`.
   */
  importSyxBytes(bytes) {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_apply_imported_syx !== "function") return false;
    const src = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    if (src.length === 0 || src.length > this._syxCap) return false;
    new Uint8Array(this.ex.memory.buffer, this._syxBufPtr, src.length).set(src);
    const rc = this.ex.blood_dsp_v1_hw_apply_imported_syx(this.sharedHandle, this._syxBufPtr, src.length);
    this._afterInteraction();
    return rc > 0;
  }

  /**
   * Builds a `.syx` export payload (`BLOOD_FILE_ACTION_EXPORT_SYX` or `BLOOD_FILE_ACTION_BACKUP_BANK`).
   */
  buildExportSyx(kind = BLOOD_FILE_ACTION_EXPORT_SYX) {
    if (!this.hasHwMidi || typeof this.ex.blood_dsp_v1_hw_build_export_syx !== "function") return null;
    const rc = this.ex.blood_dsp_v1_hw_build_export_syx(
      this.sharedHandle,
      kind,
      this._syxBufPtr,
      this._syxCap,
      this._syxLenPtr
    );
    if (rc <= 0) return null;
    const len = new DataView(this.ex.memory.buffer).getUint32(this._syxLenPtr, true);
    if (len === 0) return null;
    return new Uint8Array(this.ex.memory.buffer, this._syxBufPtr, len).slice();
  }

  /**
   * Injects live RT telemetry (playhead step / voice lamps / peak meters) from AudioWorklet.
   */
  setRtStatus(statusBigInt, hitsU32) {
    if (typeof this.ex.blood_dsp_v1_gui_set_rt_status !== "function") return;
    this.ex.blood_dsp_v1_gui_set_rt_status(this.sharedHandle, BigInt(statusBigInt), hitsU32 >>> 0);
  }

  /**
   * Injects a variable-length RT telemetry blob (up to 8192 bytes = 2048 floats) from AudioWorklet.
   */
  applyRtBlob(bytes) {
    if (!this.hasRtBlob || !bytes) return false;
    const src = bytes instanceof Uint8Array
      ? bytes
      : (ArrayBuffer.isView(bytes)
          ? new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength)
          : new Uint8Array(bytes));
    const len = Math.min(src.byteLength, this._rtBlobCap);
    if (len > 0) {
      new Uint8Array(this.ex.memory.buffer, this._rtBlobInPtr, len).set(
        len === src.byteLength ? src : src.subarray(0, len)
      );
    }
    return this.ex.blood_dsp_v1_gui_set_rt_blob(this.sharedHandle, this._rtBlobInPtr, len) > 0;
  }

  /** Saves the state into the module's own buffer and returns a view of it (valid until the next call into the module). */
  _saveStateView() {
    if (!this.hasStateBytes) return null;
    if (this.ex.blood_dsp_v1_state_save_bytes(this.sharedHandle, this._statePtr, this._stateCap, this._stateLenPtr) <= 0) {
      return null;
    }
    const len = new DataView(this.ex.memory.buffer).getUint32(this._stateLenPtr, true);
    if (len === 0) return null;
    return new Uint8Array(this.ex.memory.buffer, this._statePtr, len);
  }

  saveStateBytes() {
    const view = this._saveStateView();
    return view ? view.slice() : null;
  }

  /**
   * Copies the editor's state to the audio instance (`onStateChange`) when it changed. Parameters
   * travel on their own (`onParamChange`), so this is for everything else: patterns, samples.
   *
   * It runs once per frame at most, from `tick`, and only after an interaction asked for it.
   *   - A plugin whose `blood_dsp_v1_state_serial` counts its state changes is asked for that
   *     counter: the state is saved and sent only when it moved, so a knob drag costs one cheap
   *     call per frame. A plugin whose state is its parameters always answers 0 and is never saved.
   *   - Otherwise the saved state is hashed and compared. A state over 64 KiB waits for the
   *     pointer to be released; a small one is checked every 100 ms during a drag.
   */
  _syncStateIfDirty() {
    if (!this.hasStateBytes || !this.onStateChange || !this._stateCheckPending) return;
    if (this._hasStateSerial) {
      this._stateCheckPending = false;
      const serial = this.ex.blood_dsp_v1_state_serial(this.sharedHandle) >>> 0;
      if (serial === this._lastStateSerial || serial === STATE_SERIAL_UNKNOWN) return;
      this._lastStateSerial = serial;
      const bytes = this.saveStateBytes();
      if (bytes) this.onStateChange(bytes);
      return;
    }
    if (this._pointerDown) {
      if (this._lastStateLen > STATE_DRAG_SYNC_MAX_BYTES) return;
      const now = typeof performance !== "undefined" ? performance.now() : Date.now();
      if (now - this._lastStateCheckMs < STATE_DRAG_SYNC_MS) return;
      this._lastStateCheckMs = now;
    }
    this._stateCheckPending = false;
    const view = this._saveStateView();
    if (!view) return;
    this._lastStateLen = view.length;
    let h = 2166136261 >>> 0;
    for (let i = 0; i < view.length; i++) {
      h ^= view[i];
      h = Math.imul(h, 16777619) >>> 0;
    }
    if (h !== this._lastStateHash) {
      this._lastStateHash = h;
      this.onStateChange(view.slice());
    }
  }

  /** True when the plugin takes files (drop onto the canvas, or its own LOAD control). */
  get hasFileInput() {
    return typeof this.ex.blood_dsp_v1_gui_file === "function";
  }

  /** True when `name` has one of the plugin's accepted extensions (manifest "file_types"). */
  acceptsFileName(name) {
    return fileNameAccepted(name, this.fileTypes);
  }

  /**
   * Hands one whole file to the editor instance, as a drop or the open dialog would, then calls
   * `onFile(name, bytes, accepted)`. The page forwards the same bytes to the audio instance
   * (`node.sendFile`), because the two instances do not share memory. Returns true if accepted.
   */
  deliverFile(name, bytes) {
    if (!this.hasFileInput) return false;
    const src = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    const base = String(name || "").split(/[\\/]/).pop();
    if (src.length === 0 || src.length > BLOOD_FILE_MAX_BYTES || !this.acceptsFileName(base)) return false;
    const nameBytes = UTF8_ENCODER.encode(base).subarray(0, 4096);
    const need = src.length + nameBytes.length;
    // The buffer lives for this one call: the plugin copies what it keeps, and the module's
    // `blood_free` gives the memory back, so a session of large files does not grow the heap.
    const ptr = this.ex.blood_alloc(need, 8);
    if (!ptr) return false;
    const mem = new Uint8Array(this.ex.memory.buffer);
    mem.set(nameBytes, ptr);
    mem.set(src, ptr + nameBytes.length);
    const rc = this.ex.blood_dsp_v1_gui_file(
      this.sharedHandle, ptr, nameBytes.length, ptr + nameBytes.length, src.length
    );
    if (typeof this.ex.blood_free === "function") this.ex.blood_free(ptr, need);
    const accepted = rc > 0;
    if (this.onFile) this.onFile(base, src, accepted);
    this._afterInteraction();
    return accepted;
  }

  /** Opens the browser's file picker. Must run inside a user gesture (a click on the canvas is one). */
  openFileDialog() {
    if (!this.hasFileInput || typeof document === "undefined") return;
    if (!this._fileInput) {
      const inp = document.createElement("input");
      inp.type = "file";
      inp.hidden = true;
      inp.addEventListener("change", () => {
        const f = inp.files && inp.files[0];
        inp.value = "";
        if (f) f.arrayBuffer().then((buf) => this.deliverFile(f.name, new Uint8Array(buf))).catch(() => {});
      });
      (this.canvas && this.canvas.parentNode ? this.canvas.parentNode : document.body).appendChild(inp);
      this._fileInput = inp;
    }
    this._fileInput.accept = this.fileTypes.includes("*") ? "" : this.fileTypes.map((t) => "." + t).join(",");
    this._fileInput.click();
  }

  /** The editor asks for an open dialog through `blood_dsp_v1_gui_take_file_request`. */
  _pollFileRequest() {
    if (typeof this.ex.blood_dsp_v1_gui_take_file_request !== "function") return;
    if (this.ex.blood_dsp_v1_gui_take_file_request(this.sharedHandle) > 0) this.openFileDialog();
  }

  /**
   * Takes the export the editor left (clipboard text, or a file to save) and carries it out.
   * Runs after each interaction, so the browser still counts it as part of the user's gesture.
   */
  _pollExport() {
    const ex = this.ex;
    if (typeof ex.blood_dsp_v1_gui_peek_export !== "function" || typeof ex.blood_dsp_v1_gui_take_export !== "function") return;
    if (!this._exportHdrPtr) this._exportHdrPtr = ex.blood_alloc(12, 4);
    const hdr = this._exportHdrPtr;
    if (!hdr || ex.blood_dsp_v1_gui_peek_export(this.sharedHandle, hdr, hdr + 4, hdr + 8) <= 0) return;
    let dv = new DataView(ex.memory.buffer);
    const kind = dv.getUint32(hdr, true);
    const nameLen = dv.getUint32(hdr + 4, true);
    const len = dv.getUint32(hdr + 8, true);
    if (kind === BLOOD_EXPORT_NONE || nameLen > BLOOD_EXPORT_NAME_MAX || len > BLOOD_EXPORT_MAX_BYTES) return;
    const need = nameLen + len + 1;
    const ptr = ex.blood_alloc(need, 8);
    if (!ptr) return;
    const rc = ex.blood_dsp_v1_gui_take_export(this.sharedHandle, ptr, nameLen, ptr + nameLen, len);
    let name = "";
    let bytes = null;
    if (rc > 0) {
      // Copied out: the module's memory may move or be reused after `blood_free`.
      const mem = new Uint8Array(ex.memory.buffer);
      name = UTF8_DECODER.decode(mem.slice(ptr, ptr + nameLen));
      bytes = mem.slice(ptr + nameLen, ptr + nameLen + len);
    }
    if (typeof ex.blood_free === "function") ex.blood_free(ptr, need);
    if (!bytes) return;
    name = exportBaseName(name);
    if (this.onExport && this.onExport(kind, name, bytes) === true) return;
    if (kind === BLOOD_EXPORT_CLIPBOARD_TEXT) copyTextToClipboard(UTF8_DECODER.decode(bytes));
    else if (kind === BLOOD_EXPORT_SAVE_FILE) downloadBytes(name, bytes);
  }

  _afterInteraction() {
    this._pollFileRequest();
    this._pollExport();
    this._drainMidi();
    this._drainHw();
    this._syncParams(false);
    // The state check is deferred to the next frame so a burst of pointer events pays for it once.
    this._stateCheckPending = true;
    if (!this._raf) this._syncStateIfDirty();
    if (this.canvas) this.renderNow(false);
  }

  renderNow(force = false) {
    const changed = this.ex.blood_dsp_v1_gui_build_canvas(
      this.sharedHandle,
      this._cmdsPtr, this.maxCmds, this._cmdsLenPtr,
      this._segsPtr, this.maxSegs, this._segsLenPtr,
      this._textPtr, this.maxText, this._textLenPtr,
      this._cursorPtr
    );
    const dv = new DataView(this.ex.memory.buffer);
    const cur = dv.getUint32(this._cursorPtr, true);
    if (this.canvas) {
      this.canvas.style.cursor = CURSOR_CSS[cur < CURSOR_CSS.length ? cur : 0];
    }
    // Images and fonts load asynchronously: repaint once more when one has arrived
    if (this._imagesVersion !== bloodImagesVersion()) {
      this._imagesVersion = bloodImagesVersion();
      force = true;
    }
    if (changed > 0 || force) {
      // An unchanged frame reports no commands, but the buffers still hold the last one: paint that.
      if (changed > 0 || !this._frameLens) {
        this._frameLens = [this._cmdsLenPtr, this._segsLenPtr, this._textLenPtr].map((p) => dv.getUint32(p, true));
      }
      const [cmdsLen, segsLen, textLen] = this._frameLens;
      this.lastCmdCount = cmdsLen;
      if (cmdsLen > 0 && this.ctx) {
        this.ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);
        renderBloodCanvas2D(
          this.ctx,
          this.ex.memory.buffer,
          this._cmdsPtr, cmdsLen,
          this._segsPtr, segsLen,
          this._textPtr, textLen
        );
      }
    }
    return changed;
  }

  _flushWheel() {
    if (this._wheelDelta === 0) return;
    const d = this._wheelDelta;
    this._wheelDelta = 0;
    this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_SCROLL, this._wheelX, this._wheelY, d, this._wheelMods);
    this._afterInteraction();
  }

  _flushHover() {
    if (!this._hoverPending) return;
    this._hoverPending = false;
    this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_MOVE, this._hoverX, this._hoverY, 0, this._hoverMods);
  }

  tick(dtMs) {
    this._flushHover();
    this._flushWheel();
    if (typeof this.ex.blood_dsp_v1_hw_tick === "function") {
      this.ex.blood_dsp_v1_hw_tick(this.sharedHandle, dtMs);
    }
    this._drainMidi();
    this._drainHw();
    this._syncParams(false);
    this._syncStateIfDirty();
    if (this.canvas) this.renderNow(false);
  }

  startLoop() {
    const step = (now) => {
      const dt = Math.max(1, Math.min(100, Math.round(now - this._lastTickMs)));
      this._lastTickMs = now;
      this.tick(dt);
      this._raf = requestAnimationFrame(step);
    };
    this._raf = requestAnimationFrame(step);
  }

  /**
   * Injects a synthetic pointer event (also useful for headless Node testing).
   */
  sendPointer(kind, x, y, delta = 0, mods = 0) {
    this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, kind, x, y, delta, mods);
    this._afterInteraction();
  }

  _bindEvents() {
    const c = this.canvas;
    const sig = this._ac ? { signal: this._ac.signal } : undefined;

    c.addEventListener("pointerdown", (ev) => {
      c.focus();
      try { c.setPointerCapture(ev.pointerId); } catch {}
      const { x, y } = this._coords(ev);
      if (ev.button === 2) {
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_RIGHT_DOWN, x, y, 0, this._mods(ev));
      } else {
        this._pointerDown = true;
        const now = performance.now();
        const isDbl = (now - this._lastDownTime) < 320 && Math.hypot(x - this._lastDownX, y - this._lastDownY) < 6;
        this._lastDownTime = isDbl ? 0 : now;
        this._lastDownX = x;
        this._lastDownY = y;
        const kind = isDbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, kind, x, y, 0, this._mods(ev));
      }
      this._afterInteraction();
    }, sig);

    c.addEventListener("pointermove", (ev) => {
      const { x, y } = this._coords(ev);
      if (this._pointerDown) {
        this._hoverPending = false;
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_DRAG, x, y, 0, this._mods(ev));
        this._afterInteraction();
      } else if (this._raf) {
        this._hoverPending = true;
        this._hoverX = x;
        this._hoverY = y;
        this._hoverMods = this._mods(ev);
      } else {
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_MOVE, x, y, 0, this._mods(ev));
        this.renderNow(false);
      }
    }, sig);

    const endPointerDrag = (ev) => {
      if (!this._pointerDown) return;
      this._pointerDown = false;
      const { x, y } = this._coords(ev);
      this.ex.blood_dsp_v1_gui_pointer(
        this.sharedHandle,
        BLOOD_PTR_UP,
        Number.isFinite(x) ? x : 0,
        Number.isFinite(y) ? y : 0,
        0,
        this._mods(ev)
      );
      this._afterInteraction();
    };
    c.addEventListener("pointerup", endPointerDrag, sig);
    c.addEventListener("pointercancel", endPointerDrag, sig);

    c.addEventListener("pointerleave", (ev) => {
      if (this._pointerDown) return;
      this._hoverPending = false;
      this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_LEAVE, -1, -1, 0, this._mods(ev));
      this.renderNow(false);
    }, sig);

    c.addEventListener("contextmenu", (ev) => ev.preventDefault(), sig);

    // File drop: the first dropped file of an accepted type goes to the plugin.
    c.addEventListener("dragover", (ev) => {
      if (!this.hasFileInput) return;
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = "copy";
    }, sig);
    c.addEventListener("drop", (ev) => {
      if (!this.hasFileInput) return;
      ev.preventDefault();
      const files = ev.dataTransfer ? Array.from(ev.dataTransfer.files || []) : [];
      const f = files.find((x) => this.acceptsFileName(x.name));
      if (f) f.arrayBuffer().then((buf) => this.deliverFile(f.name, new Uint8Array(buf))).catch(() => {});
    }, sig);

    c.addEventListener("wheel", (ev) => {
      ev.preventDefault();
      const r = c.getBoundingClientRect();
      const x = r.width > 0 ? ((ev.clientX - r.left) / r.width) * this.logicalW : 0;
      const y = r.height > 0 ? ((ev.clientY - r.top) / r.height) * this.logicalH : 0;
      let dyPx = ev.deltaY;
      if (ev.deltaMode === 1) dyPx *= 24;
      else if (ev.deltaMode === 2) dyPx *= this.logicalH * 0.8;
      const scaleY = r.height > 0 ? (this.logicalH / r.height) : 1;
      // Match macOS NSEvent.scrollingDeltaY (1:1 logical pixels, positive = scroll up)
      this._wheelDelta += -dyPx * scaleY;
      this._wheelX = x;
      this._wheelY = y;
      this._wheelMods = this._mods(ev);
      if (!this._raf) {
        this._flushWheel();
      }
    }, sig ? { passive: false, signal: this._ac.signal } : { passive: false });

    c.addEventListener("keydown", (ev) => {
      if (typeof this.ex.blood_dsp_v1_gui_key !== "function") return;
      if (ev.metaKey || ev.ctrlKey) {
        const lower = ev.key.length === 1 ? ev.key.toLowerCase() : "";
        if (lower !== "z" && lower !== "y") return;
        const consumed = this.ex.blood_dsp_v1_gui_key(
          this.sharedHandle, BLOOD_KEY_CHAR, ev.key.charCodeAt(0), this._mods(ev)
        );
        if (consumed > 0) {
          ev.preventDefault();
          ev.stopPropagation();
          this._afterInteraction();
        }
        return;
      }
      let kind = -1;
      let cp = 0;
      if (ev.key === "Backspace") kind = BLOOD_KEY_BACKSPACE;
      else if (ev.key === "Delete") kind = BLOOD_KEY_DELETE;
      else if (ev.key === "Home") kind = BLOOD_KEY_HOME;
      else if (ev.key === "End") kind = BLOOD_KEY_END;
      else if (ev.key === "Enter") kind = BLOOD_KEY_ENTER;
      else if (ev.key === "Escape") kind = BLOOD_KEY_ESCAPE;
      else if (ev.key === "ArrowUp") kind = BLOOD_KEY_UP;
      else if (ev.key === "ArrowDown") kind = BLOOD_KEY_DOWN;
      else if (ev.key === "ArrowLeft") kind = BLOOD_KEY_LEFT;
      else if (ev.key === "ArrowRight") kind = BLOOD_KEY_RIGHT;
      else if (ev.key === "Tab") kind = BLOOD_KEY_TAB;
      else if (ev.key.length === 1) {
        const code = ev.key.charCodeAt(0);
        if (code >= 32 && code <= 126) { kind = BLOOD_KEY_CHAR; cp = code; }
      }
      if (kind >= 0) {
        const consumed = this.ex.blood_dsp_v1_gui_key(this.sharedHandle, kind, cp, this._mods(ev));
        if (consumed > 0) {
          ev.preventDefault();
          ev.stopPropagation();
          this._afterInteraction();
        }
      }
    }, sig);
  }

  destroy() {
    if (this._raf) cancelAnimationFrame(this._raf);
    if (this._ac) this._ac.abort();
    if (this._fileInput) {
      this._fileInput.remove();
      this._fileInput = null;
    }
    this.ex.blood_dsp_v1_destroy(this._handlesPtr);
  }
}

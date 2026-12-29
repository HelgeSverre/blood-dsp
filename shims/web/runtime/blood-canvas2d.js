/**
 * Blood DSP — HTML5 Canvas2D Decoder & Interactive Host for Tier-2 `BloodDrawCmdV1`
 *
 * Executes the exact same pure-Blood (`caps: []`) `Canvas2D` vector stream rendered on
 * macOS by CoreGraphics + CoreText (`shims/ui_native/blood_ui_macos.m`) inside any
 * browser at native `devicePixelRatio` sharpness — zero framework dependencies.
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

export const BLOOD_KEY_CHAR      = 0;
export const BLOOD_KEY_BACKSPACE = 1;
export const BLOOD_KEY_ENTER     = 2;
export const BLOOD_KEY_ESCAPE    = 3;
export const BLOOD_KEY_UP        = 4;
export const BLOOD_KEY_DOWN      = 5;
export const BLOOD_KEY_LEFT      = 6;
export const BLOOD_KEY_RIGHT     = 7;
export const BLOOD_KEY_TAB       = 8;

export const CMD_BYTES = 72;
export const SEG_BYTES = 28;

const CURSOR_CSS = ["default", "pointer", "ns-resize", "ew-resize", "crosshair"];

const FONT_SLOTS = [
  { weight: "400", style: "",       family: "'Inter', system-ui, sans-serif" },
  { weight: "700", style: "",       family: "'Inter', system-ui, sans-serif" },
  { weight: "400", style: "",       family: "'Audiowide', 'Inter', sans-serif" },
  { weight: "700", style: "",       family: "'JetBrains Mono', ui-monospace, Menlo, monospace" },
  { weight: "500", style: "",       family: "'Chakra Petch', system-ui, sans-serif" },
  { weight: "600", style: "",       family: "'Chakra Petch', system-ui, sans-serif" },
  { weight: "700", style: "",       family: "'Chakra Petch', system-ui, sans-serif" },
  { weight: "700", style: "italic", family: "'Chakra Petch', system-ui, sans-serif" },
  { weight: "500", style: "",       family: "'JetBrains Mono', ui-monospace, monospace" },
  { weight: "700", style: "",       family: "'JetBrains Mono', ui-monospace, monospace" },
  { weight: "400", style: "",       family: "'VT323', ui-monospace, monospace" },
];

const UTF8_DECODER = new TextDecoder("utf-8");

function rgbaCss(packed) {
  const r = packed & 0xff;
  const g = (packed >>> 8) & 0xff;
  const b = (packed >>> 16) & 0xff;
  const a = ((packed >>> 24) & 0xff) / 255;
  return `rgba(${r},${g},${b},${a.toFixed(4)})`;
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

function applyStrokeStyle(ctx, flags, c0, strokeW, gx0, gy0, gx1) {
  ctx.strokeStyle = rgbaCss(c0);
  ctx.lineWidth = strokeW;
  ctx.lineCap = (flags & BLOOD_STROKE_CAP_ROUND) ? "round" : "butt";
  ctx.lineJoin = (flags & BLOOD_STROKE_JOIN_ROUND) ? "round" : "miter";
  if ((flags & BLOOD_STROKE_DASHED) && gx0 > 0.001 && gy0 > 0.001) {
    ctx.setLineDash([gx0, gy0]);
    ctx.lineDashOffset = gx1 || 0;
  } else {
    ctx.setLineDash([]);
    ctx.lineDashOffset = 0;
  }
}

function drawTextCmd(ctx, flags, c0, x, y, size, tracking, str) {
  if (!str) return;
  const slot = flags & 0x0f;
  const alignH = (flags >>> 4) & 0x0f;
  const alignV = (flags >>> 8) & 0x0f;
  const f = FONT_SLOTS[slot < FONT_SLOTS.length ? slot : 0];
  ctx.font = `${f.style ? f.style + " " : ""}${f.weight} ${size}px ${f.family}`;
  ctx.fillStyle = rgbaCss(c0);
  ctx.textBaseline = alignV === 1 ? "top" : (alignV === 2 ? "bottom" : "middle");

  // Native Canvas2D letterSpacing is widely supported in modern Chrome/Safari/Firefox;
  // fall back gracefully to manual glyph advance when absent.
  const hasLetterSpacing = typeof ctx.letterSpacing === "string";
  if (hasLetterSpacing) {
    ctx.letterSpacing = tracking > 0.001 ? `${tracking}px` : "0px";
    ctx.textAlign = alignH === 1 ? "center" : (alignH === 2 ? "right" : "left");
    ctx.fillText(str, x, y);
    ctx.letterSpacing = "0px";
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
        applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1);
        ctx.stroke();
        ctx.setLineDash([]);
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
        applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1);
        ctx.stroke();
        ctx.setLineDash([]);
        break;
      case BLOOD_DRAW_LINE:
        ctx.beginPath();
        ctx.moveTo(x, y);
        ctx.lineTo(w, h);
        applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1);
        ctx.stroke();
        ctx.setLineDash([]);
        break;
      case BLOOD_DRAW_ARC:
        ctx.beginPath();
        ctx.arc(x, y, Math.max(0, w), h, radius, false);
        applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1);
        ctx.stroke();
        ctx.setLineDash([]);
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
          applyStrokeStyle(ctx, flags, color0, strokeW, gx0, gy0, gx1);
          ctx.stroke();
          ctx.setLineDash([]);
        }
        break;
      case BLOOD_DRAW_TEXT:
        if (textBytes && u1 > 0 && u0 + u1 <= textLen) {
          const str = UTF8_DECODER.decode(textBytes.subarray(u0, u0 + u1));
          drawTextCmd(ctx, flags, color0, x, y, w, h, str);
        }
        break;
      default:
        break;
    }
  }
  ctx.restore();
}

/**
 * Interactive browser host binding a zero-import Blood `wasm32-unknown` module's Tier-2
 * `Canvas2D` GUI to an HTML `<canvas>` at native DPR resolution.
 */
export class BloodCanvas2DHost {
  constructor(canvas, wasmInstance, opts = {}) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d");
    this.ex = wasmInstance.exports;
    this.onMidi = opts.onMidi || null;
    this.onParamSync = opts.onParamSync || null;
    this.maxCmds = opts.maxCmds || 4096;
    this.maxSegs = opts.maxSegs || 16384;
    this.maxText = opts.maxText || 65536;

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

    this._dpr = Math.max(1, globalThis.devicePixelRatio || 1);
    this._resizeCanvas();
    this._pointerDown = false;
    this._lastDownTime = 0;
    this._lastDownX = -100;
    this._lastDownY = -100;
    this._raf = 0;
    this._lastTickMs = performance.now();
    this._bindEvents();
    this.renderNow(true);
  }

  _resizeCanvas() {
    this.canvas.width  = Math.round(this.logicalW * this._dpr);
    this.canvas.height = Math.round(this.logicalH * this._dpr);
    this.canvas.style.width  = `${this.logicalW}px`;
    this.canvas.style.height = `${this.logicalH}px`;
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
    return (ev.shiftKey ? 1 : 0) | (ev.altKey ? 2 : 0) | ((ev.metaKey || ev.ctrlKey) ? 4 : 0);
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
    this.canvas.style.cursor = CURSOR_CSS[cur < CURSOR_CSS.length ? cur : 0];
    if (changed > 0 || force) {
      const cmdsLen = dv.getUint32(this._cmdsLenPtr, true);
      const segsLen = dv.getUint32(this._segsLenPtr, true);
      const textLen = dv.getUint32(this._textLenPtr, true);
      if (cmdsLen > 0) {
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
  }

  startLoop() {
    const tick = (now) => {
      const dt = Math.max(1, Math.min(100, Math.round(now - this._lastTickMs)));
      this._lastTickMs = now;
      if (typeof this.ex.blood_dsp_v1_hw_tick === "function") {
        this.ex.blood_dsp_v1_hw_tick(this.sharedHandle, dt);
      }
      this._drainMidi();
      this.renderNow(false);
      this._raf = requestAnimationFrame(tick);
    };
    this._raf = requestAnimationFrame(tick);
  }

  _bindEvents() {
    const c = this.canvas;
    c.addEventListener("pointerdown", (ev) => {
      c.focus();
      c.setPointerCapture(ev.pointerId);
      const { x, y } = this._coords(ev);
      if (ev.button === 2) {
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_RIGHT_DOWN, x, y, 0, this._mods(ev));
      } else {
        this._pointerDown = true;
        const now = performance.now();
        const isDbl = (now - this._lastDownTime) < 350 && Math.hypot(x - this._lastDownX, y - this._lastDownY) < 6;
        this._lastDownTime = isDbl ? 0 : now;
        this._lastDownX = x;
        this._lastDownY = y;
        const kind = isDbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
        this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, kind, x, y, 0, this._mods(ev));
      }
      this._drainMidi();
      this.renderNow(false);
    });

    c.addEventListener("pointermove", (ev) => {
      const { x, y } = this._coords(ev);
      const kind = this._pointerDown ? BLOOD_PTR_DRAG : BLOOD_PTR_MOVE;
      this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, kind, x, y, 0, this._mods(ev));
      if (this._pointerDown) {
        this._drainMidi();
        this.renderNow(false);
      }
    });

    c.addEventListener("pointerup", (ev) => {
      if (!this._pointerDown) return;
      this._pointerDown = false;
      const { x, y } = this._coords(ev);
      this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_UP, x, y, 0, this._mods(ev));
      this._drainMidi();
      this.renderNow(false);
    });

    c.addEventListener("contextmenu", (ev) => ev.preventDefault());

    c.addEventListener("wheel", (ev) => {
      ev.preventDefault();
      const { x, y } = this._coords(ev);
      this.ex.blood_dsp_v1_gui_pointer(this.sharedHandle, BLOOD_PTR_SCROLL, x, y, -ev.deltaY * 0.05, this._mods(ev));
      this._drainMidi();
      this.renderNow(false);
    }, { passive: false });

    c.addEventListener("keydown", (ev) => {
      if (typeof this.ex.blood_dsp_v1_gui_key !== "function") return;
      if (ev.metaKey || ev.ctrlKey) return;
      let kind = -1;
      let cp = 0;
      if (ev.key === "Backspace") kind = BLOOD_KEY_BACKSPACE;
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
          this._drainMidi();
          this.renderNow(false);
        }
      }
    });
  }

  destroy() {
    if (this._raf) cancelAnimationFrame(this._raf);
    this.ex.blood_dsp_v1_destroy(this._handlesPtr);
  }
}

/**
 * Blood DSP — Web Semantic ARIA Mirror for HTML5 Canvas2D Plugin UIs
 *
 * Mounts a visually-hidden (`.blood-a11y-sr-only`, visible with a high-contrast
 * `:focus-visible` ring when tabbed) semantic DOM control layer synchronized
 * with a `BloodCanvas2DHost` and plugin parameter metadata list.
 *
 * Features:
 *   - Semantic `role="slider"` and `role="checkbox"` controls with `tabindex="0"`,
 *     `aria-label`, `aria-valuemin`/`max`/`now`, `aria-checked`, and `aria-valuetext`
 *   - Full keyboard operation: `Tab`/`Shift+Tab`, `ArrowUp`/`ArrowDown`/
 *     `ArrowLeft`/`ArrowRight` (+ `Shift` fine step), `PageUp`/`PageDown`,
 *     `Home`/`End`, and `Space`/`Enter` (checkbox toggle or slider default reset)
 *   - Direct synchronization to `host.setParamFromHost(id, value)` + live WASM
 *     `blood_dsp_v1_param_format` text formatting when exported
 *   - Centralized polite `aria-live="polite"` status announcer (`role="status"`)
 *   - Clean `AbortController` teardown leaking zero DOM nodes or listeners
 */

const STYLE_ELEMENT_ID = "blood-a11y-overlay-styles";

const OVERLAY_CSS = `
.blood-a11y-root {
  position: relative;
}
.blood-a11y-sr-only:where(:not(:focus-visible, :focus-within, :active)) {
  position: absolute !important;
  clip-path: inset(50%) !important;
  overflow: hidden !important;
  width: 1px !important;
  height: 1px !important;
  margin: -1px !important;
  padding: 0 !important;
  border: 0 !important;
  white-space: nowrap !important;
}
.blood-a11y-live {
  position: absolute !important;
  clip-path: inset(50%) !important;
  overflow: hidden !important;
  width: 1px !important;
  height: 1px !important;
  margin: -1px !important;
  padding: 0 !important;
  border: 0 !important;
  white-space: nowrap !important;
}
.blood-a11y-control {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  min-block-size: 24px;
  min-inline-size: 24px;
  padding: 4px 10px;
  margin: 2px;
  border-radius: 6px;
  background: #141822;
  color: #f0f3f8;
  border: 1px solid #768092;
  font: 600 12px/1.3 system-ui, -apple-system, sans-serif;
}
.blood-a11y-control:focus-visible {
  position: relative;
  z-index: 1000;
  outline: 3px solid #7ad4ff;
  outline-offset: 2px;
  clip-path: none !important;
  width: auto !important;
  height: auto !important;
  margin: 2px !important;
  overflow: visible !important;
}
@media (forced-colors: active) {
  .blood-a11y-control:focus-visible {
    outline: 3px solid Highlight;
  }
}
`;

const UTF8_DECODER = typeof TextDecoder !== "undefined" ? new TextDecoder("utf-8") : null;

function isFiniteNum(v) {
  return typeof v === "number" && Number.isFinite(v);
}

function clamp(v, lo, hi) {
  if (hi <= lo) return lo;
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

function normalizeParamSpec(raw, index) {
  const id = isFiniteNum(raw.id) ? raw.id : index;
  const min = isFiniteNum(raw.min) ? raw.min : (isFiniteNum(raw.min_val) ? raw.min_val : 0);
  const max = isFiniteNum(raw.max) ? raw.max : (isFiniteNum(raw.max_val) ? raw.max_val : 1);
  const def = isFiniteNum(raw.def)
    ? raw.def
    : (isFiniteNum(raw.default)
      ? raw.default
      : (isFiniteNum(raw.def_val)
        ? raw.def_val
        : (isFiniteNum(raw.defaultValue)
          ? raw.defaultValue
          : (isFiniteNum(raw.cur_val) ? raw.cur_val : min))));
  const isStepped = Boolean(raw.isStepped ?? raw.is_stepped ?? raw.stepped ?? false);
  const isBinary = Boolean(
    raw.toggle === true
    || raw.role === "checkbox"
    || (isStepped && Math.abs(min) < 1e-9 && Math.abs(max - 1) < 1e-9)
  );
  const step = isFiniteNum(raw.step) && raw.step > 0
    ? raw.step
    : (isStepped ? 1 : ((max - min) * 0.05 || 0.05));
  const fineStep = isStepped ? 1 : ((max - min) * 0.01 || 0.01);
  const pageStep = isStepped
    ? Math.max(1, Math.round((max - min) * 0.1))
    : ((max - min) * 0.1 || 0.1);

  return {
    id,
    name: String(raw.name || raw.label || `Parameter ${id}`),
    symbol: String(raw.symbol || `param_${id}`),
    module: raw.module ? String(raw.module) : "",
    min,
    max,
    def: clamp(def, min, max),
    isStepped,
    isCheckbox: isBinary,
    step,
    fineStep,
    pageStep,
    unit: raw.unit ? String(raw.unit) : "",
    valueText: typeof raw.valueText === "string"
      ? raw.valueText
      : (typeof raw.value_text === "string" ? raw.value_text : null),
    format: typeof raw.format === "function" ? raw.format : null,
  };
}

function formatAriaNumber(val, isStepped) {
  if (isStepped) return String(Math.round(val));
  const rounded = Number(val.toFixed(4));
  return String(Object.is(rounded, -0) ? 0 : rounded);
}

function defaultFormatValue(spec, val) {
  if (spec.isCheckbox) {
    return val >= 0.5 ? "On" : "Off";
  }
  const numStr = spec.isStepped
    ? String(Math.round(val))
    : (Math.abs(val - Math.round(val)) < 1e-6 ? String(Math.round(val)) : val.toFixed(2));
  return spec.unit ? `${numStr} ${spec.unit}` : numStr;
}

/**
 * Semantic ARIA mirror mounted alongside a `BloodCanvas2DHost` canvas.
 */
export class BloodA11yOverlay {
  /**
   * @param {object} host - `BloodCanvas2DHost` instance (or compatible mock with `setParamFromHost(id, val)`).
   * @param {Array<object>} params - Parameter metadata list (`plugin.json` or normalized specs).
   * @param {object} [opts]
   * @param {HTMLElement} [opts.container] - Mount target (defaults to `host.canvas.parentElement`).
   * @param {Document} [opts.document] - Document factory (defaults to `container.ownerDocument || globalThis.document`).
   * @param {string} [opts.label] - Accessible label for the control group container.
   * @param {(spec: object, value: number) => string} [opts.formatValue] - Custom formatted value text hook.
   * @param {(id: number, value: number, valueText: string) => void} [opts.onParamChange] - Change listener.
   * @param {number} [opts.announceDebounceMs] - Optional live-region debounce interval in ms (default `0`).
   */
  constructor(host, params = [], opts = {}) {
    this.host = host || null;
    this.opts = opts || {};
    this.container = this.opts.container
      || (this.host && this.host.canvas ? this.host.canvas.parentElement : null);
    this.doc = this.opts.document
      || (this.container && this.container.ownerDocument)
      || (typeof document !== "undefined" ? document : null);

    if (!this.doc) {
      throw new Error("BloodA11yOverlay requires a DOM document or opts.document");
    }

    this.formatValueCb = typeof this.opts.formatValue === "function" ? this.opts.formatValue : null;
    this.onParamChange = typeof this.opts.onParamChange === "function" ? this.opts.onParamChange : null;
    this.announceDebounceMs = isFiniteNum(this.opts.announceDebounceMs) ? this.opts.announceDebounceMs : 0;

    this._ac = typeof AbortController !== "undefined" ? new AbortController() : null;
    this._announceTimer = 0;
    this._fmtBufPtr = 0;
    this._fmtBufCap = 128;
    this._paramValPtr = 0;
    this._specs = (params || []).map((p, i) => normalizeParamSpec(p, i));
    this._values = new Map();
    this._elements = new Map();

    this._ensureWasmScratch();
    this._injectStyles();
    this._mount();
    this.syncFromHost();
  }

  _ensureWasmScratch() {
    const ex = this.host && this.host.ex;
    if (!ex || typeof ex.blood_alloc !== "function") return;
    if (typeof ex.blood_dsp_v1_param_format === "function") {
      this._fmtBufPtr = ex.blood_alloc(this._fmtBufCap, 1);
    }
    if (typeof ex.blood_dsp_v1_param_get === "function") {
      this._paramValPtr = ex.blood_alloc(8, 8);
    }
  }

  _injectStyles() {
    const head = this.doc.head || this.doc.documentElement;
    if (!head || typeof this.doc.getElementById !== "function") return;
    if (this.doc.getElementById(STYLE_ELEMENT_ID)) return;
    const style = this.doc.createElement("style");
    style.id = STYLE_ELEMENT_ID;
    style.textContent = OVERLAY_CSS;
    head.appendChild(style);
  }

  _mount() {
    this.rootEl = this.doc.createElement("div");
    this.rootEl.className = "blood-a11y-root blood-a11y-sr-only";
    this.rootEl.setAttribute("role", "group");
    this.rootEl.setAttribute("aria-label", this.opts.label || "Blood DSP Plugin Controls");

    const sig = this._ac ? { signal: this._ac.signal } : undefined;

    for (const spec of this._specs) {
      const el = this.doc.createElement("div");
      el.className = "blood-a11y-control blood-a11y-sr-only";
      el.tabIndex = 0;
      el.setAttribute("tabindex", "0");
      el.setAttribute("role", spec.isCheckbox ? "checkbox" : "slider");
      el.setAttribute("aria-label", spec.name);
      el.setAttribute("data-param-id", String(spec.id));
      el.setAttribute("data-param-symbol", spec.symbol);

      if (!spec.isCheckbox) {
        el.setAttribute("aria-valuemin", String(spec.min));
        el.setAttribute("aria-valuemax", String(spec.max));
      }

      const initialVal = this._readInitialValue(spec);
      this._values.set(spec.id, initialVal);
      this._elements.set(spec.id, el);
      this._applyElementAria(spec, el, initialVal, spec.valueText);

      el.addEventListener("keydown", (ev) => this._handleKeyDown(spec, ev), sig);
      el.addEventListener("click", () => {
        if (spec.isCheckbox) {
          const cur = this._values.get(spec.id) ?? spec.def;
          const next = cur >= 0.5 ? spec.min : spec.max;
          this._commitUserValue(spec, next);
        }
      }, sig);

      this.rootEl.appendChild(el);
    }

    this.liveEl = this.doc.createElement("div");
    this.liveEl.className = "blood-a11y-live";
    this.liveEl.setAttribute("role", "status");
    this.liveEl.setAttribute("aria-live", "polite");
    this.liveEl.setAttribute("aria-atomic", "true");
    this.rootEl.appendChild(this.liveEl);

    if (this.container) {
      this.container.appendChild(this.rootEl);
    }
  }

  _readInitialValue(spec) {
    const fromHost = this._readHostParam(spec.id);
    return isFiniteNum(fromHost) ? clamp(fromHost, spec.min, spec.max) : spec.def;
  }

  _readHostParam(id) {
    if (!this.host) return null;
    if (typeof this.host.getParam === "function") {
      const v = this.host.getParam(id);
      if (isFiniteNum(v)) return v;
    }
    const ex = this.host.ex;
    if (ex && typeof ex.blood_dsp_v1_param_get === "function" && this._paramValPtr) {
      if (ex.blood_dsp_v1_param_get(this.host.sharedHandle, id, this._paramValPtr) === 1) {
        const dv = new DataView(ex.memory.buffer);
        const v = dv.getFloat64(this._paramValPtr, true);
        if (isFiniteNum(v)) return v;
      }
    }
    if (this.host._lastParams && this.host._lastParamsValid
        && id >= 0 && id < this.host._lastParams.length && this.host._lastParamsValid[id] === 1) {
      return this.host._lastParams[id];
    }
    return null;
  }

  _formatParamValue(spec, val, explicitText = null) {
    if (typeof explicitText === "string" && explicitText.length > 0) {
      return explicitText;
    }
    if (spec.format) {
      return String(spec.format(val, spec));
    }
    if (this.formatValueCb) {
      return String(this.formatValueCb(spec, val));
    }
    if (this.host && typeof this.host.formatParam === "function") {
      const s = this.host.formatParam(spec.id, val);
      if (typeof s === "string" && s.length > 0) return s;
    }
    const ex = this.host && this.host.ex;
    if (ex && typeof ex.blood_dsp_v1_param_format === "function" && this._fmtBufPtr && UTF8_DECODER) {
      const bytes = new Uint8Array(ex.memory.buffer, this._fmtBufPtr, this._fmtBufCap);
      bytes.fill(0);
      const rc = ex.blood_dsp_v1_param_format(
        this.host.sharedHandle,
        spec.id,
        val,
        this._fmtBufPtr,
        this._fmtBufCap - 1
      );
      if (rc === 1) {
        const view = new Uint8Array(ex.memory.buffer, this._fmtBufPtr, this._fmtBufCap);
        let end = 0;
        while (end < view.length && view[end] !== 0) end++;
        if (end > 0) {
          return UTF8_DECODER.decode(view.subarray(0, end));
        }
      }
    }
    return defaultFormatValue(spec, val);
  }

  _applyElementAria(spec, el, val, explicitText = null) {
    const text = this._formatParamValue(spec, val, explicitText);
    if (spec.isCheckbox) {
      el.setAttribute("aria-checked", val >= 0.5 ? "true" : "false");
    } else {
      el.setAttribute("aria-valuenow", formatAriaNumber(val, spec.isStepped));
    }
    el.setAttribute("aria-valuetext", text);
    el.textContent = `${spec.name}: ${text}`;
    return text;
  }

  _commitUserValue(spec, rawNext) {
    let next = clamp(rawNext, spec.min, spec.max);
    if (spec.isStepped) {
      next = clamp(Math.round(next), spec.min, spec.max);
    }
    this._values.set(spec.id, next);

    if (this.host && typeof this.host.setParamFromHost === "function") {
      this.host.setParamFromHost(spec.id, next);
    }

    const el = this._elements.get(spec.id);
    const formatted = el ? this._applyElementAria(spec, el, next) : this._formatParamValue(spec, next);

    if (this.onParamChange) {
      this.onParamChange(spec.id, next, formatted);
    }
    this.announce(`${spec.name}: ${formatted}`);
    return next;
  }

  _handleKeyDown(spec, ev) {
    if (!ev || ev.metaKey || ev.ctrlKey || ev.altKey) return;
    const key = ev.key;
    const cur = this._values.get(spec.id) ?? spec.def;

    if (key === " " || key === "Space" || key === "Spacebar" || ev.code === "Space") {
      ev.preventDefault();
      if (spec.isCheckbox) {
        const next = cur >= 0.5 ? spec.min : spec.max;
        this._commitUserValue(spec, next);
      } else {
        this._commitUserValue(spec, spec.def);
      }
      return;
    }

    if (spec.isCheckbox) {
      if (key === "Enter") {
        ev.preventDefault();
        const next = cur >= 0.5 ? spec.min : spec.max;
        this._commitUserValue(spec, next);
      } else if (key === "Home") {
        ev.preventDefault();
        this._commitUserValue(spec, spec.min);
      } else if (key === "End") {
        ev.preventDefault();
        this._commitUserValue(spec, spec.max);
      }
      return;
    }

    const delta = ev.shiftKey ? spec.fineStep : spec.step;
    if (key === "ArrowUp" || key === "ArrowRight") {
      ev.preventDefault();
      this._commitUserValue(spec, cur + delta);
    } else if (key === "ArrowDown" || key === "ArrowLeft") {
      ev.preventDefault();
      this._commitUserValue(spec, cur - delta);
    } else if (key === "PageUp") {
      ev.preventDefault();
      this._commitUserValue(spec, cur + spec.pageStep);
    } else if (key === "PageDown") {
      ev.preventDefault();
      this._commitUserValue(spec, cur - spec.pageStep);
    } else if (key === "Home") {
      ev.preventDefault();
      this._commitUserValue(spec, spec.min);
    } else if (key === "End") {
      ev.preventDefault();
      this._commitUserValue(spec, spec.max);
    }
  }

  /**
   * Synchronizes a single parameter's semantic ARIA attributes from host/UI state.
   */
  syncParam(id, value, valueText = null) {
    const spec = this._specs.find((s) => s.id === id);
    const el = this._elements.get(id);
    if (!spec || !el || !isFiniteNum(value)) return false;
    const clamped = clamp(value, spec.min, spec.max);
    this._values.set(id, clamped);
    this._applyElementAria(spec, el, clamped, valueText);
    return true;
  }

  /**
   * Pulls every parameter's current value from `host` and updates DOM ARIA attributes.
   */
  syncFromHost() {
    let updated = 0;
    for (const spec of this._specs) {
      const v = this._readHostParam(spec.id);
      if (isFiniteNum(v)) {
        const clamped = clamp(v, spec.min, spec.max);
        this._values.set(spec.id, clamped);
        const el = this._elements.get(spec.id);
        if (el) this._applyElementAria(spec, el, clamped);
        updated++;
      }
    }
    return updated;
  }

  /**
   * Synchronizes semantic labels, values, and states from a Pure-Blood `A11yTree.to_aria_json()` payload.
   */
  syncFromAriaJson(jsonOrObj) {
    const payload = typeof jsonOrObj === "string" ? JSON.parse(jsonOrObj) : jsonOrObj;
    if (!payload || !Array.isArray(payload.nodes)) return 0;
    let updated = 0;
    for (const node of payload.nodes) {
      if (!isFiniteNum(node.param_id) || node.param_id < 0) continue;
      const spec = this._specs.find((s) => s.id === node.param_id);
      const el = this._elements.get(node.param_id);
      if (!spec || !el) continue;
      if (typeof node.label === "string" && node.label.length > 0) {
        spec.name = node.label;
        el.setAttribute("aria-label", node.label);
      }
      const val = isFiniteNum(node.cur_val) ? node.cur_val : (this._values.get(spec.id) ?? spec.def);
      this._values.set(spec.id, clamp(val, spec.min, spec.max));
      this._applyElementAria(spec, el, clamp(val, spec.min, spec.max), node.value_text || null);
      if (node.enabled === false) {
        el.setAttribute("aria-disabled", "true");
      } else {
        el.removeAttribute("aria-disabled");
      }
      updated++;
    }
    return updated;
  }

  /**
   * Announces a polite status message via the centralized `aria-live="polite"` region.
   */
  announce(message) {
    if (!this.liveEl) return;
    const text = String(message || "");
    if (this._announceTimer) {
      clearTimeout(this._announceTimer);
      this._announceTimer = 0;
    }
    if (this.announceDebounceMs > 0) {
      this._announceTimer = setTimeout(() => {
        this._announceTimer = 0;
        if (this.liveEl) this.liveEl.textContent = text;
      }, this.announceDebounceMs);
    } else {
      this.liveEl.textContent = text;
    }
  }

  getElementForParam(id) {
    return this._elements.get(id) || null;
  }

  getElements() {
    return Array.from(this._elements.values());
  }

  focusParam(id) {
    const el = this._elements.get(id);
    if (el && typeof el.focus === "function") {
      el.focus();
      return true;
    }
    return false;
  }

  destroy() {
    if (this._announceTimer) {
      clearTimeout(this._announceTimer);
      this._announceTimer = 0;
    }
    if (this._ac) this._ac.abort();
    if (this.rootEl && typeof this.rootEl.remove === "function") {
      this.rootEl.remove();
    } else if (this.rootEl && this.rootEl.parentNode) {
      this.rootEl.parentNode.removeChild(this.rootEl);
    }
    this._elements.clear();
    this._values.clear();
    this.rootEl = null;
    this.liveEl = null;
  }
}

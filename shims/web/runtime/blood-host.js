/**
 * Blood DSP — Standalone Web ESM Host & Accessible Shadow DOM View
 *
 * - Compiles bare `wasm32-unknown` (0-import) Blood modules via compileStreaming w/ arrayBuffer fallback
 * - Auto-selects SharedArrayBuffer SPSC ring when crossOriginIsolated, transparently
 *   falling back to MessagePort on Safari or non-COOP pages
 * - Enforces mandatory Web Audio `0->0` connected silent dummy output for MIDI-only plugins (`PathogenArp`)
 * - Enforces WebMIDI permission discipline (`{ sysex: false }` unless explicitly required) + QWERTY fallback
 * - Exposes `<blood-dsp-view>` Custom Element with Shadow DOM (`delegatesFocus: true`) + semantic ARIA mirror
 */

const BLOOD_EVT_NOTE_ON     = 0;
const BLOOD_EVT_NOTE_OFF    = 1;
const BLOOD_EVT_PARAM_VALUE = 5;
const BLOOD_EVT_MIDI1       = 10;

const SAB_RING_MASK = 255;
const SAB_ENTRY_I32 = 8;
const SAB_BYTES = (2 + 256 * SAB_ENTRY_I32) * 4;

export async function compileBloodWasm(wasmUrl) {
  const resp = await fetch(wasmUrl);
  if (typeof WebAssembly.compileStreaming === "function") {
    try {
      return await WebAssembly.compileStreaming(resp.clone());
    } catch {
      // Fallback for servers missing application/wasm MIME type
    }
  }
  return WebAssembly.compile(await resp.arrayBuffer());
}

export function canUseSabTransport() {
  return Boolean(globalThis.crossOriginIsolated && typeof SharedArrayBuffer === "function");
}

export async function createBloodPluginNode(audioCtx, config) {
  const {
    wasmUrl,
    workletUrl = new URL("./blood-worklet.js", import.meta.url).href,
    pluginIndex = 0,
    audioInBuses = 1,
    audioOutBuses = 1,
    hasNoteOut = false,
    forceMessagePort = false,
  } = config;

  const [wasmModule] = await Promise.all([
    compileBloodWasm(wasmUrl),
    audioCtx.audioWorklet.addModule(workletUrl),
  ]);

  const useSab = !forceMessagePort && canUseSabTransport();
  const sabEventBuf = useSab ? new SharedArrayBuffer(SAB_BYTES) : null;
  const sabI32 = sabEventBuf ? new Int32Array(sabEventBuf) : null;
  const sabF64 = sabEventBuf ? new Float64Array(sabEventBuf) : null;

  // Mandatory Web Audio 0->0 rule: MIDI-only plugins use a connected 1-ch silent dummy output
  // so the AudioWorklet clock runs without throwing NotSupportedError!
  const numberOfInputs = audioInBuses;
  const numberOfOutputs = audioOutBuses > 0 ? audioOutBuses : 1;
  const outputChannelCount = audioOutBuses > 0 ? [2] : [1];

  const node = new AudioWorkletNode(audioCtx, "blood-dsp-worklet", {
    numberOfInputs,
    numberOfOutputs,
    outputChannelCount,
    processorOptions: {
      wasmModule,
      pluginIndex,
      audioInBuses,
      audioOutBuses,
      hasNoteOut,
      sabEventBuf,
    },
  });

  // For 0->0 MIDI-only plugins, connect silent dummy output through a zero-gain sink to keep audio clock alive
  let dummySink = null;
  if (audioOutBuses === 0) {
    dummySink = audioCtx.createGain();
    dummySink.gain.value = 0.0;
    node.connect(dummySink);
    dummySink.connect(audioCtx.destination);
  }

  function pushSab(kind, offset, targetId, a, b, val) {
    if (!sabI32) return false;
    const w = Atomics.load(sabI32, 0);
    const r = Atomics.load(sabI32, 1);
    if (((w - r) | 0) >= 255) return false;
    const idx = 2 + (w & SAB_RING_MASK) * SAB_ENTRY_I32;
    sabI32[idx + 0] = kind;
    sabI32[idx + 1] = offset | 0;
    sabI32[idx + 2] = targetId | 0;
    sabI32[idx + 3] = a | 0;
    sabI32[idx + 4] = b | 0;
    sabF64[(idx + 6) >> 1] = val;
    Atomics.store(sabI32, 0, (w + 1) | 0);
    return true;
  }

  const midiListeners = new Set();
  const faultListeners = new Set();
  const rtStatusListeners = new Set();

  const readyPromise = new Promise((resolve) => {
    node.port.onmessage = (e) => {
      const msg = e.data;
      if (!msg) return;
      if (msg.type === "ready") resolve(msg);
      else if (msg.type === "midiOut") {
        for (const fn of midiListeners) fn(msg.events);
      } else if (msg.type === "rtStatus") {
        for (const fn of rtStatusListeners) fn(msg.status, msg.hits);
      } else if (msg.type === "fault") {
        for (const fn of faultListeners) fn(msg);
      }
    };
  });

  return {
    node,
    dummySink,
    transport: useSab ? "sab" : "messageport",
    ready: readyPromise,
    setParam(id, value, offset = 0) {
      if (!pushSab(BLOOD_EVT_PARAM_VALUE, offset, id, 0, 0, value)) {
        node.port.postMessage({ type: "param", id, value, offset });
      }
    },
    noteOn(channel, key, velocity = 0.8, offset = 0) {
      if (!pushSab(BLOOD_EVT_NOTE_ON, offset, 0, channel, key, velocity)) {
        node.port.postMessage({ type: "noteOn", channel, key, velocity, offset });
      }
    },
    noteOff(channel, key, velocity = 0.0, offset = 0) {
      if (!pushSab(BLOOD_EVT_NOTE_OFF, offset, 0, channel, key, velocity)) {
        node.port.postMessage({ type: "noteOff", channel, key, velocity, offset });
      }
    },
    sendMidi(bytes, offset = 0) {
      if (!pushSab(BLOOD_EVT_MIDI1, offset, bytes[2] || 0, bytes[0], bytes[1] || 0, 0)) {
        node.port.postMessage({ type: "midi", bytes, offset });
      }
    },
    sendSysEx(bytes, offset = 0) {
      node.port.postMessage({ type: "sysex", bytes: Uint8Array.from(bytes), offset });
    },
    setTransport(playing, tempoBpm, songPosBeats) {
      node.port.postMessage({ type: "transport", playing, tempoBpm, songPosBeats });
    },
    reset() {
      node.port.postMessage({ type: "reset" });
    },
    loadState(bytes) {
      node.port.postMessage({ type: "loadState", bytes: bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes) });
    },
    dispose() {
      midiListeners.clear();
      faultListeners.clear();
      rtStatusListeners.clear();
      try { node.port.postMessage({ type: "dispose" }); } catch {}
      try { node.port.onmessage = null; } catch {}
      try { node.disconnect(); } catch {}
      if (dummySink) { try { dummySink.disconnect(); } catch {} }
    },
    onRtStatus(fn) {
      rtStatusListeners.add(fn);
      return () => rtStatusListeners.delete(fn);
    },
    onMidiOut(fn) {
      midiListeners.add(fn);
      return () => midiListeners.delete(fn);
    },
    onFault(fn) {
      faultListeners.add(fn);
      return () => faultListeners.delete(fn);
    },
  };
}

/**
 * WebMIDI permission discipline: ALWAYS requests `{ sysex: false }` unless the
 * plugin explicitly needs SysEx (`allowSysEx: true`), avoiding Chrome's scary
 * permission prompt on ordinary effects & synths!
 */
export async function connectWebMidi(pluginHost, { allowSysEx = false } = {}) {
  if (!navigator.requestMIDIAccess) return { supported: false, inputs: 0 };
  const access = await navigator.requestMIDIAccess({ sysex: Boolean(allowSysEx) });
  let count = 0;
  for (const input of access.inputs.values()) {
    count++;
    input.onmidimessage = (ev) => {
      const d = ev.data;
      if (!d || d.length === 0) return;
      if (d[0] === 0xF0) pluginHost.sendSysEx(d);
      else pluginHost.sendMidi(d);
    };
  }
  return { supported: true, inputs: count, sysexGranted: Boolean(access.sysexEnabled) };
}

/**
 * Accessible Shadow DOM Custom Element mirroring plugin controls as real semantic
 * `<input type="range">` / `<button>` elements alongside the canvas surface.
 */
const BaseElement = typeof HTMLElement !== "undefined" ? HTMLElement : class {};

export class BloodDspViewElement extends BaseElement {
  constructor() {
    super();
    this._root = this.attachShadow({ mode: "open", delegatesFocus: true });
    this._controls = [];
  }

  renderControls(title, specs, onChange) {
    this._controls = specs;
    const style = document.createElement("style");
    style.textContent = `
      :host { display: block; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; color: #f4f4f6; }
      .panel { background: #16181e; border: 1px solid #2b2f3a; border-radius: 10px; padding: 16px; }
      .hdr { display: flex; justify-content: space-between; align-items: baseline; margin-bottom: 12px; }
      .title { font-size: 16px; font-weight: 700; letter-spacing: 0.06em; color: #f8fafc; }
      .grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(150px, 1fr)); gap: 12px; }
      label { display: flex; flex-direction: column; gap: 6px; font-size: 12px; color: #a1a8b8; }
      input[type="range"] { accent-color: #d92638; width: 100%; }
      button.toggle { background: #232732; color: #f4f4f6; border: 1px solid #3c4252; border-radius: 6px; padding: 8px; cursor: pointer; }
      button.toggle[aria-pressed="true"] { background: #d92638; border-color: #f43f5e; }
    `;
    const panel = document.createElement("section");
    panel.className = "panel";
    panel.setAttribute("aria-label", title);

    const hdr = document.createElement("div");
    hdr.className = "hdr";
    const h = document.createElement("span");
    h.className = "title";
    h.textContent = title;
    hdr.appendChild(h);
    panel.appendChild(hdr);

    const grid = document.createElement("div");
    grid.className = "grid";

    for (const sp of specs) {
      if (sp.toggle) {
        const btn = document.createElement("button");
        btn.className = "toggle";
        btn.type = "button";
        let on = sp.defaultValue >= 0.5;
        btn.setAttribute("aria-pressed", String(on));
        btn.textContent = `${sp.name}: ${on ? "ON" : "OFF"}`;
        btn.addEventListener("click", () => {
          on = !on;
          btn.setAttribute("aria-pressed", String(on));
          btn.textContent = `${sp.name}: ${on ? "ON" : "OFF"}`;
          onChange(sp.id, on ? 1.0 : 0.0);
        });
        grid.appendChild(btn);
      } else {
        const lbl = document.createElement("label");
        const txt = document.createElement("span");
        txt.textContent = `${sp.name}: ${sp.defaultValue}`;
        const inp = document.createElement("input");
        inp.type = "range";
        inp.min = String(sp.min);
        inp.max = String(sp.max);
        inp.step = sp.step ? String(sp.step) : "any";
        inp.value = String(sp.defaultValue);
        inp.setAttribute("aria-label", sp.name);
        inp.addEventListener("input", () => {
          const v = Number(inp.value);
          txt.textContent = `${sp.name}: ${Number.isInteger(v) ? v : v.toFixed(2)}`;
          onChange(sp.id, v);
        });
        lbl.appendChild(txt);
        lbl.appendChild(inp);
        grid.appendChild(lbl);
      }
    }
    panel.appendChild(grid);
    this._root.replaceChildren(style, panel);
  }
}

if (typeof customElements !== "undefined" && !customElements.get("blood-dsp-view")) {
  customElements.define("blood-dsp-view", BloodDspViewElement);
}

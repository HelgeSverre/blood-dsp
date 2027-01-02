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
export const SAB_EVENT_BYTES = (2 + 256 * SAB_ENTRY_I32) * 4;            // 8200 bytes (8-byte aligned)
export const SAB_RT_BLOB_MAX_BYTES = 8192;                                // 2048 floats
export const SAB_RT_BLOB_OFFSET = SAB_EVENT_BYTES;                        // 8200 bytes
export const SAB_RT_BLOB_SEQ_I32 = SAB_RT_BLOB_OFFSET >>> 2;              // i32[2050]
export const SAB_RT_BLOB_LEN_I32 = SAB_RT_BLOB_SEQ_I32 + 1;               // i32[2051]
export const SAB_RT_BLOB_DATA_OFFSET = SAB_RT_BLOB_OFFSET + 8;            // 8208 bytes (16-byte aligned)
export const SAB_TOTAL_BYTES = SAB_RT_BLOB_DATA_OFFSET + SAB_RT_BLOB_MAX_BYTES; // 16400 bytes

const _sabBlobScratch = new Uint8Array(new ArrayBuffer(SAB_RT_BLOB_MAX_BYTES));

export function createBloodSab() {
  return new SharedArrayBuffer(SAB_TOTAL_BYTES);
}

/**
 * Interprets an RT telemetry blob `Uint8Array` as a `Float32Array` view (zero-copy when 4-byte aligned).
 */
export function rtBlobAsFloat32(bytes) {
  if (!bytes || bytes.byteLength < 4) return null;
  const count = bytes.byteLength >>> 2;
  if ((bytes.byteOffset & 3) === 0) {
    return new Float32Array(bytes.buffer, bytes.byteOffset, count);
  }
  const aligned = new Uint8Array(count * 4);
  aligned.set(bytes.subarray(0, count * 4));
  return new Float32Array(aligned.buffer);
}

/**
 * Lock-free seqlock writer for the SAB `rtBlob` region (odd seq before write, even seq after).
 */
export function writeSabRtBlob(sab, bytes) {
  if (!sab || sab.byteLength < SAB_TOTAL_BYTES) return false;
  const i32 = new Int32Array(sab);
  const dst = new Uint8Array(sab, SAB_RT_BLOB_DATA_OFFSET, SAB_RT_BLOB_MAX_BYTES);
  const src = bytes
    ? (bytes instanceof Uint8Array
        ? bytes
        : (ArrayBuffer.isView(bytes)
            ? new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength)
            : new Uint8Array(bytes)))
    : null;
  const len = src ? Math.min(src.byteLength, SAB_RT_BLOB_MAX_BYTES) : 0;
  const prev = Atomics.load(i32, SAB_RT_BLOB_SEQ_I32);
  const seqOdd = ((prev & 1) ? prev : (prev + 1)) | 1;
  Atomics.store(i32, SAB_RT_BLOB_SEQ_I32, seqOdd);
  Atomics.store(i32, SAB_RT_BLOB_LEN_I32, len);
  if (len > 0) {
    dst.set(len === src.byteLength ? src : src.subarray(0, len), 0);
  }
  let seqEven = (seqOdd + 1) | 0;
  if (seqEven === 0) seqEven = 2;
  Atomics.store(i32, SAB_RT_BLOB_SEQ_I32, seqEven);
  return true;
}

/**
 * Internal seqlock reader returning `{ ok, seq, bytes }`. Retries if the sequence counter is odd or
 * changes during copy so partial/torn payloads are never returned.
 */
function readSabRtBlobWithSeq(sabI32, sabBlobU8, outBuf, maxRetries) {
  const scratch = (outBuf && outBuf.byteLength >= SAB_RT_BLOB_MAX_BYTES) ? outBuf : _sabBlobScratch;
  for (let attempt = 0; attempt < maxRetries; attempt++) {
    const s1 = Atomics.load(sabI32, SAB_RT_BLOB_SEQ_I32);
    if (s1 === 0) return { ok: true, seq: 0, bytes: null };
    if ((s1 & 1) !== 0) continue;
    const len = Atomics.load(sabI32, SAB_RT_BLOB_LEN_I32);
    if (len < 0 || len > SAB_RT_BLOB_MAX_BYTES) continue;
    if (len > 0) {
      scratch.set(sabBlobU8.subarray(0, len), 0);
    }
    const s2 = Atomics.load(sabI32, SAB_RT_BLOB_SEQ_I32);
    if (s1 === s2) {
      if (len === 0) return { ok: true, seq: s2, bytes: null };
      if (outBuf && outBuf.byteLength >= len) {
        if (scratch !== outBuf) outBuf.set(scratch.subarray(0, len), 0);
        return { ok: true, seq: s2, bytes: outBuf.subarray(0, len) };
      }
      return { ok: true, seq: s2, bytes: scratch.slice(0, len) };
    }
  }
  return { ok: false, seq: 0, bytes: null };
}

/**
 * Torn-free seqlock reader for the SAB `rtBlob` region. Returns a `Uint8Array` (or `null` if
 * never written, zero-length, or writer held lock across all retries).
 */
export function readSabRtBlob(sab, outBuf = null, maxRetries = 8) {
  if (!sab || sab.byteLength < SAB_TOTAL_BYTES) return null;
  const i32 = new Int32Array(sab);
  const blobU8 = new Uint8Array(sab, SAB_RT_BLOB_DATA_OFFSET, SAB_RT_BLOB_MAX_BYTES);
  return readSabRtBlobWithSeq(i32, blobU8, outBuf, maxRetries).bytes;
}

const WASM_MODULE_CACHE = new Map();

async function fetchAndCompileBloodWasm(wasmUrl) {
  const resp = await fetch(wasmUrl);
  if (!resp.ok) {
    throw new Error(`${new URL(resp.url).pathname} is missing (HTTP ${resp.status}). In a checkout, run: just build-core-wasm`);
  }
  if (typeof WebAssembly.compileStreaming === "function") {
    try {
      return await WebAssembly.compileStreaming(resp.clone());
    } catch {
      // Fallback for servers missing application/wasm MIME type
    }
  }
  return WebAssembly.compile(await resp.arrayBuffer());
}

/**
 * Fetches and compiles a plugin module once per URL. The editor and the audio worklet instantiate
 * the same compiled `WebAssembly.Module`, and going back to a plugin does not compile it again.
 */
export function compileBloodWasm(wasmUrl) {
  const key = new URL(wasmUrl, globalThis.location ? globalThis.location.href : undefined).href;
  let pending = WASM_MODULE_CACHE.get(key);
  if (!pending) {
    pending = fetchAndCompileBloodWasm(wasmUrl);
    WASM_MODULE_CACHE.set(key, pending);
    pending.catch(() => { if (WASM_MODULE_CACHE.get(key) === pending) WASM_MODULE_CACHE.delete(key); });
  }
  return pending;
}

export function canUseSabTransport() {
  return Boolean(globalThis.crossOriginIsolated && typeof SharedArrayBuffer === "function");
}

export async function createBloodPluginNode(audioCtx, config) {
  const {
    wasmUrl,
    // An already compiled module (for example the editor's) is used as it is.
    wasmModule: givenModule = null,
    workletUrl = new URL("./blood-worklet.js", import.meta.url).href,
    pluginIndex = 0,
    audioInBuses = 1,
    audioOutBuses = 1,
    hasNoteOut = false,
    forceMessagePort = false,
  } = config;

  const [wasmModule] = await Promise.all([
    givenModule || compileBloodWasm(wasmUrl),
    audioCtx.audioWorklet.addModule(workletUrl),
  ]);

  const useSab = !forceMessagePort && canUseSabTransport();
  const sabEventBuf = useSab ? createBloodSab() : null;
  const sabI32 = sabEventBuf ? new Int32Array(sabEventBuf) : null;
  const sabF64 = sabEventBuf ? new Float64Array(sabEventBuf) : null;
  const sabBlobU8 = sabEventBuf
    ? new Uint8Array(sabEventBuf, SAB_RT_BLOB_DATA_OFFSET, SAB_RT_BLOB_MAX_BYTES)
    : null;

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
  const rtBlobListeners = new Set();
  const latencyListeners = new Set();
  let latencySamples = 0;

  let latestRtBlob = null;
  let latestRtBlobDirty = false;
  let lastSabBlobSeq = 0;
  let sabPollTimer = 0;
  let sabPollIsRaf = false;
  let disposed = false;

  function pollRtBlob() {
    if (disposed) return null;
    if (sabI32 && sabBlobU8) {
      const curSeq = Atomics.load(sabI32, SAB_RT_BLOB_SEQ_I32);
      if (curSeq === 0 || curSeq === lastSabBlobSeq || (curSeq & 1) !== 0) {
        return null;
      }
      const res = readSabRtBlobWithSeq(sabI32, sabBlobU8, null, 8);
      if (res.ok && res.seq !== 0 && res.seq !== lastSabBlobSeq) {
        lastSabBlobSeq = res.seq;
        latestRtBlob = res.bytes;
        if (res.bytes) {
          for (const fn of rtBlobListeners) fn(res.bytes);
        }
        return res.bytes;
      }
      return null;
    }
    if (latestRtBlobDirty) {
      latestRtBlobDirty = false;
      return latestRtBlob;
    }
    return null;
  }

  function stopSabBlobPoller() {
    if (!sabPollTimer) return;
    if (sabPollIsRaf && typeof cancelAnimationFrame === "function") {
      cancelAnimationFrame(sabPollTimer);
    } else {
      clearInterval(sabPollTimer);
    }
    sabPollTimer = 0;
    sabPollIsRaf = false;
  }

  function ensureSabBlobPoller() {
    if (disposed || !sabI32 || !sabBlobU8 || sabPollTimer || rtBlobListeners.size === 0) return;
    if (typeof requestAnimationFrame === "function") {
      sabPollIsRaf = true;
      const step = () => {
        if (disposed || rtBlobListeners.size === 0) {
          sabPollTimer = 0;
          sabPollIsRaf = false;
          return;
        }
        pollRtBlob();
        sabPollTimer = requestAnimationFrame(step);
      };
      sabPollTimer = requestAnimationFrame(step);
    } else {
      sabPollIsRaf = false;
      sabPollTimer = setInterval(() => {
        if (disposed || rtBlobListeners.size === 0) {
          stopSabBlobPoller();
          return;
        }
        pollRtBlob();
      }, 16);
    }
  }

  const fileWaiters = new Map(); // sendFile id -> resolver
  let fileSeq = 0;

  const readyPromise = new Promise((resolve) => {
    node.port.onmessage = (e) => {
      const msg = e.data;
      if (!msg) return;
      if (msg.type === "ready") {
        latencySamples = msg.latencySamples >>> 0;
        resolve(msg);
      } else if (msg.type === "latency") {
        latencySamples = msg.latencySamples >>> 0;
        for (const fn of latencyListeners) fn(latencySamples);
      } else if (msg.type === "midiOut") {
        for (const fn of midiListeners) fn(msg.events, { frame: msg.frame, sampleRate: msg.sampleRate });
      } else if (msg.type === "rtStatus") {
        for (const fn of rtStatusListeners) fn(msg.status, msg.hits);
      } else if (msg.type === "rtBlob") {
        const bytes = msg.data instanceof Uint8Array
          ? msg.data
          : (msg.data ? new Uint8Array(msg.data) : null);
        if (bytes && bytes.byteLength > 0) {
          latestRtBlob = bytes;
          latestRtBlobDirty = true;
          for (const fn of rtBlobListeners) fn(bytes);
        } else {
          latestRtBlob = null;
          latestRtBlobDirty = false;
        }
      } else if (msg.type === "fileResult") {
        const done = fileWaiters.get(msg.id);
        if (done) { fileWaiters.delete(msg.id); done(!!msg.accepted); }
      } else if (msg.type === "fault") {
        for (const fn of faultListeners) fn(msg);
      }
    };
  });

  function getRtBlob(outBuf = null) {
    if (sabI32 && sabBlobU8) {
      const res = readSabRtBlobWithSeq(sabI32, sabBlobU8, outBuf, 8);
      return res.ok ? res.bytes : null;
    }
    if (!latestRtBlob) return null;
    if (outBuf && outBuf.byteLength >= latestRtBlob.byteLength) {
      outBuf.set(latestRtBlob, 0);
      return outBuf.subarray(0, latestRtBlob.byteLength);
    }
    return latestRtBlob;
  }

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
    /**
     * Sends a file to the audio instance (`blood_dsp_v1_gui_file`), after the editor instance took
     * the same bytes (`BloodCanvas2DHost.deliverFile`). The two do not share memory. The bytes are
     * copied, so the caller keeps its array. Resolves to true when the audio instance's hook
     * accepted the file, false when it rejected it or the node was disposed first.
     */
    sendFile(name, bytes) {
      const src = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
      const copy = src.slice();
      const nameBytes = new TextEncoder().encode(String(name || "").split(/[\\/]/).pop());
      const id = ++fileSeq;
      return new Promise((done) => {
        fileWaiters.set(id, done);
        node.port.postMessage({ type: "file", id, nameBytes, bytes: copy }, [copy.buffer]);
      });
    },
    getRtBlob,
    getRtBlobF32() {
      return rtBlobAsFloat32(getRtBlob());
    },
    pollRtBlob,
    dispose() {
      disposed = true;
      stopSabBlobPoller();
      midiListeners.clear();
      faultListeners.clear();
      rtStatusListeners.clear();
      latencyListeners.clear();
      rtBlobListeners.clear();
      latestRtBlob = null;
      for (const done of fileWaiters.values()) done(false);
      fileWaiters.clear();
      try { node.port.postMessage({ type: "dispose" }); } catch {}
      try { node.port.onmessage = null; } catch {}
      try { node.disconnect(); } catch {}
      if (dummySink) { try { dummySink.disconnect(); } catch {} }
    },
    onRtStatus(fn) {
      rtStatusListeners.add(fn);
      return () => rtStatusListeners.delete(fn);
    },
    /** The plugin's current latency in samples (kept up to date while it runs). */
    get latencySamples() { return latencySamples; },
    /** Calls `fn(samples)` whenever the plugin's latency changes while running. Returns an unsubscribe function. */
    onLatency(fn) {
      latencyListeners.add(fn);
      return () => latencyListeners.delete(fn);
    },
    onRtBlob(fn) {
      rtBlobListeners.add(fn);
      ensureSabBlobPoller();
      return () => {
        rtBlobListeners.delete(fn);
        if (rtBlobListeners.size === 0) stopSabBlobPoller();
      };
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

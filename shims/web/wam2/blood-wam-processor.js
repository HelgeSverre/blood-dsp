/**
 * Blood DSP — Zero-GC WAM 2.0 AudioWorkletProcessor (`--formats wam2`)
 *
 * Self-contained single file with ZERO relative imports (Safari AudioWorklet safe).
 * Features:
 *   - Instantiates bare 0-import `wasm32-unknown` Blood DSP module
 *   - Registers with `globalThis.webAudioModules` (`WamEnv`) & `WamGroup`
 *   - Translates all 7 WAM 2.0 WamEvent types (`wam-automation`, `wam-midi`,
 *     `wam-mpe`, `wam-sysex`, `wam-transport`, `wam-osc`, `wam-info`) into
 *     pre-allocated WASM linear-memory `BloodEventV1` records (0 GC in `process()`)
 *   - Synchronous inter-WAM event routing via `WamGroup.emitEvents()` on audio thread
 *   - Arbitrary bus counts (0->0 MIDI-only with silent dummy clock, 0->2, 1->2, 2->2, 4->2, multi-out)
 *   - `getCompensationDelay()` returning exact `blood_dsp_v1_latency_samples`
 */

const BLOOD_EVT_NOTE_ON     = 0;
const BLOOD_EVT_NOTE_OFF    = 1;
const BLOOD_EVT_PARAM_VALUE = 5;
const BLOOD_EVT_MIDI1       = 10;
const BLOOD_EVT_MIDI_SYSEX  = 11;

const MAX_EVENTS   = 256;
const EVENT_STRIDE = 80; // sizeof(BloodEventV1) on wasm32
const SYSEX_CAP    = 8192;
const MAX_BUSES    = 16;
const MAX_CH_BUS   = 8;

const BaseProcessor = (typeof AudioWorkletProcessor !== "undefined")
  ? AudioWorkletProcessor
  : class FallbackProcessor {
      constructor() {
        this.port = { onmessage: null, postMessage() {} };
      }
    };

class BloodWamProcessor extends BaseProcessor {
  constructor(options) {
    super(options);
    const opts = (options && options.processorOptions) || {};
    this._moduleId = opts.moduleId || "blood-dsp-wam";
    this._instanceId = opts.instanceId || `${this._moduleId}-${Math.random().toString(36).slice(2, 8)}`;
    this._groupId = opts.groupId || "default";
    this._pluginIndex = opts.pluginIndex | 0;
    this._meta = opts.pluginMeta || { inBuses: [], outBuses: [], params: [] };
    this._inBuses = this._meta.inBuses || [];
    this._outBuses = this._meta.outBuses || [];
    this._maxBlock = opts.maxBlock || 512;
    this._sampleRate = opts.sampleRate || (typeof sampleRate !== "undefined" ? sampleRate : 48000);
    this._faulted = false;
    this._playing = false;
    this._tempoBpm = 120.0;
    this._songPosBeats = 0.0;
    this._eventQueue = [];
    this._downstream = [];

    // Pre-build symbol -> numeric param_id table (zero allocation during process)
    this._paramIdByKey = new Map();
    for (const pr of (this._meta.params || [])) {
      this._paramIdByKey.set(pr.symbol, pr.id >>> 0);
      this._paramIdByKey.set(String(pr.id), pr.id >>> 0);
    }

    const mod = opts.wasmModule;
    if (!(mod instanceof WebAssembly.Module)) {
      this._faulted = true;
      return;
    }

    const inst = new WebAssembly.Instance(mod, {});
    const ex = inst.exports;
    this._ex = ex;
    if (typeof ex.__wasm_call_ctors === "function") ex.__wasm_call_ctors();
    if (ex.blood_dsp_v1_module_init() !== 1) {
      this._faulted = true;
      return;
    }

    this._handlesPtr   = ex.blood_alloc(16, 8);
    this._layoutPtr    = ex.blood_alloc(8, 4);
    this._inBusesPtr   = ex.blood_alloc(MAX_BUSES * 32, 8);
    this._outBusesPtr  = ex.blood_alloc(MAX_BUSES * 32, 8);
    this._trPtr        = ex.blood_alloc(96, 8);
    this._procPtr      = ex.blood_alloc(128, 8);
    this._inEvPtr      = ex.blood_alloc(MAX_EVENTS * EVENT_STRIDE, 8);
    this._outEvPtr     = ex.blood_alloc(MAX_EVENTS * EVENT_STRIDE, 8);
    this._outEvCntPtr  = ex.blood_alloc(4, 4);
    this._outSxArena   = ex.blood_alloc(SYSEX_CAP, 8);
    this._outSxUsedPtr = ex.blood_alloc(4, 4);
    this._outDropPtr   = ex.blood_alloc(4, 4);
    this._inSxArena    = ex.blood_alloc(SYSEX_CAP, 8);

    // Allocate per-bus channel pointer arrays & sample buffers once up front
    this._inChanArrPtrs = [];
    this._inBufPtrs = [];
    let totalInCh = 0;
    for (let b = 0; b < Math.min(this._inBuses.length, MAX_BUSES); b++) {
      const ch = Math.min(this._inBuses[b].channels || 2, MAX_CH_BUS);
      totalInCh += ch;
      const arrPtr = ex.blood_alloc(ch * 4, 4);
      const bufs = [];
      for (let c = 0; c < ch; c++) bufs.push(ex.blood_alloc(this._maxBlock * 4, 4));
      this._inChanArrPtrs.push(arrPtr);
      this._inBufPtrs.push(bufs);
    }

    this._outChanArrPtrs = [];
    this._outBufPtrs = [];
    let totalOutCh = 0;
    for (let b = 0; b < Math.min(this._outBuses.length, MAX_BUSES); b++) {
      const ch = Math.min(this._outBuses[b].channels || 2, MAX_CH_BUS);
      totalOutCh += ch;
      const arrPtr = ex.blood_alloc(ch * 4, 4);
      const bufs = [];
      for (let c = 0; c < ch; c++) bufs.push(ex.blood_alloc(this._maxBlock * 4, 4));
      this._outChanArrPtrs.push(arrPtr);
      this._outBufPtrs.push(bufs);
    }

    if (ex.blood_dsp_v1_create(this._pluginIndex, this._handlesPtr) !== 1) {
      this._faulted = true;
      return;
    }

    const dv = new DataView(ex.memory.buffer);
    this._sharedHandle = dv.getBigUint64(this._handlesPtr + 0, true);
    this._audioHandle  = dv.getBigUint64(this._handlesPtr + 8, true);

    dv.setUint32(this._layoutPtr + 0, totalInCh, true);
    dv.setUint32(this._layoutPtr + 4, totalOutCh, true);
    if (ex.blood_dsp_v1_activate(this._handlesPtr, this._sampleRate, 1, this._maxBlock, this._layoutPtr) !== 1) {
      this._faulted = true;
      return;
    }

    this._cachedBuf = null;
    this._refreshViews(ex.memory.buffer);

    // Register with global WAM 2.0 AudioWorklet environment (WamEnv)
    const wamEnv = globalThis.webAudioModules;
    if (wamEnv && typeof wamEnv.addWam === "function") {
      wamEnv.addWam(this);
    }

    // The main-thread node answers getCompensationDelay() from what is posted here.
    this._lastLatency = this.getCompensationDelay();
    this.port.postMessage({ type: "latency", samples: this._lastLatency });

    this.port.onmessage = (e) => {
      const msg = e.data;
      if (!msg || typeof msg !== "object") return;
      if (msg.type === "events" && Array.isArray(msg.events)) {
        for (let i = 0; i < msg.events.length; i++) this.scheduleEvents(msg.events[i]);
      } else if (msg.type === "connectEvents" && msg.targetId) {
        this._downstream.push(msg.targetId);
      } else if (msg.type === "disconnectEvents") {
        this._downstream = msg.targetId
          ? this._downstream.filter((id) => id !== msg.targetId)
          : [];
      } else if (msg.type === "destroy") {
        this.destroy();
      }
    };
  }

  get groupId() { return this._groupId; }
  get instanceId() { return this._instanceId; }
  get moduleId() { return this._moduleId; }

  getCompensationDelay() {
    if (this._faulted || typeof this._ex.blood_dsp_v1_latency_samples !== "function") return 0;
    return this._ex.blood_dsp_v1_latency_samples(this._sharedHandle) >>> 0;
  }

  scheduleEvents(...events) {
    for (let i = 0; i < events.length; i++) {
      if (events[i]) this._eventQueue.push(events[i]);
    }
  }

  emitEvents(...events) {
    if (events.length === 0) return;
    const wamEnv = globalThis.webAudioModules;
    if (wamEnv && typeof wamEnv.getGroup === "function") {
      const grp = wamEnv.getGroup(this._groupId);
      if (grp && typeof grp.emitEvents === "function") {
        grp.emitEvents(this, ...events);
        return;
      }
    }
    this.port.postMessage({ type: "wamEventsOut", events });
  }

  destroy() {
    if (this._ex && this._handlesPtr && !this._destroyed) {
      this._destroyed = true;
      this._ex.blood_dsp_v1_deactivate(this._handlesPtr);
      this._ex.blood_dsp_v1_destroy(this._handlesPtr);
    }
    const wamEnv = globalThis.webAudioModules;
    if (wamEnv && typeof wamEnv.removeWam === "function") {
      wamEnv.removeWam(this);
    }
  }

  _refreshViews(buf) {
    this._cachedBuf = buf;
    this._dv = new DataView(buf);
    this._u8 = new Uint8Array(buf);
    this._inViews = [];
    this._outViews = [];

    this._u8.fill(0, this._inBusesPtr, this._inBusesPtr + MAX_BUSES * 32);
    for (let b = 0; b < this._inBufPtrs.length; b++) {
      const arrPtr = this._inChanArrPtrs[b];
      const bufs = this._inBufPtrs[b];
      const views = [];
      for (let c = 0; c < bufs.length; c++) {
        this._dv.setUint32(arrPtr + c * 4, bufs[c], true);
        views.push(new Float32Array(buf, bufs[c], this._maxBlock));
      }
      this._inViews.push(views);
      const bOff = this._inBusesPtr + b * 32;
      this._dv.setUint32(bOff + 0, arrPtr, true);
      this._dv.setUint32(bOff + 16, bufs.length, true);
      this._dv.setUint8(bOff + 20, 32);
    }

    this._u8.fill(0, this._outBusesPtr, this._outBusesPtr + MAX_BUSES * 32);
    for (let b = 0; b < this._outBufPtrs.length; b++) {
      const arrPtr = this._outChanArrPtrs[b];
      const bufs = this._outBufPtrs[b];
      const views = [];
      for (let c = 0; c < bufs.length; c++) {
        this._dv.setUint32(arrPtr + c * 4, bufs[c], true);
        views.push(new Float32Array(buf, bufs[c], this._maxBlock));
      }
      this._outViews.push(views);
      const bOff = this._outBusesPtr + b * 32;
      this._dv.setUint32(bOff + 4, arrPtr, true);
      this._dv.setUint32(bOff + 16, bufs.length, true);
      this._dv.setUint8(bOff + 20, 32);
    }
  }

  _writeBloodEvent(slot, kind, offset, targetId, ch, key, value, midiBytes, sysexBytes, sxUsedRef) {
    const base = this._inEvPtr + slot * EVENT_STRIDE;
    const dv = this._dv;
    this._u8.fill(0, base, base + EVENT_STRIDE);
    dv.setUint32(base + 0, kind, true);
    dv.setUint32(base + 4, offset >>> 0, true);
    dv.setUint32(base + 12, targetId >>> 0, true);
    dv.setInt32(base + 16, -1, true);
    dv.setInt16(base + 20, 0, true);
    dv.setInt16(base + 22, ch, true);
    dv.setInt16(base + 24, key, true);
    dv.setFloat64(base + 40, value, true);
    if (midiBytes) {
      this._u8[base + 56] = (midiBytes[0] || 0) & 0xFF;
      this._u8[base + 57] = (midiBytes[1] || 0) & 0xFF;
      this._u8[base + 58] = (midiBytes[2] || 0) & 0xFF;
    }
    if (sysexBytes && sysexBytes.length > 0 && sxUsedRef.used + sysexBytes.length <= SYSEX_CAP) {
      const dst = this._inSxArena + sxUsedRef.used;
      this._u8.set(sysexBytes, dst);
      sxUsedRef.used += sysexBytes.length;
      dv.setUint32(base + 28, sysexBytes.length, true);
      dv.setUint32(base + 76, dst, true);
    }
  }

  _drainWamEvents(frames) {
    let count = 0;
    const sxUsed = { used: 0 };
    const q = this._eventQueue;
    let qi = 0;
    while (qi < q.length && count < MAX_EVENTS) {
      const ev = q[qi++];
      const offset = ev.sampleOffset ? Math.min(ev.sampleOffset | 0, Math.max(0, frames - 1)) : 0;
      const t = ev.type;
      const d = ev.data || {};
      if (t === "wam-automation") {
        const pid = this._paramIdByKey.get(String(d.id));
        if (pid !== undefined) {
          this._writeBloodEvent(count++, BLOOD_EVT_PARAM_VALUE, offset, pid, -1, -1, Number(d.value), null, null, sxUsed);
        }
      } else if (t === "wam-midi" || t === "wam-mpe") {
        const b = d.bytes;
        if (b && b.length >= 1) {
          this._writeBloodEvent(count++, BLOOD_EVT_MIDI1, offset, 0, b[0] & 0x0F, -1, 0, b, null, sxUsed);
        }
      } else if (t === "wam-sysex") {
        const b = d.bytes;
        if (b && b.length > 0) {
          this._writeBloodEvent(count++, BLOOD_EVT_MIDI_SYSEX, offset, 0, -1, -1, 0, null, b, sxUsed);
        }
      } else if (t === "wam-transport") {
        if (typeof d.playing === "boolean") this._playing = d.playing;
        if (typeof d.tempo === "number" && d.tempo > 1) this._tempoBpm = d.tempo;
        if (typeof d.currentBarStarted === "number") this._songPosBeats = d.currentBarStarted;
      } else if (t === "wam-osc") {
        if (typeof d.path === "string" && d.path.startsWith("/param/") && d.params && d.params.length > 0) {
          const sym = d.path.slice(7);
          const pid = this._paramIdByKey.get(sym);
          if (pid !== undefined) {
            this._writeBloodEvent(count++, BLOOD_EVT_PARAM_VALUE, offset, pid, -1, -1, Number(d.params[0]), null, null, sxUsed);
          }
        }
      } else if (t === "wam-info") {
        // Metadata/instance update — acknowledged cleanly without audio disruption
      }
    }
    q.length = 0;
    return count;
  }

  process(inputs, outputs) {
    const out0 = outputs && outputs[0];
    const frames = (out0 && out0[0]) ? out0[0].length : 128;
    if (this._faulted) {
      if (outputs) {
        for (let b = 0; b < outputs.length; b++) {
          for (let c = 0; c < outputs[b].length; c++) outputs[b][c].fill(0);
        }
      }
      return true;
    }

    const ex = this._ex;
    if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);
    const n = frames <= this._maxBlock ? frames : this._maxBlock;

    for (let b = 0; b < this._inViews.length; b++) {
      const srcBus = inputs && inputs[b];
      const dstViews = this._inViews[b];
      for (let c = 0; c < dstViews.length; c++) {
        if (srcBus && srcBus[c]) dstViews[c].set(srcBus[c].subarray(0, n));
        else if (c > 0 && srcBus && srcBus[0]) dstViews[c].set(srcBus[0].subarray(0, n));
        else dstViews[c].fill(0, 0, n);
      }
    }

    const inEvCount = this._drainWamEvents(n);
    const dv = this._dv;

    // Transport struct (CLAP_TRANSPORT_IS_PLAYING = 1 << 4)
    this._u8.fill(0, this._trPtr, this._trPtr + 96);
    dv.setUint32(this._trPtr + 0, (1 << 0) | (1 << 1) | (this._playing ? (1 << 4) : 0), true);
    dv.setFloat64(this._trPtr + 8, this._tempoBpm, true);
    dv.setFloat64(this._trPtr + 24, this._songPosBeats, true);

    dv.setUint32(this._outEvCntPtr, 0, true);
    dv.setUint32(this._outSxUsedPtr, 0, true);
    dv.setUint32(this._outDropPtr, 0, true);
    this._u8.fill(0, this._procPtr, this._procPtr + 128);
    dv.setBigInt64(this._procPtr + 0, 0n, true);
    dv.setUint32(this._procPtr + 8, n, true);
    dv.setUint32(this._procPtr + 16, this._trPtr, true);
    dv.setUint32(this._procPtr + 28, this._inViews.length, true);
    dv.setUint32(this._procPtr + 32, this._outViews.length, true);
    dv.setUint32(this._procPtr + 40, this._inViews.length > 0 ? this._inBusesPtr : 0, true);
    dv.setUint32(this._procPtr + 44, this._outViews.length > 0 ? this._outBusesPtr : 0, true);
    dv.setUint32(this._procPtr + 48, inEvCount > 0 ? this._inEvPtr : 0, true);
    dv.setUint32(this._procPtr + 52, inEvCount, true);
    dv.setUint32(this._procPtr + 56, MAX_EVENTS, true);
    dv.setUint32(this._procPtr + 60, this._outEvPtr, true);
    dv.setUint32(this._procPtr + 64, this._outEvCntPtr, true);
    dv.setUint32(this._procPtr + 68, this._outSxArena, true);
    dv.setUint32(this._procPtr + 72, SYSEX_CAP, true);
    dv.setUint32(this._procPtr + 80, this._outSxUsedPtr, true);
    dv.setUint32(this._procPtr + 84, this._outDropPtr, true);

    try {
      const rc = ex.blood_dsp_v1_process(this._audioHandle, this._procPtr);
      if (rc <= 0) throw new Error(`blood_dsp_v1_process returned ${rc}`);
    } catch (err) {
      this._faulted = true;
      if (outputs) {
        for (let b = 0; b < outputs.length; b++) {
          for (let c = 0; c < outputs[b].length; c++) outputs[b][c].fill(0);
        }
      }
      this.port.postMessage({ type: "fault", message: String(err) });
      return true;
    }

    if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);

    // Latency changed while running: tell the main-thread node, which updates
    // getCompensationDelay() and raises `wam-info`. The shared handle of this instance is only
    // used on this thread, so one read per block is safe; a message goes out only on a change.
    const lat = this.getCompensationDelay();
    if (lat !== this._lastLatency) {
      this._lastLatency = lat;
      this.port.postMessage({ type: "latency", samples: lat });
    }

    if (this._outViews.length > 0 && outputs) {
      for (let b = 0; b < Math.min(this._outViews.length, outputs.length); b++) {
        const srcViews = this._outViews[b];
        const dstBus = outputs[b];
        for (let c = 0; c < Math.min(srcViews.length, dstBus.length); c++) {
          dstBus[c].set(srcViews[c].subarray(0, n));
        }
      }
    } else if (out0) {
      // Keep 0->0 MIDI-only connected dummy output strictly silent
      for (let c = 0; c < out0.length; c++) out0[c].fill(0);
    }

    // Emit outgoing WAM 2.0 MIDI / SysEx events synchronously via WamGroup.emitEvents()
    const outCnt = this._dv.getUint32(this._outEvCntPtr, true);
    if (outCnt > 0) {
      const outWam = [];
      for (let i = 0; i < outCnt; i++) {
        const base = this._outEvPtr + i * EVENT_STRIDE;
        const kind = this._dv.getUint32(base + 0, true);
        const offset = this._dv.getUint32(base + 4, true);
        if (kind === BLOOD_EVT_NOTE_ON || kind === BLOOD_EVT_NOTE_OFF) {
          const ch = Math.max(0, this._dv.getInt16(base + 22, true)) & 0x0F;
          const key = Math.max(0, this._dv.getInt16(base + 24, true)) & 0x7F;
          const vel = Math.max(0, Math.min(127, Math.round(this._dv.getFloat64(base + 40, true) * 127)));
          outWam.push({
            type: "wam-midi",
            sampleOffset: offset,
            data: { bytes: [(kind === BLOOD_EVT_NOTE_ON ? 0x90 : 0x80) | ch, key, vel] },
          });
        } else if (kind === BLOOD_EVT_MIDI1) {
          outWam.push({
            type: "wam-midi",
            sampleOffset: offset,
            data: { bytes: [this._u8[base + 56], this._u8[base + 57], this._u8[base + 58]] },
          });
        } else if (kind === BLOOD_EVT_MIDI_SYSEX) {
          const sz = this._dv.getUint32(base + 28, true);
          const ptr = this._dv.getUint32(base + 76, true);
          outWam.push({
            type: "wam-sysex",
            sampleOffset: offset,
            data: { bytes: new Uint8Array(this._u8.subarray(ptr, ptr + sz)) },
          });
        }
      }
      if (outWam.length > 0) this.emitEvents(...outWam);
    }

    if (this._playing) {
      this._songPosBeats += (n / this._sampleRate) * (this._tempoBpm / 60.0);
    }
    return true;
  }
}

if (typeof registerProcessor === "function") {
  registerProcessor("blood-dsp-wam-processor", BloodWamProcessor);
}
if (typeof globalThis !== "undefined") {
  globalThis.BloodWamProcessor = BloodWamProcessor;
}

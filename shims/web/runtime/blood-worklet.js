/**
 * Blood DSP — Self-Contained AudioWorkletProcessor (Standalone Web ESM)
 *
 * Intentionally contains ZERO relative `import` statements so Safari never throws
 * `AbortError` when loading via `audioWorklet.addModule(...)`.
 *
 * Features:
 *   - Bare `wasm32-unknown` 0-import Blood DSP module instantiation
 *   - Dual transport: lock-free SharedArrayBuffer SPSC ring OR MessagePort fallback
 *   - Dynamic quantum size (`outputs[0][0].length`, 128 or Web Audio 1.1 renderSizeHint)
 *   - Mandatory connected 1-channel silent dummy output for `0->0` MIDI-only plugins
 *     (`PathogenArp`), preserving 0 logical audio buses inside Blood
 *   - Cached `Float32Array` view refresh guard on `memory.buffer` identity
 *   - JS `try/catch` WASM trap firewall decoding `__blood_last_trap_ptr()` -> silence
 */

const BLOOD_EVT_NOTE_ON     = 0;
const BLOOD_EVT_NOTE_OFF    = 1;
const BLOOD_EVT_PARAM_VALUE = 5;
const BLOOD_EVT_MIDI1       = 10;
const BLOOD_EVT_MIDI_SYSEX  = 11;

const MAX_EVENTS = 256;
const FILE_MAX_BYTES = 268435456; // BLOOD_FILE_MAX_BYTES
const EVENT_STRIDE = 80; // sizeof(BloodEventV1) on wasm32 (verified by _Static_assert in gain_wasm32.h)
const SYSEX_CAP = 8192;

// SAB SPSC ring layout (Int32Array): [0]=writeIdx, [1]=readIdx, [2..]=entries of 8 x i32 (32 bytes each)
const SAB_RING_MASK = 255;
const SAB_ENTRY_I32 = 8;
const SAB_EVENT_BYTES = (2 + 256 * SAB_ENTRY_I32) * 4; // 8200 bytes (8-byte aligned)

// Appended lock-free seqlock region for variable-length RT -> GUI telemetry blobs (up to 8192 B = 2048 floats)
const RT_BLOB_MAX_BYTES = 8192;
const SAB_RT_BLOB_SEQ_I32 = SAB_EVENT_BYTES >>> 2;     // i32[2050] (odd = writing, even = stable)
const SAB_RT_BLOB_LEN_I32 = SAB_RT_BLOB_SEQ_I32 + 1;   // i32[2051] (byte length 0..8192)
const SAB_RT_BLOB_DATA_OFFSET = SAB_EVENT_BYTES + 8;   // byte 8208 (16-byte aligned)
const SAB_TOTAL_BYTES = SAB_RT_BLOB_DATA_OFFSET + RT_BLOB_MAX_BYTES; // 16400 bytes (8-byte aligned)

class BloodDspWorkletProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const opts = (options && options.processorOptions) || {};
    this._pluginIndex = opts.pluginIndex | 0;
    this._audioInBuses = opts.audioInBuses != null ? opts.audioInBuses : 1;
    this._audioOutBuses = opts.audioOutBuses != null ? opts.audioOutBuses : 1;
    this._hasNoteOut = Boolean(opts.hasNoteOut);
    this._maxBlock = opts.maxBlock || 512;
    this._faulted = false;
    this._playing = false;
    this._tempoBpm = 120.0;
    this._songPosBeats = 0.0;

    // Transport: SharedArrayBuffer SPSC ring (when crossOriginIsolated) or MessagePort queue
    this._sabI32 = opts.sabEventBuf ? new Int32Array(opts.sabEventBuf) : null;
    this._sabF64 = opts.sabEventBuf ? new Float64Array(opts.sabEventBuf) : null;
    this._hasSabRtBlob = Boolean(opts.sabEventBuf && opts.sabEventBuf.byteLength >= SAB_TOTAL_BYTES);
    this._sabBlobU8 = this._hasSabRtBlob
      ? new Uint8Array(opts.sabEventBuf, SAB_RT_BLOB_DATA_OFFSET, RT_BLOB_MAX_BYTES)
      : null;
    this._sabBlobSeq = 0;
    this._portQueue = [];

    // Instantiate 0-import Blood wasm32-unknown module
    const mod = opts.wasmModule;
    if (!(mod instanceof WebAssembly.Module)) {
      this._faulted = true;
      this.port.postMessage({ type: "fault", message: "Missing WebAssembly.Module" });
      return;
    }

    const inst = new WebAssembly.Instance(mod, {});
    const ex = inst.exports;
    this._ex = ex;
    if (typeof ex.__wasm_call_ctors === "function") ex.__wasm_call_ctors();
    if (ex.blood_dsp_v1_module_init() !== 1) {
      this._faulted = true;
      this.port.postMessage({ type: "fault", message: "blood_dsp_v1_module_init failed" });
      return;
    }

    this._handlesPtr = ex.blood_alloc(16, 8);
    this._layoutPtr = ex.blood_alloc(8, 4);
    this._inBusesPtr = ex.blood_alloc(64, 8);   // 2 x 32B BloodAudioBusPtrsV1
    this._outBusPtr = ex.blood_alloc(32, 8);    // 1 x 32B BloodAudioBusPtrsV1
    this._inArr0 = ex.blood_alloc(8, 4);
    this._inArr1 = ex.blood_alloc(8, 4);
    this._outArr = ex.blood_alloc(8, 4);
    this._inL = ex.blood_alloc(this._maxBlock * 4, 4);
    this._inR = ex.blood_alloc(this._maxBlock * 4, 4);
    this._scL = ex.blood_alloc(this._maxBlock * 4, 4);
    this._scR = ex.blood_alloc(this._maxBlock * 4, 4);
    this._outL = ex.blood_alloc(this._maxBlock * 4, 4);
    this._outR = ex.blood_alloc(this._maxBlock * 4, 4);
    this._trPtr = ex.blood_alloc(96, 8);
    this._procPtr = ex.blood_alloc(128, 8);
    this._inEvPtr = ex.blood_alloc(MAX_EVENTS * EVENT_STRIDE, 8);
    this._outEvPtr = ex.blood_alloc(MAX_EVENTS * EVENT_STRIDE, 8);
    this._outEvCntPtr = ex.blood_alloc(4, 4);
    this._outSxArena = ex.blood_alloc(SYSEX_CAP, 8);
    this._outSxUsedPtr = ex.blood_alloc(4, 4);
    this._outDropPtr = ex.blood_alloc(4, 4);
    this._inSxArena = ex.blood_alloc(SYSEX_CAP, 8);
    this._rtStatPtr = ex.blood_alloc(8, 8);
    this._rtHitsPtr = ex.blood_alloc(4, 4);
    this._hasRtStatus = typeof ex.blood_dsp_v1_gui_get_rt_status === "function";
    this._hasRtBlob = typeof ex.blood_dsp_v1_gui_get_rt_blob === "function";
    this._rtBlobPtr = this._hasRtBlob ? ex.blood_alloc(RT_BLOB_MAX_BYTES, 8) : 0;
    this._rtBlobLenPtr = this._hasRtBlob ? ex.blood_alloc(4, 4) : 0;
    this._rtBlobPrev = (this._hasRtBlob && !this._hasSabRtBlob) ? new Uint8Array(RT_BLOB_MAX_BYTES) : null;
    this._rtBlobPrevLen = 0;
    this._stateBufCap = 65536;
    this._stateBufPtr = ex.blood_alloc(this._stateBufCap, 1);
    this._rtTickDiv = 0;

    if (ex.blood_dsp_v1_create(this._pluginIndex, this._handlesPtr) !== 1) {
      this._faulted = true;
      this.port.postMessage({ type: "fault", message: "blood_dsp_v1_create failed" });
      return;
    }

    let dv = new DataView(ex.memory.buffer);
    this._sharedHandle = dv.getBigUint64(this._handlesPtr + 0, true);
    this._audioHandle = dv.getBigUint64(this._handlesPtr + 8, true);

    dv.setUint32(this._layoutPtr + 0, this._audioInBuses * 2, true);
    dv.setUint32(this._layoutPtr + 4, this._audioOutBuses * 2, true);
    if (ex.blood_dsp_v1_activate(this._handlesPtr, sampleRate, 1, this._maxBlock, this._layoutPtr) !== 1) {
      this._faulted = true;
      this.port.postMessage({ type: "fault", message: "blood_dsp_v1_activate failed" });
      return;
    }

    this._cachedBuf = null;
    this._refreshViews(ex.memory.buffer);

    this.port.onmessage = (e) => {
      const msg = e.data;
      if (!msg || typeof msg !== "object") return;
      if (msg.type === "dispose") {
        this._disposed = true;
        return;
      }
      if (msg.type === "transport") {
        if (typeof msg.playing === "boolean") this._playing = msg.playing;
        if (typeof msg.tempoBpm === "number" && msg.tempoBpm > 1) this._tempoBpm = msg.tempoBpm;
        if (typeof msg.songPosBeats === "number") this._songPosBeats = msg.songPosBeats;
      } else if (msg.type === "reset") {
        if (!this._faulted) this._ex.blood_dsp_v1_reset(this._audioHandle);
      } else if (msg.type === "file") {
        // The same file the editor instance took: this instance owns the audio side.
        this._deliverFile(msg);
      } else if (msg.type === "loadState" && msg.bytes && typeof this._ex.blood_dsp_v1_state_load_bytes === "function") {
        const src = msg.bytes instanceof Uint8Array ? msg.bytes : new Uint8Array(msg.bytes);
        // States that carry a sample outgrow the start-up buffer: allocate a larger one once, off the audio callback.
        if (src.length > this._stateBufCap && src.length <= 8 * 1024 * 1024) {
          if (typeof this._ex.blood_free === "function") this._ex.blood_free(this._stateBufPtr, this._stateBufCap);
          this._stateBufCap = Math.min(8 * 1024 * 1024, Math.max(src.length, 4 * 1024 * 1024));
          this._stateBufPtr = this._ex.blood_alloc(this._stateBufCap, 1);
        }
        if (src.length > 0 && src.length <= this._stateBufCap) {
          new Uint8Array(this._ex.memory.buffer, this._stateBufPtr, src.length).set(src);
          this._ex.blood_dsp_v1_state_load_bytes(this._sharedHandle, this._stateBufPtr, src.length);
        }
      } else {
        this._portQueue.push(msg);
      }
    };

    const latency = typeof ex.blood_dsp_v1_latency_samples === "function"
      ? ex.blood_dsp_v1_latency_samples(this._sharedHandle)
      : 0;
    this._hasLatency = typeof ex.blood_dsp_v1_latency_samples === "function";
    this._lastLatency = latency >>> 0;
    this.port.postMessage({
      type: "ready",
      transport: this._sabI32 ? "sab" : "messageport",
      latencySamples: latency,
    });
  }

  /**
   * Hands a file to this instance's plugin (`blood_dsp_v1_gui_file`). Editor and audio do not share
   * memory on the web, so the host sends the bytes here as well. Decoding runs on the audio thread
   * for the length of one message: a load may click, playback afterwards does not.
   */
  _deliverFile(msg) {
    const ex = this._ex;
    let accepted = false;
    if (!this._faulted && typeof ex.blood_dsp_v1_gui_file === "function" && msg.bytes) {
      const src = msg.bytes instanceof Uint8Array ? msg.bytes : new Uint8Array(msg.bytes);
      const name = msg.nameBytes instanceof Uint8Array ? msg.nameBytes : new Uint8Array(msg.nameBytes || 0);
      if (src.length > 0 && src.length <= FILE_MAX_BYTES && name.length <= 4096) {
        const need = src.length + name.length;
        // The buffer lives for this one call: the plugin copies what it keeps.
        const ptr = ex.blood_alloc(need, 8);
        if (ptr) {
          const mem = new Uint8Array(ex.memory.buffer);
          mem.set(name, ptr);
          mem.set(src, ptr + name.length);
          accepted = ex.blood_dsp_v1_gui_file(this._sharedHandle, ptr, name.length, ptr + name.length, src.length) > 0;
          if (typeof ex.blood_free === "function") ex.blood_free(ptr, need);
        }
        if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);
      }
    }
    this.port.postMessage({ type: "fileResult", id: msg.id || 0, accepted });
  }

  _refreshViews(buf) {
    this._cachedBuf = buf;
    this._dv = new DataView(buf);
    this._u8 = new Uint8Array(buf);
    this._fInL = new Float32Array(buf, this._inL, this._maxBlock);
    this._fInR = new Float32Array(buf, this._inR, this._maxBlock);
    this._fScL = new Float32Array(buf, this._scL, this._maxBlock);
    this._fScR = new Float32Array(buf, this._scR, this._maxBlock);
    this._fOutL = new Float32Array(buf, this._outL, this._maxBlock);
    this._fOutR = new Float32Array(buf, this._outR, this._maxBlock);
    this._rtBlobView = this._hasRtBlob
      ? new Uint8Array(buf, this._rtBlobPtr, RT_BLOB_MAX_BYTES)
      : null;

    const dv = this._dv;
    dv.setUint32(this._inArr0 + 0, this._inL, true);
    dv.setUint32(this._inArr0 + 4, this._inR, true);
    dv.setUint32(this._inArr1 + 0, this._scL, true);
    dv.setUint32(this._inArr1 + 4, this._scR, true);
    dv.setUint32(this._outArr + 0, this._outL, true);
    dv.setUint32(this._outArr + 4, this._outR, true);

    // Bus 0 (Main In) @ _inBusesPtr + 0, Bus 1 (Sidechain In) @ _inBusesPtr + 32
    this._u8.fill(0, this._inBusesPtr, this._inBusesPtr + 64);
    dv.setUint32(this._inBusesPtr + 0, this._inArr0, true);
    dv.setUint32(this._inBusesPtr + 16, 2, true);
    dv.setUint8(this._inBusesPtr + 20, 32);
    dv.setUint32(this._inBusesPtr + 32 + 0, this._inArr1, true);
    dv.setUint32(this._inBusesPtr + 32 + 16, 2, true);
    dv.setUint8(this._inBusesPtr + 32 + 20, 32);

    // Out Bus @ _outBusPtr
    this._u8.fill(0, this._outBusPtr, this._outBusPtr + 32);
    dv.setUint32(this._outBusPtr + 4, this._outArr, true);
    dv.setUint32(this._outBusPtr + 16, 2, true);
    dv.setUint8(this._outBusPtr + 20, 32);
  }

  _writeInEvent(slot, kind, offset, targetId, ch, key, value, midiBytes, sysexSlice, sxUsedRef) {
    const base = this._inEvPtr + slot * EVENT_STRIDE;
    const dv = this._dv;
    this._u8.fill(0, base, base + EVENT_STRIDE);
    dv.setUint32(base + 0, kind, true);
    dv.setUint32(base + 4, offset, true);
    dv.setUint32(base + 12, targetId >>> 0, true);
    dv.setInt32(base + 16, -1, true);
    dv.setInt16(base + 20, 0, true);
    dv.setInt16(base + 22, ch, true);
    dv.setInt16(base + 24, key, true);
    dv.setFloat64(base + 40, value, true);
    if (midiBytes) {
      this._u8[base + 56] = midiBytes[0] & 0xFF;
      this._u8[base + 57] = (midiBytes[1] || 0) & 0xFF;
      this._u8[base + 58] = (midiBytes[2] || 0) & 0xFF;
    }
    if (sysexSlice && sxUsedRef.used + sysexSlice.length <= SYSEX_CAP) {
      const dst = this._inSxArena + sxUsedRef.used;
      this._u8.set(sysexSlice, dst);
      sxUsedRef.used += sysexSlice.length;
      dv.setUint32(base + 28, sysexSlice.length, true);
      dv.setUint32(base + 76, dst, true);
    }
  }

  _drainEvents() {
    let count = 0;
    const sxUsed = { used: 0 };

    // 1. Lock-free SAB ring (zero GC)
    if (this._sabI32) {
      let r = Atomics.load(this._sabI32, 1);
      const w = Atomics.load(this._sabI32, 0);
      while (r !== w && count < MAX_EVENTS) {
        const idx = 2 + (r & SAB_RING_MASK) * SAB_ENTRY_I32;
        const kind = this._sabI32[idx + 0];
        const off = this._sabI32[idx + 1];
        const target = this._sabI32[idx + 2];
        const a = this._sabI32[idx + 3];
        const b = this._sabI32[idx + 4];
        const val = this._sabF64[(idx + 6) >> 1];
        if (kind === BLOOD_EVT_PARAM_VALUE) {
          this._writeInEvent(count++, kind, off, target, -1, -1, val, null, null, sxUsed);
        } else if (kind === BLOOD_EVT_NOTE_ON || kind === BLOOD_EVT_NOTE_OFF) {
          this._writeInEvent(count++, kind, off, 0, a, b, val, null, null, sxUsed);
        } else if (kind === BLOOD_EVT_MIDI1) {
          this._writeInEvent(count++, kind, off, 0, a & 0x0F, -1, 0, [a, b, target], null, sxUsed);
        }
        r = (r + 1) | 0;
      }
      Atomics.store(this._sabI32, 1, r);
    }

    // 2. MessagePort fallback queue (and SysEx payloads)
    while (this._portQueue.length > 0 && count < MAX_EVENTS) {
      const m = this._portQueue.shift();
      if (m.type === "param") {
        this._writeInEvent(count++, BLOOD_EVT_PARAM_VALUE, m.offset || 0, m.id, -1, -1, m.value, null, null, sxUsed);
      } else if (m.type === "noteOn") {
        this._writeInEvent(count++, BLOOD_EVT_NOTE_ON, m.offset || 0, 0, m.channel || 0, m.key, m.velocity, null, null, sxUsed);
      } else if (m.type === "noteOff") {
        this._writeInEvent(count++, BLOOD_EVT_NOTE_OFF, m.offset || 0, 0, m.channel || 0, m.key, m.velocity || 0, null, null, sxUsed);
      } else if (m.type === "midi") {
        this._writeInEvent(count++, BLOOD_EVT_MIDI1, m.offset || 0, 0, m.bytes[0] & 0x0F, -1, 0, m.bytes, null, sxUsed);
      } else if (m.type === "sysex" && m.bytes) {
        this._writeInEvent(count++, BLOOD_EVT_MIDI_SYSEX, m.offset || 0, 0, -1, -1, 0, null, m.bytes, sxUsed);
      }
    }
    return count;
  }

  process(inputs, outputs) {
    if (this._disposed) return false;
    const outBus0 = outputs[0];
    const frames = (outBus0 && outBus0[0]) ? outBus0[0].length : 128;
    if (this._faulted) {
      if (outBus0) {
        for (let c = 0; c < outBus0.length; c++) outBus0[c].fill(0);
      }
      return true;
    }

    const ex = this._ex;
    if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);
    const n = frames <= this._maxBlock ? frames : this._maxBlock;

    // Copy inputs (Bus 0 Main + optional Bus 1 Sidechain)
    if (this._audioInBuses >= 1) {
      const in0 = inputs[0];
      if (in0 && in0[0]) this._fInL.set(in0[0].subarray(0, n)); else this._fInL.fill(0, 0, n);
      if (in0 && in0[1]) this._fInR.set(in0[1].subarray(0, n)); else this._fInR.set(this._fInL.subarray(0, n));
    }
    if (this._audioInBuses >= 2) {
      const in1 = inputs[1];
      if (in1 && in1[0]) this._fScL.set(in1[0].subarray(0, n)); else this._fScL.fill(0, 0, n);
      if (in1 && in1[1]) this._fScR.set(in1[1].subarray(0, n)); else this._fScR.set(this._fScL.subarray(0, n));
    }

    const inEvCount = this._drainEvents();
    const dv = this._dv;

    // Transport struct (flags@0, tempo_bpm@8, song_pos_beats@24)
    this._u8.fill(0, this._trPtr, this._trPtr + 96);
    dv.setUint32(this._trPtr + 0, (1 << 0) | (1 << 1) | (this._playing ? (1 << 4) : 0), true);
    dv.setFloat64(this._trPtr + 8, this._tempoBpm, true);
    dv.setFloat64(this._trPtr + 24, this._songPosBeats, true);

    // Zero out counters & populate BloodProcessV1 (wasm32 32-bit pointer offsets)
    dv.setUint32(this._outEvCntPtr, 0, true);
    dv.setUint32(this._outSxUsedPtr, 0, true);
    dv.setUint32(this._outDropPtr, 0, true);
    this._u8.fill(0, this._procPtr, this._procPtr + 128);
    dv.setBigInt64(this._procPtr + 0, 0n, true);
    dv.setUint32(this._procPtr + 8, n, true);
    dv.setUint32(this._procPtr + 16, this._trPtr, true);
    dv.setUint32(this._procPtr + 28, this._audioInBuses, true);
    dv.setUint32(this._procPtr + 32, this._audioOutBuses, true);
    dv.setUint32(this._procPtr + 40, this._audioInBuses > 0 ? this._inBusesPtr : 0, true);
    dv.setUint32(this._procPtr + 44, this._audioOutBuses > 0 ? this._outBusPtr : 0, true);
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
      if (rc <= 0) throw new Error(`process returned status ${rc}`);
    } catch (err) {
      this._faulted = true;
      let trapKind = 0;
      if (typeof ex.__blood_last_trap_ptr === "function") {
        const tp = ex.__blood_last_trap_ptr();
        if (tp > 0) trapKind = new DataView(ex.memory.buffer).getUint32(tp, true);
      }
      if (outBus0) {
        for (let c = 0; c < outBus0.length; c++) outBus0[c].fill(0);
      }
      this.port.postMessage({ type: "fault", trapKind, message: String(err) });
      return true;
    }

    if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);

    // Copy audio outputs (or keep connected 0->0 dummy output strictly silent!)
    if (this._audioOutBuses > 0 && outBus0) {
      if (outBus0[0]) outBus0[0].set(this._fOutL.subarray(0, n));
      if (outBus0[1]) outBus0[1].set(this._fOutR.subarray(0, n));
    } else if (outBus0) {
      for (let c = 0; c < outBus0.length; c++) outBus0[c].fill(0);
    }

    // Forward outgoing MIDI/SysEx events (PathogenArp!)
    const outCnt = this._dv.getUint32(this._outEvCntPtr, true);
    if (outCnt > 0) {
      const events = [];
      for (let i = 0; i < outCnt; i++) {
        const base = this._outEvPtr + i * EVENT_STRIDE;
        const kind = this._dv.getUint32(base + 0, true);
        const offset = this._dv.getUint32(base + 4, true);
        if (kind === BLOOD_EVT_NOTE_ON || kind === BLOOD_EVT_NOTE_OFF) {
          events.push({
            kind: kind === BLOOD_EVT_NOTE_ON ? "noteOn" : "noteOff",
            offset,
            channel: this._dv.getInt16(base + 22, true),
            key: this._dv.getInt16(base + 24, true),
            velocity: this._dv.getFloat64(base + 40, true),
          });
        } else if (kind === BLOOD_EVT_MIDI1) {
          events.push({
            kind: "midi",
            offset,
            bytes: [this._u8[base + 56], this._u8[base + 57], this._u8[base + 58]],
          });
        } else if (kind === BLOOD_EVT_MIDI_SYSEX) {
          const sz = this._dv.getUint32(base + 28, true);
          const ptr = this._dv.getUint32(base + 76, true);
          events.push({
            kind: "sysex",
            offset,
            bytes: Array.from(this._u8.subarray(ptr, ptr + sz)),
          });
        }
      }
      // `frame` is the context frame this block starts at: `frame + event.offset` is the exact
      // sample each event belongs to, so a listener can schedule it without message jitter.
      this.port.postMessage({ type: "midiOut", events, frame: currentFrame, sampleRate });
    }

    if (this._playing) {
      this._songPosBeats += (n / sampleRate) * (this._tempoBpm / 60.0);
    }

    // Publish lightweight RT telemetry (playhead step / voice lamps / peak meters / rtBlob) (~60 Hz)
    // Latency changed while running (a look-ahead switch, for example). This instance's shared
    // handle is only ever used on this thread, so one read per block is safe; a message is posted
    // only when the value differs.
    if (this._hasLatency) {
      const lat = ex.blood_dsp_v1_latency_samples(this._sharedHandle) >>> 0;
      if (lat !== this._lastLatency) {
        this._lastLatency = lat;
        this.port.postMessage({ type: "latency", latencySamples: lat });
      }
    }

    if (this._hasRtStatus || this._hasRtBlob) {
      const fire = this._rtTickDiv === 0;
      this._rtTickDiv = (this._rtTickDiv + 1) % 6;
      if (fire) {
        if (this._hasRtStatus) {
          if (ex.blood_dsp_v1_gui_get_rt_status(this._sharedHandle, this._rtStatPtr, this._rtHitsPtr) > 0) {
            if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);
            const status = this._dv.getBigUint64(this._rtStatPtr, true);
            const hits = this._dv.getUint32(this._rtHitsPtr, true);
            this.port.postMessage({ type: "rtStatus", status, hits });
          }
        }
        if (this._hasRtBlob) {
          this._dv.setUint32(this._rtBlobLenPtr, 0, true);
          const brc = ex.blood_dsp_v1_gui_get_rt_blob(
            this._sharedHandle,
            this._rtBlobPtr,
            RT_BLOB_MAX_BYTES,
            this._rtBlobLenPtr
          );
          if (ex.memory.buffer !== this._cachedBuf) this._refreshViews(ex.memory.buffer);
          if (brc > 0) {
            let blen = this._dv.getUint32(this._rtBlobLenPtr, true);
            if (blen > RT_BLOB_MAX_BYTES) blen = RT_BLOB_MAX_BYTES;
            if (this._hasSabRtBlob) {
              // Lock-free seqlock write: odd seq before mutation, even seq after -> zero tearing, zero GC
              const seqOdd = (this._sabBlobSeq + 1) | 1;
              Atomics.store(this._sabI32, SAB_RT_BLOB_SEQ_I32, seqOdd);
              Atomics.store(this._sabI32, SAB_RT_BLOB_LEN_I32, blen);
              if (blen > 0) {
                this._sabBlobU8.set(
                  blen === RT_BLOB_MAX_BYTES ? this._rtBlobView : this._rtBlobView.subarray(0, blen),
                  0
                );
              }
              let seqEven = (seqOdd + 1) | 0;
              if (seqEven === 0) seqEven = 2;
              Atomics.store(this._sabI32, SAB_RT_BLOB_SEQ_I32, seqEven);
              this._sabBlobSeq = seqEven;
            } else if (blen > 0) {
              // MessagePort fallback: post only when len > 0 and payload bytes changed
              let changed = blen !== this._rtBlobPrevLen;
              if (!changed) {
                for (let i = 0; i < blen; i++) {
                  if (this._rtBlobView[i] !== this._rtBlobPrev[i]) {
                    changed = true;
                    break;
                  }
                }
              }
              if (changed) {
                const src = blen === RT_BLOB_MAX_BYTES ? this._rtBlobView : this._rtBlobView.subarray(0, blen);
                this._rtBlobPrev.set(src, 0);
                this._rtBlobPrevLen = blen;
                const copySlice = src.slice();
                this.port.postMessage({ type: "rtBlob", data: copySlice }, [copySlice.buffer]);
              }
            }
          }
        }
      }
    }
    return true;
  }
}

registerProcessor("blood-dsp-worklet", BloodDspWorkletProcessor);

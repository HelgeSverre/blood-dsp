// web_thru — runs the playground worklet on the WASM core outside a browser and checks the two
// things the web build of a MIDI thru plugin depends on:
//
//   1. every message posted to the worklet comes back in a `midiOut` message, unchanged, in order
//      and at its sample offset;
//   2. the editor, which on the web is a second WASM instance sharing no memory with the audio one,
//      shows the messages after it is handed the worklet's `rtBlob`.
//
//   node scripts/verify/midi/web_thru.mjs <bloodwork_core.wasm>

import { readFileSync } from "node:fs";
import { fileURLToPath, pathToFileURL } from "node:url";
import path from "node:path";

const wasmPath = process.argv[2];
if (!wasmPath) { console.error("usage: web_thru.mjs <core.wasm>"); process.exit(1); }

let failed = 0;
const check = (ok, what) => { console.log(`${ok ? "PASS" : "FAIL"}  ${what}`); if (!ok) failed++; };

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../../..");
const wasmModule = new WebAssembly.Module(readFileSync(wasmPath));

// A message port pair: what one side posts, the other receives after a microtask.
function portPair() {
  const mk = () => { const t = new EventTarget(); t.onmessage = null; t.start = () => {}; return t; };
  const a = mk(), b = mk();
  const link = (from, to) => {
    from.postMessage = (data) => queueMicrotask(() => {
      const ev = new Event("message");
      ev.data = data;
      if (typeof to.onmessage === "function") to.onmessage(ev);
      to.dispatchEvent(ev);
    });
  };
  link(a, b);
  link(b, a);
  return [a, b];
}
const settle = () => new Promise((r) => setTimeout(r, 5));

const [procPort, nodePort] = portPair();
const messages = [];
nodePort.addEventListener("message", (e) => messages.push(e.data));
let Registered = null;
globalThis.sampleRate = 48000;
globalThis.currentFrame = 0;
globalThis.AudioWorkletProcessor = class { constructor() { this.port = procPort; } };
globalThis.registerProcessor = (name, cls) => { Registered = cls; };
await import(pathToFileURL(path.join(root, "shims/web/runtime/blood-worklet.js")).href);
check(typeof Registered === "function", "worklet processor registered");

const proc = new Registered({
  processorOptions: { wasmModule, pluginIndex: 0, sampleRate: 48000, audioIn: 0, audioOut: 0, audioInBuses: 0, paramCount: 0 },
});
const outs = [[new Float32Array(128), new Float32Array(128)]];
const run = async (blocks) => {
  for (let i = 0; i < blocks; i++) { proc.process([], outs); globalThis.currentFrame += 128; }
  await settle();
};
await settle();
await run(4);
check(messages.some((m) => m.type === "ready"), "worklet reports ready");
check(!messages.some((m) => m.type === "fault"), "no fault while idle");

// One block of mixed traffic: every kind the worklet accepts on its port.
const sysex = [0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7];
const sent = [
  { type: "midi", offset: 0, bytes: [0xB0, 0x65, 0x00] },
  { type: "midi", offset: 0, bytes: [0xB0, 0x64, 0x00] },
  { type: "midi", offset: 0, bytes: [0xB0, 0x06, 0x0C] },
  { type: "noteOn", offset: 3, channel: 0, key: 60, velocity: 96 / 127 },
  { type: "midi", offset: 7, bytes: [0xB0, 0x4A, 0x5B] },
  { type: "midi", offset: 7, bytes: [0xE2, 0x6C, 0x53] },
  { type: "midi", offset: 20, bytes: [0xD4, 0x4D, 0x00] },
  { type: "midi", offset: 31, bytes: [0xC5, 0x0B, 0x00] },
  { type: "sysex", offset: 40, bytes: Uint8Array.from(sysex) },
  { type: "midi", offset: 64, bytes: [0xA0, 0x3C, 0x22] },
  { type: "midi", offset: 90, bytes: [0xF8, 0x00, 0x00] },
  { type: "noteOff", offset: 127, channel: 0, key: 60, velocity: 0.25 },
];
const before = messages.length;
for (const m of sent) nodePort.postMessage(m);
await settle();
await run(1);
const outMsgs = messages.slice(before).filter((m) => m.type === "midiOut");
const got = outMsgs.flatMap((m) => m.events);
check(outMsgs.length === 1, "one midiOut message for the block");
check(got.length === sent.length, `${sent.length} messages in, ${got.length} out`);
let same = got.length === sent.length;
for (let i = 0; same && i < sent.length; i++) {
  const a = sent[i], b = got[i];
  if (b.offset !== a.offset) same = false;
  else if (a.type === "midi") same = b.kind === "midi" && b.bytes.every((v, k) => v === a.bytes[k]);
  else if (a.type === "sysex") same = b.kind === "sysex" && b.bytes.length === sysex.length && b.bytes.every((v, k) => v === sysex[k]);
  else same = b.kind === a.type && b.key === a.key && b.channel === a.channel && Math.abs(b.velocity - a.velocity) < 1e-12;
  if (!same) console.log(`      differs at ${i}: sent ${JSON.stringify(a)} got ${JSON.stringify(b)}`);
}
check(same, "notes, MIDI and SysEx come back unchanged, in order, at the same offsets");

// A dense block: as many controller messages as the worklet takes in one block.
const dense = [];
for (let i = 0; i < 200; i++) dense.push({ type: "midi", offset: Math.floor(i * 128 / 200), bytes: [0xB0 | (i & 15), 1 + (i % 100), i & 127] });
const before2 = messages.length;
for (const m of dense) nodePort.postMessage(m);
await settle();
await run(1);
const got2 = messages.slice(before2).filter((m) => m.type === "midiOut").flatMap((m) => m.events);
check(got2.length === dense.length && got2.every((b, i) => b.offset === dense[i].offset && b.bytes.every((v, k) => v === dense[i].bytes[k])),
  `${dense.length} controller messages in one block come back unchanged and in order`);
await run(12);
check(!messages.some((m) => m.type === "fault"), "no fault");

// The relay to the editor instance.
const blobs = messages.filter((m) => m.type === "rtBlob").map((m) => new Uint8Array(m.data.buffer || m.data, m.data.byteOffset || 0, m.data.byteLength));
check(blobs.length > 0, "the worklet posts the capture as an rtBlob");
const last = blobs[blobs.length - 1];
if (last) {
  const dv = new DataView(last.buffer, last.byteOffset, last.byteLength);
  check(dv.getUint32(0, true) === 0x42525742, "the blob starts with BWRB");
  const words = dv.getUint32(4, true);
  const seen = Number(dv.getBigUint64(16, true));
  const dropped = Number(dv.getBigUint64(24, true));
  const thruDropped = Number(dv.getBigUint64(32, true));
  console.log(`      blob: ${last.byteLength} bytes, ${words} words, seen ${seen}, log dropped ${dropped}, thru dropped ${thruDropped}`);
  check(seen === sent.length + dense.length, `the audio side counted all ${sent.length + dense.length} messages`);
  check(dropped === 0 && thruDropped === 0, "nothing dropped from the log or the thru");
  check(last.byteLength <= 8192, "the blob fits the 8192 bytes the web hosts carry");
}

// The editor: a second instance of the same module, fed nothing but the blobs.
{
  const ex = new WebAssembly.Instance(wasmModule, {}).exports;
  if (typeof ex.__wasm_call_ctors === "function") ex.__wasm_call_ctors();
  check(ex.blood_dsp_v1_module_init() === 1, "editor instance: module init");
  const handles = ex.blood_alloc(16, 8);
  check(ex.blood_dsp_v1_create(0, handles) === 1, "editor instance: create");
  const shared = new DataView(ex.memory.buffer).getBigUint64(handles, true);
  const maxCmds = 16384, maxSegs = 65536, maxText = 65536;
  const cmds = ex.blood_alloc(maxCmds * 72, 4), cmdsLen = ex.blood_alloc(4, 4);
  const segs = ex.blood_alloc(maxSegs * 28, 4), segsLen = ex.blood_alloc(4, 4);
  const text = ex.blood_alloc(maxText, 1), textLen = ex.blood_alloc(4, 4);
  const cursor = ex.blood_alloc(4, 4);
  const blobPtr = ex.blood_alloc(8192, 8);
  // The text of the last frame that was built; the frame gate skips a frame nothing changed in.
  let drawn = "", built = 0, skipped = 0;
  const frame = () => {
    const changed = ex.blood_dsp_v1_gui_build_canvas(shared, cmds, maxCmds, cmdsLen, segs, maxSegs, segsLen, text, maxText, textLen, cursor);
    if (changed > 0) {
      const n = new DataView(ex.memory.buffer).getUint32(textLen, true);
      drawn = new TextDecoder().decode(new Uint8Array(ex.memory.buffer, text, n));
      built++;
    } else skipped++;
    return drawn;
  };
  const empty = frame();
  check(!empty.includes("NOTE ON"), "editor instance: nothing in the log before a blob arrives");
  let applied = 0;
  for (const b of blobs) {
    new Uint8Array(ex.memory.buffer, blobPtr, b.byteLength).set(b);
    if (ex.blood_dsp_v1_gui_set_rt_blob(shared, blobPtr, b.byteLength) > 0) applied++;
    frame();
  }
  check(applied === blobs.length, `editor instance: took all ${blobs.length} blobs`);
  // The last blob again, as a host that repeats itself would send it: it must add nothing.
  new Uint8Array(ex.memory.buffer, blobPtr, last.byteLength).set(last);
  ex.blood_dsp_v1_gui_set_rt_blob(shared, blobPtr, last.byteLength);
  const shown = frame();
  console.log(`      editor frames: ${built} built, ${skipped} skipped`);
  const total = sent.length + dense.length;
  check(shown.includes(`${total} in`), `editor instance: the footer counts ${total} messages in`);
  check(shown.includes("0 dropped"), "editor instance: the footer shows 0 dropped");
  // The newest rows are the dense block's controllers on all 16 channels.
  // The text buffer is every string of the frame end to end, so there are no word boundaries.
  // The dense block's last message is B7 64 47 (controller 100 on channel 8, value 71).
  check(shown.includes("B7 64 47"), "editor instance: the last message's raw bytes are in the log");
  check(shown.includes("16 active"), "editor instance: all 16 channels show activity");
}

console.log(failed === 0 ? "web_thru: all checks passed" : "web_thru: FAILED");
process.exit(failed === 0 ? 0 : 1);

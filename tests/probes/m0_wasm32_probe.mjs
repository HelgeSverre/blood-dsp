import fs from "node:fs";
import path from "node:path";

const wasmPath = process.argv[2] || path.resolve("build/m0/gain_core.wasm");
const wasmBytes = fs.readFileSync(wasmPath);
const mod = new WebAssembly.Module(wasmBytes);
const imports = WebAssembly.Module.imports(mod);
if (imports.length !== 0) {
  throw new Error(`Expected 0 WASM imports, found: ${JSON.stringify(imports)}`);
}

const inst = new WebAssembly.Instance(mod, {});
const ex = inst.exports;
ex.__wasm_call_ctors();

if (ex.blood_dsp_v1_module_init() !== 1) {
  throw new Error("blood_dsp_v1_module_init failed on wasm32");
}

// Allocate Handles (16B), Layout (8B), 2 adjacent 32B BloodAudioBusPtrsV1 structs,
// 2 channel ptr arrays, stereo float buffers, and BloodProcessV1 (96B on wasm32)
const handlesPtr = ex.blood_alloc(16, 8);
const layoutPtr = ex.blood_alloc(8, 4);
const inBusBase = ex.blood_alloc(64, 8);
const outBusPtr = ex.blood_alloc(32, 8);
const inArr = ex.blood_alloc(8, 4);
const outArr = ex.blood_alloc(8, 4);
const inL = ex.blood_alloc(64 * 4, 4);
const inR = ex.blood_alloc(64 * 4, 4);
const outL = ex.blood_alloc(64 * 4, 4);
const outR = ex.blood_alloc(64 * 4, 4);
const procPtr = ex.blood_alloc(128, 8);

if (ex.blood_dsp_v1_create(0, handlesPtr) !== 1) {
  throw new Error("blood_dsp_v1_create failed on wasm32");
}

let dv = new DataView(ex.memory.buffer);
const sharedHandle = dv.getBigUint64(handlesPtr + 0, true);
const audioHandle = dv.getBigUint64(handlesPtr + 8, true);
if (sharedHandle === 0n || audioHandle === 0n) {
  throw new Error(`Invalid handles: shared=${sharedHandle} audio=${audioHandle}`);
}

dv.setUint32(layoutPtr + 0, 2, true);
dv.setUint32(layoutPtr + 4, 2, true);
if (ex.blood_dsp_v1_activate(handlesPtr, 48000.0, 1, 4096, layoutPtr) !== 1) {
  throw new Error("blood_dsp_v1_activate failed on wasm32");
}
if (ex.blood_dsp_v1_param_set(sharedHandle, 0, 0.5) !== 1) {
  throw new Error("blood_dsp_v1_param_set failed on wasm32");
}

// Refresh DataView after create/activate
dv = new DataView(ex.memory.buffer);
for (let i = 0; i < 64; i++) {
  dv.setFloat32(inL + i * 4, 2.0, true);
  dv.setFloat32(inR + i * 4, -4.0, true);
}
dv.setUint32(inArr + 0, inL, true);
dv.setUint32(inArr + 4, inR, true);
dv.setUint32(outArr + 0, outL, true);
dv.setUint32(outArr + 4, outR, true);

// Populate two adjacent 32-byte input buses to verify exact wasm32 stride & offsets
// BloodAudioBusPtrsV1 (wasm32): in_f32@0, out_f32@4, in_f64@8, out_f64@12, ch@16, bits@20, mask@24
dv.setUint32(inBusBase + 0, inArr, true);
dv.setUint32(inBusBase + 4, 0, true);
dv.setUint32(inBusBase + 8, 0, true);
dv.setUint32(inBusBase + 12, 0, true);
dv.setUint32(inBusBase + 16, 2, true);
dv.setUint8(inBusBase + 20, 32);
dv.setBigUint64(inBusBase + 24, 0x05n, true);

dv.setUint32(inBusBase + 32 + 16, 1, true);
dv.setBigUint64(inBusBase + 32 + 24, 0xABn, true);

const ch0 = ex.blood_dsp_v1_test_probe_bus_ch(inBusBase);
const m0 = ex.blood_dsp_v1_test_probe_bus_mask(inBusBase);
const ch1 = ex.blood_dsp_v1_test_probe_bus_ch(inBusBase + 32);
const m1 = ex.blood_dsp_v1_test_probe_bus_mask(inBusBase + 32);
if (ch0 !== 2 || m0 !== 5n || ch1 !== 1 || m1 !== 0xABn) {
  throw new Error(`wasm32 2-bus layout mismatch: ch=${ch0}/${ch1}, mask=${m0}/${m1}`);
}

// Output bus (32B)
dv.setUint32(outBusPtr + 0, 0, true);
dv.setUint32(outBusPtr + 4, outArr, true);
dv.setUint32(outBusPtr + 8, 0, true);
dv.setUint32(outBusPtr + 12, 0, true);
dv.setUint32(outBusPtr + 16, 2, true);
dv.setUint8(outBusPtr + 20, 32);
dv.setBigUint64(outBusPtr + 24, 0n, true);

// Zero BloodProcessV1 (wasm32 layout: steady_time@0(8), frames@8(4), flags@12(4),
// transport@16(4), ev_transports@20(4), ev_t_cnt@24(4), in_cnt@28(4), out_cnt@32(4), _pad0@36(4),
// audio_inputs@40(4), audio_outputs@44(4), in_events@48(4), ...)
for (let i = 0; i < 128; i++) dv.setUint8(procPtr + i, 0);
dv.setBigInt64(procPtr + 0, 0n, true);
dv.setUint32(procPtr + 8, 64, true);
dv.setUint32(procPtr + 12, 0, true);
dv.setUint32(procPtr + 28, 1, true);
dv.setUint32(procPtr + 32, 1, true);
dv.setUint32(procPtr + 40, inBusBase, true);
dv.setUint32(procPtr + 44, outBusPtr, true);

const memBefore = ex.memory.buffer.byteLength;
for (let k = 0; k < 1000; k++) {
  const rc = ex.blood_dsp_v1_process(audioHandle, procPtr);
  if (rc !== 1) throw new Error(`wasm32 process rc=${rc}`);
}
const memAfter = ex.memory.buffer.byteLength;
if (memAfter !== memBefore) {
  throw new Error(`WASM linear memory grew during process(): ${memBefore} -> ${memAfter}`);
}

dv = new DataView(ex.memory.buffer);
const yL = dv.getFloat32(outL, true);
const yR = dv.getFloat32(outR, true);
if (Math.abs(yL - 1.0) > 1e-5 || Math.abs(yR + 2.0) > 1e-5) {
  throw new Error(`wasm32 DSP output mismatch: yL=${yL}, yR=${yR}`);
}

if (ex.blood_dsp_v1_destroy(handlesPtr) !== 1) {
  throw new Error("blood_dsp_v1_destroy failed on wasm32");
}
console.log(
  `[OK] Node wasm32-unknown: 0 imports, ${wasmBytes.length} B raw, 2-bus 32B layout exact (ch=${ch0}/${ch1}, mask=${m0}/${m1}), 1000x process 0 memory growth, yL=${yL}, yR=${yR}`
);

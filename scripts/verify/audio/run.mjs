// Run from the checkout. Pass a release plugin directory to verify packaged binaries.
import { execFileSync } from "node:child_process";
import { mkdirSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { buildHost } from "./build-host.mjs";
import assert from "node:assert/strict";

const mac = process.platform === "darwin",
  win = process.platform === "win32";
const run = (bin, ...args) => execFileSync(bin, args, { stdio: "inherit" });
const dir = resolve("build/audio");
const plugins = resolve(process.argv[2] || join(dir, "plugins"));
const host = join(dir, win ? "render.exe" : "render");
const ext = mac ? ".dylib" : win ? ".dll" : ".so";
mkdirSync(dir, { recursive: true });
buildHost(host);

// Use the shipped processor, with only the browser messaging endpoints supplied by Node.
let Processor;
globalThis.sampleRate = 48000;
globalThis.registerProcessor = (_, cls) => {
  Processor = cls;
};
globalThis.AudioWorkletProcessor = class {
  port = {
    postMessage(message) {
      if (message.type === "fault") throw Error(message.message);
    },
  };
};
await import("../../../shims/web/runtime/blood-worklet.js");

const PARAM = 5,
  ON = 0,
  OFF = 1;
// Absolute frames. An automation step includes the previous value one frame before it.
const scenes = [
  {
    name: "Gain",
    inputs: 1,
    peakLimit: 0,
    rmsLimit: 0,
    events: [
      [7, PARAM, 0, 1],
      [8, PARAM, 0, 0],
      [89, PARAM, 1, 0],
      [90, PARAM, 1, 1],
      [1023, PARAM, 0, 0],
      [1024, PARAM, 0, 0.5],
      [1278, PARAM, 1, 1],
      [1279, PARAM, 1, 0],
      [2302, PARAM, 0, 0.5],
      [2303, PARAM, 0, 1.5],
    ],
  },
  {
    name: "Post",
    inputs: 0,
    peakLimit: 1e-5,
    rmsLimit: 1e-6,
    events: [
      // Exact MIDI 1.0 velocities are representable in every adapter.
      [11, ON, 60, Math.fround(95 / 127)],
      [127, ON, 67, 1],
      [511, OFF, 67, 0],
      [768, OFF, 60, 0],
      [1024, ON, 72, Math.fround(64 / 127)],
      [1607, OFF, 72, 0],
      [2047, ON, 55, 1],
      [3013, OFF, 55, 0],
    ],
  },
];

function renderWeb(wasmModule, inputs, blocks, input, shared) {
  const sabEventBuf = shared ? new SharedArrayBuffer(8200) : undefined;
  const worklet = new Processor({
    processorOptions: { wasmModule, audioInBuses: inputs, sabEventBuf, maxBlock: 512 },
  });
  const out = new Float32Array(input.length).fill(NaN);
  for (const { start, n, events } of blocks) {
    globalThis.currentFrame = start;
    for (const [offset, kind, id, value] of events) {
      if (shared) {
        const ints = new Int32Array(sabEventBuf);
        const idx = 2 + (ints[0] & 255) * 8;
        ints.set([kind, offset, id, 0, id, 0], idx);
        new Float64Array(sabEventBuf)[(idx + 6) / 2] = value;
        Atomics.add(ints, 0, 1);
      } else {
        const type = kind === PARAM ? "param" : kind === ON ? "noteOn" : "noteOff";
        worklet.port.onmessage({ data: { type, offset, id, value, key: id, velocity: value } });
      }
    }
    const stereo = (a) => [0, 1].map((c) => a.subarray(start * 2 + c * n, start * 2 + (c + 1) * n));
    assert(worklet.process(inputs ? [stereo(input)] : [], [stereo(out)]));
  }
  return out;
}

const report = [];
let failed = false;
function compare(scene, blocks, key, reference, actual) {
  assert.equal(actual.length, reference.length, key + " length");
  const difference = new Float32Array(actual.length);
  let peak = 0,
    sum = 0,
    first = null;
  for (const { start, n } of blocks)
    for (let c = 0; c < 2; c++)
      for (let i = 0; i < n; i++) {
        const index = start * 2 + c * n + i;
        const error = actual[index] - reference[index];
        assert(Number.isFinite(error), key + " nonfinite at frame " + (start + i));
        difference[index] = error;
        if (error && !first) first = { frame: start + i, channel: c };
        peak = Math.max(peak, Math.abs(error));
        sum += error * error;
      }
  const rms = Math.sqrt(sum / actual.length);
  const pass = peak <= scene.peakLimit && rms <= scene.rmsLimit;
  report.push({ key, peak, rms, first, pass, peakLimit: scene.peakLimit, rmsLimit: scene.rmsLimit });
  console.log(pass ? "PASS" : "FAIL", key, { peak, rms, first });
  if (!pass) {
    failed = true;
    writeFileSync(join(dir, key + ".diff.f32"), difference);
  }
}

for (const scene of scenes) {
  const { name, inputs } = scene;
  const slug = name.toLowerCase();
  const prefix = "blood" + slug;
  const entry = slug + "_entry";
  const core = join(dir, slug + ext),
    wasm = join(dir, slug + ".wasm");
  const build = ["build", entry, "--release", "--emit", "cdylib", "--rt-prefix", prefix];
  run("blood", ...build, "-o", core);
  run("blood", ...build, "--target", "wasm32-unknown", "-o", wasm);
  if (!process.argv[2]) {
    run(
      "build/bin/blood-dsp" + (win ? ".exe" : ""),
      "bundle",
      "examples/" + slug,
      "--name",
      name,
      "--slug",
      slug,
      "--entry-pkg",
      entry,
      "--rt-prefix",
      prefix,
      "--formats",
      mac ? "clap,vst3,lv2,auv2" : "clap,vst3,lv2",
      "--out-dir",
      plugins,
    );
  }
  const contents = join(plugins, name + ".vst3", "Contents");
  const arch = readdirSync(contents).find((f) => (mac ? f === "MacOS" : f.endsWith(win ? "-win" : "-linux")));
  assert(arch, "Missing VST3 binary directory");
  const vst = join(contents, arch, name + (mac ? "" : win ? ".vst3" : ".so"));
  const formats = {
    native: core,
    clap: join(plugins, name + ".clap", mac ? "Contents/MacOS/" + name : ""),
    vst3: vst,
    lv2: join(plugins, name + ".lv2", slug + ext),
  };
  if (inputs) formats["vst3-reversed"] = vst;
  if (mac) formats.au = join(plugins, name + ".component", "Contents/MacOS", name);
  const manifest = JSON.parse(readFileSync("examples/" + slug + "/plugin.json", "utf8"));
  const controls = manifest.params.map((p) => String(p.lv2_invert_enabled ? 1 - p.default : p.default));
  const module = new WebAssembly.Module(readFileSync(wasm));
  for (const size of [128, 63, 512]) {
    const key = name + "-" + size;
    const path = join(dir, key);
    const blocks = [];
    const input = new Float32Array(4096 * 2);
    for (let start = 0; start < 4096; start += size) {
      const n = Math.min(size, 4096 - start);
      const events = scene.events
        .filter(([at]) => at >= start && at < start + n)
        .map(([at, ...e]) => [at - start, ...e]);
      blocks.push({ start, n, events });
      if (inputs)
        for (let i = 0; i < n; i++) {
          input[start * 2 + i] = 0.5;
          input[start * 2 + n + i] = -0.25;
        }
    }
    writeFileSync(
      path + ".txt",
      blocks.map(({ n, events }) => [n, events.length, ...events.flat()].join(" ")).join("\n"),
    );
    writeFileSync(path + ".in.f32", input);
    let reference;
    for (const [fmt, plugin] of Object.entries(formats)) {
      const file = path + "-" + fmt + ".f32";
      run(
        host,
        fmt,
        plugin,
        String(inputs),
        path + ".txt",
        path + ".in.f32",
        file,
        ...(fmt === "lv2" ? controls : []),
      );
      const actual = new Float32Array(Uint8Array.from(readFileSync(file)).buffer);
      assert.equal(actual.length, input.length);
      if (fmt === "native") {
        assert(
          actual.every(Number.isFinite) && actual.some((v) => Math.abs(v) > 1e-4),
          key + " invalid native render",
        );
        if (inputs) {
          assert.equal(actual[7], 0.5);
          assert.equal(actual[8], 0);
          assert.equal(actual[32], 0);
        }
        reference = actual;
      } else compare(scene, blocks, key + "-" + fmt, reference, actual);
    }
    for (const shared of [false, true]) {
      const fmt = shared ? "wasm-sab" : "wasm-port";
      const actual = renderWeb(module, inputs, blocks, input, shared);
      writeFileSync(path + "-" + fmt + ".f32", actual);
      compare(scene, blocks, key + "-" + fmt, reference, actual);
    }
  }
}
writeFileSync(join(dir, "report.json"), JSON.stringify(report, null, 2) + "\n");
if (failed) process.exitCode = 1;

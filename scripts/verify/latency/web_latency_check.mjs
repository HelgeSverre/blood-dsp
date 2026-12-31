// web_latency_check — runs the WAM 2.0 processor and node, and the playground worklet, outside a
// browser and checks that a run-time latency change reaches the main-thread side.
//
//   node scripts/verify/latency/web_latency_check.mjs <core.wasm> <plugin.json> --symbol lookahead --value 2 [--back 0]
//
// The worklet processors run on the real WASM core with stand-ins for the AudioWorklet globals; the
// message port between processor and node is a pair of EventTargets.

import { readFileSync } from "node:fs";
import { fileURLToPath, pathToFileURL } from "node:url";
import path from "node:path";

const args = process.argv.slice(2);
const opt = (name) => { const i = args.indexOf(name); return i >= 0 ? args[i + 1] : undefined; };
const positional = args.filter((a, i) => !a.startsWith("--") && !(i > 0 && args[i - 1].startsWith("--")));
const [wasmPath, manifestPath] = positional;
const symbol = opt("--symbol");
const value = Number(opt("--value"));
const back = opt("--back") === undefined ? undefined : Number(opt("--back"));
if (!wasmPath || !manifestPath || !symbol || Number.isNaN(value)) {
  console.error("usage: web_latency_check.mjs <core.wasm> <plugin.json> --symbol NAME --value V [--back V0]");
  process.exit(1);
}

let failed = 0;
const check = (ok, what) => { console.log(`${ok ? "PASS" : "FAIL"}  ${what}`); if (!ok) failed++; };

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../../..");
const manifest = JSON.parse(readFileSync(manifestPath, "utf8"));
const plug = manifest.plugins ? manifest.plugins[0] : manifest;
const wasmModule = new WebAssembly.Module(readFileSync(wasmPath));
const param = plug.params.find((p) => p.symbol === symbol);
if (!param) { console.error(`no parameter "${symbol}" in the manifest`); process.exit(1); }
const meta = {
  pluginIndex: 0,
  inBuses: (plug.in_buses || []).map((b) => ({ channels: b.channels })),
  outBuses: (plug.out_buses || []).map((b) => ({ channels: b.channels })),
  // The shape `blood-dsp` writes into plugin-meta.json for the WAM module.
  params: plug.params.map((p) => ({
    id: p.id, symbol: p.symbol, label: p.name, type: p.stepped ? "int" : "float",
    minValue: p.min, maxValue: p.max, defaultValue: p.default,
  })),
};
const N = 128;
const mkBuses = (buses) => buses.map((b) => Array.from({ length: b.channels }, () => new Float32Array(N)));

// A message port pair: what one side posts, the other receives after a microtask.
function portPair() {
  const mk = () => {
    const t = new EventTarget();
    t.onmessage = null;
    t.start = () => {};
    return t;
  };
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

// ---------------------------------------------------------------------------------------------
console.log("== WAM 2.0 processor and node");
{
  const [procPort, nodePort] = portPair();
  globalThis.sampleRate = 48000;
  globalThis.AudioWorkletProcessor = class { constructor() { this.port = procPort; } };
  globalThis.registerProcessor = () => {};
  await import(pathToFileURL(path.join(root, "shims/web/wam2/blood-wam-processor.js")).href);
  if (typeof globalThis.CustomEvent !== "function") {
    globalThis.CustomEvent = class extends Event { constructor(t, o) { super(t); this.detail = o && o.detail; } };
  }
  const { BloodWamNode } = await import(pathToFileURL(path.join(root, "shims/web/wam2/blood-wam-module.js")).href);

  // The node first, as in a browser, so it hears the processor's first message.
  const workletNode = new EventTarget();
  workletNode.port = nodePort;
  const wamInfo = [];
  workletNode.addEventListener("wam-info", (e) => wamInfo.push(e.detail));
  const node = new BloodWamNode({ instanceId: "check-1", groupId: "g" }, workletNode, meta);
  const proc = new globalThis.BloodWamProcessor({
    processorOptions: { moduleId: "check", instanceId: "check-1", groupId: "g", pluginIndex: 0, pluginMeta: meta, wasmModule, sampleRate: 48000 },
  });
  check(!proc._faulted, "processor starts on the WASM core");
  const ins = mkBuses(meta.inBuses), outs = mkBuses(meta.outBuses);
  const run = async (blocks) => { for (let i = 0; i < blocks; i++) proc.process(ins, outs); await settle(); };

  await run(20);
  const idle = node.getCompensationDelay();
  check(idle === proc.getCompensationDelay(), `node and processor agree when idle (${idle} samples)`);
  check(wamInfo.length === 0, "idle: no wam-info event");

  const targets = back === undefined ? [value] : [value, back];
  let last = idle;
  for (const target of targets) {
    const had = wamInfo.length;
    await node.setParameterValues({ [symbol]: { id: symbol, value: target, normalized: false } });
    await settle();
    await run(20);
    const now = node.getCompensationDelay();
    console.log(`      ${symbol} = ${target}: getCompensationDelay ${last} -> ${now}, wam-info x${wamInfo.length - had}`);
    check(now !== last, "the node's getCompensationDelay() changed");
    check(now === proc.getCompensationDelay(), "node and processor agree");
    check(wamInfo.length - had === 1, "exactly one wam-info event on the audio node");
    check(wamInfo.length > 0 && wamInfo[wamInfo.length - 1].data.instanceId === "check-1", "the event names this instance");
    await run(40);
    check(wamInfo.length - had === 1, "no repeated event for the same value");
    last = now;
  }
}

// ---------------------------------------------------------------------------------------------
console.log("== Playground worklet (blood-worklet.js)");
{
  const [procPort, nodePort] = portPair();
  const messages = [];
  nodePort.addEventListener("message", (e) => messages.push(e.data));
  let Registered = null;
  globalThis.AudioWorkletProcessor = class { constructor() { this.port = procPort; } };
  globalThis.registerProcessor = (name, cls) => { Registered = cls; };
  globalThis.currentFrame = 0;
  await import(pathToFileURL(path.join(root, "shims/web/runtime/blood-worklet.js")).href);
  check(typeof Registered === "function", "worklet processor registered");
  const proc = new Registered({
    processorOptions: {
      wasmModule, pluginIndex: 0, sampleRate: 48000,
      audioIn: (meta.inBuses[0] || { channels: 0 }).channels, audioOut: (meta.outBuses[0] || { channels: 2 }).channels,
      audioInBuses: meta.inBuses.length, paramCount: meta.params.length,
    },
  });
  const ins = mkBuses(meta.inBuses), outs = mkBuses(meta.outBuses.length ? meta.outBuses : [{ channels: 2 }]);
  const run = async (blocks) => { for (let i = 0; i < blocks; i++) proc.process(ins, outs); await settle(); };
  await settle();
  await run(20);
  const ready = messages.find((m) => m.type === "ready");
  check(!!ready, "worklet reports ready");
  check(messages.filter((m) => m.type === "latency").length === 0, "idle: no latency message");
  const targets = back === undefined ? [value] : [value, back];
  let last = ready ? ready.latencySamples : 0;
  for (const target of targets) {
    const had = messages.filter((m) => m.type === "latency").length;
    nodePort.postMessage({ type: "param", id: param.id, value: target });
    await settle();
    await run(20);
    const got = messages.filter((m) => m.type === "latency");
    const now = got.length ? got[got.length - 1].latencySamples : last;
    console.log(`      ${symbol} = ${target}: latency message ${last} -> ${now}, messages x${got.length - had}`);
    check(got.length - had === 1 && now !== last, "exactly one latency message with a new value");
    last = now;
  }
}

console.log(failed === 0 ? "OK" : "FAILED");
process.exit(failed === 0 ? 0 : 1);

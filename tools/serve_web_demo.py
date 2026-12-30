#!/usr/bin/env python3
"""Blood DSP — Local Web Playground & Consumer Plugin Preview Server.

Serves either:
  1. The 9-plugin reference Web Playground (when run without `--plugin-dir`), OR
  2. Any consumer plugin's bundled WebAssembly directory (`--plugin-dir ./dist`)
     with a self-contained AudioWorklet + Canvas2D + ARIA preview page.

Always sets `application/wasm` MIME type and COOP/COEP (`credentialless`) headers
so Chromium & Firefox unlock lock-free `SharedArrayBuffer` transport automatically
while Safari falls back cleanly to `MessagePort`.
"""

import argparse
import html
import json
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys
from urllib.parse import unquote, urlsplit

REPO_ROOT = Path(__file__).resolve().parent.parent


def _discover_plugin_wasm(plugin_dir: Path) -> tuple[Path, Path | None]:
    """Locate `*_core.wasm` (or `*.wasm`) and optional `plugin.json` / `descriptor.json`."""
    candidates: list[Path] = []
    if plugin_dir.is_file() and plugin_dir.suffix == ".wasm":
        candidates.append(plugin_dir)
        base = plugin_dir.parent
    else:
        base = plugin_dir
        for pat in ("wasm/*_core.wasm", "*_core.wasm", "wam2/*/*.wasm", "wasm/*.wasm", "*.wasm"):
            for p in sorted(base.glob(pat)):
                if not p.name.endswith(".wclap.wasm"):
                    candidates.append(p)
    if not candidates:
        raise FileNotFoundError(
            f"No *_core.wasm found under '{plugin_dir}' (build first with `blood-dsp bundle . --formats wasm,wam2 --out-dir dist`)"
        )
    wasm_path = candidates[0].resolve()
    meta_path: Path | None = None
    for cand in (
        base / "plugin.json",
        base.parent / "plugin.json",
        *sorted(base.glob("wam2/*/descriptor.json")),
    ):
        if cand.is_file():
            meta_path = cand.resolve()
            break
    return wasm_path, meta_path


def _render_consumer_preview_html(title: str, wasm_url: str, has_note_in: bool, params_json: str) -> bytes:
    esc_title = html.escape(title)
    note_btn = (
        '<button id="btnNote">Hold Note (C4)</button>'
        if has_note_in
        else '<button id="btnTone">Test Tone (220 Hz)</button>'
    )
    body = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>{esc_title} — Blood DSP Web Preview</title>
<style>
  * {{ box-sizing: border-box; }}
  body {{ margin: 0; min-height: 100vh; background: #0c0e13; color: #e8ecf2;
          font: 13px/1.45 ui-monospace, SFMono-Regular, Menlo, monospace;
          display: flex; flex-direction: column; align-items: center; padding: 24px; gap: 14px; }}
  .bar {{ display: flex; flex-wrap: wrap; gap: 10px; align-items: center;
          background: #151923; border: 1px solid #262d3d; border-radius: 10px; padding: 10px 14px; }}
  button {{ background: #dc1f3a; color: #fff; border: 0; border-radius: 6px; padding: 7px 14px;
            font: 600 12px/1 ui-sans-serif, system-ui, sans-serif; cursor: pointer; }}
  button.sec {{ background: #262d3d; }}
  button:disabled {{ opacity: 0.45; cursor: default; }}
  #status {{ color: #94a3b8; font-size: 12px; }}
  #stage {{ position: relative; border-radius: 12px; overflow: hidden; box-shadow: 0 18px 48px rgba(0,0,0,.55); }}
  #canvas {{ display: block; }}
  #sliders {{ display: grid; grid-template-columns: repeat(auto-fill, minmax(220px, 1fr));
              gap: 10px; width: min(720px, 100%); }}
  .param {{ background: #151923; border: 1px solid #262d3d; border-radius: 8px; padding: 10px 12px; }}
  .param label {{ display: flex; justify-content: space-between; font-size: 11px; color: #cbd5e1; margin-bottom: 6px; }}
  .param input {{ width: 100%; accent-color: #dc1f3a; }}
</style>
</head>
<body>
  <div class="bar">
    <strong>{esc_title}</strong>
    <button id="btnAudio">Start Audio</button>
    {note_btn}
    <span id="status">Loading WASM…</span>
  </div>
  <div id="stage"><canvas id="canvas"></canvas></div>
  <div id="sliders"></div>
<script type="module">
  import {{ compileBloodWasm, createBloodPluginNode, canUseSabTransport }} from "/sdk/runtime/blood-host.js";
  import {{ BloodCanvas2DHost }} from "/sdk/runtime/blood-canvas2d.js";
  import {{ BloodA11yOverlay }} from "/sdk/runtime/blood-a11y.js";

  const PARAMS = {params_json};
  const WASM_URL = {json.dumps(wasm_url)};
  const HAS_NOTE_IN = {"true" if has_note_in else "false"};
  const statusEl = document.getElementById("status");
  const canvasEl = document.getElementById("canvas");
  const stageEl = document.getElementById("stage");
  const slidersEl = document.getElementById("sliders");

  let audioCtx = null;
  let pluginNode = null;
  let testOsc = null;
  let guiHost = null;

  const wasmModule = await compileBloodWasm(WASM_URL);
  const exportsList = WebAssembly.Module.exports(wasmModule).map(e => e.name);
  const hasCanvasGui = exportsList.includes("blood_dsp_v1_gui_build_canvas");
  statusEl.textContent = `Ready · SAB=${{canUseSabTransport() ? "on" : "fallback"}} · GUI=${{hasCanvasGui ? "Canvas2D" : "auto-sliders"}}`;

  if (hasCanvasGui) {{
    guiHost = new BloodCanvas2DHost({{
      canvas: canvasEl,
      wasmModule,
      onParamChange: (id, plain) => pluginNode && pluginNode.setParam(id, plain),
      onMidiOut: (st, d1, d2) => pluginNode && pluginNode.sendMidi1(st, d1, d2),
    }});
    await guiHost.init();
    if (PARAMS.length > 0) {{
      const a11y = new BloodA11yOverlay({{ container: stageEl, host: guiHost, params: PARAMS }});
      a11y.mount();
    }}
  }} else {{
    stageEl.style.display = "none";
    for (const p of PARAMS) {{
      const box = document.createElement("div");
      box.className = "param";
      const valSpan = document.createElement("span");
      valSpan.textContent = String(p.default ?? p.min ?? 0);
      const lbl = document.createElement("label");
      lbl.append(document.createTextNode(p.name || p.symbol || `Param ${{p.id}}`), valSpan);
      const inp = document.createElement("input");
      inp.type = "range";
      inp.min = String(p.min ?? 0);
      inp.max = String(p.max ?? 1);
      inp.step = p.stepped ? "1" : "any";
      inp.value = String(p.default ?? p.min ?? 0);
      inp.addEventListener("input", () => {{
        const v = Number(inp.value);
        valSpan.textContent = v.toFixed(p.stepped ? 0 : 2);
        if (pluginNode) pluginNode.setParam(p.id, v);
      }});
      box.append(lbl, inp);
      slidersEl.append(box);
    }}
  }}

  document.getElementById("btnAudio").addEventListener("click", async (ev) => {{
    if (audioCtx) {{
      await audioCtx.resume();
      return;
    }}
    audioCtx = new AudioContext();
    pluginNode = await createBloodPluginNode(audioCtx, wasmModule, {{
      workletUrl: "/sdk/runtime/blood-worklet.js",
      onRtStatus: (st, hits) => guiHost && guiHost.applyRtStatus(st, hits),
      onRtBlob: (bytes) => guiHost && guiHost.applyRtBlob(bytes),
    }});
    pluginNode.connect(audioCtx.destination);
    if (guiHost) guiHost.syncAllParamsToHost();
    ev.target.textContent = "Audio Running";
    ev.target.disabled = true;
    statusEl.textContent = `Live @ ${{audioCtx.sampleRate}} Hz · transport=${{pluginNode.transportMode}}`;
  }});

  const noteBtn = document.getElementById("btnNote");
  if (noteBtn) {{
    const on = () => pluginNode && pluginNode.sendMidi1(0x90, 60, 110);
    const off = () => pluginNode && pluginNode.sendMidi1(0x80, 60, 0);
    noteBtn.addEventListener("pointerdown", on);
    noteBtn.addEventListener("pointerup", off);
    noteBtn.addEventListener("pointerleave", off);
  }}
  const toneBtn = document.getElementById("btnTone");
  if (toneBtn) {{
    toneBtn.addEventListener("click", () => {{
      if (!audioCtx || !pluginNode) return;
      if (testOsc) {{ testOsc.stop(); testOsc.disconnect(); testOsc = null; toneBtn.textContent = "Test Tone (220 Hz)"; return; }}
      testOsc = audioCtx.createOscillator();
      const g = audioCtx.createGain();
      testOsc.type = "sawtooth";
      testOsc.frequency.value = 220;
      g.gain.value = 0.2;
      testOsc.connect(g).connect(pluginNode);
      testOsc.start();
      toneBtn.textContent = "Stop Test Tone";
    }});
  }}
</script>
</body>
</html>
"""
    return body.encode("utf-8")


class BloodDemoHandler(SimpleHTTPRequestHandler):
    extensions_map = {
        **SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".js": "application/javascript; charset=utf-8",
        ".mjs": "application/javascript; charset=utf-8",
        ".ttf": "font/ttf",
    }

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(REPO_ROOT), **kwargs)

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "credentialless")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def _make_consumer_handler(plugin_root: Path, index_html: bytes):
    sdk_web_root = (REPO_ROOT / "shims" / "web").resolve()

    class ConsumerPreviewHandler(SimpleHTTPRequestHandler):
        extensions_map = BloodDemoHandler.extensions_map

        def end_headers(self):
            self.send_header("Cross-Origin-Opener-Policy", "same-origin")
            self.send_header("Cross-Origin-Embedder-Policy", "credentialless")
            self.send_header("Cache-Control", "no-store")
            super().end_headers()

        def do_GET(self):
            req_path = unquote(urlsplit(self.path).path)
            if req_path in ("/", "/index.html"):
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(index_html)))
                self.end_headers()
                self.wfile.write(index_html)
                return
            super().do_GET()

        def translate_path(self, path: str) -> str:
            req_path = unquote(urlsplit(path).path)
            if req_path.startswith("/sdk/"):
                rel = req_path[len("/sdk/"):].lstrip("/")
                return str((sdk_web_root / rel).resolve())
            if req_path.startswith("/dist/"):
                rel = req_path[len("/dist/"):].lstrip("/")
                return str((plugin_root / rel).resolve())
            return str((plugin_root / req_path.lstrip("/")).resolve())

    return ConsumerPreviewHandler


def main() -> int:
    ap = argparse.ArgumentParser(description="Blood DSP Web Playground & Plugin Preview Server")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8787)
    ap.add_argument("--plugin-dir", default="", help="Optional consumer plugin dist/ directory (containing wasm/*.wasm)")
    args = ap.parse_args()

    if args.plugin_dir:
        pdir = Path(args.plugin_dir).resolve()
        try:
            wasm_path, meta_path = _discover_plugin_wasm(pdir)
        except FileNotFoundError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 2
        serve_root = pdir.parent if pdir.is_file() else pdir
        wasm_rel = wasm_path.relative_to(serve_root).as_posix()
        title = wasm_path.stem.replace("_core", "").replace("_", " ").title()
        has_note_in = False
        params: list[dict] = []
        if meta_path:
            try:
                raw = json.loads(meta_path.read_text(encoding="utf-8"))
                p0 = raw["plugins"][0] if "plugins" in raw else raw
                title = str(p0.get("name", title))
                has_note_in = bool(p0.get("has_note_in", False))
                params = list(p0.get("params", []))
            except Exception:
                pass
        index_html = _render_consumer_preview_html(title, f"/dist/{wasm_rel}", has_note_in, json.dumps(params))
        handler = _make_consumer_handler(serve_root, index_html)
        url = f"http://{args.host}:{args.port}/"
        print(f"Blood DSP Web Preview ({title}) running at: {url}", flush=True)
        print(f"  WASM: {wasm_path}", flush=True)
        print("Press Ctrl+C to stop.", flush=True)
        server = ThreadingHTTPServer((args.host, args.port), handler)
    else:
        url = f"http://{args.host}:{args.port}/shims/web/runtime/canvas-demo.html"
        print(f"Blood DSP Web Playground running at: {url}", flush=True)
        print("Press Ctrl+C to stop.", flush=True)
        server = ThreadingHTTPServer((args.host, args.port), BloodDemoHandler)

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

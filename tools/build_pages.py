#!/usr/bin/env python3
"""Blood DSP — Static GitHub Pages Playground Bundler (`tools/build_pages.py`).

Assembles a self-contained static site (default `dist/pages`) hosting all 9
zero-import Blood `wasm32-unknown` plugins, the HTML5 Canvas2D + AudioWorklet +
ARIA runtime, SIL OFL fonts, OpenGraph metadata, and a minimal COOP/COEP
Service Worker (`coi-serviceworker.js`) so Chromium/Firefox unlock lock-free
`SharedArrayBuffer` transport on GitHub Pages while Safari falls back cleanly
to `MessagePort`.
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

WASM_FILES = [
    "bloody_core.wasm",
    "jt4000_editor_core.wasm",
    "awakth_core.wasm",
    "nineohnine_core.wasm",
    "reverberb_core.wasm",
    "pathogen_suite_core.wasm",
    "spectral_afterimage_core.wasm",
    "rack_core.wasm",
]

MANIFEST_FILES = [
    "examples/bloody/plugin.json",
    "examples/jt4000_editor/plugin.json",
    "examples/awakth/plugin.json",
    "examples/nineohnine/plugin.json",
    "examples/reverberb/plugin.json",
    "examples/pathogen_suite_entry/plugin.json",
    "examples/spectral_afterimage/plugin.json",
    "examples/rack/plugin.json",
]

RUNTIME_FILES = [
    "blood-host.js",
    "blood-worklet.js",
    "blood-canvas2d.js",
    "blood-a11y.js",
]

COI_SW_JS = """/* Blood DSP — Minimal COOP/COEP Service Worker for GitHub Pages SharedArrayBuffer */
if (typeof window === "undefined") {
  self.addEventListener("install", () => self.skipWaiting());
  self.addEventListener("activate", (ev) => ev.waitUntil(self.clients.claim()));
  self.addEventListener("fetch", (ev) => {
    const req = ev.request;
    if (req.cache === "only-if-cached" && req.mode !== "same-origin") return;
    ev.respondWith(
      fetch(req).then((res) => {
        if (res.status === 0) return res;
        const headers = new Headers(res.headers);
        headers.set("Cross-Origin-Embedder-Policy", "credentialless");
        headers.set("Cross-Origin-Opener-Policy", "same-origin");
        return new Response(res.body, {
          status: res.status,
          statusText: res.statusText,
          headers,
        });
      }).catch((err) => { throw err; })
    );
  });
} else if (!window.crossOriginIsolated && "serviceWorker" in navigator) {
  const key = "blood_dsp_coi_reloaded";
  navigator.serviceWorker.register("./coi-serviceworker.js").then((reg) => {
    if (reg.active && !navigator.serviceWorker.controller && !sessionStorage.getItem(key)) {
      sessionStorage.setItem(key, "1");
      window.location.reload();
      return;
    }
    reg.addEventListener("updatefound", () => {
      const sw = reg.installing;
      if (!sw) return;
      sw.addEventListener("statechange", () => {
        if (sw.state === "activated" && !window.crossOriginIsolated && !sessionStorage.getItem(key)) {
          sessionStorage.setItem(key, "1");
          window.location.reload();
        }
      });
    });
  }).catch(() => {});
}
"""


def build_pages(out_dir: Path, site_url: str) -> None:
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Runtime JS modules alongside index.html so ./blood-*.js imports match identically
    rt_src = REPO_ROOT / "shims" / "web" / "runtime"
    for fname in RUNTIME_FILES:
        shutil.copy2(rt_src / fname, out_dir / fname)

    # 2. COOP/COEP service worker + .nojekyll
    (out_dir / "coi-serviceworker.js").write_text(COI_SW_JS, encoding="utf-8")
    (out_dir / ".nojekyll").write_text("", encoding="utf-8")

    # 3. Fonts + SIL OFL license texts
    fonts_dst = out_dir / "assets" / "fonts"
    fonts_dst.mkdir(parents=True, exist_ok=True)
    for f in sorted((REPO_ROOT / "assets" / "fonts").iterdir()):
        if f.is_file() and f.suffix.lower() in (".ttf", ".txt"):
            shutil.copy2(f, fonts_dst / f.name)

    # 4. Brand SVG + OpenGraph preview image
    assets_dst = out_dir / "docs" / "assets"
    assets_dst.mkdir(parents=True, exist_ok=True)
    shutil.copy2(REPO_ROOT / "docs" / "assets" / "blood-dsp-dark.svg", assets_dst / "blood-dsp-dark.svg")
    og_src = REPO_ROOT / "docs" / "assets" / "blood-dsp-og.png"
    if og_src.is_file():
        shutil.copy2(og_src, assets_dst / "blood-dsp-og.png")

    # 5. Zero-import WASM binaries
    wasm_dst = out_dir / "build" / "core"
    wasm_dst.mkdir(parents=True, exist_ok=True)
    missing_wasm: list[str] = []
    for wf in WASM_FILES:
        src = REPO_ROOT / "build" / "core" / wf
        if not src.is_file():
            missing_wasm.append(wf)
        else:
            shutil.copy2(src, wasm_dst / wf)
    if missing_wasm:
        raise FileNotFoundError(
            f"Missing built WASM binaries in build/core/: {', '.join(missing_wasm)}. "
            "Build them first with `just build-web`."
        )

    # 6. Plugin manifests + any declared plugin bitmap/font assets
    for rel in MANIFEST_FILES:
        src = REPO_ROOT / rel
        dst = out_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        try:
            manifest_data = json.loads(src.read_text(encoding="utf-8"))
            for asset_rel in manifest_data.get("assets", []):
                a_src = src.parent / asset_rel
                if a_src.is_file():
                    a_dst = dst.parent / asset_rel
                    a_dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(a_src, a_dst)
        except Exception:
            pass

    # 7. Transform canvas-demo.html -> index.html for site root
    raw_html = (rt_src / "canvas-demo.html").read_text(encoding="utf-8")
    html_out = (
        raw_html
        .replace('data-root="../../.."', 'data-root="."')
        .replace("../../../assets/fonts/", "./assets/fonts/")
        .replace("../../../docs/assets/", "./docs/assets/")
    )
    og_url = site_url.rstrip("/") + "/"
    og_img = og_url + "docs/assets/blood-dsp-og.png"
    head_inject = (
        f'<meta property="og:title" content="Blood DSP — Live WebAssembly Playground">\n'
        f'<meta property="og:description" content="9 pure-Blood zero-import WebAssembly audio plugins running in your browser with AudioWorklet + Canvas2D + WebMIDI.">\n'
        f'<meta property="og:type" content="website">\n'
        f'<meta property="og:url" content="{og_url}">\n'
        f'<meta property="og:image" content="{og_img}">\n'
        f'<meta name="twitter:card" content="summary_large_image">\n'
        f'<script src="./coi-serviceworker.js"></script>\n'
        f'<title>'
    )
    html_out = html_out.replace("<title>", head_inject, 1)
    (out_dir / "index.html").write_text(html_out, encoding="utf-8")

    total_bytes = sum(p.stat().st_size for p in out_dir.rglob("*") if p.is_file())
    print(f"[OK] Built Blood DSP GitHub Pages site -> {out_dir} ({total_bytes / (1024 * 1024):.2f} MB)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build static GitHub Pages WebAssembly Playground")
    ap.add_argument("--out-dir", default="dist/pages")
    ap.add_argument("--url", default="https://helgesverre.github.io/blood-dsp/")
    args = ap.parse_args()
    try:
        build_pages(Path(args.out_dir).resolve(), args.url)
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

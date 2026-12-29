#!/usr/bin/env python3
"""Blood DSP — Local Web Playground Static Server.

Serves the repository root with proper `application/wasm` MIME type and
COOP/COEP (`credentialless`) headers so Chromium & Firefox unlock lock-free
`SharedArrayBuffer` AudioWorklet transport automatically while Safari falls
back cleanly to `MessagePort`.
"""

import argparse
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys

REPO_ROOT = Path(__file__).resolve().parent.parent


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


def main() -> int:
    ap = argparse.ArgumentParser(description="Blood DSP Web Playground Server")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8787)
    args = ap.parse_args()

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

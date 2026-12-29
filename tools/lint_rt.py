#!/usr/bin/env python3
"""
Blood DSP — Layer-4 Real-Time Safety Static Linter (M0)

Audits pure DSP/plugin packages (`packages/blood_dsp_core`, `examples/gain`, etc.)
for patterns that Blood 0.0.26's `needs {}` does not yet reject statically:
  1. Blocking sync primitives (`std.sync.Mutex`, `Channel`, `Barrier`, `Latch`, `WaitFlag`)
  2. RT-forbidden `std.hot.box_retire` (calls `_free` on calling thread!)
  3. Nested `.Claimed((...))` tuple pattern on `try_box_lease` (allocates 2x/call in 0.0.26!)
  4. Missing `caps: []` or unauthorized `ffi:` block in pure packages
"""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent

PURE_PACKAGES = [
    ROOT / "packages" / "blood_dsp_core",
    ROOT / "packages" / "blood_dsp_params",
    ROOT / "packages" / "blood_dsp_midi",
    ROOT / "packages" / "blood_dsp_synth",
    ROOT / "packages" / "blood_dsp_plugin",
    ROOT / "packages" / "blood_dsp_ui",
    ROOT / "packages" / "blood_dsp_ui_cpu",
    ROOT / "examples" / "gain",
    ROOT / "examples" / "reverberb",
    ROOT / "examples" / "threeohthree",
    ROOT / "examples" / "pathogen_fx",
    ROOT / "examples" / "pathogen_arp",
    ROOT / "examples" / "nineohnine",
    ROOT / "examples" / "spectral_afterimage",
    ROOT / "examples" / "awakth",
    ROOT / "examples" / "virus_editor",
]

ALL_SOURCE_DIRS = [
    ROOT / "packages",
    ROOT / "examples",
]

FORBIDDEN_IN_PURE_DSP = [
    (re.compile(r"\bstd\.sync\.Mutex\b|\bMutex\b"), "Blocking std.sync.Mutex is forbidden in pure DSP packages"),
    (re.compile(r"\bstd\.sync\.Channel\b|\bChannel\b"), "Blocking std.sync.Channel is forbidden in pure DSP packages"),
    (re.compile(r"\bstd\.sync\.(Barrier|Latch|WaitFlag)\b"), "Blocking sync primitive is forbidden in pure DSP packages"),
    (re.compile(r"\bbox_retire\b"), "std.hot.box_retire calls _free on the calling thread; use reusable slots + ReaperCap"),
    (re.compile(r"@export\s*\("), "@export is forbidden in pure caps: [] packages (must live in FFI entry package)"),
]

FORBIDDEN_EVERYWHERE = [
    (re.compile(r"\.Claimed\s*\(\s*\("), "Nested .Claimed((a, b)) allocates 2x/call in Blood 0.0.26; use .Claimed(pair) => let (a, b) = move pair or try_box_ticket -> box_open"),
]


def strip_line_comment(line: str) -> str:
    idx = line.find("//")
    return line if idx == -1 else line[:idx]


def main() -> int:
    errors: list[str] = []

    # 1. Pure package manifest checks (`caps: []` required, no `ffi:`)
    for pkg_dir in PURE_PACKAGES:
        manifest = pkg_dir / "package.blood"
        if not manifest.exists():
            errors.append(f"{manifest.relative_to(ROOT)}: missing package.blood")
            continue
        text = manifest.read_text()
        if not re.search(r"\bcaps\s*:\s*\[\s*\]", text):
            errors.append(f"{manifest.relative_to(ROOT)}: pure DSP package MUST explicitly declare `caps: []`")
        if re.search(r"\bffi\s*:", text):
            errors.append(f"{manifest.relative_to(ROOT)}: pure DSP package MUST NOT declare `ffi:`")

        for bf in sorted(pkg_dir.rglob("*.blood")):
            if bf.name == "package.blood" or bf.name.endswith("_tests.blood"):
                continue
            for lineno, raw in enumerate(bf.read_text().splitlines(), 1):
                code = strip_line_comment(raw)
                for pat, msg in FORBIDDEN_IN_PURE_DSP:
                    if pat.search(code):
                        errors.append(f"{bf.relative_to(ROOT)}:{lineno}: {msg}")

    # 2. Workspace-wide Blood 0.0.26 RT traps
    for base in ALL_SOURCE_DIRS:
        if not base.exists():
            continue
        for bf in sorted(base.rglob("*.blood")):
            if bf.name == "package.blood":
                continue
            for lineno, raw in enumerate(bf.read_text().splitlines(), 1):
                code = strip_line_comment(raw)
                for pat, msg in FORBIDDEN_EVERYWHERE:
                    if pat.search(code):
                        errors.append(f"{bf.relative_to(ROOT)}:{lineno}: {msg}")

    if errors:
        print("lint-rt FAILED:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1

    print(f"lint-rt OK: audited {len(PURE_PACKAGES)} pure DSP packages + workspace Blood sources (0 violations)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

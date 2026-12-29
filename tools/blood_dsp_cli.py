#!/usr/bin/env python3
"""Blood DSP — Unified Developer CLI (`blood-dsp`).

Plugin-agnostic scaffolding, RT linting, metadata/format codegen, building,
testing, validation, and release packaging for ANY Blood DSP plugin:
  blood-dsp new <name> --archetype <fx|synth|midi-fx|hw-editor> --dir <path>
  blood-dsp lint-rt
  blood-dsp check
  blood-dsp test [--filter <expr>]
  blood-dsp build [--web]
  blood-dsp validate
  blood-dsp gen-meta --manifest <plugin.json> [--emit-c-header ...] [--emit-lv2 ...] [--emit-wam2 ...]
  blood-dsp package --installer <tarball|pkg|dmg> [--out-dir ...]
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BLOOD_CC = os.environ.get("BLOOD_CC", "/opt/homebrew/opt/llvm@22/bin/clang")


def cmd_new(args: argparse.Namespace) -> int:
    slug = args.name.lower().replace("-", "_").replace(" ", "_")
    title = "".join(w.capitalize() for w in slug.split("_"))
    out = Path(args.dir) / slug
    entry_out = Path(args.dir) / f"{slug}_entry"
    out.mkdir(parents=True, exist_ok=True)
    entry_out.mkdir(parents=True, exist_ok=True)

    is_inst = args.archetype in ("synth", "hw-editor")
    is_midi_only = args.archetype == "midi-fx"
    in_buses = [] if (is_inst or is_midi_only) else [{"id": 0, "symbol": "in", "name": "Main Input", "channels": 2, "is_main": True}]
    out_buses = [] if is_midi_only else [{"id": 1, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": True}]

    manifest = {
        "vendor": args.vendor,
        "url": args.url,
        "email": "mailto:dev@example.com",
        "license": "https://spdx.org/licenses/MIT",
        "project_uri": f"https://example.com/projects/{slug}",
        "project_name": title,
        "version": "0.1.0",
        "auv2_manufacturer": "BlDs",
        "id": f"com.example.{slug}",
        "name": title,
        "desc": f"{title} ({args.archetype}) written in Blood DSP",
        "vst3_features": "Instrument|Synth" if is_inst else "Fx|Tools",
        "auv2_type": "aumu" if is_inst else ("aumi" if is_midi_only else "aufx"),
        "auv2_subt": (title[:4].ljust(4, "X")),
        "in_buses": in_buses,
        "out_buses": out_buses,
        "has_note_in": is_inst or is_midi_only,
        "has_note_out": is_midi_only or args.archetype == "hw-editor",
        "clap_features": ["instrument", "synthesizer", "stereo"] if is_inst else (["note-effect"] if is_midi_only else ["audio-effect", "stereo"]),
        "lv2_uri": f"https://example.com/plugins/{slug}",
        "lv2_class": "lv2:InstrumentPlugin" if is_inst else "lv2:UtilityPlugin",
        "params": [
            {"id": 0, "symbol": "amount", "name": "Amount", "module": "Main", "min": 0.0, "max": 1.0, "default": 0.5},
        ],
    }
    (out / "plugin.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    # Authentic Blood 0.0.26 Package manifest (`caps: []` enforces compile-time RT safety)
    (out / "package.blood").write_text(
        f'Package {{\n'
        f'    name: "{slug}"\n'
        f'    version: "0.1.0"\n'
        f'    caps: []\n'
        f'    deps: [\n'
        f'        Dep {{ name: "blood_dsp_core" }}\n'
        f'        Dep {{ name: "blood_dsp_params" }}\n'
        f'        Dep {{ name: "blood_dsp_midi" }}\n'
        f'    ]\n'
        f'}}\n',
        encoding="utf-8",
    )
    (out / f"{slug}.blood").write_text(
        f"namespace {slug}\n\n"
        f"pub const PARAM_COUNT: u32 = 1u32\n\n"
        f"pub struct {title}Dsp {{\n"
        f"    pub sample_rate: f64\n"
        f"    pub amount: f32\n"
        f"}}\n\n"
        f"pub fn {title}Dsp.new() -> {title}Dsp {{\n"
        f"    {title}Dsp {{ sample_rate: 48000.0, amount: 0.5f32 }}\n"
        f"}}\n\n"
        f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
        f"pub fn {title}Dsp.process_sample(d: {title}Dsp, x: f32) -> f32 {{\n"
        f"    blood_dsp_core.math.safe_output_f32(x * d.amount, 4.0f32)\n"
        f"}}\n",
        encoding="utf-8",
    )
    (entry_out / "package.blood").write_text(
        f'Package {{\n'
        f'    name: "{slug}_entry"\n'
        f'    version: "0.1.0"\n'
        f'    caps: []\n'
        f'    deps: [\n'
        f'        Dep {{ name: "blood_dsp_core" }}\n'
        f'        Dep {{ name: "blood_dsp_params" }}\n'
        f'        Dep {{ name: "blood_dsp_cabi" }}\n'
        f'        Dep {{ name: "{slug}" }}\n'
        f'    ]\n'
        f'    ffi: Ffi {{\n'
        f'        symbols: [\n'
        f'            "blood_dsp_v1_module_init",\n'
        f'            "blood_dsp_v1_module_deinit",\n'
        f'            "blood_dsp_v1_plugin_count",\n'
        f'            "blood_dsp_v1_param_count",\n'
        f'        ]\n'
        f'    }}\n'
        f'}}\n',
        encoding="utf-8",
    )
    (entry_out / "entry.blood").write_text(
        f"namespace {slug}_entry\n\n"
        f'@export("blood_dsp_v1_module_init")\n'
        f"pub fn cabi_module_init() -> i32 {{ blood_dsp_cabi.abi.BLOOD_OK }}\n\n"
        f'@export("blood_dsp_v1_module_deinit")\n'
        f"pub fn cabi_module_deinit() {{}}\n\n"
        f'@export("blood_dsp_v1_plugin_count")\n'
        f"pub fn cabi_plugin_count() -> u32 {{ 1u32 }}\n\n"
        f'@export("blood_dsp_v1_param_count")\n'
        f"pub fn cabi_param_count() -> u32 {{ {slug}.PARAM_COUNT }}\n",
        encoding="utf-8",
    )
    print(f"[OK] Scaffolded {args.archetype} plugin '{title}' at {out} and C-ABI entry at {entry_out}")
    print(f"     Add both paths to workspace.blood and see examples/gain_entry/entry.blood for full process/state hooks.")
    return 0


def run_blood(subargs: list[str]) -> int:
    env = os.environ.copy()
    env.setdefault("BLOOD_CC", DEFAULT_BLOOD_CC)
    return subprocess.call(["blood", *subargs], cwd=REPO_ROOT, env=env)


def run_just(recipe: str) -> int:
    return subprocess.call(["just", recipe], cwd=REPO_ROOT)


def main() -> int:
    ap = argparse.ArgumentParser(prog="blood-dsp", description="Blood DSP developer CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_new = sub.add_parser("new", help="Scaffold a pure Blood DSP plugin + C-ABI entry package + plugin.json")
    p_new.add_argument("name")
    p_new.add_argument("--archetype", choices=["fx", "synth", "midi-fx", "hw-editor"], default="fx")
    p_new.add_argument("--dir", default=".")
    p_new.add_argument("--vendor", default="Example Audio")
    p_new.add_argument("--url", default="https://example.com")
    p_new.set_defaults(func=cmd_new)

    sub.add_parser("lint-rt", help="Run static RT-safety linter on pure DSP packages")
    sub.add_parser("check", help="Type-check the Blood workspace")

    p_test = sub.add_parser("test", help="Run release unit + @budget(0) tests")
    p_test.add_argument("-k", "--filter", default="", help="Optional test name filter")

    p_build = sub.add_parser("build", help="Build native plugin bundles (and optional Web WAM2/WCLAP32)")
    p_build.add_argument("--web", action="store_true", help="Also build WAM 2.0 and zero-import WCLAP32 bundles")

    sub.add_parser("validate", help="Run clap-validator, pluginval, auval, sord_validate, and lv2lint")
    sub.add_parser("gen-meta", add_help=False, help="Generate C profile header, LV2 TTLs, or WAM 2.0 bundle")
    sub.add_parser("package", add_help=False, help="Package staged plugins into tarball/pkg/dmg")

    args, rest = ap.parse_known_args()
    if args.cmd == "new":
        if rest:
            ap.error(f"unrecognized arguments: {' '.join(rest)}")
        return args.func(args)
    if args.cmd == "lint-rt":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "lint_rt.py")])
    if args.cmd == "check":
        return run_blood(["check"])
    if args.cmd == "test":
        cmd = ["test", "--release"]
        if args.filter:
            cmd.extend(["-k", args.filter])
        return run_blood(cmd)
    if args.cmd == "build":
        rc = run_just("build")
        if rc == 0 and args.web:
            rc = run_just("build-web")
        return rc
    if args.cmd == "validate":
        return run_just("validate")
    if args.cmd == "gen-meta":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"), *rest])
    if args.cmd == "package":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "package_release.py"), *rest])
    return 1


if __name__ == "__main__":
    sys.exit(main())

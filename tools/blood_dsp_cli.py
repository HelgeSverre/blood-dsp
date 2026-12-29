#!/usr/bin/env python3
"""Blood DSP — Unified Developer CLI (`blood-dsp`).

Plugin-agnostic scaffolding, RT linting, metadata/format codegen, building,
standalone/web preview, headless Retina screenshots, multi-format validation,
local DAW installation, and release packaging for ANY Blood DSP plugin:
  blood-dsp new <name> --archetype <fx|synth|midi-fx|hw-editor> --dir <path>
  blood-dsp lint-rt
  blood-dsp check
  blood-dsp test [--filter <expr>] [--sanitizers]
  blood-dsp build [--web]
  blood-dsp install | uninstall
  blood-dsp preview <plugin> | --web [--port 8787]
  blood-dsp screenshots [--out-dir probes] [--scale 2]
  blood-dsp validate
  blood-dsp auv3 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json>
  blood-dsp direct-auv2 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json>
  blood-dsp direct-vst3 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json> [--has-gui]
  blood-dsp gen-meta --manifest <plugin.json> [--emit-c-header ...] [--emit-lv2 ...] [--emit-wam2 ...]
  blood-dsp package --installer <tarball|pkg|dmg> [--out-dir ...]
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BLOOD_CC = os.environ.get("BLOOD_CC", "/opt/homebrew/opt/llvm@22/bin/clang")


def _cid_from_id(plugin_id: str) -> list[int]:
    return list(hashlib.sha256(plugin_id.encode("utf-8")).digest()[:16])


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
    out_buses = [] if is_midi_only else [{"id": 0 if is_inst else 1, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": True}]
    plugin_id = f"com.example.{slug}"

    manifest = {
        "vendor": args.vendor,
        "url": args.url,
        "email": "mailto:dev@example.com",
        "license": "https://spdx.org/licenses/MIT",
        "project_uri": f"https://example.com/projects/{slug}",
        "project_name": title,
        "version": "0.1.0",
        "auv2_manufacturer": "BlDs",
        "id": plugin_id,
        "name": title,
        "desc": f"{title} ({args.archetype}) written in Blood DSP",
        "vst3_features": "Instrument|Synth" if is_inst else "Fx|Tools",
        "vst3_cid": _cid_from_id(plugin_id),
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
        f"pub const PARAM_COUNT: u32 = 1u32\n"
        f"pub const STATE_SCHEMA_VER: u32 = 1u32\n\n"
        f"pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {{\n"
        f'    let _ = id\n'
        f'    blood_dsp_params.spec.ParamSpec.linear(0u32, "amount", "Amount", "Main", 0.0, 1.0, 0.5, blood_dsp_params.spec.UnitKind.Percent)\n'
        f"}}\n\n"
        f"pub linear struct {title}Shared {{\n"
        f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
        f"}}\n\n"
        f"pub linear struct {title}Audio {{\n"
        f"    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>\n"
        f"    pub last_gen: u64\n"
        f"    pub sample_rate: f64\n"
        f"    pub amount: f32\n"
        f"}}\n\n"
        f"pub fn create_pair() -> ({title}Shared, {title}Audio) {{\n"
        f"    let st = std.sync.Shared.new(blood_dsp_params.store.ParamStore.new(1u64))\n"
        f"    std.sync.Shared.with(st, {{ s => s.set_normalized_from(0u64, 0.5f32, .StateRestore) }})\n"
        f"    let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}\n"
        f"    let au = {title}Audio {{ store: .Some(move st), last_gen: 0u64, sample_rate: 48000.0, amount: 0.5f32 }}\n"
        f"    (move sh, move au)\n"
        f"}}\n\n"
        f"pub fn {title}Audio.empty_sentinel() -> {title}Audio {{\n"
        f"    {title}Audio {{ store: .None, last_gen: 0u64, sample_rate: 48000.0, amount: 0.5f32 }}\n"
        f"}}\n\n"
        f"pub fn {title}Shared.destroy(move s: {title}Shared) {{ let {title}Shared {{ store }} = move s; store.release() }}\n"
        f"pub fn {title}Audio.destroy(move a: {title}Audio) {{ let {title}Audio {{ store, last_gen: _, sample_rate: _, amount: _ }} = move a; match move store {{ .Some(s) => s.release(), .None => {{}} }} }}\n\n"
        f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
        f"pub fn {title}Audio.process_sample(d: {title}Audio, x: f32) -> f32 {{\n"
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
        f'            "blood_dsp_v1_create",\n'
        f'            "blood_dsp_v1_destroy",\n'
        f'            "blood_dsp_v1_activate",\n'
        f'            "blood_dsp_v1_deactivate",\n'
        f'            "blood_dsp_v1_set_render_mode",\n'
        f'            "blood_dsp_v1_reset",\n'
        f'            "blood_dsp_v1_unstrand_after_trap",\n'
        f'            "blood_dsp_v1_latency_samples",\n'
        f'            "blood_dsp_v1_tail_samples",\n'
        f'            "blood_dsp_v1_param_get",\n'
        f'            "blood_dsp_v1_param_set",\n'
        f'            "blood_dsp_v1_param_format",\n'
        f'            "blood_dsp_v1_param_parse",\n'
        f'            "blood_dsp_v1_state_save",\n'
        f'            "blood_dsp_v1_state_load",\n'
        f'            "blood_dsp_v1_flush",\n'
        f'            "blood_dsp_v1_process",\n'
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
        f"pub fn cabi_param_count() -> u32 {{ {slug}.PARAM_COUNT }}\n\n"
        f'@export("blood_dsp_v1_create")\n'
        f"pub fn cabi_create(index: u32, out_handles: std.ffi.MutPtr<blood_dsp_cabi.abi.BloodInstanceHandlesV1>) -> i32 {{\n"
        f"    if index != 0u32 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    let (sh, au) = {slug}.create_pair()\n"
        f"    let h_s = match std.hot.try_box_new_shared(move sh) {{ .Ok(h) => h, .Err(d) => {{ d.destroy(); au.destroy(); return blood_dsp_cabi.abi.BLOOD_ERR_FAILED }} }}\n"
        f"    let h_a = match std.hot.try_box_new_shared(move au) {{ .Ok(h) => h, .Err(d) => {{ d.destroy(); match std.hot.try_box_into_inner<{slug}.{title}Shared>(h_s) {{ .Some(s) => s.destroy(), .None => {{}} }}; return blood_dsp_cabi.abi.BLOOD_ERR_FAILED }} }}\n"
        f"    provide {{ std.Unsafe }} {{ std.ffi.MutPtr.write(out_handles, blood_dsp_cabi.abi.BloodInstanceHandlesV1 {{ shared_handle: h_s, audio_handle: h_a }}) }}\n"
        f"    blood_dsp_cabi.abi.BLOOD_OK\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_destroy")\n'
        f"pub fn cabi_destroy(h: blood_dsp_cabi.abi.BloodInstanceHandlesV1) -> i32 {{\n"
        f"    if h.audio_handle != 0u64 {{ match std.hot.try_box_into_inner<{slug}.{title}Audio>(h.audio_handle) {{ .Some(a) => a.destroy(), .None => {{}} }} }}\n"
        f"    if h.shared_handle != 0u64 {{ match std.hot.try_box_into_inner<{slug}.{title}Shared>(h.shared_handle) {{ .Some(s) => s.destroy(), .None => {{}} }} }}\n"
        f"    blood_dsp_cabi.abi.BLOOD_OK\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_activate")\n'
        f"pub fn cabi_activate(h: blood_dsp_cabi.abi.BloodInstanceHandlesV1, sr: f64, _minf: u32, _maxf: u32, _lay: blood_dsp_cabi.abi.BloodChannelPairConfigV1) -> i32 {{\n"
        f"    if !(sr > 0.0) {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    match std.hot.try_with_box_mut<{slug}.{title}Audio, i32>(h.audio_handle, {{ mut a => a.sample_rate = sr; blood_dsp_cabi.abi.BLOOD_OK }}) {{ .Some(r) => r, .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_deactivate")\n'
        f"pub fn cabi_deactivate(_h: blood_dsp_cabi.abi.BloodInstanceHandlesV1) {{}}\n\n"
        f'@export("blood_dsp_v1_set_render_mode")\n'
        f"pub fn cabi_render_mode(_h: blood_dsp_cabi.abi.BloodInstanceHandlesV1, _m: u32) -> i32 {{ blood_dsp_cabi.abi.BLOOD_OK }}\n\n"
        f'@export("blood_dsp_v1_reset")\n'
        f"pub fn cabi_reset(_ah: u64) -> i32 {{ blood_dsp_cabi.abi.BLOOD_OK }}\n\n"
        f'@export("blood_dsp_v1_unstrand_after_trap")\n'
        f"pub fn cabi_unstrand(ah: u64) -> i32 {{\n"
        f"    match std.hot.try_box_put(ah, {slug}.{title}Audio.empty_sentinel()) {{ .None => blood_dsp_cabi.abi.BLOOD_OK, .Some(u) => {{ u.destroy(); blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }} }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_latency_samples")\n'
        f"pub fn cabi_latency(_sh: u64) -> u32 {{ 0u32 }}\n\n"
        f'@export("blood_dsp_v1_tail_samples")\n'
        f"pub fn cabi_tail(_sh: u64) -> u32 {{ 0u32 }}\n\n"
        f'@export("blood_dsp_v1_param_get")\n'
        f"pub fn cabi_pget(sh: u64, id: u32, out: std.ffi.MutPtr<f64>) -> i32 {{\n"
        f"    if id != 0u32 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    match std.hot.try_with_box_mut<{slug}.{title}Shared, i32>(sh, {{ s =>\n"
        f"        let v = std.sync.Shared.with(s.store, {{ st => st.get_normalized(0u64) }}).to_f64()\n"
        f"        provide {{ std.Unsafe }} {{ std.ffi.MutPtr.write(out, v) }}\n"
        f"        blood_dsp_cabi.abi.BLOOD_OK\n"
        f"    }}) {{ .Some(r) => r, .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_param_set")\n'
        f"pub fn cabi_pset(sh: u64, id: u32, plain: f64) -> i32 {{\n"
        f"    if id != 0u32 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    let c = blood_dsp_core.math.clamp_f64(plain, 0.0, 1.0).to_f32()\n"
        f"    match std.hot.try_with_box_mut<{slug}.{title}Shared, i32>(sh, {{ s =>\n"
        f"        std.sync.Shared.with(s.store, {{ st => st.set_normalized_from(0u64, c, .PluginUi) }})\n"
        f"        blood_dsp_cabi.abi.BLOOD_OK\n"
        f"    }}) {{ .Some(r) => r, .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_param_format")\n'
        f"pub fn cabi_pfmt(_sh: u64, id: u32, val: f64, buf: std.ffi.MutPtr<u8>, cap: u32) -> i32 {{\n"
        f"    if id != 0u32 || cap == 0u32 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    let tmp = Vec.with_capacity<u8>(32u64)\n"
        f"    blood_dsp_params.format.format_plain_bytes({slug}.param_spec_of(id), val, mut tmp)\n"
        f"    let n = if tmp.len() < (cap - 1u32).to_u64() {{ tmp.len() }} else {{ (cap - 1u32).to_u64() }}\n"
        f"    provide {{ std.Unsafe }} {{ let i = 0u64; while i < n {{ std.ffi.MutPtr.write_at(buf, i, tmp[i]); i = i + 1u64 }}; std.ffi.MutPtr.write_at(buf, n, 0u8) }}\n"
        f"    blood_dsp_cabi.abi.BLOOD_OK\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_param_parse")\n'
        f"pub fn cabi_pparse(_sh: u64, id: u32, text: std.ffi.CStr, out: std.ffi.MutPtr<f64>) -> i32 {{\n"
        f"    if id != 0u32 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    let n = std.ffi.CStr.len(text)\n"
        f"    if n == 0u64 || n > 64u64 {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}\n"
        f"    let raw = Vec.filled<u8>(n, 0u8)\n"
        f"    provide {{ std.Unsafe }} {{ let ptr = std.ffi.Ptr.from_raw<u8>(std.ffi.CStr.as_ptr(text)); let i = 0u64; while i < n {{ raw[i] = std.ffi.Ptr.read_at(ptr, i); i = i + 1u64 }} }}\n"
        f"    match blood_dsp_params.format.parse_plain_bytes({slug}.param_spec_of(id), raw.view_of()) {{\n"
        f"        .Some(v) => {{ provide {{ std.Unsafe }} {{ std.ffi.MutPtr.write(out, v) }}; blood_dsp_cabi.abi.BLOOD_OK }}\n"
        f"        .None => blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG\n"
        f"    }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_state_save")\n'
        f"pub fn cabi_save(sh: u64, stream: blood_dsp_cabi.abi.BloodStreamV1, _ctx: u32) -> i32 {{\n"
        f"    let v = match std.hot.try_with_box_mut<{slug}.{title}Shared, f32>(sh, {{ s => std.sync.Shared.with(s.store, {{ st => st.get_normalized(0u64) }}) }}) {{ .Some(x) => x, .None => return blood_dsp_cabi.abi.BLOOD_ERR_BUSY }}\n"
        f"    let b = v.to_bits()\n"
        f"    let pay: [u8; 4] = [(b & 0xFFu32).to_u8(), ((b >> 8u32) & 0xFFu32).to_u8(), ((b >> 16u32) & 0xFFu32).to_u8(), ((b >> 24u32) & 0xFFu32).to_u8()]\n"
        f"    let fr = blood_dsp_cabi.bridge.encode_bdsp_frame({slug}.STATE_SCHEMA_VER, pay)\n"
        f"    let ok = provide {{ std.Unsafe }} {{ provide {{ blood_dsp_cabi.bridge.HostStreamVtable }} {{ blood_dsp_cabi.bridge.stream_write_all(stream, fr.view_of()) }} }}\n"
        f"    if ok {{ blood_dsp_cabi.abi.BLOOD_OK }} else {{ blood_dsp_cabi.abi.BLOOD_ERR_FAILED }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_state_load")\n'
        f"pub fn cabi_load(h: blood_dsp_cabi.abi.BloodInstanceHandlesV1, stream: blood_dsp_cabi.abi.BloodStreamV1, _ctx: u32) -> i32 {{\n"
        f"    let raw = provide {{ std.Unsafe }} {{ provide {{ blood_dsp_cabi.bridge.HostStreamVtable }} {{ blood_dsp_cabi.bridge.stream_read_all(stream, 4096u64) }} }}\n"
        f"    match blood_dsp_cabi.bridge.decode_bdsp_frame(raw.view_of()) {{\n"
        f"        .Some((ver, p)) => {{\n"
        f"            if ver != {slug}.STATE_SCHEMA_VER || p.len() < 4u64 {{ return blood_dsp_cabi.abi.BLOOD_ERR_CORRUPT }}\n"
        f"            let bits = p[0].to_u32() | (p[1].to_u32() << 8u32) | (p[2].to_u32() << 16u32) | (p[3].to_u32() << 24u32)\n"
        f"            cabi_pset(h.shared_handle, 0u32, std.f32.from_bits(bits).to_f64())\n"
        f"        }}\n"
        f"        .None => blood_dsp_cabi.abi.BLOOD_ERR_CORRUPT\n"
        f"    }}\n"
        f"}}\n\n"
        f'@export("blood_dsp_v1_flush")\n'
        f"pub fn cabi_flush(_h: blood_dsp_cabi.abi.BloodInstanceHandlesV1, _act: u8, _ev: Option<std.ffi.Ptr<blood_dsp_cabi.abi.BloodEventV1>>, _n: u32) -> i32 {{ blood_dsp_cabi.abi.BLOOD_OK }}\n\n"
        f'@export("blood_dsp_v1_process")\n'
        f"pub fn cabi_process(ah: u64, proc: blood_dsp_cabi.abi.BloodProcessV1) -> i32 {{\n"
        f"    match std.hot.try_with_box_mut<{slug}.{title}Audio, i32>(ah, {{ mut a =>\n"
        f"        match a.store {{ .Some(st) => {{ let lg = a.last_gen; std.sync.Shared.with(st, {{ s => s.drain_dirty(mut lg, {{ _sl, nm, _m, _src => a.amount = nm }}) }}); a.last_gen = lg }}, .None => {{}} }}\n"
        f"        provide {{ std.Unsafe }} {{\n"
        f"            if proc.audio_output_count > 0u32 && !std.ffi.MutPtr.is_null(proc.audio_outputs) {{\n"
        f"                let ob = std.ffi.MutPtr.read_at(proc.audio_outputs, 0u64)\n"
        f"                let has_in = proc.audio_input_count > 0u32 && !std.ffi.Ptr.is_null(proc.audio_inputs)\n"
        f"                let ib = if has_in {{ std.ffi.Ptr.read_at(proc.audio_inputs, 0u64) }} else {{ ob }}\n"
        f"                let ch = 0u64\n"
        f"                while ch < ob.channel_count.to_u64() {{\n"
        f"                    let op = std.ffi.Ptr.read_at(ob.out_f32, ch).ptr\n"
        f"                    let i = 0u64\n"
        f"                    while i < proc.frames_count.to_u64() {{\n"
        f"                        let x = if has_in && ch < ib.channel_count.to_u64() {{ std.ffi.Ptr.read_at(std.ffi.Ptr.read_at(ib.in_f32, ch).ptr, i) }} else {{ 0.0f32 }}\n"
        f"                        std.ffi.MutPtr.write_at(op, i, a.process_sample(x))\n"
        f"                        i = i + 1u64\n"
        f"                    }}\n"
        f"                    ch = ch + 1u64\n"
        f"                }}\n"
        f"            }}\n"
        f"        }}\n"
        f"        blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE\n"
        f"    }}) {{ .Some(r) => r, .None => blood_dsp_cabi.abi.BLOOD_PROC_SLEEP }}\n"
        f"}}\n",
        encoding="utf-8",
    )
    print(f"[OK] Scaffolded compile-ready {args.archetype} plugin '{title}' at {out} and full C-ABI entry at {entry_out}")
    return 0


def run_blood(subargs: list[str]) -> int:
    env = os.environ.copy()
    env.setdefault("BLOOD_CC", DEFAULT_BLOOD_CC)
    return subprocess.call(["blood", *subargs], cwd=REPO_ROOT, env=env)


def run_just(*recipes: str) -> int:
    return subprocess.call(["just", *recipes], cwd=REPO_ROOT)


def main() -> int:
    ap = argparse.ArgumentParser(prog="blood-dsp", description="Blood DSP developer CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_new = sub.add_parser("new", help="Scaffold a compile-ready pure Blood DSP plugin + full C-ABI entry + plugin.json")
    p_new.add_argument("name")
    p_new.add_argument("--archetype", choices=["fx", "synth", "midi-fx", "hw-editor"], default="fx")
    p_new.add_argument("--dir", default=".")
    p_new.add_argument("--vendor", default="Example Audio")
    p_new.add_argument("--url", default="https://example.com")
    p_new.set_defaults(func=cmd_new)

    sub.add_parser("lint-rt", help="Run static RT-safety linter on pure DSP packages")
    sub.add_parser("check", help="Type-check the Blood workspace")

    p_test = sub.add_parser("test", help="Run release unit + @budget(0) tests (or --sanitizers)")
    p_test.add_argument("-k", "--filter", default="", help="Optional test name filter")
    p_test.add_argument("--sanitizers", action="store_true", help="Run ASan, TSan, and UBSan passes")

    p_build = sub.add_parser("build", help="Build native plugin bundles (and optional Web WAM2/WCLAP32)")
    p_build.add_argument("--web", action="store_true", help="Also build WAM 2.0 and zero-import WCLAP32 bundles")

    sub.add_parser("install", help="Install all built CLAP/VST3/AUv2/LV2 bundles to ~/Library/Audio/Plug-Ins/")
    sub.add_parser("uninstall", help="Uninstall Blood DSP bundles from ~/Library/Audio/Plug-Ins/")

    p_prev = sub.add_parser("preview", help="Launch standalone GUI preview or browser Web Demo (--web)")
    p_prev.add_argument("plugin", nargs="?", default="bloody", help="Plugin recipe (bloody, awakth, threeohthree, ...)")
    p_prev.add_argument("--web", action="store_true", help="Serve the interactive 9-plugin Web Demo")
    p_prev.add_argument("--port", default="8787", help="Port for --web server")

    p_ss = sub.add_parser("screenshots", help="Capture headless 2x Retina PNG snapshots for all GUI plugins")
    p_ss.add_argument("--out-dir", default="probes", help="Output directory for PNG snapshots")
    p_ss.add_argument("--scale", default="2", help="Retina scale factor (default 2)")

    sub.add_parser("validate", help="Run clap-validator, pluginval, auval, sord_validate, and lv2lint")
    sub.add_parser("auv3", add_help=False, help="Build signed macOS AUv3 .appex + host .app")
    sub.add_parser("direct-auv2", add_help=False, help="Build Phase-2 zero-C++ Direct C11 AUv2 component")
    sub.add_parser("direct-vst3", add_help=False, help="Build Phase-2 zero-C++ Direct C11 VST3 bundle")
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
        if args.sanitizers:
            return run_just("sanitizers")
        cmd = ["test", "--release"]
        if args.filter:
            cmd.extend(["-k", args.filter])
        return run_blood(cmd)
    if args.cmd == "build":
        rc = run_just("build")
        if rc == 0 and args.web:
            rc = run_just("build-web")
        return rc
    if args.cmd == "install":
        return run_just("install")
    if args.cmd == "uninstall":
        return run_just("uninstall")
    if args.cmd == "preview":
        if args.web:
            return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "serve_web_demo.py"), "--port", str(args.port)])
        return run_just(args.plugin)
    if args.cmd == "screenshots":
        out_dir = Path(args.out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
        bins = [
            "bloody", "threeohthree", "awakth", "jt4000_editor",
            "nineohnine", "reverberb", "pathogen_fx", "pathogen_arp", "spectral_afterimage",
        ]
        for b in bins:
            exe = REPO_ROOT / "output" / f"blood_dsp_{b}_standalone"
            if not exe.exists():
                print(f"[SKIP] Missing {exe} (run `just build` first)")
                continue
            rc = subprocess.call([str(exe), "--scale", str(args.scale), "--snapshot", str(out_dir / f"{b}_{args.scale}x.png")])
            if rc != 0:
                return rc
        return 0
    if args.cmd == "validate":
        return run_just("validate")
    if args.cmd == "auv3":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "auv3" / "build_auv3.sh"), *rest])
    if args.cmd == "direct-auv2":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_auv2" / "build_direct_auv2.sh"), *rest])
    if args.cmd == "direct-vst3":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_vst3" / "build_direct_vst3.sh"), *rest])
    if args.cmd == "gen-meta":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"), *rest])
    if args.cmd == "package":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "package_release.py"), *rest])
    return 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Blood DSP — Zero-Boilerplate C-ABI Entry Package Generator (`gen_entry_blood.py`).

Synthesizes `<slug>_entry/{package.blood, entry.blood}` directly from `plugin.json`
and a pure `caps: []` Blood DSP plugin package — eliminating hand-written FFI
boilerplate for external plugin authors.

Supports:
  - Arbitrary `PARAM_COUNT` (0, 1, 2, ..., N, including sparse 31-bit param IDs)
  - `ParamSpec` / `ParamStore` (`param_get`, `param_set`, `param_format`, `param_parse`)
  - Non-zero `BLOOD_OK == 1` trap-safe return contract
  - CRC-32 `"BDSP"` framed `state_save` / `state_load` (and `state_save_bytes` / `state_load_bytes`)
  - `activate` / `deactivate` / `set_render_mode` / `reset` / `unstrand_after_trap` / `flush` / `process`
  - All topologies from `plugin.json`:
      * Stereo / multi-channel FX (`2->2`, `1->1`, `1->2`, etc.) with output overlap & cross-alias guards
      * Synthesizers & hardware editors (`0->2`) with sample-accurate Note/MIDI/Param events
      * MIDI-only note effects (`0->0`) with sample-accurate MIDI/Note/SysEx out
  - Optional GUI C-ABI hooks (`blood_dsp_v1_gui_size`, `blood_dsp_v1_gui_build_canvas`,
    `blood_dsp_v1_gui_render_bgra`, `blood_dsp_v1_render_png`, `blood_dsp_v1_gui_pointer`,
    `blood_dsp_v1_gui_key`, `blood_dsp_v1_gui_pop_midi`, `blood_dsp_v1_gui_get_rt_status`,
    `blood_dsp_v1_gui_set_rt_status`) auto-detected from the plugin crate or `plugin.json`.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class ParamDef:
    id: int
    symbol: str
    name: str
    module: str
    lo: float
    hi: float
    default: float
    stepped: bool
    scale: str  # linear | log | power | toggle | stepped | enum
    exponent: float
    unit: str
    is_bypass: bool
    enum_count: int


@dataclass
class PluginInspection:
    slug: str
    pkg_name: str
    entry_pkg_name: str
    version: str
    namespace: str
    plugin_rel_path: str

    shared_fq: str
    shared_short: str
    audio_fq: str
    audio_short: str
    create_pair_arity: int

    params: list[ParamDef]
    dense_param_ids: bool
    has_param_count_const: bool
    has_state_schema_ver_const: bool
    has_param_spec_of: bool
    has_format_param_bytes: bool
    has_parse_param_bytes: bool
    has_denorm_fast: bool
    has_norm_fast: bool
    has_encode_state_payload: bool
    has_decode_state_payload: bool

    shared_store_field: str | None
    shared_has_destroy: bool
    shared_has_ui_vec: bool
    shared_has_get_param_plain: bool
    shared_set_param_plain_arity: int  # 0=none, 2=(id,plain), 3=(id,plain,source)
    shared_set_param_plain_returns_bool: bool
    shared_latency_method: bool
    shared_latency_field: bool
    shared_tail_method: bool
    shared_tail_field: bool
    shared_render_mode_field: bool

    audio_store_field: str | None
    audio_has_last_gen: bool
    audio_has_sample_rate: bool
    audio_has_is_offline: bool
    audio_has_scratch_lr: bool
    audio_has_destroy: bool
    audio_has_empty_sentinel: bool
    audio_prepare_arity: int  # 0=none, 1=(sr), 2=(sr, max_block)
    audio_has_reset: bool
    audio_has_set_render_mode: bool
    audio_has_set_param: bool
    audio_has_dsp_set_param: bool
    audio_has_params_arr: bool
    audio_has_amount_f32: bool
    audio_has_set_transport: bool
    audio_has_begin_block: bool
    audio_has_note_on: bool
    audio_has_note_off: bool
    audio_has_all_notes_off: bool
    audio_has_on_midi1: bool
    audio_has_pop_midi_out: bool
    audio_has_tick_midi: bool
    audio_has_process_stereo: bool
    audio_has_render_stereo: bool
    audio_has_process_sample: bool
    audio_process_sample_mut: bool

    # Topology from plugin.json
    has_audio_in: bool
    has_audio_out: bool
    in_channels: int
    out_channels: int
    has_note_in: bool
    has_note_out: bool

    # Optional GUI hooks
    has_any_gui: bool
    has_gui_size_method: bool
    gui_w_expr: str | None
    gui_h_expr: str | None
    has_gui_build_canvas: bool
    has_gui_render_bgra: bool
    has_render_png: bool
    has_gui_pointer: bool
    has_gui_key: bool
    gui_pop_midi_kind: str | None  # None | "struct" | "tuple"
    gui_get_rt_status_method: str | None  # None | "get_rt_status" | "pack_rt_status"
    gui_set_rt_status_method: str | None  # None | "set_rt_status" | "apply_rt_status"
    extra_deps: list[str] = field(default_factory=list)


def _blood_str(s: str) -> str:
    esc = s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    return f'"{esc}"'


def _f64_lit(v: float) -> str:
    s = repr(float(v))
    if "." not in s and "e" not in s and "E" not in s:
        s += ".0"
    return s


def _strip_comments(text: str) -> str:
    out_lines: list[str] = []
    for line in text.splitlines():
        in_str = False
        buf: list[str] = []
        i = 0
        n = len(line)
        while i < n:
            ch = line[i]
            if in_str:
                buf.append(ch)
                if ch == "\\" and i + 1 < n:
                    buf.append(line[i + 1])
                    i += 2
                    continue
                if ch == '"':
                    in_str = False
                i += 1
                continue
            if ch == "/" and i + 1 < n and line[i + 1] == "/":
                break
            if ch == '"':
                in_str = True
            buf.append(ch)
            i += 1
        out_lines.append("".join(buf))
    return "\n".join(out_lines)


def _extract_struct_body(code: str, struct_name: str) -> str:
    pat = re.compile(
        rf"\bpub\s+(?:linear\s+)?struct\s+{re.escape(struct_name)}\s*\{{",
        re.MULTILINE,
    )
    m = pat.search(code)
    if not m:
        return ""
    start = m.end()
    depth = 1
    i = start
    n = len(code)
    while i < n and depth > 0:
        if code[i] == "{":
            depth += 1
        elif code[i] == "}":
            depth -= 1
        i += 1
    return code[start : i - 1]


def _extract_fn_signature(code: str, fn_pat: str) -> tuple[str, str] | None:
    """Return (params_str, return_type_str) for first matching `pub fn <fn_pat>(...) [-> ...]`."""
    m = re.search(rf"\bpub\s+fn\s+{fn_pat}\s*\(", code)
    if not m:
        return None
    start = m.end()
    depth = 1
    i = start
    n = len(code)
    while i < n and depth > 0:
        if code[i] == "(":
            depth += 1
        elif code[i] == ")":
            depth -= 1
        i += 1
    params = code[start : i - 1].strip()
    rest = code[i : i + 200]
    m_ret = re.match(r"\s*->\s*([^\{\n]+)", rest)
    ret = m_ret.group(1).strip() if m_ret else ""
    return params, ret


def _split_top_level_commas(s: str) -> list[str]:
    if not s.strip():
        return []
    parts: list[str] = []
    cur: list[str] = []
    depth = 0
    for ch in s:
        if ch in "([<{":
            depth += 1
        elif ch in ")]>}":
            depth = max(0, depth - 1)
        elif ch == "," and depth == 0:
            item = "".join(cur).strip()
            if item:
                parts.append(item)
            cur = []
            continue
        cur.append(ch)
    tail = "".join(cur).strip()
    if tail:
        parts.append(tail)
    return parts


def _parse_params_from_manifest(p0: dict) -> list[ParamDef]:
    out: list[ParamDef] = []
    for idx, pr in enumerate(p0.get("params", [])):
        pid = int(pr.get("id", idx))
        lo = float(pr.get("min", 0.0))
        hi = float(pr.get("max", 1.0))
        df = float(pr.get("default", lo))
        stepped = bool(pr.get("stepped", False))
        is_bypass = bool(pr.get("is_bypass", False) or pr.get("lv2_invert_enabled", False))
        choices = pr.get("choices", []) or []
        raw_scale = str(pr.get("scale", "")).lower().strip()
        exponent = float(pr.get("exponent", 1.0))
        if raw_scale in ("log", "logarithmic"):
            scale = "log"
        elif raw_scale == "toggle" or is_bypass or (stepped and lo == 0.0 and hi == 1.0 and not choices):
            scale = "toggle"
        elif raw_scale == "enum" or len(choices) > 1:
            scale = "enum"
        elif raw_scale == "stepped" or stepped:
            scale = "stepped"
        elif raw_scale == "power" or (exponent != 1.0 and exponent > 0.0):
            scale = "power"
        else:
            scale = "linear"
        unit = str(pr.get("units", pr.get("unit", ""))).strip()
        out.append(
            ParamDef(
                id=pid,
                symbol=str(pr.get("symbol", f"param_{pid}")),
                name=str(pr.get("name", f"Param {pid}")),
                module=str(pr.get("module", "Main")),
                lo=lo,
                hi=hi,
                default=df,
                stepped=stepped,
                scale=scale,
                exponent=exponent,
                unit=unit,
                is_bypass=is_bypass,
                enum_count=len(choices) if choices else (int(round(hi - lo)) + 1 if scale == "enum" else 0),
            )
        )
    return out


def _unit_to_blood_kind(unit: str) -> str:
    u = unit.lower().strip()
    if u in ("%", "percent", "pct"):
        return "blood_dsp_params.spec.UnitKind.Percent"
    if u in ("db", "decibels"):
        return "blood_dsp_params.spec.UnitKind.Decibels"
    if u in ("hz", "khz", "hertz"):
        return "blood_dsp_params.spec.UnitKind.Hertz"
    if u in ("s", "sec", "seconds"):
        return "blood_dsp_params.spec.UnitKind.Seconds"
    if u in ("ms", "milliseconds"):
        return "blood_dsp_params.spec.UnitKind.Milliseconds"
    if u in ("ct", "cents"):
        return "blood_dsp_params.spec.UnitKind.Cents"
    if u in ("st", "semitones"):
        return "blood_dsp_params.spec.UnitKind.Semitones"
    if u in ("bpm",):
        return "blood_dsp_params.spec.UnitKind.Bpm"
    if u in ("x", "ratio"):
        return "blood_dsp_params.spec.UnitKind.Ratio"
    return "blood_dsp_params.spec.UnitKind.None"


def inspect_plugin_crate(
    manifest_path: Path,
    plugin_dir: Path,
    entry_pkg_name: str | None = None,
    plugin_rel_path: str | None = None,
) -> PluginInspection:
    raw_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    plugins = raw_manifest["plugins"] if "plugins" in raw_manifest else [raw_manifest]
    p0 = plugins[0]

    # Parse plugin package.blood
    pb_path = plugin_dir / "package.blood"
    if not pb_path.is_file():
        raise FileNotFoundError(f"Pure plugin package.blood not found at {pb_path}")
    pb_text = pb_path.read_text(encoding="utf-8")
    m_pkg = re.search(r'Package\s*\{[^}]*?\bname\s*:\s*"([^"]+)"', pb_text, re.DOTALL)
    if not m_pkg:
        raise ValueError(f"Could not parse package name from {pb_path}")
    pkg_name = m_pkg.group(1)
    m_ver = re.search(r'Package\s*\{[^}]*?\bversion\s*:\s*"([^"]+)"', pb_text, re.DOTALL)
    version = m_ver.group(1) if m_ver else str(p0.get("version", raw_manifest.get("version", "0.1.0")))

    raw_slug = p0.get("id", pkg_name).rsplit(".", 1)[-1]
    slug = re.sub(r"[^a-zA-Z0-9_]", "_", raw_slug).strip("_").lower() or pkg_name
    resolved_entry_pkg = entry_pkg_name or f"{pkg_name}_entry"
    rel_path = plugin_rel_path or f"../{pkg_name}"

    # Collect non-test .blood source files
    sources: dict[Path, tuple[str, str]] = {}  # path -> (namespace, stripped_code)
    for bf in sorted(plugin_dir.glob("*.blood")):
        if bf.name == "package.blood" or bf.name.endswith("_tests.blood") or bf.name.endswith("_test.blood"):
            continue
        stripped = _strip_comments(bf.read_text(encoding="utf-8"))
        m_ns = re.search(r"^\s*namespace\s+([A-Za-z_][A-Za-z0-9_.]*)", stripped, re.MULTILINE)
        ns = m_ns.group(1) if m_ns else pkg_name
        sources[bf] = (ns, stripped)

    if not sources:
        raise FileNotFoundError(f"No .blood source files found in {plugin_dir}")

    # Locate the main module containing `pub fn create_pair`
    main_ns = pkg_name
    main_code = ""
    create_sig: tuple[str, str] | None = None
    for bf, (ns, code) in sources.items():
        sig = _extract_fn_signature(code, r"create_pair")
        if sig is not None:
            main_ns = ns
            main_code = code
            create_sig = sig
            break

    if create_sig is None:
        # Fall back to <pkg_name>.blood or first file
        for bf, (ns, code) in sources.items():
            if bf.stem in (pkg_name, slug):
                main_ns, main_code = ns, code
                break
        if not main_code:
            main_ns, main_code = next(iter(sources.values()))
        raise ValueError(
            f"Could not find `pub fn create_pair(...) -> (SharedType, AudioType)` in {plugin_dir}"
        )

    all_main_ns_code = "\n".join(code for ns, code in sources.values() if ns == main_ns)
    ui_ns = f"{main_ns}.ui"
    ui_ns_code = "\n".join(code for ns, code in sources.values() if ns == ui_ns)

    cp_params, cp_ret = create_sig
    create_pair_arity = len(_split_top_level_commas(cp_params))
    m_pair = re.match(r"\(\s*([A-Za-z0-9_.]+)\s*,\s*([A-Za-z0-9_.]+)\s*\)", cp_ret)
    if not m_pair:
        raise ValueError(f"Expected `create_pair` to return `(SharedType, AudioType)`, got `{cp_ret}`")
    raw_sh, raw_au = m_pair.group(1), m_pair.group(2)
    shared_fq = raw_sh if "." in raw_sh else f"{main_ns}.{raw_sh}"
    audio_fq = raw_au if "." in raw_au else f"{main_ns}.{raw_au}"
    shared_short = shared_fq.rsplit(".", 1)[-1]
    audio_short = audio_fq.rsplit(".", 1)[-1]

    # Parse manifest params & topology
    params = _parse_params_from_manifest(p0)
    dense_param_ids = all(pr.id == idx for idx, pr in enumerate(params))

    in_buses = p0.get("in_buses", []) or []
    out_buses = p0.get("out_buses", []) or []
    in_channels = sum(int(b.get("channels", 2)) for b in in_buses)
    out_channels = sum(int(b.get("channels", 2)) for b in out_buses)
    has_audio_in = len(in_buses) > 0 and in_channels > 0
    has_audio_out = len(out_buses) > 0 and out_channels > 0
    has_note_in = bool(p0.get("has_note_in", False))
    has_note_out = bool(p0.get("has_note_out", False))

    # Constants & free functions in main_ns
    has_param_count_const = bool(re.search(r"\bpub\s+const\s+PARAM_COUNT\b", all_main_ns_code))
    has_state_schema_ver_const = bool(re.search(r"\bpub\s+const\s+STATE_SCHEMA_VER\b", all_main_ns_code))
    has_param_spec_of = _extract_fn_signature(all_main_ns_code, r"param_spec_of") is not None
    has_format_param_bytes = _extract_fn_signature(all_main_ns_code, r"format_param_bytes") is not None
    has_parse_param_bytes = _extract_fn_signature(all_main_ns_code, r"parse_param_bytes") is not None
    has_denorm_fast = _extract_fn_signature(all_main_ns_code, r"denormalize_norm_fast") is not None
    has_norm_fast = _extract_fn_signature(all_main_ns_code, r"normalize_plain_fast") is not None

    enc_sig = _extract_fn_signature(all_main_ns_code, r"encode_state_payload")
    dec_sig = _extract_fn_signature(all_main_ns_code, r"decode_state_payload")
    has_encode_state_payload = (
        enc_sig is not None
        and len(_split_top_level_commas(enc_sig[0])) == 1
        and shared_short in enc_sig[0]
    )
    has_decode_state_payload = (
        dec_sig is not None
        and len(_split_top_level_commas(dec_sig[0])) == 2
        and shared_short in dec_sig[0]
    )

    # Inspect Shared struct & methods
    sh_body = _extract_struct_body(all_main_ns_code, shared_short)
    shared_store_field: str | None = None
    if re.search(r"\bpub\s+store\s*:", sh_body):
        shared_store_field = "store"
    elif re.search(r"\bpub\s+params\s*:", sh_body):
        shared_store_field = "params"
    shared_has_ui_vec = bool(re.search(r"\bpub\s+ui\s*:\s*Vec<", sh_body))
    shared_latency_field = bool(re.search(r"\bpub\s+latency_samples\s*:", sh_body))
    shared_tail_field = bool(re.search(r"\bpub\s+tail_samples\s*:", sh_body))
    shared_render_mode_field = bool(re.search(r"\bpub\s+render_mode\s*:", sh_body))

    sh_re = re.escape(shared_short)
    shared_has_destroy = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.destroy") is not None
    shared_has_get_param_plain = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.get_param_plain") is not None
    sp_sig = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.set_param_plain")
    shared_set_param_plain_arity = 0
    shared_set_param_plain_returns_bool = False
    if sp_sig is not None:
        # Exclude `self` arg
        shared_set_param_plain_arity = max(0, len(_split_top_level_commas(sp_sig[0])) - 1)
        shared_set_param_plain_returns_bool = sp_sig[1].strip() == "bool"
    shared_latency_method = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.latency_samples") is not None
    shared_tail_method = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.tail_samples") is not None

    # Inspect Audio struct & methods
    au_body = _extract_struct_body(all_main_ns_code, audio_short)
    audio_store_field: str | None = None
    if re.search(r"\bpub\s+store\s*:", au_body):
        audio_store_field = "store"
    elif re.search(r"\bpub\s+params\s*:\s*Option<", au_body):
        audio_store_field = "params"
    audio_has_last_gen = bool(re.search(r"\bpub\s+last_gen\s*:\s*u64\b", au_body))
    audio_has_sample_rate = bool(re.search(r"\bpub\s+sample_rate\s*:\s*f64\b", au_body))
    audio_has_is_offline = bool(re.search(r"\bpub\s+is_offline\s*:\s*bool\b", au_body))
    audio_has_scratch_lr = bool(
        re.search(r"\bpub\s+scratch_l\s*:\s*Vec<f32>", au_body)
        and re.search(r"\bpub\s+scratch_r\s*:\s*Vec<f32>", au_body)
    )
    audio_has_params_arr = bool(re.search(r"\bpub\s+params\s*:\s*\[f32\s*;", au_body))
    audio_has_amount_f32 = bool(re.search(r"\bpub\s+amount\s*:\s*f32\b", au_body))

    au_re = re.escape(audio_short)
    audio_has_destroy = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.destroy") is not None
    audio_has_empty_sentinel = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.empty_sentinel") is not None
    prep_sig = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.prepare")
    audio_prepare_arity = max(0, len(_split_top_level_commas(prep_sig[0])) - 1) if prep_sig else 0
    audio_has_reset = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.reset") is not None
    audio_has_set_render_mode = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.set_render_mode") is not None
    audio_has_set_param = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.set_param") is not None
    audio_has_dsp_set_param = bool(re.search(r"\bpub\s+dsp\s*:", au_body)) and bool(
        re.search(r"\bpub\s+fn\s+\w+\.set_param\s*\(", all_main_ns_code)
    )
    audio_has_set_transport = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.set_transport") is not None
    audio_has_begin_block = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.begin_block") is not None
    audio_has_note_on = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.note_on") is not None
    audio_has_note_off = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.note_off") is not None
    audio_has_all_notes_off = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.all_notes_off") is not None
    audio_has_on_midi1 = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.on_midi1") is not None
    audio_has_pop_midi_out = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.pop_midi_out") is not None
    audio_has_tick_midi = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.tick_midi") is not None
    audio_has_process_stereo = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.process_stereo") is not None
    audio_has_render_stereo = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.render_stereo") is not None
    ps_sig = _extract_fn_signature(all_main_ns_code, rf"{au_re}\.process_sample")
    audio_has_process_sample = ps_sig is not None
    audio_process_sample_mut = bool(ps_sig and re.match(r"mut\s+", ps_sig[0].strip()))

    # Optional GUI detection (from crate + plugin.json)
    gui_cfg = p0.get("gui") if isinstance(p0.get("gui"), dict) else {}
    has_gui_size_method = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_size") is not None
    gui_w_expr: str | None = None
    gui_h_expr: str | None = None
    if re.search(r"\bpub\s+const\s+GUI_W\b", ui_ns_code) and re.search(r"\bpub\s+const\s+GUI_H\b", ui_ns_code):
        gui_w_expr = f"{ui_ns}.GUI_W"
        gui_h_expr = f"{ui_ns}.GUI_H"
    elif re.search(r"\bpub\s+const\s+GUI_W\b", all_main_ns_code) and re.search(r"\bpub\s+const\s+GUI_H\b", all_main_ns_code):
        gui_w_expr = f"{main_ns}.GUI_W"
        gui_h_expr = f"{main_ns}.GUI_H"
    elif "width" in gui_cfg and "height" in gui_cfg:
        gui_w_expr = f"{int(gui_cfg['width'])}u32"
        gui_h_expr = f"{int(gui_cfg['height'])}u32"

    has_gui_build_canvas = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_build_canvas") is not None
    has_gui_render_bgra = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_render_bgra") is not None
    has_render_png = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.render_png") is not None
    has_gui_pointer = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_pointer") is not None
    has_gui_key = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_key") is not None

    pm_sig = _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.gui_pop_midi")
    gui_pop_midi_kind: str | None = None
    if pm_sig is not None:
        if "Option<(" in pm_sig[1].replace(" ", ""):
            gui_pop_midi_kind = "tuple"
        else:
            gui_pop_midi_kind = "struct"

    gui_get_rt_status_method: str | None = None
    if _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.get_rt_status") is not None:
        gui_get_rt_status_method = "get_rt_status"
    elif _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.pack_rt_status") is not None:
        gui_get_rt_status_method = "pack_rt_status"

    gui_set_rt_status_method: str | None = None
    if _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.set_rt_status") is not None:
        gui_set_rt_status_method = "set_rt_status"
    elif _extract_fn_signature(all_main_ns_code, rf"{sh_re}\.apply_rt_status") is not None:
        gui_set_rt_status_method = "apply_rt_status"

    has_any_gui = bool(
        has_gui_build_canvas
        or has_gui_render_bgra
        or has_gui_size_method
        or (gui_w_expr is not None and gui_h_expr is not None and (has_gui_pointer or p0.get("has_gui") or p0.get("gui")))
    )
    if has_any_gui and not has_gui_size_method and (gui_w_expr is None or gui_h_expr is None):
        gui_w_expr = "800u32"
        gui_h_expr = "480u32"

    extra_deps: list[str] = []
    if has_gui_build_canvas:
        extra_deps.append("blood_dsp_ui")

    return PluginInspection(
        slug=slug,
        pkg_name=pkg_name,
        entry_pkg_name=resolved_entry_pkg,
        version=version,
        namespace=main_ns,
        plugin_rel_path=rel_path,
        shared_fq=shared_fq,
        shared_short=shared_short,
        audio_fq=audio_fq,
        audio_short=audio_short,
        create_pair_arity=create_pair_arity,
        params=params,
        dense_param_ids=dense_param_ids,
        has_param_count_const=has_param_count_const,
        has_state_schema_ver_const=has_state_schema_ver_const,
        has_param_spec_of=has_param_spec_of,
        has_format_param_bytes=has_format_param_bytes,
        has_parse_param_bytes=has_parse_param_bytes,
        has_denorm_fast=has_denorm_fast,
        has_norm_fast=has_norm_fast,
        has_encode_state_payload=has_encode_state_payload,
        has_decode_state_payload=has_decode_state_payload,
        shared_store_field=shared_store_field,
        shared_has_destroy=shared_has_destroy,
        shared_has_ui_vec=shared_has_ui_vec,
        shared_has_get_param_plain=shared_has_get_param_plain,
        shared_set_param_plain_arity=shared_set_param_plain_arity,
        shared_set_param_plain_returns_bool=shared_set_param_plain_returns_bool,
        shared_latency_method=shared_latency_method,
        shared_latency_field=shared_latency_field,
        shared_tail_method=shared_tail_method,
        shared_tail_field=shared_tail_field,
        shared_render_mode_field=shared_render_mode_field,
        audio_store_field=audio_store_field,
        audio_has_last_gen=audio_has_last_gen,
        audio_has_sample_rate=audio_has_sample_rate,
        audio_has_is_offline=audio_has_is_offline,
        audio_has_scratch_lr=audio_has_scratch_lr,
        audio_has_destroy=audio_has_destroy,
        audio_has_empty_sentinel=audio_has_empty_sentinel,
        audio_prepare_arity=audio_prepare_arity,
        audio_has_reset=audio_has_reset,
        audio_has_set_render_mode=audio_has_set_render_mode,
        audio_has_set_param=audio_has_set_param,
        audio_has_dsp_set_param=audio_has_dsp_set_param,
        audio_has_params_arr=audio_has_params_arr,
        audio_has_amount_f32=audio_has_amount_f32,
        audio_has_set_transport=audio_has_set_transport,
        audio_has_begin_block=audio_has_begin_block,
        audio_has_note_on=audio_has_note_on,
        audio_has_note_off=audio_has_note_off,
        audio_has_all_notes_off=audio_has_all_notes_off,
        audio_has_on_midi1=audio_has_on_midi1,
        audio_has_pop_midi_out=audio_has_pop_midi_out,
        audio_has_tick_midi=audio_has_tick_midi,
        audio_has_process_stereo=audio_has_process_stereo,
        audio_has_render_stereo=audio_has_render_stereo,
        audio_has_process_sample=audio_has_process_sample,
        audio_process_sample_mut=audio_process_sample_mut,
        has_audio_in=has_audio_in,
        has_audio_out=has_audio_out,
        in_channels=in_channels,
        out_channels=out_channels,
        has_note_in=has_note_in,
        has_note_out=has_note_out,
        has_any_gui=has_any_gui,
        has_gui_size_method=has_gui_size_method,
        gui_w_expr=gui_w_expr,
        gui_h_expr=gui_h_expr,
        has_gui_build_canvas=has_gui_build_canvas,
        has_gui_render_bgra=has_gui_render_bgra,
        has_render_png=has_render_png,
        has_gui_pointer=has_gui_pointer,
        has_gui_key=has_gui_key,
        gui_pop_midi_kind=gui_pop_midi_kind,
        gui_get_rt_status_method=gui_get_rt_status_method,
        gui_set_rt_status_method=gui_set_rt_status_method,
        extra_deps=extra_deps,
    )


def render_entry_package_blood(info: PluginInspection) -> str:
    deps = [
        '        Dep { name: "blood_dsp_core" }',
        '        Dep { name: "blood_dsp_params" }',
        '        Dep { name: "blood_dsp_midi" }',
    ]
    for dep in info.extra_deps:
        deps.append(f'        Dep {{ name: "{dep}" }}')
    deps.append('        Dep { name: "blood_dsp_cabi", allow_ffi: true }')
    deps.append(f'        Dep {{ name: "{info.pkg_name}", source: .Path {{ path: "{info.plugin_rel_path}" }} }}')
    deps_block = "\n".join(deps)
    return (
        f"Package {{\n"
        f'    name: "{info.entry_pkg_name}"\n'
        f'    version: "{info.version}"\n'
        f"    caps: []\n"
        f"    deps: [\n"
        f"{deps_block}\n"
        f"    ]\n"
        f"    ffi: Ffi {{\n"
        f"        symbols: [\n"
        f'            "@indirect",\n'
        f'            "blood_dsp_v1_*",\n'
        f"        ]\n"
        f"    }}\n"
        f"}}\n"
    )


def _render_destroy_stmt(var: str, has_destroy: bool) -> str:
    return f"{var}.destroy()" if has_destroy else f"let _ = move {var}"


def _render_param_helpers(info: PluginInspection) -> list[str]:
    n_params = len(info.params)
    lines: list[str] = []

    if info.has_param_count_const:
        lines.append(f"const ENTRY_PARAM_COUNT: u32 = {info.namespace}.PARAM_COUNT")
    else:
        lines.append(f"const ENTRY_PARAM_COUNT: u32 = {n_params}u32")

    if info.has_state_schema_ver_const:
        lines.append(f"const ENTRY_SCHEMA_VER: u32 = {info.namespace}.STATE_SCHEMA_VER")
    else:
        lines.append("const ENTRY_SCHEMA_VER: u32 = 1u32")
    lines.append("")

    # param_slot_of(id) -> Option<u64>
    lines.append("priv fn param_slot_of(id: u32) -> Option<u64> {")
    if n_params == 0:
        lines.append("    let _ = id")
        lines.append("    .None")
    elif info.dense_param_ids:
        lines.append(f"    if id < {n_params}u32 {{ .Some(id.to_u64()) }} else {{ .None }}")
    else:
        for slot, pr in enumerate(info.params):
            lines.append(f"    if id == {pr.id}u32 {{ return .Some({slot}u64) }}")
        lines.append("    .None")
    lines.append("}")
    lines.append("")

    # param_id_of(slot) -> u32
    lines.append("priv fn param_id_of(slot: u32) -> u32 {")
    if n_params == 0 or info.dense_param_ids:
        lines.append("    slot")
    else:
        for slot, pr in enumerate(info.params):
            lines.append(f"    if slot == {slot}u32 {{ return {pr.id}u32 }}")
        lines.append("    0u32")
    lines.append("}")
    lines.append("")

    # Zero-allocation RT-safe normalize/denormalize from plugin.json (or crate *_fast)
    lines.append("priv fn auto_normalize_plain(id: u32, plain: f64) -> f64 {")
    if info.has_norm_fast:
        lines.append(f"    {info.namespace}.normalize_plain_fast(id, plain)")
    elif n_params == 0:
        lines.append("    let _ = id; let _ = plain; 0.0")
    else:
        for pr in info.params:
            lo = _f64_lit(pr.lo)
            hi = _f64_lit(pr.hi)
            span = _f64_lit(max(pr.hi - pr.lo, 0.0))
            lines.append(f"    if id == {pr.id}u32 {{")
            lines.append(f"        let c = blood_dsp_core.math.clamp_f64(plain, {lo}, {hi})")
            if pr.scale == "toggle":
                lines.append("        return if c >= 0.5 { 1.0 } else { 0.0 }")
            elif pr.scale == "log" and pr.lo > 0.0 and pr.hi > pr.lo:
                lines.append(
                    f"        return blood_dsp_core.math.clamp_f64(std.f64.ln(c / {lo}) / std.f64.ln({hi} / {lo}), 0.0, 1.0)"
                )
            elif pr.scale == "power" and pr.exponent > 0.0 and pr.hi > pr.lo:
                inv_exp = _f64_lit(1.0 / pr.exponent)
                lines.append(
                    f"        let lin = blood_dsp_core.math.clamp_f64((c - {lo}) / {span}, 0.0, 1.0)"
                )
                lines.append(
                    f"        return blood_dsp_core.math.clamp_f64(std.f64.pow(lin, {inv_exp}), 0.0, 1.0)"
                )
            elif pr.scale in ("stepped", "enum") and pr.hi > pr.lo:
                lines.append(
                    f"        return blood_dsp_core.math.clamp_f64((std.f64.round(c) - {lo}) / {span}, 0.0, 1.0)"
                )
            elif pr.hi > pr.lo:
                lines.append(
                    f"        return blood_dsp_core.math.clamp_f64((c - {lo}) / {span}, 0.0, 1.0)"
                )
            else:
                lines.append("        return 0.0")
            lines.append("    }")
        lines.append("    0.0")
    lines.append("}")
    lines.append("")

    lines.append("priv fn auto_denormalize_norm(id: u32, norm: f64) -> f64 {")
    if info.has_denorm_fast:
        lines.append(f"    {info.namespace}.denormalize_norm_fast(id, norm)")
    elif n_params == 0:
        lines.append("    let _ = id; let _ = norm; 0.0")
    else:
        lines.append("    let n = blood_dsp_core.math.clamp_f64(norm, 0.0, 1.0)")
        for pr in info.params:
            lo = _f64_lit(pr.lo)
            hi = _f64_lit(pr.hi)
            span = _f64_lit(max(pr.hi - pr.lo, 0.0))
            lines.append(f"    if id == {pr.id}u32 {{")
            if pr.scale == "toggle":
                lines.append("        return if n >= 0.5 { 1.0 } else { 0.0 }")
            elif pr.scale == "log" and pr.lo > 0.0 and pr.hi > pr.lo:
                lines.append(f"        return {lo} * std.f64.pow({hi} / {lo}, n)")
            elif pr.scale == "power" and pr.exponent > 0.0 and pr.hi > pr.lo:
                exp_s = _f64_lit(pr.exponent)
                lines.append(f"        return {lo} + {span} * std.f64.pow(n, {exp_s})")
            elif pr.scale in ("stepped", "enum") and pr.hi > pr.lo:
                lines.append(
                    f"        return blood_dsp_core.math.clamp_f64(std.f64.round({lo} + {span} * n), {lo}, {hi})"
                )
            else:
                lines.append(f"        return {lo} + {span} * n")
            lines.append("    }")
        lines.append("    0.0")
    lines.append("}")
    lines.append("")

    # Fallback ParamSpec builder if crate does not define `param_spec_of`
    if not info.has_param_spec_of and not (info.has_format_param_bytes and info.has_parse_param_bytes):
        lines.append("priv fn auto_param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {")
        for pr in info.params:
            lo = _f64_lit(pr.lo)
            hi = _f64_lit(pr.hi)
            df = _f64_lit(pr.default)
            sym = _blood_str(pr.symbol)
            nm = _blood_str(pr.name)
            mod = _blood_str(pr.module)
            unit = _unit_to_blood_kind(pr.unit)
            lines.append(f"    if id == {pr.id}u32 {{")
            if pr.is_bypass:
                lines.append(f"        return blood_dsp_params.spec.ParamSpec.bypass({pr.id}u32, {sym}, {nm})")
            else:
                lines.append(
                    f"        let s = blood_dsp_params.spec.ParamSpec.linear({pr.id}u32, {sym}, {nm}, {mod}, {lo}, {hi}, {df}, {unit})"
                )
                if pr.scale == "toggle":
                    lines.append("        s.scale = .Toggle; s.decimals = 0u8")
                elif pr.scale == "log":
                    lines.append("        s.scale = .Logarithmic")
                elif pr.scale == "stepped":
                    lines.append("        s.scale = .Stepped; s.decimals = 0u8")
                elif pr.scale == "enum" and pr.enum_count > 1:
                    lines.append(f"        s.scale = .Enum {{ count: {pr.enum_count}u32 }}; s.decimals = 0u8")
                elif pr.scale == "power" and pr.exponent > 0.0:
                    lines.append(f"        s.scale = .Power {{ exponent: {_f64_lit(pr.exponent)} }}")
                lines.append("        return s")
            lines.append("    }")
        lines.append(
            '    blood_dsp_params.spec.ParamSpec.linear(id, "param", "Param", "Main", 0.0, 1.0, 0.0, blood_dsp_params.spec.UnitKind.None)'
        )
        lines.append("}")
        lines.append("")

    # Helper to read/write plain param on Shared
    spec_fn = f"{info.namespace}.param_spec_of" if info.has_param_spec_of else "auto_param_spec_of"
    lines.append(f"priv fn shared_get_plain(s: {info.shared_fq}, param_id: u32) -> Option<f64> {{")
    if info.shared_has_get_param_plain:
        lines.append("    s.get_param_plain(param_id)")
    elif info.shared_store_field:
        lines.append("    match param_slot_of(param_id) {")
        lines.append("        .Some(slot) => {")
        lines.append(f"            let norm = std.sync.Shared.with(s.{info.shared_store_field}, {{ st => st.get_normalized(slot) }})")
        if info.has_param_spec_of:
            lines.append(f"            .Some(blood_dsp_params.spec.denormalize_norm({spec_fn}(param_id), norm.to_f64()))")
        else:
            lines.append("            .Some(auto_denormalize_norm(param_id, norm.to_f64()))")
        lines.append("        }")
        lines.append("        .None => .None")
        lines.append("    }")
    else:
        lines.append("    let _ = s; let _ = param_id; .None")
    lines.append("}")
    lines.append("")

    lines.append(
        f"priv fn shared_set_plain(mut s: {info.shared_fq}, param_id: u32, plain: f64, source: blood_dsp_params.store.ParamSource) -> bool {{"
    )
    if info.shared_set_param_plain_arity == 3:
        if info.shared_set_param_plain_returns_bool:
            lines.append("    s.set_param_plain(param_id, plain, source)")
        else:
            lines.append("    match param_slot_of(param_id) { .Some(_) => { s.set_param_plain(param_id, plain, source); true }, .None => false }")
    elif info.shared_set_param_plain_arity == 2:
        lines.append("    let _ = source")
        if info.shared_set_param_plain_returns_bool:
            lines.append("    s.set_param_plain(param_id, plain)")
        else:
            lines.append("    match param_slot_of(param_id) { .Some(_) => { s.set_param_plain(param_id, plain); true }, .None => false }")
    elif info.shared_store_field:
        lines.append("    match param_slot_of(param_id) {")
        lines.append("        .Some(slot) => {")
        if info.has_param_spec_of:
            lines.append(f"            let norm = blood_dsp_params.spec.normalize_plain({spec_fn}(param_id), plain).to_f32()")
        else:
            lines.append("            let norm = auto_normalize_plain(param_id, plain).to_f32()")
        lines.append(f"            std.sync.Shared.with(s.{info.shared_store_field}, {{ st => st.set_normalized_from(slot, norm, source) }})")
        lines.append("            true")
        lines.append("        }")
        lines.append("        .None => false")
        lines.append("    }")
    else:
        lines.append("    let _ = s; let _ = param_id; let _ = plain; let _ = source; false")
    lines.append("}")
    lines.append("")

    # Binary state payload codec for arbitrary PARAM_COUNT (when crate doesn't supply custom codec)
    if not (info.has_encode_state_payload and info.has_decode_state_payload):
        lines.extend([
            "priv fn push_u32_le(mut out: Vec<u8>, v: u32) {",
            "    out.push((v & 0xFFu32).to_u8())",
            "    out.push(((v >> 8u32) & 0xFFu32).to_u8())",
            "    out.push(((v >> 16u32) & 0xFFu32).to_u8())",
            "    out.push(((v >> 24u32) & 0xFFu32).to_u8())",
            "}",
            "",
            "priv fn read_u32_le(bytes: [u8], off: u64) -> u32 {",
            "    bytes[off].to_u32()",
            "        | (bytes[off + 1u64].to_u32() << 8u32)",
            "        | (bytes[off + 2u64].to_u32() << 16u32)",
            "        | (bytes[off + 3u64].to_u32() << 24u32)",
            "}",
            "",
            f"priv fn auto_encode_state(s: {info.shared_fq}) -> Vec<u8> {{",
            "    let n = ENTRY_PARAM_COUNT",
            "    let out = Vec.with_capacity<u8>(4u64 + n.to_u64() * 8u64)",
            "    push_u32_le(mut out, n)",
            "    let slot = 0u32",
            "    while slot < n {",
            "        let id = param_id_of(slot)",
            "        let v = match shared_get_plain(s, id) {",
            "            .Some(x) => x",
            "            .None => 0.0",
            "        }",
            "        push_u32_le(mut out, id)",
            "        push_u32_le(mut out, v.to_f32().to_bits())",
            "        slot = slot + 1u32",
            "    }",
            "    out",
            "}",
            "",
            f"priv fn auto_decode_state(mut s: {info.shared_fq}, payload: [u8]) -> bool {{",
            "    if payload.len() < 4u64 { return false }",
            "    let n = read_u32_le(payload, 0u64)",
            "    if payload.len() != 4u64 + n.to_u64() * 8u64 { return false }",
            "    // Validate all encoded values are finite before mutating live state",
            "    let i = 0u64",
            "    while i < n.to_u64() {",
            "        let bits = read_u32_le(payload, 4u64 + i * 8u64 + 4u64)",
            "        let v = std.f32.from_bits(bits).to_f64()",
            "        if !(v == v && (v - v) == 0.0) { return false }",
            "        i = i + 1u64",
            "    }",
            "    let j = 0u64",
            "    while j < n.to_u64() {",
            "        let id = read_u32_le(payload, 4u64 + j * 8u64)",
            "        let bits = read_u32_le(payload, 4u64 + j * 8u64 + 4u64)",
            "        let v = std.f32.from_bits(bits).to_f64()",
            "        let _ = shared_set_plain(mut s, id, v, .StateRestore)",
            "        j = j + 1u64",
            "    }",
            "    true",
            "}",
            "",
        ])

    return lines


def _render_apply_audio_param_stmt(info: PluginInspection, id_expr: str, val_expr: str) -> str:
    if info.audio_has_set_param:
        return f"a.set_param({id_expr}, {val_expr})"
    if info.audio_has_dsp_set_param:
        return f"a.dsp.set_param({id_expr}, {val_expr})"
    if info.audio_has_params_arr:
        return f"match param_slot_of({id_expr}) {{ .Some(sl) => {{ a.params[sl] = {val_expr}.to_f32() }}, .None => {{}} }}"
    if info.audio_has_amount_f32:
        return f"if {id_expr} == 0u32 {{ a.amount = {val_expr}.to_f32() }}"
    return f"let _ = {id_expr}; let _ = {val_expr}"


def _render_sync_and_rt_helpers(info: PluginInspection) -> list[str]:
    lines: list[str] = []
    n_params = len(info.params)

    # sync_store_to_audio(mut a)
    lines.append(f"priv fn sync_store_to_audio(mut a: {info.audio_fq}) {{")
    if info.audio_store_field and info.audio_has_last_gen and n_params > 0:
        cap = max(n_params, 1)
        apply_stmt = _render_apply_audio_param_stmt(info, "ids[i]", "vals[i]")
        lines.extend([
            "    let lg = a.last_gen",
            f"    let ids: [u32; {cap}] = [0u32; {cap}]",
            f"    let vals: [f64; {cap}] = [0.0; {cap}]",
            "    let count = 0u64",
            f"    match a.{info.audio_store_field} {{",
            "        .Some(sh) => {",
            "            std.sync.Shared.with(sh, { st =>",
            "                st.drain_dirty(mut lg, { slot, norm, _mmod, _src =>",
            f"                    if count < {cap}u64 {{",
            "                        let id = param_id_of(slot.to_u32())",
            "                        ids[count] = id",
            "                        vals[count] = auto_denormalize_norm(id, norm.to_f64())",
            "                        count = count + 1u64",
            "                    }",
            "                })",
            "            })",
            "        }",
            "        .None => {}",
            "    }",
            "    a.last_gen = lg",
            "    let i = 0u64",
            "    while i < count {",
            f"        {apply_stmt}",
            "        i = i + 1u64",
            "    }",
        ])
    else:
        lines.append("    let _ = a")
    lines.append("}")
    lines.append("")

    # MIDI out helper if plugin can emit events
    need_out_events = info.has_note_out or info.audio_has_pop_midi_out
    if need_out_events:
        lines.extend([
            "priv fn push_out_event(proc: blood_dsp_cabi.abi.BloodProcessV1, ev: blood_dsp_cabi.abi.BloodEventV1) -> bool needs { std.Unsafe } {",
            "    if std.ffi.MutPtr.is_null(proc.out_events) || std.ffi.MutPtr.is_null(proc.out_event_count) { return false }",
            "    let cur = std.ffi.MutPtr.read(proc.out_event_count)",
            "    if cur >= proc.out_event_cap {",
            "        if !std.ffi.MutPtr.is_null(proc.out_dropped_events) {",
            "            std.ffi.MutPtr.write(proc.out_dropped_events, std.ffi.MutPtr.read(proc.out_dropped_events) + 1u32)",
            "        }",
            "        return false",
            "    }",
            "    std.ffi.MutPtr.write_at(proc.out_events, cur.to_u64(), ev)",
            "    std.ffi.MutPtr.write(proc.out_event_count, cur + 1u32)",
            "    true",
            "}",
            "",
            "priv fn emit_midi_out(proc: blood_dsp_cabi.abi.BloodProcessV1, frame: u32, status: u8, d1: u8, d2: u8) needs { std.Unsafe } {",
            "    let st_hi = status & 0xF0u8",
            "    let ch = (status & 0x0Fu8).to_i16()",
            "    if st_hi == 0x90u8 && d2 > 0u8 {",
            "        let out_ev = blood_dsp_cabi.abi.BloodEventV1 {",
            "            kind: blood_dsp_cabi.abi.BLOOD_EVT_NOTE_ON",
            "            sample_offset: frame",
            "            flags: 0u32",
            "            target_id: 0u32",
            "            note_id: -1i32",
            "            port_index: 0i16",
            "            channel: ch",
            "            key: d1.to_i16()",
            "            ump_word_count: 0u16",
            "            sysex_size: 0u32",
            "            ramp_frames: 0u32",
            "            value: d2.to_f64() / 127.0",
            "            value2: 0.0",
            "            midi_bytes: [status, d1, d2, 0u8]",
            "            ump_words: [0u32; 4]",
            "            sysex_ptr: std.ffi.Ptr.null<u8>()",
            "        }",
            "        let _ = push_out_event(proc, out_ev)",
            "    } else if st_hi == 0x80u8 || (st_hi == 0x90u8 && d2 == 0u8) {",
            "        let out_ev = blood_dsp_cabi.abi.BloodEventV1 {",
            "            kind: blood_dsp_cabi.abi.BLOOD_EVT_NOTE_OFF",
            "            sample_offset: frame",
            "            flags: 0u32",
            "            target_id: 0u32",
            "            note_id: -1i32",
            "            port_index: 0i16",
            "            channel: ch",
            "            key: d1.to_i16()",
            "            ump_word_count: 0u16",
            "            sysex_size: 0u32",
            "            ramp_frames: 0u32",
            "            value: d2.to_f64() / 127.0",
            "            value2: 0.0",
            "            midi_bytes: [0x80u8 | (status & 0x0Fu8), d1, d2, 0u8]",
            "            ump_words: [0u32; 4]",
            "            sysex_ptr: std.ffi.Ptr.null<u8>()",
            "        }",
            "        let _ = push_out_event(proc, out_ev)",
            "    } else {",
            "        let out_ev = blood_dsp_cabi.abi.BloodEventV1 {",
            "            kind: blood_dsp_cabi.abi.BLOOD_EVT_MIDI1",
            "            sample_offset: frame",
            "            flags: 0u32",
            "            target_id: 0u32",
            "            note_id: -1i32",
            "            port_index: 0i16",
            "            channel: ch",
            "            key: -1i16",
            "            ump_word_count: 0u16",
            "            sysex_size: 0u32",
            "            ramp_frames: 0u32",
            "            value: 0.0",
            "            value2: 0.0",
            "            midi_bytes: [status, d1, d2, 0u8]",
            "            ump_words: [0u32; 4]",
            "            sysex_ptr: std.ffi.Ptr.null<u8>()",
            "        }",
            "        let _ = push_out_event(proc, out_ev)",
            "    }",
            "}",
            "",
        ])

    # apply_rt_event(mut a, proc, ev)
    lines.append(
        f"priv fn apply_rt_event(mut a: {info.audio_fq}, proc: blood_dsp_cabi.abi.BloodProcessV1, ev: blood_dsp_cabi.abi.BloodEventV1) needs {{ std.Unsafe }} {{"
    )
    if not need_out_events and not info.audio_has_set_transport:
        lines.append("    let _ = proc")
    apply_ev_param = _render_apply_audio_param_stmt(info, "ev.target_id", "ev.value")
    apply_ramp_param = _render_apply_audio_param_stmt(info, "ev.target_id", "ev.value2")
    lines.append("    if ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_PARAM_VALUE {")
    lines.append("        match param_slot_of(ev.target_id) {")
    lines.append("            .Some(slot) => {")
    lines.append(f"                {apply_ev_param}")
    if info.audio_store_field:
        lines.append(f"                match a.{info.audio_store_field} {{")
        lines.append("                    .Some(sh) => {")
        lines.append("                        let norm = auto_normalize_plain(ev.target_id, ev.value).to_f32()")
        lines.append("                        std.sync.Shared.with(sh, { st => st.set_normalized_from(slot, norm, .DawAutomation) })")
        lines.append("                    }")
        lines.append("                    .None => {}")
        lines.append("                }")
    else:
        lines.append("                let _ = slot")
    lines.append("            }")
    lines.append("            .None => {}")
    lines.append("        }")
    lines.append("    } else if ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_PARAM_RAMP {")
    lines.append("        match param_slot_of(ev.target_id) {")
    lines.append("            .Some(slot) => {")
    lines.append(f"                {apply_ramp_param}")
    if info.audio_store_field:
        lines.append(f"                match a.{info.audio_store_field} {{")
        lines.append("                    .Some(sh) => {")
        lines.append("                        let norm = auto_normalize_plain(ev.target_id, ev.value2).to_f32()")
        lines.append("                        std.sync.Shared.with(sh, { st => st.set_normalized_from(slot, norm, .DawAutomation) })")
        lines.append("                    }")
        lines.append("                    .None => {}")
        lines.append("                }")
    else:
        lines.append("                let _ = slot")
    lines.append("            }")
    lines.append("            .None => {}")
    lines.append("        }")
    lines.append("    }")

    # Note / MIDI events
    def _append_else_if(cond: str) -> None:
        if lines and lines[-1] == "    }":
            lines[-1] = f"    }} else if {cond} {{"
        else:
            lines.append(f"    if {cond} {{")

    if info.audio_has_note_on or info.audio_has_on_midi1:
        _append_else_if("ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_NOTE_ON")
        lines.append("        if ev.key >= 0i16 {")
        lines.append("            let ch = if ev.channel >= 0i16 { (ev.channel & 0x0Fi16).to_u8() } else { 0u8 }")
        lines.append("            let key = (ev.key & 0x7Fi16).to_u8()")
        if info.audio_has_note_on:
            lines.append("            let vel = blood_dsp_core.math.clamp_f64(ev.value, 0.0, 1.0).to_f32()")
            lines.append("            a.note_on(ch, key, vel)")
        else:
            lines.append("            let vel7 = blood_dsp_core.math.clamp_f64(std.f64.round(ev.value * 127.0), 1.0, 127.0).to_u8()")
            lines.append("            a.on_midi1(ev.sample_offset, 0x90u8 | ch, key, vel7)")
        lines.append("        }")
        lines.append("    }")

    if info.audio_has_note_off or info.audio_has_on_midi1:
        _append_else_if("ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_NOTE_OFF")
        lines.append("        if ev.key >= 0i16 {")
        lines.append("            let ch = if ev.channel >= 0i16 { (ev.channel & 0x0Fi16).to_u8() } else { 0u8 }")
        lines.append("            let key = (ev.key & 0x7Fi16).to_u8()")
        if info.audio_has_note_off:
            lines.append("            a.note_off(ch, key)")
        else:
            lines.append("            a.on_midi1(ev.sample_offset, 0x80u8 | ch, key, 0u8)")
        lines.append("        }")
        lines.append("    }")

    if info.audio_has_all_notes_off or info.audio_has_on_midi1:
        _append_else_if("ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_NOTE_CHOKE")
        if info.audio_has_all_notes_off:
            lines.append("        a.all_notes_off()")
        else:
            lines.append("        let ch = if ev.channel >= 0i16 { (ev.channel & 0x0Fi16).to_u8() } else { 0u8 }")
            lines.append("        if ev.key >= 0i16 { a.on_midi1(ev.sample_offset, 0x80u8 | ch, (ev.key & 0x7Fi16).to_u8(), 0u8) }")
            lines.append("        else { a.on_midi1(ev.sample_offset, 0xB0u8 | ch, 123u8, 0u8) }")
        lines.append("    }")

    if info.audio_has_on_midi1 or info.audio_has_note_on or info.audio_has_note_off or info.audio_has_all_notes_off:
        _append_else_if("ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_MIDI1")
        lines.append("        let st = ev.midi_bytes[0]")
        lines.append("        let d1 = ev.midi_bytes[1]")
        lines.append("        let d2 = ev.midi_bytes[2]")
        if info.audio_has_on_midi1:
            lines.append("        a.on_midi1(ev.sample_offset, st, d1, d2)")
        else:
            lines.append("        let hi = st & 0xF0u8")
            lines.append("        let ch = st & 0x0Fu8")
            midi_started = False
            if info.audio_has_note_on:
                lines.append("        if hi == 0x90u8 && d2 > 0u8 {")
                lines.append("            a.note_on(ch, d1 & 0x7Fu8, d2.to_f32() / 127.0f32)")
                lines.append("        }")
                midi_started = True
            if info.audio_has_note_off:
                if midi_started:
                    lines[-1] = "        } else if hi == 0x80u8 || (hi == 0x90u8 && d2 == 0u8) {"
                else:
                    lines.append("        if hi == 0x80u8 || (hi == 0x90u8 && d2 == 0u8) {")
                lines.append("            a.note_off(ch, d1 & 0x7Fu8)")
                lines.append("        }")
                midi_started = True
            if info.audio_has_all_notes_off:
                if midi_started:
                    lines[-1] = "        } else if hi == 0xB0u8 && (d1 == 120u8 || d1 == 123u8) {"
                else:
                    lines.append("        if hi == 0xB0u8 && (d1 == 120u8 || d1 == 123u8) {")
                lines.append("            a.all_notes_off()")
                lines.append("        }")
        lines.append("    }")

    if need_out_events:
        _append_else_if("ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_MIDI_SYSEX")
        lines.extend([
            "        if !std.ffi.MutPtr.is_null(proc.out_sysex_arena)",
            "            && !std.ffi.MutPtr.is_null(proc.out_sysex_used)",
            "            && !std.ffi.Ptr.is_null(ev.sysex_ptr)",
            "        {",
            "            let used = std.ffi.MutPtr.read(proc.out_sysex_used)",
            "            let sz = ev.sysex_size",
            "            if sz <= proc.out_sysex_cap && used <= proc.out_sysex_cap - sz {",
            "                let b = 0u64",
            "                let sz64 = sz.to_u64()",
            "                let base_off = used.to_u64()",
            "                while b < sz64 {",
            "                    std.ffi.MutPtr.write_at(proc.out_sysex_arena, base_off + b, std.ffi.Ptr.read_at(ev.sysex_ptr, b))",
            "                    b = b + 1u64",
            "                }",
            "                let out_ptr = std.ffi.Ptr.as_const(std.ffi.MutPtr.add(proc.out_sysex_arena, base_off))",
            "                let sx_ev = blood_dsp_cabi.abi.BloodEventV1 {",
            "                    kind: blood_dsp_cabi.abi.BLOOD_EVT_MIDI_SYSEX",
            "                    sample_offset: ev.sample_offset",
            "                    flags: ev.flags",
            "                    target_id: 0u32",
            "                    note_id: -1i32",
            "                    port_index: ev.port_index",
            "                    channel: -1i16",
            "                    key: -1i16",
            "                    ump_word_count: 0u16",
            "                    sysex_size: sz",
            "                    ramp_frames: 0u32",
            "                    value: 0.0",
            "                    value2: 0.0",
            "                    midi_bytes: [0u8; 4]",
            "                    ump_words: [0u32; 4]",
            "                    sysex_ptr: out_ptr",
            "                }",
            "                if push_out_event(proc, sx_ev) {",
            "                    std.ffi.MutPtr.write(proc.out_sysex_used, used + sz)",
            "                }",
            "            } else if !std.ffi.MutPtr.is_null(proc.out_dropped_events) {",
            "                std.ffi.MutPtr.write(proc.out_dropped_events, std.ffi.MutPtr.read(proc.out_dropped_events) + 1u32)",
            "            }",
            "        }",
            "    }",
        ])
    lines.append("}")
    lines.append("")
    return lines


def _render_process_body(info: PluginInspection) -> list[str]:
    lines: list[str] = []
    lines.extend([
        '@export("blood_dsp_v1_process")',
        "pub fn cabi_process(",
        "    audio_handle: u64,",
        "    proc: blood_dsp_cabi.abi.BloodProcessV1,",
        ") -> i32 {",
        "    provide { std.Unsafe } {",
        f"        match std.hot.try_with_box_mut<{info.audio_fq}, i32>(audio_handle, {{ mut a =>",
        "            sync_store_to_audio(mut a)",
    ])

    if info.audio_has_is_offline:
        lines.append("            a.is_offline = (proc.process_flags & blood_dsp_cabi.abi.BLOOD_PROCESS_OFFLINE) != 0u32")

    if info.audio_has_set_transport:
        lines.extend([
            "            if !std.ffi.Ptr.is_null(proc.transport) {",
            "                let tr = std.ffi.Ptr.read(proc.transport)",
            "                let playing = (tr.flags & (1u32 << 4u32)) != 0u32",
            "                let tempo = if (tr.flags & 1u32) != 0u32 && tr.tempo_bpm > 1.0 { tr.tempo_bpm } else { 120.0 }",
            "                a.set_transport(tempo, playing, tr.song_pos_beats)",
            "            }",
        ])

    if info.audio_has_begin_block:
        lines.append("            a.begin_block(proc.frames_count)")

    lines.extend([
        "            let n = proc.frames_count.to_u64()",
        "            let ev_n = proc.in_event_count.to_u64()",
    ])

    flush_midi_lines: list[str] = []
    if info.audio_has_pop_midi_out:
        flush_midi_lines = [
            "            while true {",
            "                match a.pop_midi_out() {",
            "                    .Some((off, st, d1, d2)) => emit_midi_out(proc, off, st, d1, d2)",
            "                    .None => break",
            "                }",
            "            }",
        ]

    # Topology 1: MIDI-only (0->0)
    if not info.has_audio_in and not info.has_audio_out:
        lines.extend([
            "            if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                let e = 0u64",
            "                while e < ev_n {",
            "                    apply_rt_event(mut a, proc, std.ffi.Ptr.read_at(proc.in_events, e))",
            "                    e = e + 1u64",
            "                }",
            "            }",
        ])
        if info.audio_has_tick_midi:
            lines.append("            a.tick_midi(proc.frames_count)")
        lines.extend(flush_midi_lines)
        # Zero any dummy audio outputs passed by generic hosts (e.g. Web Audio / standalone)
        lines.extend([
            "            if proc.audio_output_count > 0u32 && !std.ffi.MutPtr.is_null(proc.audio_outputs) && n > 0u64 {",
            "                let out_bus = std.ffi.MutPtr.read_at(proc.audio_outputs, 0u64)",
            "                if !std.ffi.Ptr.is_null(out_bus.out_f32) {",
            "                    let c = 0u64",
            "                    let cn = out_bus.channel_count.to_u64()",
            "                    while c < cn {",
            "                        let op = std.ffi.Ptr.read_at(out_bus.out_f32, c).ptr",
            "                        if !std.ffi.MutPtr.is_null(op) {",
            "                            let i = 0u64",
            "                            while i < n { std.ffi.MutPtr.write_at(op, i, 0.0f32); i = i + 1u64 }",
            "                        }",
            "                        c = c + 1u64",
            "                    }",
            "                }",
            "            }",
            "            blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
        ])

    # Topology 2: Synth / Instrument / HW Editor (0->2 or 0->M)
    elif not info.has_audio_in and info.has_audio_out:
        lines.extend([
            "            if n == 0u64 {",
            "                if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                    let e = 0u64",
            "                    while e < ev_n {",
            "                        apply_rt_event(mut a, proc, std.ffi.Ptr.read_at(proc.in_events, e))",
            "                        e = e + 1u64",
            "                    }",
            "                }",
        ])
        lines.extend(["    " + fl for fl in flush_midi_lines])
        lines.extend([
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            if proc.audio_output_count == 0u32 || std.ffi.MutPtr.is_null(proc.audio_outputs) {",
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            let out_bus = std.ffi.MutPtr.read_at(proc.audio_outputs, 0u64)",
            "            if out_bus.channel_count == 0u32 || std.ffi.Ptr.is_null(out_bus.out_f32) {",
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            let out_ch0 = std.ffi.Ptr.read_at(out_bus.out_f32, 0u64).ptr",
            "            let out_ch1 = if out_bus.channel_count > 1u32 {",
            "                std.ffi.Ptr.read_at(out_bus.out_f32, 1u64).ptr",
            "            } else {",
            "                std.ffi.MutPtr.null<f32>()",
            "            }",
            "            let out_addrs = [std.ffi.MutPtr.raw(out_ch0), std.ffi.MutPtr.raw(out_ch1)]",
            "            if blood_dsp_core.buffers.has_overlapping_outputs(out_addrs, n, 4u64) {",
            "                return blood_dsp_cabi.abi.BLOOD_ERR_OVERLAP_OUT",
            "            }",
            "            let ev_idx = 0u64",
            "            let i = 0u64",
            "            while i < n {",
            "                if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                    while ev_idx < ev_n {",
            "                        let ev = std.ffi.Ptr.read_at(proc.in_events, ev_idx)",
            "                        if ev.sample_offset.to_u64() > i { break }",
            "                        apply_rt_event(mut a, proc, ev)",
            "                        ev_idx = ev_idx + 1u64",
            "                    }",
            "                }",
        ])
        if info.audio_has_render_stereo:
            lines.append("                let (y0, y1) = a.render_stereo()")
        elif info.audio_has_process_stereo:
            lines.append("                let (y0, y1) = a.process_stereo(0.0f32, 0.0f32)")
        elif info.audio_has_process_sample:
            lines.append("                let s0 = a.process_sample(0.0f32)")
            lines.append("                let (y0, y1) = (s0, s0)")
        else:
            lines.append("                let (y0, y1) = (0.0f32, 0.0f32)")
        lines.extend([
            "                if !std.ffi.MutPtr.is_null(out_ch0) { std.ffi.MutPtr.write_at(out_ch0, i, y0) }",
            "                if !std.ffi.MutPtr.is_null(out_ch1) { std.ffi.MutPtr.write_at(out_ch1, i, y1) }",
            "                i = i + 1u64",
            "            }",
            "            if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                while ev_idx < ev_n {",
            "                    apply_rt_event(mut a, proc, std.ffi.Ptr.read_at(proc.in_events, ev_idx))",
            "                    ev_idx = ev_idx + 1u64",
            "                }",
            "            }",
            "            if out_bus.channel_count > 2u32 {",
            "                let ec = 2u64",
            "                while ec < out_bus.channel_count.to_u64() {",
            "                    let ep = std.ffi.Ptr.read_at(out_bus.out_f32, ec).ptr",
            "                    if !std.ffi.MutPtr.is_null(ep) {",
            "                        let j = 0u64",
            "                        while j < n { std.ffi.MutPtr.write_at(ep, j, 0.0f32); j = j + 1u64 }",
            "                    }",
            "                    ec = ec + 1u64",
            "                }",
            "            }",
        ])
        lines.extend(flush_midi_lines)
        lines.append("            blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE")

    # Topology 3: Audio FX (2->2, 1->1, 1->2, etc.)
    else:
        lines.extend([
            "            if n == 0u64 {",
            "                if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                    let e = 0u64",
            "                    while e < ev_n {",
            "                        apply_rt_event(mut a, proc, std.ffi.Ptr.read_at(proc.in_events, e))",
            "                        e = e + 1u64",
            "                    }",
            "                }",
        ])
        lines.extend(["    " + fl for fl in flush_midi_lines])
        lines.extend([
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            if proc.audio_output_count == 0u32 || std.ffi.MutPtr.is_null(proc.audio_outputs) {",
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            let out_bus = std.ffi.MutPtr.read_at(proc.audio_outputs, 0u64)",
            "            if out_bus.channel_count == 0u32 || std.ffi.Ptr.is_null(out_bus.out_f32) {",
            "                return blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE",
            "            }",
            "            let out_ch0 = std.ffi.Ptr.read_at(out_bus.out_f32, 0u64).ptr",
            "            let out_ch1 = if out_bus.channel_count > 1u32 {",
            "                std.ffi.Ptr.read_at(out_bus.out_f32, 1u64).ptr",
            "            } else {",
            "                std.ffi.MutPtr.null<f32>()",
            "            }",
            "            let in_ch0 = std.ffi.Ptr.null<f32>()",
            "            let in_ch1 = std.ffi.Ptr.null<f32>()",
            "            if proc.audio_input_count > 0u32 && !std.ffi.Ptr.is_null(proc.audio_inputs) {",
            "                let in_bus = std.ffi.Ptr.read_at(proc.audio_inputs, 0u64)",
            "                if !std.ffi.Ptr.is_null(in_bus.in_f32) && in_bus.channel_count > 0u32 {",
            "                    in_ch0 = std.ffi.Ptr.read_at(in_bus.in_f32, 0u64).ptr",
            "                    if in_bus.channel_count > 1u32 {",
            "                        in_ch1 = std.ffi.Ptr.read_at(in_bus.in_f32, 1u64).ptr",
            "                    }",
            "                }",
            "            }",
            "            let out_addrs = [std.ffi.MutPtr.raw(out_ch0), std.ffi.MutPtr.raw(out_ch1)]",
            "            if blood_dsp_core.buffers.has_overlapping_outputs(out_addrs, n, 4u64) {",
            "                return blood_dsp_cabi.abi.BLOOD_ERR_OVERLAP_OUT",
            "            }",
        ])
        if info.audio_has_scratch_lr:
            lines.extend([
                "            let st0 = blood_dsp_core.buffers.check_any_cross_alias(std.ffi.Ptr.raw(in_ch0), 0u32, out_addrs, n, 4u64) == blood_dsp_core.buffers.ChannelAccess.StagedScratch { in_idx: 0u32 }",
                "            let st1 = blood_dsp_core.buffers.check_any_cross_alias(std.ffi.Ptr.raw(in_ch1), 1u32, out_addrs, n, 4u64) == blood_dsp_core.buffers.ChannelAccess.StagedScratch { in_idx: 1u32 }",
                "            if st0 && !std.ffi.Ptr.is_null(in_ch0) && n <= a.scratch_l.len() {",
                "                let si = 0u64",
                "                while si < n { a.scratch_l[si] = std.ffi.Ptr.read_at(in_ch0, si); si = si + 1u64 }",
                "            }",
                "            if st1 && !std.ffi.Ptr.is_null(in_ch1) && n <= a.scratch_r.len() {",
                "                let si = 0u64",
                "                while si < n { a.scratch_r[si] = std.ffi.Ptr.read_at(in_ch1, si); si = si + 1u64 }",
                "            }",
            ])
        lines.extend([
            "            let ev_idx = 0u64",
            "            let i = 0u64",
            "            while i < n {",
            "                if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                    while ev_idx < ev_n {",
            "                        let ev = std.ffi.Ptr.read_at(proc.in_events, ev_idx)",
            "                        if ev.sample_offset.to_u64() > i { break }",
            "                        apply_rt_event(mut a, proc, ev)",
            "                        ev_idx = ev_idx + 1u64",
            "                    }",
            "                }",
        ])
        if info.audio_has_scratch_lr:
            lines.extend([
                "                let x0 = if st0 && i < a.scratch_l.len() { a.scratch_l[i] }",
                "                    else if !std.ffi.Ptr.is_null(in_ch0) { std.ffi.Ptr.read_at(in_ch0, i) } else { 0.0f32 }",
                "                let x1 = if st1 && i < a.scratch_r.len() { a.scratch_r[i] }",
                "                    else if !std.ffi.Ptr.is_null(in_ch1) { std.ffi.Ptr.read_at(in_ch1, i) } else { x0 }",
            ])
        else:
            lines.extend([
                "                let x0 = if !std.ffi.Ptr.is_null(in_ch0) { std.ffi.Ptr.read_at(in_ch0, i) } else { 0.0f32 }",
                "                let x1 = if !std.ffi.Ptr.is_null(in_ch1) { std.ffi.Ptr.read_at(in_ch1, i) } else { x0 }",
            ])
        if info.audio_has_process_stereo:
            lines.append("                let (y0, y1) = a.process_stereo(x0, x1)")
        elif info.audio_has_process_sample:
            lines.append("                let y0 = a.process_sample(x0)")
            lines.append("                let y1 = a.process_sample(x1)")
        else:
            lines.append("                let (y0, y1) = (x0, x1)")
        lines.extend([
            "                if !std.ffi.MutPtr.is_null(out_ch0) { std.ffi.MutPtr.write_at(out_ch0, i, y0) }",
            "                if !std.ffi.MutPtr.is_null(out_ch1) { std.ffi.MutPtr.write_at(out_ch1, i, y1) }",
            "                i = i + 1u64",
            "            }",
            "            if !std.ffi.Ptr.is_null(proc.in_events) {",
            "                while ev_idx < ev_n {",
            "                    apply_rt_event(mut a, proc, std.ffi.Ptr.read_at(proc.in_events, ev_idx))",
            "                    ev_idx = ev_idx + 1u64",
            "                }",
            "            }",
            "            if out_bus.channel_count > 2u32 {",
            "                let ec = 2u64",
            "                while ec < out_bus.channel_count.to_u64() {",
            "                    let ep = std.ffi.Ptr.read_at(out_bus.out_f32, ec).ptr",
            "                    if !std.ffi.MutPtr.is_null(ep) {",
            "                        let j = 0u64",
            "                        while j < n { std.ffi.MutPtr.write_at(ep, j, 0.0f32); j = j + 1u64 }",
            "                    }",
            "                    ec = ec + 1u64",
            "                }",
            "            }",
        ])
        lines.extend(flush_midi_lines)
        lines.append("            blood_dsp_cabi.abi.BLOOD_PROC_CONTINUE")

    lines.extend([
        "        }) {",
        "            .Some(rc) => rc",
        "            .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "        }",
        "    }",
        "}",
        "",
    ])
    return lines


def _render_gui_exports(info: PluginInspection) -> list[str]:
    if not info.has_any_gui:
        return []
    lines: list[str] = [
        "// ============================================================================",
        "// Auto-Detected Optional GUI C-ABI Exports",
        "// ============================================================================",
        "",
    ]

    # blood_dsp_v1_gui_size
    lines.extend([
        '@export("blood_dsp_v1_gui_size")',
        "pub fn cabi_gui_size(",
        "    shared_handle: u64,",
        "    out_w: std.ffi.MutPtr<u32>,",
        "    out_h: std.ffi.MutPtr<u32>,",
        ") -> i32 {",
    ])
    if info.has_gui_size_method:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ s =>",
            "        let (w, h) = s.gui_size()",
            "        provide { std.Unsafe } {",
            "            std.ffi.MutPtr.write(out_w, w)",
            "            std.ffi.MutPtr.write(out_h, h)",
            "        }",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
        ])
    else:
        w_expr = info.gui_w_expr or "800u32"
        h_expr = info.gui_h_expr or "480u32"
        lines.extend([
            "    let _ = shared_handle",
            "    provide { std.Unsafe } {",
            f"        std.ffi.MutPtr.write(out_w, {w_expr})",
            f"        std.ffi.MutPtr.write(out_h, {h_expr})",
            "    }",
            "    blood_dsp_cabi.abi.BLOOD_OK",
        ])
    lines.extend(["}", ""])

    # blood_dsp_v1_gui_build_canvas
    if info.has_gui_build_canvas:
        lines.extend([
            '@export("blood_dsp_v1_gui_build_canvas")',
            "pub fn cabi_gui_build_canvas(",
            "    shared_handle: u64,",
            "    dst_cmds: std.ffi.MutPtr<blood_dsp_ui.canvas.DrawCmd>,",
            "    cmds_cap: u32,",
            "    out_cmds_len: std.ffi.MutPtr<u32>,",
            "    dst_segs: std.ffi.MutPtr<blood_dsp_ui.canvas.PathSeg>,",
            "    segs_cap: u32,",
            "    out_segs_len: std.ffi.MutPtr<u32>,",
            "    dst_text: std.ffi.MutPtr<u8>,",
            "    text_cap: u32,",
            "    out_text_len: std.ffi.MutPtr<u32>,",
            "    out_cursor: std.ffi.MutPtr<u32>,",
            ") -> i32 {",
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        let changed = s.gui_build_canvas()",
            "        if s.ui.len() == 0u64 { return 0i32 }",
            "        provide { std.Unsafe } {",
            "            std.ffi.MutPtr.write(out_cursor, s.ui[0].canvas.cursor)",
            "            if !changed {",
            "                std.ffi.MutPtr.write(out_cmds_len, 0u32)",
            "                std.ffi.MutPtr.write(out_segs_len, 0u32)",
            "                std.ffi.MutPtr.write(out_text_len, 0u32)",
            "                return 0i32",
            "            }",
            "            let cmds = s.ui[0].canvas.cmds.view_of()",
            "            let nc = if cmds.len() < cmds_cap.to_u64() { cmds.len() } else { cmds_cap.to_u64() }",
            "            let i = 0u64",
            "            while i < nc { std.ffi.MutPtr.write_at(dst_cmds, i, cmds[i]); i = i + 1u64 }",
            "            std.ffi.MutPtr.write(out_cmds_len, nc.to_u32())",
            "",
            "            let segs = s.ui[0].canvas.segs.view_of()",
            "            let ns = if segs.len() < segs_cap.to_u64() { segs.len() } else { segs_cap.to_u64() }",
            "            let si = 0u64",
            "            while si < ns { std.ffi.MutPtr.write_at(dst_segs, si, segs[si]); si = si + 1u64 }",
            "            std.ffi.MutPtr.write(out_segs_len, ns.to_u32())",
            "",
            "            let tx = s.ui[0].canvas.text_bytes.view_of()",
            "            let nt = if tx.len() < text_cap.to_u64() { tx.len() } else { text_cap.to_u64() }",
            "            let ti = 0u64",
            "            while ti < nt { std.ffi.MutPtr.write_at(dst_text, ti, tx[ti]); ti = ti + 1u64 }",
            "            std.ffi.MutPtr.write(out_text_len, nt.to_u32())",
            "        }",
            "        1i32",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
            "}",
            "",
        ])

    # Optional Tier-1 BGRA render hook
    if info.has_gui_render_bgra:
        lines.extend([
            '@export("blood_dsp_v1_gui_render_bgra")',
            "pub fn cabi_gui_render_bgra(",
            "    shared_handle: u64,",
            "    dst_bgra: std.ffi.MutPtr<u32>,",
            "    phys_w: u32,",
            "    phys_h: u32,",
            "    scale: f32,",
            ") -> i32 {",
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        let px = s.gui_render_bgra(phys_w, phys_h, scale)",
            "        let total = phys_w.to_u64() * phys_h.to_u64()",
            "        let n = if px.len() < total { px.len() } else { total }",
            "        provide { std.Unsafe } {",
            "            let i = 0u64",
            "            while i < n { std.ffi.MutPtr.write_at(dst_bgra, i, px[i]); i = i + 1u64 }",
            "        }",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
            "}",
            "",
        ])

    # Optional headless PNG render hook
    if info.has_render_png:
        lines.extend([
            '@export("blood_dsp_v1_render_png")',
            "pub fn cabi_render_png(",
            "    shared_handle: u64,",
            "    scale: f32,",
            "    out_buf: std.ffi.MutPtr<u8>,",
            "    cap: u32,",
            "    out_len: std.ffi.MutPtr<u32>,",
            ") -> i32 {",
            f"    let png_opt = std.hot.try_with_box_mut<{info.shared_fq}, Vec<u8>>(shared_handle, {{ mut s =>",
            "        s.render_png(scale)",
            "    })",
            "    let png = match move png_opt {",
            "        .Some(v) => move v",
            "        .None => return blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
            "    let len = png.len()",
            "    provide { std.Unsafe } { std.ffi.MutPtr.write(out_len, len.to_u32()) }",
            "    if len > cap.to_u64() { return blood_dsp_cabi.abi.BLOOD_ERR_OVERFLOW }",
            "    provide { std.Unsafe } {",
            "        let i = 0u64",
            "        while i < len { std.ffi.MutPtr.write_at(out_buf, i, png[i]); i = i + 1u64 }",
            "    }",
            "    blood_dsp_cabi.abi.BLOOD_OK",
            "}",
            "",
        ])

    # blood_dsp_v1_gui_pointer (always emitted when GUI active so native shims link cleanly)
    lines.extend([
        '@export("blood_dsp_v1_gui_pointer")',
        "pub fn cabi_gui_pointer(",
        "    shared_handle: u64,",
        "    kind: u32,",
        "    x: f32,",
        "    y: f32,",
        "    delta: f32,",
        "    modifiers: u32,",
        ") -> i32 {",
    ])
    if info.has_gui_pointer:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        s.gui_pointer(kind, x, y, delta, modifiers)",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
        ])
    else:
        lines.append("    let _ = shared_handle; let _ = kind; let _ = x; let _ = y; let _ = delta; let _ = modifiers")
        lines.append("    blood_dsp_cabi.abi.BLOOD_OK")
    lines.extend(["}", ""])

    # Optional blood_dsp_v1_gui_key (ONLY emitted when detected, as shims probe via nm)
    if info.has_gui_key:
        lines.extend([
            '@export("blood_dsp_v1_gui_key")',
            "pub fn cabi_gui_key(",
            "    shared_handle: u64,",
            "    kind: u32,",
            "    codepoint: u32,",
            "    modifiers: u32,",
            ") -> i32 {",
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        if s.gui_key(kind, codepoint, modifiers) { 1i32 } else { 0i32 }",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => 0i32",
            "    }",
            "}",
            "",
        ])

    # blood_dsp_v1_gui_pop_midi (always emitted when GUI active so blood_clap_gui_macos.m links cleanly)
    lines.extend([
        '@export("blood_dsp_v1_gui_pop_midi")',
        "pub fn cabi_gui_pop_midi(",
        "    shared_handle: u64,",
        "    out_status: std.ffi.MutPtr<u8>,",
        "    out_d1: std.ffi.MutPtr<u8>,",
        "    out_d2: std.ffi.MutPtr<u8>,",
        ") -> i32 {",
    ])
    if info.gui_pop_midi_kind == "tuple":
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        match s.gui_pop_midi() {",
            "            .Some((st, d1, d2)) => {",
            "                provide { std.Unsafe } {",
            "                    std.ffi.MutPtr.write(out_status, st)",
            "                    std.ffi.MutPtr.write(out_d1, d1)",
            "                    std.ffi.MutPtr.write(out_d2, d2)",
            "                }",
            "                1i32",
            "            }",
            "            .None => 0i32",
            "        }",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => 0i32",
            "    }",
        ])
    elif info.gui_pop_midi_kind == "struct":
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            "        match s.gui_pop_midi() {",
            "            .Some(ev) => {",
            "                provide { std.Unsafe } {",
            "                    std.ffi.MutPtr.write(out_status, ev.status)",
            "                    std.ffi.MutPtr.write(out_d1, ev.d1)",
            "                    std.ffi.MutPtr.write(out_d2, ev.d2)",
            "                }",
            "                1i32",
            "            }",
            "            .None => 0i32",
            "        }",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => 0i32",
            "    }",
        ])
    else:
        lines.append("    let _ = shared_handle; let _ = out_status; let _ = out_d1; let _ = out_d2")
        lines.append("    0i32")
    lines.extend(["}", ""])

    # Optional RT status telemetry hooks (Web Demo AudioWorklet <-> UI bridge)
    if info.gui_get_rt_status_method:
        lines.extend([
            '@export("blood_dsp_v1_gui_get_rt_status")',
            "pub fn cabi_gui_get_rt_status(",
            "    shared_handle: u64,",
            "    out_status: std.ffi.MutPtr<u64>,",
            "    out_hits: std.ffi.MutPtr<u32>,",
            ") -> i32 {",
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
            f"        let (rstat, rhits) = s.{info.gui_get_rt_status_method}()",
            "        provide { std.Unsafe } {",
            "            if !std.ffi.MutPtr.is_null(out_status) { std.ffi.MutPtr.write(out_status, rstat) }",
            "            if !std.ffi.MutPtr.is_null(out_hits) { std.ffi.MutPtr.write(out_hits, rhits) }",
            "        }",
            "        1i32",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => 0i32",
            "    }",
            "}",
            "",
        ])

    if info.gui_set_rt_status_method:
        lines.extend([
            '@export("blood_dsp_v1_gui_set_rt_status")',
            "pub fn cabi_gui_set_rt_status(",
            "    shared_handle: u64,",
            "    status: u64,",
            "    hits: u32,",
            ") -> i32 {",
        ])
        if info.gui_set_rt_status_method == "apply_rt_status":
            lines.extend([
                "    let _ = hits",
                f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
                "        s.apply_rt_status(status)",
                "        1i32",
                "    }) {",
                "        .Some(rc) => rc",
                "        .None => 0i32",
                "    }",
            ])
        else:
            lines.extend([
                f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
                "        s.set_rt_status(status, hits)",
                "        1i32",
                "    }) {",
                "        .Some(rc) => rc",
                "        .None => 0i32",
                "    }",
            ])
        lines.extend(["}", ""])

    return lines


def render_entry_blood(info: PluginInspection) -> str:
    sh_destroy = _render_destroy_stmt("s", info.shared_has_destroy)
    au_destroy = _render_destroy_stmt("a", info.audio_has_destroy)
    dropped_sh = _render_destroy_stmt("dropped", info.shared_has_destroy)
    dropped_au = _render_destroy_stmt("dropped", info.audio_has_destroy)
    au_destroy_init = _render_destroy_stmt("audio_st", info.audio_has_destroy)
    unused_au = _render_destroy_stmt("unused", info.audio_has_destroy)
    create_call = f"{info.namespace}.create_pair(4096u32)" if info.create_pair_arity >= 1 else f"{info.namespace}.create_pair()"
    spec_fn = f"{info.namespace}.param_spec_of" if info.has_param_spec_of else "auto_param_spec_of"

    topo = (
        f"{info.in_channels}->{info.out_channels}"
        if (info.has_audio_in or info.has_audio_out)
        else "0->0 MIDI-only"
    )

    lines: list[str] = [
        f"namespace {info.entry_pkg_name}",
        "",
        f"// AUTO-GENERATED C-ABI v1 entry unit by tools/gen_entry_blood.py",
        f"// Pure plugin: `{info.pkg_name}` ({topo}, {len(info.params)} param(s), GUI={'yes' if info.has_any_gui else 'no'})",
        "",
    ]

    lines.extend(_render_param_helpers(info))
    lines.extend(_render_sync_and_rt_helpers(info))

    # Core lifecycle exports
    lines.extend([
        '@export("blood_dsp_v1_module_init")',
        "pub fn cabi_module_init() -> i32 {",
        "    blood_dsp_cabi.abi.BLOOD_OK",
        "}",
        "",
        '@export("blood_dsp_v1_module_deinit")',
        "pub fn cabi_module_deinit() {}",
        "",
        '@export("blood_dsp_v1_plugin_count")',
        "pub fn cabi_plugin_count() -> u32 {",
        "    1u32",
        "}",
        "",
        '@export("blood_dsp_v1_param_count")',
        "pub fn cabi_param_count() -> u32 {",
        "    ENTRY_PARAM_COUNT",
        "}",
        "",
        '@export("blood_dsp_v1_create")',
        "pub fn cabi_create(",
        "    index: u32,",
        "    out_handles: std.ffi.MutPtr<blood_dsp_cabi.abi.BloodInstanceHandlesV1>,",
        ") -> i32 {",
        "    if index != 0u32 { return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        f"    let (shared, audio_st) = {create_call}",
        "    let sh = match std.hot.try_box_new_shared(move shared) {",
        "        .Ok(h) => h",
        "        .Err(dropped) => {",
        f"            {dropped_sh}",
        f"            {au_destroy_init}",
        "            return blood_dsp_cabi.abi.BLOOD_ERR_FAILED",
        "        }",
        "    }",
        "    let ah = match std.hot.try_box_new_shared(move audio_st) {",
        "        .Ok(h) => h",
        "        .Err(dropped) => {",
        f"            {dropped_au}",
        f"            match std.hot.try_box_into_inner<{info.shared_fq}>(sh) {{",
        f"                .Some(s) => {{ {sh_destroy} }}",
        "                .None => {}",
        "            }",
        "            return blood_dsp_cabi.abi.BLOOD_ERR_FAILED",
        "        }",
        "    }",
        "    provide { std.Unsafe } {",
        "        std.ffi.MutPtr.write(out_handles, blood_dsp_cabi.abi.BloodInstanceHandlesV1 {",
        "            shared_handle: sh",
        "            audio_handle: ah",
        "        })",
        "    }",
        "    blood_dsp_cabi.abi.BLOOD_OK",
        "}",
        "",
        '@export("blood_dsp_v1_destroy")',
        "pub fn cabi_destroy(handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1) -> i32 {",
        "    let ok_a = if handles.audio_handle != 0u64 {",
        f"        match std.hot.try_box_into_inner<{info.audio_fq}>(handles.audio_handle) {{",
        f"            .Some(a) => {{ {au_destroy}; true }}",
        "            .None => false",
        "        }",
        "    } else { true }",
        "    let ok_s = if handles.shared_handle != 0u64 {",
        f"        match std.hot.try_box_into_inner<{info.shared_fq}>(handles.shared_handle) {{",
        f"            .Some(s) => {{ {sh_destroy}; true }}",
        "            .None => false",
        "        }",
        "    } else { true }",
        "    if ok_a && ok_s { blood_dsp_cabi.abi.BLOOD_OK } else { blood_dsp_cabi.abi.BLOOD_ERR_BUSY }",
        "}",
        "",
        '@export("blood_dsp_v1_activate")',
        "pub fn cabi_activate(",
        "    handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1,",
        "    sample_rate: f64,",
        "    min_frames: u32,",
        "    max_frames: u32,",
        "    layout: blood_dsp_cabi.abi.BloodChannelPairConfigV1,",
        ") -> i32 {",
        "    let _ = min_frames",
        "    let _ = layout",
        "    if !(sample_rate > 0.0) { return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        f"    match std.hot.try_with_box_mut<{info.audio_fq}, i32>(handles.audio_handle, {{ mut a =>",
    ])
    if info.audio_has_scratch_lr:
        lines.extend([
            "        let cap = if max_frames < 4096u32 { 4096u64 } else { max_frames.to_u64() }",
            "        if a.scratch_l.len() < cap {",
            "            a.scratch_l = Vec.filled<f32>(cap, 0.0f32)",
            "            a.scratch_r = Vec.filled<f32>(cap, 0.0f32)",
            "        }",
        ])
    elif info.audio_prepare_arity < 2:
        lines.append("        let _ = max_frames")

    if info.audio_prepare_arity >= 2:
        lines.append("        a.prepare(sample_rate, max_frames)")
    elif info.audio_prepare_arity == 1:
        lines.append("        a.prepare(sample_rate)")
    elif info.audio_has_sample_rate:
        lines.append("        a.sample_rate = sample_rate")

    lines.append("        sync_store_to_audio(mut a)")
    if info.audio_has_reset:
        lines.append("        a.reset()")
    lines.extend([
        "        blood_dsp_cabi.abi.BLOOD_OK",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_deactivate")',
        "pub fn cabi_deactivate(handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1) {",
    ])
    if info.audio_has_all_notes_off:
        lines.extend([
            f"    let _ = std.hot.try_with_box_mut<{info.audio_fq}, i32>(handles.audio_handle, {{ mut a =>",
            "        a.all_notes_off()",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    })",
        ])
    else:
        lines.append("    let _ = handles")
    lines.extend([
        "}",
        "",
        '@export("blood_dsp_v1_set_render_mode")',
        "pub fn cabi_set_render_mode(handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1, mode: u32) -> i32 {",
    ])
    if info.shared_render_mode_field:
        lines.extend([
            f"    let _ = std.hot.try_with_box_mut<{info.shared_fq}, i32>(handles.shared_handle, {{ s =>",
            "        std.sync.Shared.with(s.render_mode, { m => m.store(mode, std.sync.Ordering.Release) })",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    })",
        ])
    if info.audio_has_set_render_mode:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.audio_fq}, i32>(handles.audio_handle, {{ mut a =>",
            "        a.set_render_mode(mode)",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
        ])
    elif info.audio_has_is_offline:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.audio_fq}, i32>(handles.audio_handle, {{ mut a =>",
            "        a.is_offline = mode == blood_dsp_cabi.abi.BLOOD_RENDER_OFFLINE",
            "        blood_dsp_cabi.abi.BLOOD_OK",
            "    }) {",
            "        .Some(rc) => rc",
            "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
            "    }",
        ])
    else:
        if not info.shared_render_mode_field:
            lines.append("    let _ = handles")
        lines.append("    let _ = mode")
        lines.append("    blood_dsp_cabi.abi.BLOOD_OK")
    lines.extend([
        "}",
        "",
        '@export("blood_dsp_v1_reset")',
        "pub fn cabi_reset(audio_handle: u64) -> i32 {",
        f"    match std.hot.try_with_box_mut<{info.audio_fq}, i32>(audio_handle, {{ mut a =>",
        "        sync_store_to_audio(mut a)",
    ])
    if info.audio_has_reset:
        lines.append("        a.reset()")
    lines.extend([
        "        blood_dsp_cabi.abi.BLOOD_OK",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_unstrand_after_trap")',
        "pub fn cabi_unstrand_after_trap(audio_handle: u64) -> i32 {",
    ])
    if info.audio_has_empty_sentinel:
        lines.extend([
            f"    match std.hot.try_box_put(audio_handle, {info.audio_fq}.empty_sentinel()) {{",
            "        .None => blood_dsp_cabi.abi.BLOOD_OK",
            "        .Some(unused) => {",
            f"            {unused_au}",
            "            blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG",
            "        }",
            "    }",
        ])
    else:
        lines.append("    let _ = audio_handle")
        lines.append("    blood_dsp_cabi.abi.BLOOD_OK")
    lines.extend([
        "}",
        "",
        '@export("blood_dsp_v1_latency_samples")',
        "pub fn cabi_latency_samples(shared_handle: u64) -> u32 {",
    ])
    if info.shared_latency_method:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, u32>(shared_handle, {{ s => s.latency_samples() }}) {{",
            "        .Some(v) => v",
            "        .None => 0u32",
            "    }",
        ])
    elif info.shared_latency_field:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, u32>(shared_handle, {{ s =>",
            "        std.sync.Shared.with(s.latency_samples, { l => l.load(std.sync.Ordering.Relaxed) })",
            "    }) {",
            "        .Some(v) => v",
            "        .None => 0u32",
            "    }",
        ])
    else:
        lines.append("    let _ = shared_handle; 0u32")
    lines.extend([
        "}",
        "",
        '@export("blood_dsp_v1_tail_samples")',
        "pub fn cabi_tail_samples(shared_handle: u64) -> u32 {",
    ])
    if info.shared_tail_method:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, u32>(shared_handle, {{ s => s.tail_samples() }}) {{",
            "        .Some(v) => v",
            "        .None => 0u32",
            "    }",
        ])
    elif info.shared_tail_field:
        lines.extend([
            f"    match std.hot.try_with_box_mut<{info.shared_fq}, u32>(shared_handle, {{ s =>",
            "        std.sync.Shared.with(s.tail_samples, { t => t.load(std.sync.Ordering.Relaxed) })",
            "    }) {",
            "        .Some(v) => v",
            "        .None => 0u32",
            "    }",
        ])
    else:
        lines.append("    let _ = shared_handle; 0u32")
    lines.extend(["}", ""])

    # Parameter get/set/format/parse
    lines.extend([
        '@export("blood_dsp_v1_param_get")',
        "pub fn cabi_param_get(shared_handle: u64, param_id: u32, out_val: std.ffi.MutPtr<f64>) -> i32 {",
        f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ s =>",
        "        match shared_get_plain(s, param_id) {",
        "            .Some(v) => {",
        "                provide { std.Unsafe } { std.ffi.MutPtr.write(out_val, v) }",
        "                blood_dsp_cabi.abi.BLOOD_OK",
        "            }",
        "            .None => blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG",
        "        }",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_param_set")',
        "pub fn cabi_param_set(shared_handle: u64, param_id: u32, plain: f64) -> i32 {",
        f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
        "        if shared_set_plain(mut s, param_id, plain, .DawAutomation) {",
        "            blood_dsp_cabi.abi.BLOOD_OK",
        "        } else {",
        "            blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG",
        "        }",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_param_format")',
        "pub fn cabi_param_format(",
        "    shared_handle: u64,",
        "    param_id: u32,",
        "    value: f64,",
        "    buf: std.ffi.MutPtr<u8>,",
        "    cap: u32,",
        ") -> i32 {",
        "    let _ = shared_handle",
        "    if cap == 0u32 { return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        "    match param_slot_of(param_id) { .Some(_) => {}, .None => return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        "    let tmp = Vec.with_capacity<u8>(64u64)",
    ])
    if info.has_format_param_bytes:
        lines.append(f"    if !{info.namespace}.format_param_bytes(param_id, value, mut tmp) {{ return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }}")
    else:
        lines.append(f"    blood_dsp_params.format.format_plain_bytes({spec_fn}(param_id), value, mut tmp)")
    lines.extend([
        "    let max_write = (cap - 1u32).to_u64()",
        "    let n = if tmp.len() < max_write { tmp.len() } else { max_write }",
        "    provide { std.Unsafe } {",
        "        let i = 0u64",
        "        while i < n {",
        "            std.ffi.MutPtr.write_at(buf, i, tmp[i])",
        "            i = i + 1u64",
        "        }",
        "        std.ffi.MutPtr.write_at(buf, n, 0u8)",
        "    }",
        "    blood_dsp_cabi.abi.BLOOD_OK",
        "}",
        "",
        '@export("blood_dsp_v1_param_parse")',
        "pub fn cabi_param_parse(",
        "    shared_handle: u64,",
        "    param_id: u32,",
        "    text: std.ffi.CStr,",
        "    out_val: std.ffi.MutPtr<f64>,",
        ") -> i32 {",
        "    let _ = shared_handle",
        "    match param_slot_of(param_id) { .Some(_) => {}, .None => return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        "    let n = std.ffi.CStr.len(text)",
        "    if n == 0u64 || n > 256u64 { return blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG }",
        "    let raw = Vec.filled<u8>(n, 0u8)",
        "    provide { std.Unsafe } {",
        "        let ptr = std.ffi.Ptr.from_raw<u8>(std.ffi.CStr.as_ptr(text))",
        "        let i = 0u64",
        "        while i < n {",
        "            raw[i] = std.ffi.Ptr.read_at(ptr, i)",
        "            i = i + 1u64",
        "        }",
        "    }",
    ])
    if info.has_parse_param_bytes:
        lines.append(f"    match {info.namespace}.parse_param_bytes(param_id, raw.view_of()) {{")
    else:
        lines.append(f"    match blood_dsp_params.format.parse_plain_bytes({spec_fn}(param_id), raw.view_of()) {{")
    lines.extend([
        "        .Some(v) => {",
        "            provide { std.Unsafe } { std.ffi.MutPtr.write(out_val, v) }",
        "            blood_dsp_cabi.abi.BLOOD_OK",
        "        }",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_INVALID_ARG",
        "    }",
        "}",
        "",
    ])

    # State save / load (CRC-32 BDSP framed, arbitrary PARAM_COUNT!)
    use_custom_codec = info.has_encode_state_payload and info.has_decode_state_payload
    enc_call = f"{info.namespace}.encode_state_payload(s)" if use_custom_codec else "auto_encode_state(s)"
    dec_call = f"{info.namespace}.decode_state_payload(mut s, payload.view_of())" if use_custom_codec else "auto_decode_state(mut s, payload.view_of())"

    lines.extend([
        '@export("blood_dsp_v1_state_save")',
        "pub fn cabi_state_save(",
        "    shared_handle: u64,",
        "    stream: blood_dsp_cabi.abi.BloodStreamV1,",
        "    context: u32,",
        ") -> i32 {",
        "    let _ = context",
        f"    let payload_opt = std.hot.try_with_box_mut<{info.shared_fq}, Vec<u8>>(shared_handle, {{ s =>",
        f"        {enc_call}",
        "    })",
        "    let payload = match move payload_opt {",
        "        .Some(p) => move p",
        "        .None => return blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "    let framed = blood_dsp_cabi.bridge.encode_bdsp_frame(ENTRY_SCHEMA_VER, payload.view_of())",
        "    let ok = provide { std.Unsafe } {",
        "        provide { blood_dsp_cabi.bridge.HostStreamVtable } {",
        "            blood_dsp_cabi.bridge.stream_write_all(stream, framed.view_of())",
        "        }",
        "    }",
        "    if ok { blood_dsp_cabi.abi.BLOOD_OK } else { blood_dsp_cabi.abi.BLOOD_ERR_FAILED }",
        "}",
        "",
        '@export("blood_dsp_v1_state_load")',
        "pub fn cabi_state_load(",
        "    handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1,",
        "    stream: blood_dsp_cabi.abi.BloodStreamV1,",
        "    context: u32,",
        ") -> i32 {",
        "    let _ = context",
        "    let decoded = provide { std.Unsafe } {",
        "        provide { blood_dsp_cabi.bridge.HostStreamVtable } {",
        "            blood_dsp_cabi.bridge.stream_read_bdsp_frame(stream)",
        "        }",
        "    }",
        "    let (schema_ver, payload) = match move decoded {",
        "        .Some(pair) => move pair",
        "        .None => return blood_dsp_cabi.abi.BLOOD_ERR_CORRUPT",
        "    }",
        "    if schema_ver != ENTRY_SCHEMA_VER {",
        "        return blood_dsp_cabi.abi.BLOOD_ERR_CORRUPT",
        "    }",
        f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(handles.shared_handle, {{ mut s =>",
        f"        if {dec_call} {{",
        "            blood_dsp_cabi.abi.BLOOD_OK",
        "        } else {",
        "            blood_dsp_cabi.abi.BLOOD_ERR_CORRUPT",
        "        }",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => blood_dsp_cabi.abi.BLOOD_ERR_BUSY",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_state_save_bytes")',
        "pub fn cabi_state_save_bytes(",
        "    shared_handle: u64,",
        "    dst: std.ffi.MutPtr<u8>,",
        "    cap: u32,",
        "    out_len: std.ffi.MutPtr<u32>,",
        ") -> i32 {",
        f"    let payload_opt = std.hot.try_with_box_mut<{info.shared_fq}, Vec<u8>>(shared_handle, {{ s =>",
        f"        {enc_call}",
        "    })",
        "    let payload = match move payload_opt {",
        "        .Some(p) => move p",
        "        .None => return 0i32",
        "    }",
        "    let framed = blood_dsp_cabi.bridge.encode_bdsp_frame(ENTRY_SCHEMA_VER, payload.view_of())",
        "    if framed.len() > cap.to_u64() { return 0i32 }",
        "    let n = framed.len()",
        "    provide { std.Unsafe } {",
        "        let i = 0u64",
        "        while i < n { std.ffi.MutPtr.write_at(dst, i, framed[i]); i = i + 1u64 }",
        "        if !std.ffi.MutPtr.is_null(out_len) { std.ffi.MutPtr.write(out_len, n.to_u32()) }",
        "    }",
        "    1i32",
        "}",
        "",
        '@export("blood_dsp_v1_state_load_bytes")',
        "pub fn cabi_state_load_bytes(",
        "    shared_handle: u64,",
        "    src: std.ffi.Ptr<u8>,",
        "    len: u32,",
        ") -> i32 {",
        "    if len == 0u32 { return 0i32 }",
        "    let raw = Vec.filled<u8>(len.to_u64(), 0u8)",
        "    provide { std.Unsafe } {",
        "        if std.ffi.Ptr.is_null(src) { return 0i32 }",
        "        let i = 0u64",
        "        while i < len.to_u64() { raw[i] = std.ffi.Ptr.read_at(src, i); i = i + 1u64 }",
        "    }",
        "    let (schema_ver, payload) = match blood_dsp_cabi.bridge.decode_bdsp_frame(raw.view_of()) {",
        "        .Some(pair) => move pair",
        "        .None => return 0i32",
        "    }",
        "    if schema_ver != ENTRY_SCHEMA_VER { return 0i32 }",
        f"    match std.hot.try_with_box_mut<{info.shared_fq}, i32>(shared_handle, {{ mut s =>",
        f"        if {dec_call} {{ 1i32 }} else {{ 0i32 }}",
        "    }) {",
        "        .Some(rc) => rc",
        "        .None => 0i32",
        "    }",
        "}",
        "",
        '@export("blood_dsp_v1_flush")',
        "pub fn cabi_flush(",
        "    handles: blood_dsp_cabi.abi.BloodInstanceHandlesV1,",
        "    is_active: u8,",
        "    in_events: Option<std.ffi.Ptr<blood_dsp_cabi.abi.BloodEventV1>>,",
        "    in_count: u32,",
        ") -> i32 {",
        "    let _ = is_active",
        "    if in_count == 0u32 { return blood_dsp_cabi.abi.BLOOD_OK }",
        "    match in_events {",
        "        .Some(ev_ptr) => {",
        f"            let _ = std.hot.try_with_box_mut<{info.shared_fq}, i32>(handles.shared_handle, {{ mut s =>",
        "                provide { std.Unsafe } {",
        "                    let i = 0u64",
        "                    let n = in_count.to_u64()",
        "                    while i < n {",
        "                        let ev = std.ffi.Ptr.read_at(ev_ptr, i)",
        "                        if ev.kind == blood_dsp_cabi.abi.BLOOD_EVT_PARAM_VALUE {",
        "                            let _ = shared_set_plain(mut s, ev.target_id, ev.value, .DawAutomation)",
        "                        }",
        "                        i = i + 1u64",
        "                    }",
        "                }",
        "                blood_dsp_cabi.abi.BLOOD_OK",
        "            })",
        "            blood_dsp_cabi.abi.BLOOD_OK",
        "        }",
        "        .None => blood_dsp_cabi.abi.BLOOD_OK",
        "    }",
        "}",
        "",
    ])

    lines.extend(_render_process_body(info))
    lines.extend(_render_gui_exports(info))
    return "\n".join(lines).rstrip() + "\n"


def generate_entry_package(
    manifest_path: Path,
    plugin_dir: Path,
    out_entry_dir: Path,
    entry_pkg_name: str | None = None,
    plugin_rel_path: str | None = None,
) -> PluginInspection:
    """Inspect `plugin_dir` + `manifest_path` and write `<out_entry_dir>/{package.blood,entry.blood}`."""
    info = inspect_plugin_crate(
        manifest_path=manifest_path,
        plugin_dir=plugin_dir,
        entry_pkg_name=entry_pkg_name,
        plugin_rel_path=plugin_rel_path,
    )
    out_entry_dir.mkdir(parents=True, exist_ok=True)
    (out_entry_dir / "package.blood").write_text(render_entry_package_blood(info), encoding="utf-8")
    (out_entry_dir / "entry.blood").write_text(render_entry_blood(info), encoding="utf-8")
    return info


def main() -> int:
    ap = argparse.ArgumentParser(description="Auto-generate Blood DSP C-ABI entry package from plugin.json + pure crate")
    ap.add_argument("--manifest", required=True, help="Path to plugin.json")
    ap.add_argument("--plugin-dir", default="", help="Path to pure caps: [] plugin directory (default: manifest parent)")
    ap.add_argument("--out-dir", required=True, help="Output directory for generated <slug>_entry package")
    ap.add_argument("--entry-pkg", default="", help="Override generated entry package name (default: <pkg>_entry)")
    ap.add_argument("--plugin-rel-path", default="", help="Relative path from entry package to pure plugin package")
    args = ap.parse_args()

    manifest_path = Path(args.manifest).resolve()
    plugin_dir = Path(args.plugin_dir).resolve() if args.plugin_dir else manifest_path.parent
    out_dir = Path(args.out_dir).resolve()

    info = generate_entry_package(
        manifest_path=manifest_path,
        plugin_dir=plugin_dir,
        out_entry_dir=out_dir,
        entry_pkg_name=args.entry_pkg or None,
        plugin_rel_path=args.plugin_rel_path or None,
    )
    print(
        f"[OK] Generated C-ABI entry '{info.entry_pkg_name}' -> {out_dir} "
        f"(ns={info.namespace}, params={len(info.params)}, "
        f"in={info.in_channels}ch, out={info.out_channels}ch, gui={info.has_any_gui})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

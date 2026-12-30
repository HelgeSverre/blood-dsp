#!/usr/bin/env python3
"""Blood DSP — Plugin-Agnostic Metadata & Format Code Generator.

Reads ANY declarative `plugin.json` manifest (single plugin or N-plugin suite,
any bus topology from 0->0 to 16x8ch surround/multi-out, arbitrary 31-bit param IDs)
and generates:
  1. `--emit-c-header <path>` : C11 `BloodPluginProfile kBloodPlugins[]` header for
     CLAP, VST3, AUv2 (`clap-wrapper`), Direct LV2, and zero-import WCLAP32
  2. `--emit-lv2 <bundle_dir> --lv2-binary <dylib>` : LV2 `manifest.ttl` + `<slug>.ttl`
  3. `--emit-wam2 <out_dir> [--wasm <dsp.wasm>]` : WAM 2.0 `descriptor.json` (all 12
     WamIODescriptor booleans), `plugin-meta.json`, `index.js`, `worklet.js`, `dsp.wasm`
  4. `--emit-presets <out_dir>` : `.bdsp-preset` factory files

Manifest Schema & External Param Generation:
  - Single-plugin manifests put plugin fields at top level; multi-plugin suites
    use `"plugins": [ { ... }, ... ]` inheriting top-level vendor/version defaults.
  - Required plugin fields: `id`, `name`, `desc`, `auv2_type` (4 ASCII chars),
    `auv2_subt` (4 ASCII chars), `lv2_uri`.
  - `"params_include"`: optional relative (to manifest dir) or absolute path (or list
    of paths) to a JSON file containing either a bare array `[ ... ]` or
    `{"params": [ ... ]}`. Merged seamlessly with any inline `"params"` before
    validation and code generation. Supported at top-level or per-plugin inside
    `"plugins": [...]`.
  - `"params_generator"`: optional pre-generate hook metadata (string command, argv
    list `["python3", "gen.py"]`, or `{"command": [...], "check_args": ["--check"], "cwd": "."}`).
    Executed when `--run-generators` is passed (using `check_args` in `--check` mode).
  - `--check`: validates the manifest (and included params) schema thoroughly without
    modifying disk; when combined with `--emit-c-header`, `--emit-lv2`, `--emit-wam2`,
    or `--emit-presets`, compares generated content against existing files on disk
    and exits non-zero with a clear diff if missing or out of date.

Zero demo plugins are hardcoded in this script or in `shims/`.
"""

from __future__ import annotations

import argparse
import difflib
import hashlib
import json
import math
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
MAX_HOST_PARAM_ID = 0x7FFF_FFFF  # Signed 32-bit FL Studio / CLAP param ID ceiling (< 0x8000_0000)
_SYMBOL_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_RESERVED_LV2_PORTS = frozenset({"events_in", "events_out", "latency", "freewheel"})


class ManifestError(Exception):
    """Raised when a manifest or included params file fails to load or validate."""


def _is_int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _is_num(v) -> bool:
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(float(v))


def _is_fourcc(v) -> bool:
    return isinstance(v, str) and len(v) == 4 and all(32 <= ord(c) <= 126 for c in v)


def _c_str(s: str) -> str:
    esc = s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    return f'"{esc}"'


def _c_bool(b: bool) -> str:
    return "true" if b else "false"


def _cid_bytes(plugin: dict) -> list:
    raw = plugin.get("vst3_cid")
    if isinstance(raw, list) and len(raw) == 16:
        return [int(x) & 0xFF for x in raw]
    if isinstance(raw, str):
        hx = raw.replace("-", "").replace(" ", "")
        if len(hx) == 32:
            return [int(hx[i:i + 2], 16) for i in range(0, 32, 2)]
    # Deterministic UUID-like 16-byte VST3 component ID derived from plugin id
    return list(hashlib.sha256(plugin["id"].encode("utf-8")).digest()[:16])


def _parse_generator_spec(gen_spec, manifest_dir: Path, label: str) -> tuple[list[str], list[str] | None, Path]:
    """Validates and normalizes a `params_generator` spec into `(argv, check_args, cwd)`."""
    if isinstance(gen_spec, str):
        argv = shlex.split(gen_spec)
        if not argv:
            raise ManifestError(f"{label}: `params_generator` command string must not be empty")
        return argv, None, manifest_dir
    if isinstance(gen_spec, list):
        if not gen_spec or not all(isinstance(x, str) and x for x in gen_spec):
            raise ManifestError(f"{label}: `params_generator` list must be a non-empty list of non-empty strings")
        return list(gen_spec), None, manifest_dir
    if isinstance(gen_spec, dict):
        cmd = gen_spec.get("command")
        if isinstance(cmd, str):
            argv = shlex.split(cmd)
        elif isinstance(cmd, list) and cmd and all(isinstance(x, str) and x for x in cmd):
            argv = list(cmd)
        else:
            raise ManifestError(f"{label}: `params_generator.command` must be a non-empty string or list of strings")
        if not argv:
            raise ManifestError(f"{label}: `params_generator.command` must not be empty")

        check_args = gen_spec.get("check_args")
        if check_args is not None:
            if not isinstance(check_args, list) or not all(isinstance(x, str) for x in check_args):
                raise ManifestError(f"{label}: `params_generator.check_args` must be a list of strings")
            check_args = list(check_args)

        cwd_raw = gen_spec.get("cwd")
        if cwd_raw is not None:
            if not isinstance(cwd_raw, str) or not cwd_raw:
                raise ManifestError(f"{label}: `params_generator.cwd` must be a non-empty string")
            cwd_p = Path(cwd_raw)
            cwd = cwd_p if cwd_p.is_absolute() else (manifest_dir / cwd_p).resolve()
        else:
            cwd = manifest_dir
        return argv, check_args, cwd
    raise ManifestError(
        f"{label}: `params_generator` must be a command string, list of argv strings, "
        f"or object {{command, check_args?, cwd?}}"
    )


def _format_generator_hint(gen_spec) -> str | None:
    if isinstance(gen_spec, str) and gen_spec.strip():
        return gen_spec.strip()
    if isinstance(gen_spec, list) and all(isinstance(x, str) for x in gen_spec) and gen_spec:
        return " ".join(shlex.quote(x) for x in gen_spec)
    if isinstance(gen_spec, dict):
        cmd = gen_spec.get("command")
        if isinstance(cmd, str) and cmd.strip():
            return cmd.strip()
        if isinstance(cmd, list) and all(isinstance(x, str) for x in cmd) and cmd:
            return " ".join(shlex.quote(x) for x in cmd)
    return None


def _run_params_generators(raw: dict, manifest_dir: Path, check_mode: bool) -> None:
    """Runs declared `params_generator` pre-generate hook(s) when `--run-generators` is passed."""
    if not isinstance(raw, dict):
        return
    entries: list[tuple[str, object]] = []
    if "plugins" in raw and isinstance(raw["plugins"], list):
        if "params_generator" in raw:
            entries.append(("manifest", raw["params_generator"]))
        for idx, p in enumerate(raw["plugins"]):
            if isinstance(p, dict) and "params_generator" in p:
                entries.append((f"plugins[{idx}]", p["params_generator"]))
    elif "params_generator" in raw:
        entries.append(("manifest", raw["params_generator"]))

    seen: set[tuple[tuple[str, ...], Path]] = set()
    for label, spec in entries:
        argv, check_args, cwd = _parse_generator_spec(spec, manifest_dir, label)
        if check_mode:
            if check_args is None:
                raise ManifestError(
                    f"{label}: `--run-generators` with `--check` requires `params_generator.check_args` "
                    f"(e.g. `{{\"command\": ..., \"check_args\": [\"--check\"]}}`) to avoid modifying files"
                )
            run_argv = argv + check_args
        else:
            run_argv = argv
        key = (tuple(run_argv), cwd)
        if key in seen:
            continue
        seen.add(key)
        res = subprocess.run(run_argv, cwd=str(cwd), capture_output=True, text=True)
        if res.returncode != 0:
            detail = (res.stderr or res.stdout or "").strip()
            raise ManifestError(
                f"{label}: params_generator failed (exit {res.returncode}): "
                f"{' '.join(shlex.quote(a) for a in run_argv)}"
                + (f"\n{detail}" if detail else "")
            )


def _load_params_include(
    manifest_dir: Path,
    include_spec,
    label: str,
    generator_spec=None,
) -> list:
    """Loads external parameter list(s) referenced by `params_include` relative to `manifest_dir`.

    Accepts a single path string or a list of path strings. Each included JSON file may be
    either a bare JSON list `[...]` or an object `{"params": [...]}`.
    """
    if isinstance(include_spec, str):
        paths = [include_spec]
    elif isinstance(include_spec, list) and all(isinstance(x, str) for x in include_spec):
        paths = include_spec
    else:
        raise ManifestError(f"{label}: `params_include` must be a path string or list of path strings")

    loaded: list = []
    hint = _format_generator_hint(generator_spec)
    for raw_path in paths:
        if not raw_path.strip():
            raise ManifestError(f"{label}: `params_include` path must not be empty")
        inc_p = Path(raw_path)
        full_p = inc_p if inc_p.is_absolute() else (manifest_dir / inc_p)
        if not full_p.exists():
            msg = f"{label}: `params_include` file not found: {full_p}"
            if hint:
                msg += f" (run `{hint}` or pass --run-generators)"
            raise ManifestError(msg)
        try:
            inc_data = json.loads(full_p.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            raise ManifestError(f"{label}: invalid JSON in `params_include` {full_p}: {exc}") from exc

        if isinstance(inc_data, list):
            loaded.extend(inc_data)
        elif isinstance(inc_data, dict) and isinstance(inc_data.get("params"), list):
            loaded.extend(inc_data["params"])
        else:
            raise ManifestError(
                f"{label}: `params_include` {full_p} must be a JSON list `[...]` "
                f"or an object `{{\"params\": [...]}}`"
            )
    return loaded


def _normalize_manifest(data: dict, manifest_dir: Path | None = None) -> dict:
    """Supports both single-plugin manifests and multi-plugin suite manifests,
    resolving any `params_include` files relative to `manifest_dir`."""
    if not isinstance(data, dict):
        raise ManifestError("manifest root must be a JSON object")

    base_dir = manifest_dir if manifest_dir is not None else Path.cwd()
    defaults = {
        "vendor": data.get("vendor", "Blood DSP"),
        "url": data.get("url", "https://github.com/HelgeSverre/blood-dsp"),
        "email": data.get("email", "mailto:dev@blood-dsp.local"),
        "license": data.get("license", "https://spdx.org/licenses/MIT"),
        "project_uri": data.get("project_uri", "https://helge.audio/projects/blood-dsp"),
        "project_name": data.get("project_name", "Blood DSP"),
        "version": data.get("version", "0.1.0"),
        "auv2_manufacturer": data.get("auv2_manufacturer", "BlDs"),
    }
    if "plugins" in data:
        plugins = data["plugins"]
        if not isinstance(plugins, list) or len(plugins) == 0:
            raise ManifestError("`plugins` must be a non-empty list of plugin objects")
    else:
        plugins = [data]

    top_gen = data.get("params_generator")
    out_plugins = []
    for idx, p in enumerate(plugins):
        label = f"plugins[{idx}]" if "plugins" in data else "plugin"
        if not isinstance(p, dict):
            raise ManifestError(f"{label}: plugin entry must be a JSON object")
        merged = dict(defaults)
        merged.update(p)
        merged.setdefault("in_buses", [])
        merged.setdefault("out_buses", [])
        merged.setdefault("bus_configs", [])
        merged.setdefault("has_note_in", False)
        merged.setdefault("has_note_out", False)
        merged.setdefault("clap_features", ["audio-effect"])
        merged.setdefault("vst3_features", "Fx|Tools")
        merged.setdefault("lv2_class", "lv2:Plugin")
        merged.setdefault("voice_count", 0)
        merged.setdefault("remote_pages", [])
        merged.setdefault("presets", [])

        inline_params = merged.get("params")
        if inline_params is None:
            inline_list = []
        elif isinstance(inline_params, list):
            inline_list = list(inline_params)
        else:
            raise ManifestError(f"{label}: `params` must be a JSON list")

        if "params_include" in p and p["params_include"] is not None:
            gen_hint = p.get("params_generator", top_gen)
            inc_params = _load_params_include(base_dir, p["params_include"], label, generator_spec=gen_hint)
            merged["params"] = inline_list + inc_params
        else:
            merged["params"] = inline_list

        lv2_uri = merged.get("lv2_uri")
        if isinstance(lv2_uri, str) and lv2_uri:
            merged.setdefault("lv2_state_key", lv2_uri + "#state")
        else:
            merged.setdefault("lv2_state_key", "")
        out_plugins.append(merged)
    out = {"defaults": defaults, "plugins": out_plugins}
    if "plugins" in data and "params_generator" in data:
        out["params_generator"] = data["params_generator"]
    return out


def validate_manifest(manifest: dict, manifest_dir: Path | None = None) -> list[str]:
    """Thoroughly validates a normalized manifest and returns a list of schema errors."""
    errors: list[str] = []
    base_dir = manifest_dir if manifest_dir is not None else Path.cwd()
    if "params_generator" in manifest and manifest["params_generator"] is not None:
        try:
            _parse_generator_spec(manifest["params_generator"], base_dir, "manifest")
        except ManifestError as exc:
            errors.append(str(exc))
    plugins = manifest.get("plugins")
    if not isinstance(plugins, list) or not plugins:
        return ["manifest must declare at least one plugin"]

    seen_plugin_ids: set[str] = set()
    seen_lv2_uris: set[str] = set()

    for pidx, p in enumerate(plugins):
        plabel = f"plugin[{pidx}]"
        if isinstance(p, dict) and isinstance(p.get("id"), str) and p["id"].strip():
            plabel = f"plugin[{pidx}] ({p['id']})"
        if not isinstance(p, dict):
            errors.append(f"{plabel}: must be a JSON object")
            continue

        # 1. Required string fields
        for req_key in ("id", "name", "desc", "lv2_uri"):
            val = p.get(req_key)
            if not isinstance(val, str) or not val.strip():
                errors.append(f"{plabel}: missing or empty required string field `{req_key}`")

        pid_str = p.get("id")
        if isinstance(pid_str, str) and pid_str.strip():
            if pid_str in seen_plugin_ids:
                errors.append(f"{plabel}: duplicate plugin `id` {pid_str!r}")
            seen_plugin_ids.add(pid_str)

        lv2_uri = p.get("lv2_uri")
        if isinstance(lv2_uri, str) and lv2_uri.strip():
            if lv2_uri in seen_lv2_uris:
                errors.append(f"{plabel}: duplicate `lv2_uri` {lv2_uri!r}")
            seen_lv2_uris.add(lv2_uri)

        # 2. AUv2 FourCC fields
        for fcc_key in ("auv2_manufacturer", "auv2_type", "auv2_subt"):
            val = p.get(fcc_key)
            if not _is_fourcc(val):
                errors.append(f"{plabel}: `{fcc_key}` must be a 4-character printable ASCII string (got {val!r})")

        # 3. Optional vst3_cid
        if "vst3_cid" in p and p["vst3_cid"] is not None:
            cid = p["vst3_cid"]
            if isinstance(cid, list):
                if len(cid) != 16 or not all(_is_int(x) and 0 <= x <= 255 for x in cid):
                    errors.append(f"{plabel}: `vst3_cid` list must have exactly 16 integers in 0..255")
            elif isinstance(cid, str):
                hx = cid.replace("-", "").replace(" ", "")
                if len(hx) != 32 or not re.fullmatch(r"[0-9A-Fa-f]{32}", hx):
                    errors.append(f"{plabel}: `vst3_cid` string must contain 32 hexadecimal characters")
            else:
                errors.append(f"{plabel}: `vst3_cid` must be a 16-byte int list or 32-char hex string")

        # 4. Basic plugin metadata types
        if not isinstance(p.get("has_note_in"), bool):
            errors.append(f"{plabel}: `has_note_in` must be a boolean")
        if not isinstance(p.get("has_note_out"), bool):
            errors.append(f"{plabel}: `has_note_out` must be a boolean")
        vc = p.get("voice_count", 0)
        if not _is_int(vc) or vc < 0:
            errors.append(f"{plabel}: `voice_count` must be a non-negative integer (got {vc!r})")
        cfeats = p.get("clap_features")
        if not isinstance(cfeats, list) or not cfeats or not all(isinstance(f, str) and f.strip() for f in cfeats):
            errors.append(f"{plabel}: `clap_features` must be a non-empty list of non-empty strings")

        # 5. Optional params_generator schema
        if "params_generator" in p and p["params_generator"] is not None:
            try:
                _parse_generator_spec(p["params_generator"], base_dir, plabel)
            except ManifestError as exc:
                errors.append(str(exc))

        # 6. Bus specs validation
        lv2_port_symbols: set[str] = set(_RESERVED_LV2_PORTS)
        for bus_dir, default_base_id, default_sym_pfx in (
            ("in_buses", 0, "in"),
            ("out_buses", 100, "out"),
        ):
            buses = p.get(bus_dir)
            if not isinstance(buses, list):
                errors.append(f"{plabel}: `{bus_dir}` must be a list")
                continue
            seen_bus_ids: set[int] = set()
            seen_bus_syms: set[str] = set()
            main_count = 0
            for bi, b in enumerate(buses):
                blabel = f"{plabel}.{bus_dir}[{bi}]"
                if not isinstance(b, dict):
                    errors.append(f"{blabel}: bus entry must be a JSON object")
                    continue
                bid = b.get("id", default_base_id + bi)
                if not _is_int(bid) or bid < 0:
                    errors.append(f"{blabel}: `id` must be a non-negative integer (got {bid!r})")
                elif bid in seen_bus_ids:
                    errors.append(f"{blabel}: duplicate bus `id` {bid} in `{bus_dir}`")
                else:
                    seen_bus_ids.add(bid)

                bsym = b.get("symbol", f"{default_sym_pfx}_{bi}")
                if not isinstance(bsym, str) or not _SYMBOL_RE.match(bsym):
                    errors.append(f"{blabel}: `symbol` must match [A-Za-z_][A-Za-z0-9_]* (got {bsym!r})")
                elif bsym in seen_bus_syms:
                    errors.append(f"{blabel}: duplicate bus `symbol` {bsym!r} in `{bus_dir}`")
                else:
                    seen_bus_syms.add(bsym)

                bname = b.get("name", f"Bus {bi}")
                if not isinstance(bname, str) or not bname.strip():
                    errors.append(f"{blabel}: `name` must be a non-empty string")

                ch = b.get("channels", 2)
                if not _is_int(ch) or ch < 1 or ch > 64:
                    errors.append(f"{blabel}: `channels` must be an integer in 1..64 (got {ch!r})")
                elif isinstance(bsym, str) and _SYMBOL_RE.match(bsym):
                    for _, sfx, _ in _lv2_channel_specs(ch):
                        psym = f"{bsym}{sfx}"
                        if psym in lv2_port_symbols:
                            errors.append(f"{blabel}: audio port symbol {psym!r} collides with an existing LV2 port")
                        lv2_port_symbols.add(psym)

                for bflag in ("is_main", "is_sidechain", "is_optional"):
                    if bflag in b and not isinstance(b[bflag], bool):
                        errors.append(f"{blabel}: `{bflag}` must be a boolean")
                if bool(b.get("is_main", bi == 0)):
                    main_count += 1
            if main_count > 1:
                errors.append(f"{plabel}: `{bus_dir}` declares {main_count} main buses (at most 1 allowed)")

        bcfgs = p.get("bus_configs", [])
        if not isinstance(bcfgs, list):
            errors.append(f"{plabel}: `bus_configs` must be a list")
        else:
            for ci, c in enumerate(bcfgs):
                clabel = f"{plabel}.bus_configs[{ci}]"
                if not isinstance(c, dict):
                    errors.append(f"{clabel}: bus_config entry must be a JSON object")
                    continue
                if "name" in c and (not isinstance(c["name"], str) or not c["name"].strip()):
                    errors.append(f"{clabel}: `name` must be a non-empty string")
                for ck in ("main_in_channels", "main_out_channels"):
                    cv = c.get(ck, 0)
                    if not _is_int(cv) or cv < 0 or cv > 64:
                        errors.append(f"{clabel}: `{ck}` must be an integer in 0..64 (got {cv!r})")

        # 7. Parameters validation
        params = p.get("params", [])
        if not isinstance(params, list):
            errors.append(f"{plabel}: `params` must be a list")
            continue

        seen_param_ids: set[int] = set()
        seen_param_syms: set[str] = set()
        for pi, pr in enumerate(params):
            prlabel = f"{plabel}.params[{pi}]"
            if not isinstance(pr, dict):
                errors.append(f"{prlabel}: param entry must be a JSON object")
                continue

            if "id" in pr:
                pid = pr["id"]
                if not _is_int(pid):
                    errors.append(f"{prlabel}: `id` must be an integer (got {pid!r})")
                    pid = None
            else:
                pid = pi

            if pid is not None:
                if pid < 0 or pid > MAX_HOST_PARAM_ID:
                    errors.append(
                        f"{prlabel}: param `id` {pid} out of legal host range 0..{MAX_HOST_PARAM_ID} (< 0x8000_0000)"
                    )
                elif pid in seen_param_ids:
                    errors.append(f"{prlabel}: duplicate param `id` {pid}")
                else:
                    seen_param_ids.add(pid)

            sym = pr.get("symbol")
            if not isinstance(sym, str) or not sym.strip():
                errors.append(f"{prlabel}: missing or empty required string field `symbol`")
            else:
                if not _SYMBOL_RE.match(sym):
                    errors.append(f"{prlabel}: `symbol` {sym!r} must match [A-Za-z_][A-Za-z0-9_]*")
                if sym in seen_param_syms:
                    errors.append(f"{prlabel}: duplicate param `symbol` {sym!r}")
                elif sym in lv2_port_symbols:
                    errors.append(f"{prlabel}: param `symbol` {sym!r} collides with a reserved or bus LV2 port symbol")
                seen_param_syms.add(sym)

            pname = pr.get("name")
            if not isinstance(pname, str) or not pname.strip():
                errors.append(f"{prlabel}: missing or empty required string field `name`")

            if "module" in pr and (not isinstance(pr["module"], str) or not pr["module"].strip()):
                errors.append(f"{prlabel}: `module` must be a non-empty string")

            lo_raw = pr.get("min")
            hi_raw = pr.get("max")
            df_raw = pr.get("default")
            bounds_ok = True
            for bk, bv in (("min", lo_raw), ("max", hi_raw), ("default", df_raw)):
                if not _is_num(bv):
                    errors.append(f"{prlabel}: `{bk}` must be a finite number (got {bv!r})")
                    bounds_ok = False

            stepped = pr.get("stepped", False)
            if not isinstance(stepped, bool):
                errors.append(f"{prlabel}: `stepped` must be a boolean (got {stepped!r})")
                stepped = False

            for pflag in ("automatable", "poly_mod", "lv2_invert_enabled"):
                if pflag in pr and not isinstance(pr[pflag], bool):
                    errors.append(f"{prlabel}: `{pflag}` must be a boolean")

            if bounds_ok:
                lo = float(lo_raw)
                hi = float(hi_raw)
                df = float(df_raw)
                if not (lo < hi):
                    errors.append(f"{prlabel}: `min` ({lo}) must be strictly less than `max` ({hi})")
                if not (lo <= df <= hi):
                    errors.append(f"{prlabel}: `default` ({df}) must lie within [{lo}, {hi}]")
                if stepped:
                    if not lo.is_integer() or not hi.is_integer() or not df.is_integer():
                        errors.append(
                            f"{prlabel}: stepped param bounds and default must be integers "
                            f"(min={lo}, default={df}, max={hi})"
                        )
                if pr.get("lv2_invert_enabled", False) and not (lo == 0.0 and hi == 1.0):
                    errors.append(
                        f"{prlabel}: `lv2_invert_enabled` requires [0.0, 1.0] bounds (got [{lo}, {hi}])"
                    )

        # 8. Remote control pages validation
        rpages = p.get("remote_pages", [])
        if not isinstance(rpages, list):
            errors.append(f"{plabel}: `remote_pages` must be a list")
        else:
            for ri, rp in enumerate(rpages):
                rlabel = f"{plabel}.remote_pages[{ri}]"
                if not isinstance(rp, dict):
                    errors.append(f"{rlabel}: remote_page entry must be a JSON object")
                    continue
                rpids = rp.get("param_ids", [])
                if not isinstance(rpids, list) or len(rpids) > 8:
                    errors.append(f"{rlabel}: `param_ids` must be a list of at most 8 parameter IDs")
                else:
                    for slot_i, rpid in enumerate(rpids):
                        if not _is_int(rpid):
                            errors.append(f"{rlabel}.param_ids[{slot_i}]: must be an integer (got {rpid!r})")
                        elif rpid != 0xFFFFFFFF and rpid not in seen_param_ids:
                            errors.append(
                                f"{rlabel}.param_ids[{slot_i}]: references unknown param id {rpid}"
                            )

        # 9. Presets validation
        presets = p.get("presets", [])
        if not isinstance(presets, list):
            errors.append(f"{plabel}: `presets` must be a list")
        else:
            for psi, ps in enumerate(presets):
                pslabel = f"{plabel}.presets[{psi}]"
                if not isinstance(ps, dict):
                    errors.append(f"{pslabel}: preset entry must be a JSON object")
                    continue
                if not isinstance(ps.get("name"), str) or not ps["name"].strip():
                    errors.append(f"{pslabel}: missing or empty required string field `name`")

    return errors


def emit_c_header(manifest: dict) -> str:
    lines = [
        "/* AUTO-GENERATED by tools/gen_plugin_meta.py — DO NOT EDIT BY HAND. */",
        "#pragma once",
        "",
    ]
    plugins = manifest["plugins"]
    for idx, p in enumerate(plugins):
        pfx = f"kP{idx}"
        feats = ", ".join(_c_str(f) for f in p["clap_features"]) + ", NULL"
        lines.append(f"static const char *const {pfx}_ClapFeatures[] = {{ {feats} }};")

        if p["in_buses"]:
            lines.append(f"static const BloodAudioBusMeta {pfx}_InBuses[] = {{")
            for bi, b in enumerate(p["in_buses"]):
                bid = int(b.get("id", bi))
                sym = b.get("symbol", f"in_{bi}")
                nm = b.get("name", f"Input {bi}")
                ch = int(b.get("channels", 2))
                is_main = bool(b.get("is_main", bi == 0))
                is_sc = bool(b.get("is_sidechain", False))
                is_opt = bool(b.get("is_optional", is_sc or not is_main))
                lines.append(
                    f"    {{ {bid}u, {_c_str(sym)}, {_c_str(nm)}, {ch}u, "
                    f"{_c_bool(is_main)}, {_c_bool(is_sc)}, {_c_bool(is_opt)} }},"
                )
            lines.append("};")

        if p["out_buses"]:
            lines.append(f"static const BloodAudioBusMeta {pfx}_OutBuses[] = {{")
            for bi, b in enumerate(p["out_buses"]):
                bid = int(b.get("id", 100 + bi))
                sym = b.get("symbol", f"out_{bi}")
                nm = b.get("name", f"Output {bi}")
                ch = int(b.get("channels", 2))
                is_main = bool(b.get("is_main", bi == 0))
                is_opt = bool(b.get("is_optional", not is_main))
                lines.append(
                    f"    {{ {bid}u, {_c_str(sym)}, {_c_str(nm)}, {ch}u, "
                    f"{_c_bool(is_main)}, false, {_c_bool(is_opt)} }},"
                )
            lines.append("};")

        if p["bus_configs"]:
            lines.append(f"static const BloodBusConfigMeta {pfx}_BusConfigs[] = {{")
            for ci, c in enumerate(p["bus_configs"]):
                cid = int(c.get("id", ci))
                nm = c.get("name", f"Config {ci}")
                inch = int(c.get("main_in_channels", 0))
                outch = int(c.get("main_out_channels", 0))
                lines.append(f"    {{ {cid}u, {_c_str(nm)}, {inch}u, {outch}u }},")
            lines.append("};")

        if p["params"]:
            lines.append(f"static const BloodParamMeta {pfx}_Params[] = {{")
            for pi, pr in enumerate(p["params"]):
                pid = int(pr.get("id", pi))
                sym = pr["symbol"]
                nm = pr["name"]
                mod = pr.get("module", "Main")
                lo = float(pr["min"])
                hi = float(pr["max"])
                df = float(pr["default"])
                stepped = bool(pr.get("stepped", False))
                auto = bool(pr.get("automatable", True))
                pmod = bool(pr.get("poly_mod", False))
                inv = bool(pr.get("lv2_invert_enabled", False))
                lines.append(
                    f"    {{ {pid}u, {_c_str(sym)}, {_c_str(nm)}, {_c_str(mod)}, "
                    f"{lo!r}, {hi!r}, {df!r}, {_c_bool(stepped)}, {_c_bool(auto)}, "
                    f"{_c_bool(pmod)}, {_c_bool(inv)} }},"
                )
            lines.append("};")

        if p["remote_pages"]:
            lines.append(f"static const BloodRemotePageMeta {pfx}_RemotePages[] = {{")
            for ri, rp in enumerate(p["remote_pages"]):
                rpid = int(rp.get("id", ri))
                sec = rp.get("section", "Main")
                nm = rp.get("name", f"Page {ri + 1}")
                pids = list(rp.get("param_ids", []))
                while len(pids) < 8:
                    pids.append(0xFFFFFFFF)
                pids_s = ", ".join(f"{int(x)}u" for x in pids[:8])
                lines.append(f"    {{ {rpid}u, {_c_str(sec)}, {_c_str(nm)}, {{ {pids_s} }} }},")
            lines.append("};")

        if p["presets"]:
            lines.append(f"static const BloodPresetMeta {pfx}_Presets[] = {{")
            for psi, ps in enumerate(p["presets"]):
                nm = ps["name"]
                cat = ps.get("category", "synth")
                lk = ps.get("load_key", f"factory:{psi:02d}")
                lines.append(f"    {{ {_c_str(nm)}, {_c_str(cat)}, {_c_str(lk)} }},")
            lines.append("};")

        lines.append("")

    lines.append("static const BloodPluginProfile kBloodPlugins[] = {")
    for idx, p in enumerate(plugins):
        pfx = f"kP{idx}"
        cid = ", ".join(f"0x{b:02X}" for b in _cid_bytes(p))
        in_ptr = f"{pfx}_InBuses" if p["in_buses"] else "NULL"
        out_ptr = f"{pfx}_OutBuses" if p["out_buses"] else "NULL"
        cfg_ptr = f"{pfx}_BusConfigs" if p["bus_configs"] else "NULL"
        prm_ptr = f"{pfx}_Params" if p["params"] else "NULL"
        rp_ptr = f"{pfx}_RemotePages" if p["remote_pages"] else "NULL"
        ps_ptr = f"{pfx}_Presets" if p["presets"] else "NULL"
        lines.extend([
            "    {",
            f"        {_c_str(p['id'])},",
            f"        {_c_str(p['name'])},",
            f"        {_c_str(p['vendor'])},",
            f"        {_c_str(p['url'])},",
            f"        {_c_str(p['version'])},",
            f"        {_c_str(p['desc'])},",
            f"        {_c_str(p['vst3_features'])},",
            f"        {{ {cid} }},",
            f"        {_c_str(p['auv2_manufacturer'])},",
            f"        {_c_str(p['auv2_type'])},",
            f"        {_c_str(p['auv2_subt'])},",
            f"        {in_ptr}, {len(p['in_buses'])}u,",
            f"        {out_ptr}, {len(p['out_buses'])}u,",
            f"        {cfg_ptr}, {len(p['bus_configs'])}u,",
            f"        {_c_bool(p['has_note_in'])}, {_c_bool(p['has_note_out'])},",
            f"        {pfx}_ClapFeatures,",
            f"        {_c_str(p['lv2_uri'])},",
            f"        {_c_str(p['lv2_state_key'])},",
            f"        {prm_ptr}, {len(p['params'])}u,",
            f"        {int(p['voice_count'])}u,",
            f"        {rp_ptr}, {len(p['remote_pages'])}u,",
            f"        {ps_ptr}, {len(p['presets'])}u,",
            "    },",
        ])
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


_LV2_CH_DESIGNATIONS = {
    1: [("pg:center", "", "")],
    2: [("pg:left", "_l", " Left"), ("pg:right", "_r", " Right")],
    4: [
        ("pg:left", "_fl", " Front Left"),
        ("pg:right", "_fr", " Front Right"),
        ("pg:rearLeft", "_rl", " Rear Left"),
        ("pg:rearRight", "_rr", " Rear Right"),
    ],
    6: [
        ("pg:left", "_fl", " Front Left"),
        ("pg:right", "_fr", " Front Right"),
        ("pg:center", "_c", " Center"),
        ("pg:lowFrequencyEffects", "_lfe", " LFE"),
        ("pg:rearLeft", "_rl", " Rear Left"),
        ("pg:rearRight", "_rr", " Rear Right"),
    ],
    8: [
        ("pg:left", "_fl", " Front Left"),
        ("pg:right", "_fr", " Front Right"),
        ("pg:center", "_c", " Center"),
        ("pg:lowFrequencyEffects", "_lfe", " LFE"),
        ("pg:rearLeft", "_rl", " Rear Left"),
        ("pg:rearRight", "_rr", " Rear Right"),
        ("pg:sideLeft", "_sl", " Side Left"),
        ("pg:sideRight", "_sr", " Side Right"),
    ],
}

_LV2_GROUP_CLASS = {
    1: "pg:MonoGroup",
    2: "pg:StereoGroup",
    4: "pg:FourPointZeroGroup",
    6: "pg:FivePointOneGroup",
    8: "pg:SevenPointOneGroup",
}


def _lv2_channel_specs(ch: int):
    if ch in _LV2_CH_DESIGNATIONS:
        return _LV2_CH_DESIGNATIONS[ch]
    return [(None, f"_ch{c}", f" Ch {c + 1}") for c in range(ch)]


def _ttl_filename(plugin: dict, idx: int) -> str:
    if plugin.get("lv2_ttl"):
        return plugin["lv2_ttl"]
    slug = plugin["id"].rsplit(".", 1)[-1].replace("-", "_")
    return f"{slug}.ttl"


def emit_lv2_manifest(manifest: dict, binary_name: str, ui_binary_name: str | None = None) -> str:
    entries = []
    for idx, p in enumerate(manifest["plugins"]):
        ttl = _ttl_filename(p, idx)
        entries.append(
            f"<{p['lv2_uri']}>\n"
            f"    a lv2:Plugin ,\n"
            f"      {p['lv2_class']} ;\n"
            f"    lv2:binary <{binary_name}> ;\n"
            f"    rdfs:seeAlso <{ttl}> ."
        )
        if ui_binary_name:
            entries.append(
                f"<{p['lv2_uri']}#ui>\n"
                f"    a ui:CocoaUI ;\n"
                f"    ui:binary <{ui_binary_name}> ;\n"
                f"    rdfs:seeAlso <{ttl}> ."
            )
    ui_pfx = "@prefix ui:   <http://lv2plug.in/ns/extensions/ui#> .\n" if ui_binary_name else ""
    return (
        "@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .\n"
        "@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .\n"
        + ui_pfx + "\n"
        + "\n\n".join(entries)
        + "\n"
    )


def emit_lv2_plugin_ttl(p: dict, has_ui: bool = False) -> str:
    uri = p["lv2_uri"]
    ports = []
    groups = []
    bus_props = []
    idx = 0
    main_in_sym = None

    for bi, b in enumerate(p["in_buses"]):
        ch = int(b.get("channels", 2))
        sym = b.get("symbol", f"in_{bi}")
        nm = b.get("name", f"Input {bi}")
        is_main = bool(b.get("is_main", bi == 0))
        is_sc = bool(b.get("is_sidechain", False))
        is_opt = bool(b.get("is_optional", is_sc or not is_main))
        if is_main and main_in_sym is None:
            main_in_sym = sym
        gclass = _LV2_GROUP_CLASS.get(ch, "pg:InputGroup")
        gtype = f"{gclass} ,\n      pg:InputGroup" if gclass != "pg:InputGroup" else "pg:InputGroup"
        sc_rel = f" ;\n    pg:sideChainOf <{uri}#{main_in_sym}>" if (is_sc and main_in_sym) else ""
        groups.append(
            f"<{uri}#{sym}>\n"
            f"    a {gtype} ;\n"
            f'    lv2:name "{nm}" ;\n'
            f'    lv2:symbol "{sym}"{sc_rel} .'
        )
        if is_main:
            bus_props.append(f"    pg:mainInput <{uri}#{sym}> ;")
        for desig, sfx, nsfx in _lv2_channel_specs(ch):
            plines = [
                "    [",
                "        a lv2:AudioPort ,",
                "          lv2:InputPort ;",
                f"        lv2:index {idx} ;",
                f'        lv2:symbol "{sym}{sfx}" ;',
                f'        lv2:name "{nm}{nsfx}" ;',
            ]
            props = []
            if is_sc:
                props.append("lv2:isSideChain")
            if is_opt:
                props.append("lv2:connectionOptional")
            if props:
                plines.append("        lv2:portProperty " + " ,\n                         ".join(props) + " ;")
            plines.append(f"        pg:group <{uri}#{sym}> ;")
            if desig:
                plines.append(f"        lv2:designation {desig} ;")
            plines.append("    ]")
            ports.append("\n".join(plines))
            idx += 1

    for bi, b in enumerate(p["out_buses"]):
        ch = int(b.get("channels", 2))
        sym = b.get("symbol", f"out_{bi}")
        nm = b.get("name", f"Output {bi}")
        is_main = bool(b.get("is_main", bi == 0))
        is_opt = bool(b.get("is_optional", not is_main))
        gclass = _LV2_GROUP_CLASS.get(ch, "pg:OutputGroup")
        gtype = f"{gclass} ,\n      pg:OutputGroup" if gclass != "pg:OutputGroup" else "pg:OutputGroup"
        src_rel = f" ;\n    pg:source <{uri}#{main_in_sym}>" if (is_main and main_in_sym) else ""
        groups.append(
            f"<{uri}#{sym}>\n"
            f"    a {gtype} ;\n"
            f'    lv2:name "{nm}" ;\n'
            f'    lv2:symbol "{sym}"{src_rel} .'
        )
        if is_main:
            bus_props.append(f"    pg:mainOutput <{uri}#{sym}> ;")
        for desig, sfx, nsfx in _lv2_channel_specs(ch):
            plines = [
                "    [",
                "        a lv2:AudioPort ,",
                "          lv2:OutputPort ;",
                f"        lv2:index {idx} ;",
                f'        lv2:symbol "{sym}{sfx}" ;',
                f'        lv2:name "{nm}{nsfx}" ;',
            ]
            if is_opt:
                plines.append("        lv2:portProperty lv2:connectionOptional ;")
            plines.append(f"        pg:group <{uri}#{sym}> ;")
            if desig:
                plines.append(f"        lv2:designation {desig} ;")
            plines.append("    ]")
            ports.append("\n".join(plines))
            idx += 1

    ports.append(
        f"""    [
        a atom:AtomPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "events_in" ;
        lv2:name "Events In" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ]"""
    )
    idx += 1

    ports.append(
        f"""    [
        a atom:AtomPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "events_out" ;
        lv2:name "Events Out" ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        rsz:minimumSize 8192 ;
    ]"""
    )
    idx += 1

    ports.append(
        f"""    [
        a lv2:ControlPort ,
          lv2:OutputPort ;
        lv2:index {idx} ;
        lv2:symbol "latency" ;
        lv2:name "Latency" ;
        lv2:designation lv2:latency ;
        lv2:portProperty lv2:reportsLatency ,
                         lv2:integer ;
        lv2:default 0 ;
        lv2:minimum 0 ;
        lv2:maximum 65536 ;
    ]"""
    )
    idx += 1

    for pr in p["params"]:
        sym = pr["symbol"]
        inv = bool(pr.get("lv2_invert_enabled", False))
        nm = "Enabled" if inv else pr["name"]
        lo = float(pr["min"])
        hi = float(pr["max"])
        df = 1.0 if inv else float(pr["default"])
        stepped = bool(pr.get("stepped", False))
        props = []
        if inv or (stepped and lo == 0.0 and hi == 1.0):
            props.append("lv2:toggled")
        elif stepped:
            props.append("lv2:integer")

        plines = [
            "    [",
            "        a lv2:ControlPort ,",
            "          lv2:InputPort ;",
            f"        lv2:index {idx} ;",
            f'        lv2:symbol "{sym}" ;',
            f'        lv2:name "{nm}" ;',
        ]
        if inv:
            plines.append("        lv2:designation lv2:enabled ;")
        if props:
            plines.append("        lv2:portProperty " + " , ".join(props) + " ;")
        plines.append(f"        lv2:default {df} ;")
        plines.append(f"        lv2:minimum {lo} ;")
        plines.append(f"        lv2:maximum {hi} ;")
        plines.append("    ]")
        ports.append("\n".join(plines))
        idx += 1

    ports.append(
        f"""    [
        a lv2:ControlPort ,
          lv2:InputPort ;
        lv2:index {idx} ;
        lv2:symbol "freewheel" ;
        lv2:name "Freewheel" ;
        lv2:designation lv2:freeWheeling ;
        lv2:portProperty lv2:toggled ,
                         lv2:connectionOptional ;
        lv2:default 0.0 ;
        lv2:minimum 0.0 ;
        lv2:maximum 1.0 ;
    ]"""
    )

    groups_block = ("\n\n".join(groups) + "\n\n") if groups else ""
    bus_props_block = ("\n".join(bus_props) + "\n") if bus_props else ""
    ports_block = " ,\n".join(ports)
    ui_prefix = "@prefix ui:    <http://lv2plug.in/ns/extensions/ui#> .\n" if has_ui else ""
    ui_link = f"    ui:ui <{uri}#ui> ;\n" if has_ui else ""
    ui_decl = (
        f"\n<{uri}#ui>\n"
        f"    a ui:CocoaUI ;\n"
        f"    lv2:optionalFeature ui:noUserResize ,\n"
        f"                        ui:idleInterface ,\n"
        f"                        ui:resize ,\n"
        f"                        urid:map ;\n"
        f"    lv2:extensionData ui:idleInterface .\n"
    ) if has_ui else ""

    return f"""@prefix atom:  <http://lv2plug.in/ns/ext/atom#> .
@prefix bufsz: <http://lv2plug.in/ns/ext/buf-size#> .
@prefix doap:  <http://usefulinc.com/ns/doap#> .
@prefix foaf:  <http://xmlns.com/foaf/0.1/> .
@prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
@prefix midi:  <http://lv2plug.in/ns/ext/midi#> .
@prefix opts:  <http://lv2plug.in/ns/ext/options#> .
@prefix pg:    <http://lv2plug.in/ns/ext/port-groups#> .
@prefix rdfs:  <http://www.w3.org/2000/01/rdf-schema#> .
@prefix rsz:   <http://lv2plug.in/ns/ext/resize-port#> .
@prefix state: <http://lv2plug.in/ns/ext/state#> .
{ui_prefix}@prefix urid:  <http://lv2plug.in/ns/ext/urid#> .

{groups_block}<{p['project_uri']}>
    a doap:Project ;
    doap:name "{p['project_name']}" ;
    doap:license <{p['license']}> ;
    doap:maintainer [
        a foaf:Person ;
        foaf:name "{p['vendor']}" ;
        foaf:homepage <{p['url']}> ;
        foaf:mbox <{p['email']}> ;
    ] .

<{uri}>
    a lv2:Plugin ,
      {p['lv2_class']} ;
    lv2:project <{p['project_uri']}> ;
    doap:name "{p['name']}" ;
    doap:license <{p['license']}> ;
    lv2:minorVersion 2 ;
    lv2:microVersion 0 ;
    rdfs:comment "{p['desc']}" ;
    lv2:requiredFeature urid:map ;
    lv2:optionalFeature lv2:hardRTCapable ,
                        opts:options ;
    opts:supportedOption bufsz:maxBlockLength ;
    lv2:extensionData state:interface ;
{ui_link}{bus_props_block}    lv2:port
{ports_block} .
{ui_decl}"""


def emit_wam2_descriptor(p: dict) -> dict:
    """Builds a full WAM 2.0 `descriptor.json` including all 12 WamIODescriptor booleans."""
    has_audio_in = len(p["in_buses"]) > 0
    has_audio_out = len(p["out_buses"]) > 0
    has_midi_in = bool(p["has_note_in"])
    has_midi_out = bool(p["has_note_out"])
    has_auto = len(p["params"]) > 0
    has_sysex = has_midi_in or has_midi_out
    feats = set(p.get("clap_features", []))
    is_inst = "instrument" in feats or p.get("auv2_type") == "aumu"
    return {
        "identifier": p["id"],
        "name": p["name"],
        "vendor": p["vendor"],
        "description": p["desc"],
        "version": p["version"],
        "apiVersion": "2.0.0",
        "thumbnail": "",
        "keywords": sorted(feats),
        "isInstrument": is_inst,
        "website": p["url"],
        # All 12 canonical WAM 2.0 WamIODescriptor booleans:
        "hasAudioInput": has_audio_in,
        "hasAudioOutput": has_audio_out,
        "hasMidiInput": has_midi_in,
        "hasMidiOutput": has_midi_out,
        "hasAutomationInput": has_auto,
        "hasAutomationOutput": False,
        "hasMpeInput": has_midi_in,
        "hasMpeOutput": False,
        "hasOscInput": False,
        "hasOscOutput": False,
        "hasSysexInput": has_sysex,
        "hasSysexOutput": has_midi_out,
    }


def _wam2_meta_dict(pidx: int, p: dict, desc: dict) -> dict:
    return {
        "pluginIndex": pidx,
        "descriptor": desc,
        "inBuses": p["in_buses"],
        "outBuses": p["out_buses"],
        "params": [
            {
                "id": int(pr.get("id", i)),
                "symbol": pr["symbol"],
                "label": pr["name"],
                "module": pr.get("module", "Main"),
                "minValue": float(pr["min"]),
                "maxValue": float(pr["max"]),
                "defaultValue": float(pr["default"]),
                "type": "boolean" if (pr.get("stepped") and pr["min"] == 0 and pr["max"] == 1)
                else ("int" if pr.get("stepped") else "float"),
                "exponent": float(pr.get("exponent", 1.0)),
                "units": pr.get("units", ""),
                "choices": pr.get("choices", []),
            }
            for i, pr in enumerate(p["params"])
        ],
    }


def emit_wam2_bundle(manifest: dict, out_root: Path, wasm_path: str | None) -> None:
    wam_shim_dir = REPO_ROOT / "shims" / "web" / "wam2"
    for pidx, p in enumerate(manifest["plugins"]):
        slug = p["id"].rsplit(".", 1)[-1]
        pdir = out_root / slug
        pdir.mkdir(parents=True, exist_ok=True)

        desc = emit_wam2_descriptor(p)
        (pdir / "descriptor.json").write_text(json.dumps(desc, indent=2) + "\n", encoding="utf-8")

        meta = _wam2_meta_dict(pidx, p, desc)
        (pdir / "plugin-meta.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")

        if (wam_shim_dir / "blood-wam-processor.js").exists():
            shutil.copyfile(wam_shim_dir / "blood-wam-processor.js", pdir / "worklet.js")
        if (wam_shim_dir / "blood-wam-module.js").exists():
            shutil.copyfile(wam_shim_dir / "blood-wam-module.js", pdir / "index.js")
        if wasm_path and os.path.exists(wasm_path):
            shutil.copyfile(wasm_path, pdir / "dsp.wasm")


def _render_bdsp_preset_files(manifest: dict, out_dir: Path) -> list[tuple[Path, str]]:
    files: list[tuple[Path, str]] = []
    for p in manifest["plugins"]:
        presets = p.get("presets", [])
        if not presets:
            continue
        for idx, ps in enumerate(presets):
            nm = ps["name"]
            cat = ps.get("category", "synth")
            slug = "".join(c if c.isalnum() else "_" for c in nm).strip("_")
            lines = [
                "format=bdsp-preset-v1",
                f"plugin_id={p['id']}",
                f"name={nm}",
                f"category={cat}",
                f"vendor={p['vendor']}",
            ]
            for pid, val in ps.get("params", {}).items():
                lines.append(f"param.{pid}={val}")
            files.append((out_dir / f"{idx:02d}_{slug}.bdsp-preset", "\n".join(lines) + "\n"))
    return files


def emit_bdsp_presets(manifest: dict, out_dir: Path) -> int:
    files = _render_bdsp_preset_files(manifest, out_dir)
    if files:
        out_dir.mkdir(parents=True, exist_ok=True)
        for path, content in files:
            path.write_text(content, encoding="utf-8")
    return len(files)


def _diff_against_disk(path: Path, expected: str, max_diff_lines: int = 60) -> str | None:
    """Compares `expected` text against `path` on disk without modifying anything."""
    if not path.exists():
        return f"OUT OF DATE (missing file): {path}"
    actual = path.read_text(encoding="utf-8")
    if actual == expected:
        return None
    diff_lines = list(
        difflib.unified_diff(
            actual.splitlines(keepends=True),
            expected.splitlines(keepends=True),
            fromfile=f"disk/{path.name}",
            tofile=f"generated/{path.name}",
            n=2,
        )
    )
    shown = "".join(diff_lines[:max_diff_lines])
    extra = len(diff_lines) - max_diff_lines
    tail = f"\n... ({extra} more diff lines omitted)" if extra > 0 else ""
    return f"OUT OF DATE: {path}\n{shown.rstrip()}{tail}"


def main() -> int:
    ap = argparse.ArgumentParser(description="Blood DSP plugin-agnostic manifest codegen")
    ap.add_argument("--manifest", required=True, help="Path to plugin.json manifest")
    ap.add_argument("--emit-c-header", help="Output path for generated C profile header")
    ap.add_argument("--emit-lv2", help="Output .lv2 bundle directory")
    ap.add_argument("--lv2-binary", help="LV2 binary filename inside .lv2 bundle")
    ap.add_argument("--lv2-ui-binary", help="Separate LV2 ui:CocoaUI binary filename inside .lv2 bundle")
    ap.add_argument("--emit-wam2", help="Output directory for WAM 2.0 bundle(s)")
    ap.add_argument("--emit-presets", help="Output directory for .bdsp-preset factory files")
    ap.add_argument("--wasm", help="Path to compiled wasm32 dsp.wasm to stage into WAM 2.0 bundle")
    ap.add_argument(
        "--check",
        action="store_true",
        help="Validate manifest & included params schema; compare emitted outputs against disk without writing",
    )
    ap.add_argument(
        "--run-generators",
        action="store_true",
        help="Execute declared `params_generator` pre-generate hook(s) before reading `params_include`",
    )
    args = ap.parse_args()

    manifest_path = Path(args.manifest).resolve()
    manifest_dir = manifest_path.parent

    if not manifest_path.exists():
        print(f"ERROR: manifest not found: {manifest_path}", file=sys.stderr)
        return 1

    try:
        raw = json.loads(manifest_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        print(f"ERROR: invalid JSON in {manifest_path}: {exc}", file=sys.stderr)
        return 1

    try:
        if args.run_generators:
            _run_params_generators(raw, manifest_dir, check_mode=args.check)
            # Re-read manifest in case a generator updated it in non-check mode
            if not args.check:
                raw = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest = _normalize_manifest(raw, manifest_dir=manifest_dir)
    except ManifestError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    schema_errors = validate_manifest(manifest, manifest_dir=manifest_dir)
    if schema_errors:
        print(f"ERROR: manifest validation failed for {args.manifest} ({len(schema_errors)} issue(s)):", file=sys.stderr)
        for err in schema_errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    if args.emit_lv2 and not args.lv2_binary:
        print("ERROR: --lv2-binary is required with --emit-lv2", file=sys.stderr)
        return 2

    if args.check:
        mismatches: list[str] = []
        checked_files: list[Path] = []

        if args.emit_c_header:
            out_p = Path(args.emit_c_header)
            checked_files.append(out_p)
            diff = _diff_against_disk(out_p, emit_c_header(manifest))
            if diff is not None:
                mismatches.append(diff)

        if args.emit_lv2:
            lv2_dir = Path(args.emit_lv2)
            has_ui = bool(args.lv2_ui_binary)
            mpath = lv2_dir / "manifest.ttl"
            checked_files.append(mpath)
            diff = _diff_against_disk(
                mpath,
                emit_lv2_manifest(manifest, args.lv2_binary, ui_binary_name=args.lv2_ui_binary),
            )
            if diff is not None:
                mismatches.append(diff)
            for idx, p in enumerate(manifest["plugins"]):
                ttl_p = lv2_dir / _ttl_filename(p, idx)
                checked_files.append(ttl_p)
                diff = _diff_against_disk(ttl_p, emit_lv2_plugin_ttl(p, has_ui=has_ui))
                if diff is not None:
                    mismatches.append(diff)

        if args.emit_wam2:
            out_root = Path(args.emit_wam2)
            for pidx, p in enumerate(manifest["plugins"]):
                slug = p["id"].rsplit(".", 1)[-1]
                pdir = out_root / slug
                desc = emit_wam2_descriptor(p)
                meta = _wam2_meta_dict(pidx, p, desc)
                for fname, expected in (
                    ("descriptor.json", json.dumps(desc, indent=2) + "\n"),
                    ("plugin-meta.json", json.dumps(meta, indent=2) + "\n"),
                ):
                    fp = pdir / fname
                    checked_files.append(fp)
                    diff = _diff_against_disk(fp, expected)
                    if diff is not None:
                        mismatches.append(diff)

        if args.emit_presets:
            for fp, expected in _render_bdsp_preset_files(manifest, Path(args.emit_presets)):
                checked_files.append(fp)
                diff = _diff_against_disk(fp, expected)
                if diff is not None:
                    mismatches.append(diff)

        if mismatches:
            print(
                f"ERROR: --check failed for {args.manifest} ({len(mismatches)} file(s) out of date):",
                file=sys.stderr,
            )
            for m in mismatches:
                print(m, file=sys.stderr)
            return 1

        total_params = sum(len(p["params"]) for p in manifest["plugins"])
        extra = f", {len(checked_files)} generated file(s) up to date" if checked_files else ""
        print(
            f"[OK] Manifest valid: {args.manifest} "
            f"({len(manifest['plugins'])} plugin(s), {total_params} param(s){extra})"
        )
        return 0

    if args.emit_c_header:
        out_p = Path(args.emit_c_header)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(emit_c_header(manifest), encoding="utf-8")
        print(f"[OK] Generated C profile header -> {out_p} ({len(manifest['plugins'])} plugin(s))")

    if args.emit_lv2:
        lv2_dir = Path(args.emit_lv2)
        lv2_dir.mkdir(parents=True, exist_ok=True)
        has_ui = bool(args.lv2_ui_binary)
        (lv2_dir / "manifest.ttl").write_text(
            emit_lv2_manifest(manifest, args.lv2_binary, ui_binary_name=args.lv2_ui_binary),
            encoding="utf-8",
        )
        for idx, p in enumerate(manifest["plugins"]):
            ttl = _ttl_filename(p, idx)
            (lv2_dir / ttl).write_text(emit_lv2_plugin_ttl(p, has_ui=has_ui), encoding="utf-8")
        print(f"[OK] Generated LV2 TTLs -> {lv2_dir} ({len(manifest['plugins'])} plugin(s))")

    if args.emit_wam2:
        emit_wam2_bundle(manifest, Path(args.emit_wam2), args.wasm)
        print(f"[OK] Generated WAM 2.0 bundle(s) -> {args.emit_wam2} ({len(manifest['plugins'])} plugin(s))")

    if args.emit_presets:
        n = emit_bdsp_presets(manifest, Path(args.emit_presets))
        if n > 0:
            print(f"[OK] Generated {n} .bdsp-preset factory file(s) -> {args.emit_presets}")

    return 0


if __name__ == "__main__":
    sys.exit(main())

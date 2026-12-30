#!/usr/bin/env python3
"""
Blood DSP — Rack table generator.

Single source of truth for everything in `examples/rack` that mirrors the design data:

  docs/design/rack/rack_catalogue.json   module types, controls, jacks, default rack and patch
  docs/design/rack/ClassicRack.dc.html   panel layout data of the mock-up (KN, JK, SG, TG, ST)
                                         (modules added after the mock-up carry their layout in the
                                         catalogue instead: `xy` / `w` on controls, `cell` on jacks)
  docs/design/rack/modules-*.md          which knobs are "stepped knobs" (Controls tables)

Outputs (all checked in):

  examples/rack/tables.blood     data tables + index constants   (namespace example.rack.tables)
  examples/rack/registry.blood   state struct + dispatcher        (namespace example.rack.registry)
  examples/rack/plugin.json      the "params" array is replaced; every other key is kept
  examples/rack/modules/mod_<id>.blood   a compiling stub, ONLY when the file does not exist yet

Usage:
  python3 tools/gen_rack_tables.py           write the files
  python3 tools/gen_rack_tables.py --check   exit 1 when a generated file is out of date

The script cross-checks the three sources against each other (ids, ranges, defaults, jack
lists) and refuses to write anything when they disagree.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DESIGN = ROOT / "docs" / "design" / "rack"
CATALOGUE = DESIGN / "rack_catalogue.json"
MOCKUP = DESIGN / "ClassicRack.dc.html"
SPECS = [DESIGN / "modules-core.md", DESIGN / "modules-extended.md", DESIGN / "modules-additions.md",
         DESIGN / "modules-additions-2.md"]
OUT_DIR = ROOT / "examples" / "rack"
MOD_DIR = OUT_DIR / "modules"

# Engine capacity limits (fixed-size arrays in `engine.blood`; array lengths must be literals).
MAX_MODS = 64
MAX_INS = 192
MAX_OUTS = 192
MAX_MOD_CTL = 16
MAX_MOD_IN = 8
MAX_MOD_OUT = 8
MAX_MOD_TRACE = 4
MAX_TRACES = 64

# Host parameter layout: transport first (so that growing the catalogue never moves it),
# then one parameter per control in catalogue order.
P_TEMPO = 0
P_RUN = 1
CTL_PARAM_BASE = 2

# Trace channels per module type (io.trace[0..n]). Default: 1 when the module has a display.
# Overrides follow the "Display" sections of the module specs:
#   ar  three channels (SAW, PULSE, TRI): the UI picks the one feeding the oldest cable
#   mh  four stacked traces (OUT 1..4)
#   ve, ox, ti, mu, sq  draw a computed picture, not a recorded waveform
#   vm, eu, sr, ca  draw text, dots or bars from display() only
#   lz      X and Z for the phase plot
TRACE_CHANNELS = {"ar": 3, "mh": 4, "ve": 0, "ox": 0, "ti": 0, "mu": 0, "sq": 0, "vm": 0, "eu": 0,
                  "sr": 0, "ca": 0, "lz": 2}

KIND_KNOB, KIND_STEPPED, KIND_SELECTOR, KIND_STEPPER, KIND_TOGGLE = 0, 1, 2, 3, 4
KIND_NAMES = ["knob", "stepped knob", "selector", "stepper", "toggle"]
SIGNALS = ["audio", "pitch", "cv", "gate", "clock"]          # index = signal type code
SIG_LETTER = {"a": 0, "p": 1, "m": 2, "g": 3, "c": 4}
FINISHES = ["aluminium", "black", "cream", "blue", "mustard"]
FLAG_ACCENT, FLAG_BIG, FLAG_NARROW, FLAG_TRIMMER = 1, 2, 4, 8
FLAG_LETTER = {"g": FLAG_ACCENT, "b": FLAG_BIG, "n": FLAG_NARROW, "t": FLAG_TRIMMER}

SPEC_FILE_OF = {}  # module id -> (spec file name, blood name)


class GenError(Exception):
    pass


# ---------------------------------------------------------------------------------------------
# Mock-up parsing: a small reader for the JS array literals of the component class
# ---------------------------------------------------------------------------------------------

def _js_block(src: str, name: str) -> str:
    """Text of `  NAME = <array literal>;` (the literal only)."""
    m = re.search(r"^\s*" + re.escape(name) + r"\s*=\s*\[", src, re.M)
    if not m:
        raise GenError(f"mock-up: `{name} = [` not found")
    i = m.end() - 1
    depth = 0
    quote = None
    j = i
    while j < len(src):
        ch = src[j]
        if quote:
            if ch == "\\":
                j += 2
                continue
            if ch == quote:
                quote = None
        elif ch in "'\"":
            quote = ch
        elif ch == "[":
            depth += 1
        elif ch == "]":
            depth -= 1
            if depth == 0:
                return src[i : j + 1]
        j += 1
    raise GenError(f"mock-up: unterminated array `{name}`")


def _js_parse(text: str, env: dict):
    """Parses a JS array literal of strings, numbers, nested arrays and `this.NAME` references."""
    pos = 0

    def ws():
        nonlocal pos
        while pos < len(text) and text[pos] in " \t\r\n":
            pos += 1

    def value():
        nonlocal pos
        ws()
        ch = text[pos]
        if ch == "[":
            pos += 1
            out = []
            while True:
                ws()
                if text[pos] == "]":
                    pos += 1
                    return out
                out.append(value())
                ws()
                if text[pos] == ",":
                    pos += 1
        if ch in "'\"":
            q = ch
            pos += 1
            buf = []
            while text[pos] != q:
                if text[pos] == "\\":
                    pos += 1
                buf.append(text[pos])
                pos += 1
            pos += 1
            return "".join(buf)
        m = re.match(r"-?\d+(\.\d+)?", text[pos:])
        if m:
            pos += m.end()
            s = m.group(0)
            return float(s) if "." in s else int(s)
        m = re.match(r"this\.([A-Z]+)", text[pos:])
        if m:
            pos += m.end()
            return env[m.group(1)]
        raise GenError(f"mock-up: cannot parse JS near `{text[pos:pos + 40]}`")

    return value()


def read_mockup() -> dict:
    src = MOCKUP.read_text(encoding="utf-8")
    env = {}
    for name in ("RNG", "ENG", "ENGC", "SCN"):
        env[name] = _js_parse(_js_block(src, name), env)
    kn = _js_parse(_js_block(src, "KN"), env)
    jk = _js_parse(_js_block(src, "JK"), env)
    sg = _js_parse(_js_block(src, "SG"), env)
    st = _js_parse(_js_block(src, "ST"), env)
    # TG ends with a spread expression that generates the eight DRIP gate toggles:
    #   ...[1, 1, 1, 0, 1, 1, 0, 1].map((on, i) => ['sq.g' + i, 10 + i * 26, 96, '', on, 'GATE ' + (i + 1)])
    tg_text = _js_block(src, "TG")
    cut = tg_text.find("...[")
    if cut < 0:
        raise GenError("mock-up: the DRIP gate spread in TG was not found; update read_mockup()")
    spread = re.match(
        r"\.\.\.\[([0-9, ]+)\]\.map\(\(on, i\) => \['sq\.g' \+ i, 10 \+ i \* 26, 96, '', on, 'GATE ' \+ \(i \+ 1\)\]\)\]",
        tg_text[cut:],
    )
    if not spread:
        raise GenError("mock-up: the DRIP gate spread in TG changed shape; update read_mockup()")
    tg = _js_parse(tg_text[:cut].rstrip().rstrip(",") + "]", env)
    for i, on in enumerate(int(x) for x in spread.group(1).split(",")):
        tg.append([f"sq.g{i}", 10 + i * 26, 96, "", on, f"GATE {i + 1}"])
    # MUTATION bit lamps are drawn by renderVals(), not listed in TG:
    #   togs.push({ x: R.mu.x + 10 + i * 26, y: R.mu.y + 96, label: '' ... })   for i in 0..7
    if "R.mu.x + 10 + i * 26, y: R.mu.y + 96" not in src:
        raise GenError("mock-up: the MUTATION bit lamp rule changed; update read_mockup()")
    for i in range(8):
        tg.append([f"mu.bit{i + 1}", 10 + i * 26, 96, "", None, f"BIT {i + 1}"])
    return {"KN": kn, "JK": jk, "SG": sg, "TG": tg, "ST": st}


# ---------------------------------------------------------------------------------------------
# Spec parsing: stepped knobs and the section title of every module
# ---------------------------------------------------------------------------------------------

def read_specs() -> tuple[set, dict]:
    stepped = set()
    listed = {}
    for path in SPECS:
        section = None
        for line in path.read_text(encoding="utf-8").splitlines():
            m = re.match(r"^## (.+?) · ", line)
            if m:
                section = m.group(1)
                continue
            m = re.match(r"^(?:Classic name: .* · )?HP: \d+ · Category: .* · (?:Mock-up|Catalogue) id: `([a-z0-9]+)`", line)
            if m and section:
                SPEC_FILE_OF[m.group(1)] = (path.name, section)
                continue
            m = re.match(r"^\| `([a-z0-9]+\.[a-z0-9]+)` \| [^|]* \| ([^|]+) \|", line)
            if m:
                kind = m.group(2).strip()
                if kind.startswith("stepped knob"):
                    stepped.add(m.group(1))
                if kind.split(" (")[0] in ("knob", "stepped knob", "selector", "stepper", "toggle"):
                    listed[m.group(1)] = kind
    return stepped, listed


# ---------------------------------------------------------------------------------------------
# Model
# ---------------------------------------------------------------------------------------------

def build_model() -> dict:
    cat = json.loads(CATALOGUE.read_text(encoding="utf-8"))
    mock = read_mockup()
    stepped, spec_controls = read_specs()

    kn = {r[0]: r for r in mock["KN"]}
    jk = {}
    for r in mock["JK"]:
        jk[(r[0], r[4])] = r          # control ids and jack ids are separate; so are in/out
    sg = {r[0]: r for r in mock["SG"]}
    tg = {r[0]: r for r in mock["TG"]}
    st = {r[0]: r for r in mock["ST"]}
    cat_labels = {c["label"]: c["id"] for c in cat["categories"]}
    cat_ids = [c["id"] for c in cat["categories"]]

    mods, ctls, ins, outs, options = [], [], [], [], []
    errors = []
    seen_layout = set()
    for mi, m in enumerate(cat["modules"]):
        mid = m["id"]
        if mid not in SPEC_FILE_OF:
            errors.append(f"{mid}: no spec section found in modules-*.md")
        mod = {
            "idx": mi, "id": mid, "name": m["name"]["classic"], "blood": m["name"]["blood"],
            "sub": m["subtitle"]["classic"], "hp": m["hp"],
            "cat": cat_ids.index(cat_labels[m["category"]]),
            "finish": FINISHES.index(m["classicFinish"]), "display": bool(m["hasDisplay"]),
            "ctl0": len(ctls), "in0": len(ins), "out0": len(outs),
            "purpose": m["purpose"], "tags": " ".join(m.get("tags", [])), "ctls": [], "ins": [], "outs": [],
        }
        for c in m["controls"]:
            cid = f"{mid}.{c['id']}"
            kind_name = c["kind"]
            lay = {"x": 0.0, "y": 0.0, "w": 0.0, "tx": 0.0, "ty": 0.0, "tw": 0.0, "prefix": "", "flags": 0}
            panel_label = c.get("labelClassic", c["label"])
            if kind_name == "knob":
                kind = KIND_STEPPED if cid in stepped else KIND_KNOB
                if "xy" in c:      # layout carried by the catalogue (module not in the mock-up)
                    r = [cid, c["label"], c["xy"][0], c["xy"][1], c["min"], c["max"], c["default"], c["unit"],
                         c.get("flags", "") + ("t" if c.get("trimmer") else "")]
                else:
                    r = kn.get(cid)
                if not r:
                    errors.append(f"{cid}: knob missing from the mock-up KN table")
                    continue
                if [r[4], r[5], r[6]] != [c["min"], c["max"], c["default"]] or r[7] != c["unit"] or r[1] != c["label"]:
                    errors.append(f"{cid}: catalogue {c['label']} {c['min']}..{c['max']} def {c['default']} '{c['unit']}' != mock-up {r[1:8]}")
                lay["x"], lay["y"] = float(r[2]), float(r[3])
                for ch in (r[8] if len(r) > 8 else ""):
                    lay["flags"] |= FLAG_LETTER[ch]
                if bool(c.get("trimmer")) != bool(lay["flags"] & FLAG_TRIMMER):
                    errors.append(f"{cid}: trimmer flag differs between catalogue and mock-up")
            elif kind_name == "selector":
                kind = KIND_SELECTOR
                r = [cid, c["xy"][1], c["w"], c["options"]] if "xy" in c else sg.get(cid)
                if not r:
                    errors.append(f"{cid}: selector missing from the mock-up SG table")
                    continue
                if r[3] != c["options"]:
                    errors.append(f"{cid}: selector options differ: {c['options']} != {r[3]}")
                lay["y"], lay["w"] = float(r[1]), float(r[2])
            elif kind_name == "stepper":
                kind = KIND_STEPPER
                r = st.get(cid)
                if not r:
                    errors.append(f"{cid}: stepper missing from the mock-up ST table")
                    continue
                if r[8] != c["options"] or r[9] != c["default"]:
                    errors.append(f"{cid}: stepper options/default differ from the mock-up")
                lay["x"], lay["w"], lay["y"] = float(r[1]), float(r[2]), float(r[3])
                lay["tx"], lay["tw"], lay["ty"], lay["prefix"] = float(r[4]), float(r[5]), float(r[6]), r[7]
            elif kind_name == "toggle":
                kind = KIND_TOGGLE
                r = [cid, c["xy"][0], c["xy"][1], c["label"], c["default"], c["label"]] if "xy" in c else tg.get(cid)
                if not r:
                    errors.append(f"{cid}: toggle missing from the mock-up TG table")
                    continue
                mock_default = r[4] if len(r) > 4 else 0
                if mock_default is not None and int(bool(mock_default)) != c["default"]:
                    errors.append(f"{cid}: toggle default differs from the mock-up")
                lay["x"], lay["y"] = float(r[1]), float(r[2])
                panel_label = r[3]          # '' for lamp rows (DRIP gates, MUTATION bits)
            else:
                errors.append(f"{cid}: unknown control kind {kind_name}")
                continue
            seen_layout.add(cid)
            spec_kind = spec_controls.get(cid)
            if spec_kind is None and not cid.startswith("mu.bit"):
                errors.append(f"{cid}: not listed in a Controls table of the specs")
            opts = c.get("optionsClassic") or c.get("options") or []
            ctl = {
                "idx": len(ctls), "mod": mi, "id": c["id"], "full": cid, "name": c.get("labelClassic", c["label"]),
                "label": panel_label, "kind": kind, "min": c["min"], "max": c["max"], "def": c["default"],
                "unit": c["unit"], "opt0": len(options), "nopt": len(opts), **lay,
            }
            if kind in (KIND_SELECTOR, KIND_STEPPER) and len(opts) != c["max"] - c["min"] + 1:
                errors.append(f"{cid}: {len(opts)} options for range {c['min']}..{c['max']}")
            options.extend(opts)
            ctls.append(ctl)
            mod["ctls"].append(ctl)
        for direction, src, dst, key in (("i", m["inputs"], ins, "ins"), ("o", m["outputs"], outs, "outs")):
            for j in src:
                jid = f"{mid}.{j['id']}"
                r = [jid, j["label"], j["cell"][0], j["cell"][1], direction] if "cell" in j else jk.get((jid, direction))
                if not r:
                    errors.append(f"{jid}: {'input' if direction == 'i' else 'output'} jack missing from the mock-up JK table")
                    continue
                if r[1] != j["label"]:
                    errors.append(f"{jid}: jack label differs: {j['label']} != {r[1]}")
                if len(r) > 5 and SIGNALS[SIG_LETTER[r[5]]] != j["signal"]:
                    errors.append(f"{jid}: signal differs: {j['signal']} != {r[5]}")
                jack = {
                    "idx": len(dst), "mod": mi, "id": j["id"], "full": jid, "label": j["label"],
                    "col": float(r[2]), "row": float(r[3]), "sig": SIGNALS.index(j["signal"]),
                }
                dst.append(jack)
                mod[key].append(jack)
        nt = TRACE_CHANNELS.get(mid, 1 if mod["display"] else 0)
        mod["ntrace"] = nt
        mods.append(mod)

    # anything in the mock-up that the catalogue does not know (header knobs excepted)
    for cid in list(kn) + list(sg) + list(tg) + list(st):
        if cid.startswith("hd."):
            continue
        if cid not in seen_layout:
            errors.append(f"{cid}: in the mock-up but not in the catalogue")
    n_jacks = sum(1 for (jid, _d) in jk)
    n_cat = sum(1 for m in cat["modules"] for j in m["inputs"] + m["outputs"] if "cell" not in j)
    if n_jacks != n_cat:
        errors.append(f"mock-up has {n_jacks} jacks, catalogue has {n_cat} without a layout of their own")

    t0 = 0
    for mod in mods:
        mod["trace0"] = t0
        t0 += mod["ntrace"]
        if len(mod["ctls"]) > MAX_MOD_CTL or len(mod["ins"]) > MAX_MOD_IN or len(mod["outs"]) > MAX_MOD_OUT or mod["ntrace"] > MAX_MOD_TRACE:
            errors.append(f"{mod['id']}: exceeds the per-module Io capacity of engine.blood")
    if len(mods) > MAX_MODS or len(ins) > MAX_INS or len(outs) > MAX_OUTS or t0 > MAX_TRACES:
        errors.append("catalogue exceeds the Plan capacity of engine.blood (raise MAX_* in both places)")

    by_id = {m["id"]: m for m in mods}
    out_by = {j["full"]: j for j in outs}
    in_by = {j["full"]: j for j in ins}
    rack = []
    for r in cat["defaultRack"]:
        rack.append((by_id[r["moduleId"]]["idx"], r["row"], r["hpStart"]))
    if sorted(x[0] for x in rack) != sorted(m["idx"] for m in mods if cat["modules"][m["idx"]]["mountedByDefault"]):
        errors.append("defaultRack and mountedByDefault disagree")
    cables = []
    for c in cat["defaultPatch"]:
        if c["from"] not in out_by or c["to"] not in in_by:
            errors.append(f"default cable {c['from']}>{c['to']}: unknown jack")
            continue
        cables.append((out_by[c["from"]]["idx"], in_by[c["to"]]["idx"]))

    hd = {r[0]: r for r in mock["KN"] if r[0].startswith("hd.")}
    for need in ("hd.bpm", "hd.op", "hd.slack"):
        if need not in hd:
            errors.append(f"{need}: header knob missing from the mock-up")
    if errors:
        raise GenError("design sources disagree:\n  - " + "\n  - ".join(errors))

    return {
        "mods": mods, "ctls": ctls, "ins": ins, "outs": outs, "options": options,
        "rack": rack, "cables": cables, "ntraces": t0, "hd": hd,
        "categories": cat["categories"], "hp_px": cat["hpPx"], "row_hp": cat["rowHp"], "rows": cat["rows"],
    }


# ---------------------------------------------------------------------------------------------
# Blood emitters
# ---------------------------------------------------------------------------------------------

def bstr(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("$", "$$") + '"'


def f32(x) -> str:
    v = float(x)
    s = repr(v)
    if "e" in s or "E" in s:
        s = f"{v:.6f}"
    return s + "f32"


def arr(name: str, ty: str, items: list, per_line: int = 12, doc: str = "") -> str:
    n = len(items)
    out = []
    if doc:
        out.append(f"/// {doc}")
    if n == 0:
        raise GenError(f"{name}: empty table")
    out.append(f"pub const {name}: [{ty}; {n}] = [")
    for i in range(0, n, per_line):
        out.append("    " + ", ".join(items[i : i + per_line]) + ",")
    out.append("]")
    return "\n".join(out)


HEADER = """// GENERATED FILE — DO NOT EDIT.
// Written by `tools/gen_rack_tables.py` (run `just rack-tables`) from
//   docs/design/rack/rack_catalogue.json, docs/design/rack/ClassicRack.dc.html, docs/design/rack/modules-*.md
// Edit those sources or the generator, then regenerate. `just rack-tables-check` fails when this file is stale.
"""


def const_name(s: str) -> str:
    return re.sub(r"[^A-Z0-9]", "_", s.upper())


def emit_tables(md: dict) -> str:
    mods, ctls, ins, outs = md["mods"], md["ctls"], md["ins"], md["outs"]
    o = [HEADER, "namespace example.rack.tables", ""]
    o.append("// Catalogue data for the `classic` skin: module types, controls, jacks, panel layout,")
    o.append("// default rack and default patch. Indices are stable: module type = catalogue order,")
    o.append("// controls / inputs / outputs = catalogue order inside their module.")
    o.append("")
    o.append(f"pub const MOD_COUNT: u64 = {len(mods)}u64")
    o.append(f"pub const CTL_COUNT: u64 = {len(ctls)}u64")
    o.append(f"pub const IN_COUNT: u64 = {len(ins)}u64")
    o.append(f"pub const OUT_COUNT: u64 = {len(outs)}u64")
    o.append(f"pub const TRACE_COUNT: u64 = {md['ntraces']}u64")
    o.append(f"pub const OPTION_COUNT: u64 = {len(md['options'])}u64")
    o.append("")
    o.append("// Host parameters: transport first, then one per control (param id = CTL_PARAM_BASE + control index).")
    o.append(f"pub const PARAM_COUNT: u32 = {CTL_PARAM_BASE + len(ctls)}u32")
    o.append(f"pub const P_TEMPO: u32 = {P_TEMPO}u32")
    o.append(f"pub const P_RUN: u32 = {P_RUN}u32")
    o.append(f"pub const CTL_PARAM_BASE: u32 = {CTL_PARAM_BASE}u32")
    hd = md["hd"]
    o.append(f"pub const TEMPO_MIN: f32 = {f32(hd['hd.bpm'][4])}")
    o.append(f"pub const TEMPO_MAX: f32 = {f32(hd['hd.bpm'][5])}")
    o.append(f"pub const TEMPO_DEFAULT: f32 = {f32(hd['hd.bpm'][6])}")
    o.append(f"pub const CABLE_OPACITY_MIN: f32 = {f32(hd['hd.op'][4])}")
    o.append(f"pub const CABLE_OPACITY_MAX: f32 = {f32(hd['hd.op'][5])}")
    o.append(f"pub const CABLE_OPACITY_DEFAULT: f32 = {f32(hd['hd.op'][6])}")
    o.append(f"pub const SLACK_MIN: f32 = {f32(hd['hd.slack'][4])}")
    o.append(f"pub const SLACK_MAX: f32 = {f32(hd['hd.slack'][5])}")
    o.append(f"pub const SLACK_DEFAULT: f32 = {f32(hd['hd.slack'][6])}")
    o.append("")
    o.append("// Rack frame (rack-system.md section 4.1)")
    o.append(f"pub const HP_PX: f32 = {f32(md['hp_px'])}")
    o.append(f"pub const ROW_HP: u64 = {md['row_hp']}u64")
    o.append(f"pub const ROW_COUNT: u64 = {md['rows']}u64")
    o.append("")
    o.append("// Control kinds (CTL_KIND)")
    for i, n in enumerate(KIND_NAMES):
        o.append(f"pub const KIND_{const_name(n).replace('STEPPED_KNOB', 'STEPPED')}: u8 = {i}u8")
    o.append("")
    o.append("// Knob flags (CTL_FLAGS): accent colour, big (46 px), narrow cell (42 px), trimmer (24 px)")
    o.append(f"pub const FLAG_ACCENT: u8 = {FLAG_ACCENT}u8")
    o.append(f"pub const FLAG_BIG: u8 = {FLAG_BIG}u8")
    o.append(f"pub const FLAG_NARROW: u8 = {FLAG_NARROW}u8")
    o.append(f"pub const FLAG_TRIMMER: u8 = {FLAG_TRIMMER}u8")
    o.append("")
    o.append("// Jack signal types (IN_SIG / OUT_SIG): they colour cables and nothing else")
    for i, n in enumerate(SIGNALS):
        o.append(f"pub const SIG_{n.upper()}: u8 = {i}u8")
    o.append("")
    o.append("// Classic panel finishes (MOD_FINISH)")
    for i, n in enumerate(FINISHES):
        o.append(f"pub const FINISH_{n.upper()}: u8 = {i}u8")
    o.append("")
    o.append("// Module type indices")
    for m in mods:
        o.append(f"pub const M_{const_name(m['id'])}: u64 = {m['idx']}u64    // {m['name']} ({m['blood']})")
    o.append("")

    o.append("// ── Modules (index = module type) ───────────────────────────────────────────────")
    o.append(arr("MOD_ID", "str", [bstr(m["id"]) for m in mods], doc="Type id, also the instance id in version 1."))
    o.append(arr("MOD_NAME", "str", [bstr(m["name"]) for m in mods], 6, doc="Classic skin name."))
    o.append(arr("MOD_SUBTITLE", "str", [bstr(m["sub"]) for m in mods], 4, doc="Classic skin subtitle."))
    o.append(arr("MOD_SUBTITLE_UPPER", "str", [bstr(m["sub"].upper()) for m in mods], 4, doc="Subtitle as printed on the panel (upper case)."))
    o.append(arr("MOD_TAGS", "str", [bstr(m["tags"]) for m in mods], 3, doc="Search tags of the module picker."))
    o.append(arr("MOD_HP", "u8", [f"{m['hp']}u8" for m in mods], 19))
    o.append(arr("MOD_CATEGORY", "u8", [f"{m['cat']}u8" for m in mods], 19, doc="Index into CATEGORY_ID / CATEGORY_LABEL."))
    o.append(arr("MOD_FINISH", "u8", [f"{m['finish']}u8" for m in mods], 19))
    o.append(arr("MOD_HAS_DISPLAY", "bool", ["true" if m["display"] else "false" for m in mods], 10))
    o.append(arr("MOD_CTL0", "u16", [f"{m['ctl0']}u16" for m in mods], 13, doc="First global control index."))
    o.append(arr("MOD_NCTL", "u8", [f"{len(m['ctls'])}u8" for m in mods], 19))
    o.append(arr("MOD_IN0", "u16", [f"{m['in0']}u16" for m in mods], 13, doc="First global input index."))
    o.append(arr("MOD_NIN", "u8", [f"{len(m['ins'])}u8" for m in mods], 19))
    o.append(arr("MOD_OUT0", "u16", [f"{m['out0']}u16" for m in mods], 13, doc="First global output index."))
    o.append(arr("MOD_NOUT", "u8", [f"{len(m['outs'])}u8" for m in mods], 19))
    o.append(arr("MOD_TRACE0", "u16", [f"{m['trace0']}u16" for m in mods], 13, doc="First global trace ring index."))
    o.append(arr("MOD_NTRACE", "u8", [f"{m['ntrace']}u8" for m in mods], 19, doc="Trace channels (io.trace[0..n])."))
    o.append(arr("CATEGORY_ID", "str", [bstr(c["id"]) for c in md["categories"]], 9))
    o.append(arr("CATEGORY_LABEL", "str", [bstr(c["label"]) for c in md["categories"]], 5))
    o.append("")

    o.append("// ── Controls (global index; host parameter id = CTL_PARAM_BASE + index) ─────────")
    o.append(arr("CTL_MOD", "u8", [f"{c['mod']}u8" for c in ctls], 20))
    o.append(arr("CTL_ID", "str", [bstr(c["id"]) for c in ctls], 10, doc="Control id without the module prefix."))
    o.append(arr("CTL_NAME", "str", [bstr(c["name"]) for c in ctls], 8, doc="Spoken name (status line, host parameter name)."))
    o.append(arr("CTL_LABEL", "str", [bstr(c["label"]) for c in ctls], 8, doc="Text printed on the panel; empty for lamp rows."))
    o.append(arr("CTL_KIND", "u8", [f"{c['kind']}u8" for c in ctls], 20))
    o.append(arr("CTL_MIN", "f32", [f32(c["min"]) for c in ctls], 10))
    o.append(arr("CTL_MAX", "f32", [f32(c["max"]) for c in ctls], 10))
    o.append(arr("CTL_DEFAULT", "f32", [f32(c["def"]) for c in ctls], 10))
    o.append(arr("CTL_UNIT", "str", [bstr(c["unit"]) for c in ctls], 14))
    o.append(arr("CTL_FLAGS", "u8", [f"{c['flags']}u8" for c in ctls], 20))
    o.append(arr("CTL_OPT0", "u16", [f"{c['opt0']}u16" for c in ctls], 14, doc="First entry in OPTION_TEXT (selectors, steppers, toggles)."))
    o.append(arr("CTL_NOPT", "u8", [f"{c['nopt']}u8" for c in ctls], 20))
    o.append(arr("OPTION_TEXT", "str", [bstr(x) for x in md["options"]], 8))
    o.append("")
    o.append("// Panel layout, relative to the module origin (mock-up tables KN, SG, TG, ST):")
    o.append("//   knob      X = centre x, Y = cell top")
    o.append("//   selector  Y = row top, W = button width (buttons start at x 8, 4 px apart)")
    o.append("//   toggle    X, Y = top-left of the 22 px lamp")
    o.append("//   stepper   X = minus button x, W = plus button x, Y = button top; TX, TY, TW = tag text box")
    o.append(arr("CTL_X", "f32", [f32(c["x"]) for c in ctls], 10))
    o.append(arr("CTL_Y", "f32", [f32(c["y"]) for c in ctls], 10))
    o.append(arr("CTL_W", "f32", [f32(c["w"]) for c in ctls], 10))
    o.append(arr("CTL_TX", "f32", [f32(c["tx"]) for c in ctls], 10))
    o.append(arr("CTL_TY", "f32", [f32(c["ty"]) for c in ctls], 10))
    o.append(arr("CTL_TW", "f32", [f32(c["tw"]) for c in ctls], 10))
    o.append(arr("CTL_TAG_PREFIX", "str", [bstr(c["prefix"]) for c in ctls], 14))
    o.append("")

    o.append("// ── Jacks (inputs and outputs have separate global index spaces) ────────────────")
    for tag, lst in (("IN", ins), ("OUT", outs)):
        o.append(arr(f"{tag}_MOD", "u8", [f"{j['mod']}u8" for j in lst], 20))
        o.append(arr(f"{tag}_ID", "str", [bstr(j["id"]) for j in lst], 10))
        o.append(arr(f"{tag}_LABEL", "str", [bstr(j["label"]) for j in lst], 10))
        o.append(arr(f"{tag}_COL", "f32", [f32(j["col"]) for j in lst], 12, doc="Jack column (mock-up JK table)."))
        o.append(arr(f"{tag}_ROW", "f32", [f32(j["row"]) for j in lst], 12, doc="Jack row: 0 and 1 are the bottom pair, negative rows stack upward."))
        o.append(arr(f"{tag}_SIG", "u8", [f"{j['sig']}u8" for j in lst], 20))
    o.append("")

    o.append("// ── Default rack and default patch (rack-system.md sections 4.4 and 13.5) ───────")
    o.append(f"pub const DEFAULT_RACK_COUNT: u64 = {len(md['rack'])}u64")
    o.append(arr("DEFAULT_RACK_MOD", "u8", [f"{r[0]}u8" for r in md["rack"]], 14))
    o.append(arr("DEFAULT_RACK_ROW", "u8", [f"{r[1]}u8" for r in md["rack"]], 14))
    o.append(arr("DEFAULT_RACK_HP0", "u8", [f"{r[2]}u8" for r in md["rack"]], 14))
    o.append(f"pub const DEFAULT_CABLE_COUNT: u64 = {len(md['cables'])}u64")
    o.append(arr("DEFAULT_CABLE_FROM", "u16", [f"{c[0]}u16" for c in md["cables"]], 12, doc="Global output index."))
    o.append(arr("DEFAULT_CABLE_TO", "u16", [f"{c[1]}u16" for c in md["cables"]], 12, doc="Global input index."))
    o.append("")

    o.append("// ── Per-module local indices for `io.k` / `io.u`, `io.v` and `io.o` ─────────────")
    for m in mods:
        if not (m["ctls"] or m["ins"] or m["outs"]):
            continue
        p = const_name(m["id"])
        o.append(f"// {m['id']} · {m['name']} ({m['blood']})")
        for i, c in enumerate(m["ctls"]):
            o.append(f"pub const {p}_K_{const_name(c['id'])}: u64 = {i}u64")
        for i, j in enumerate(m["ins"]):
            o.append(f"pub const {p}_IN_{const_name(j['id'])}: u64 = {i}u64")
        for i, j in enumerate(m["outs"]):
            o.append(f"pub const {p}_OUT_{const_name(j['id'])}: u64 = {i}u64")
    o.append("")
    return "\n".join(o)


def emit_registry(md: dict) -> str:
    mods = md["mods"]
    o = [HEADER, "namespace example.rack.registry", ""]
    o.append("// One state per module type (version 1 mounts at most one instance per type) and the")
    o.append("// dispatcher the engine uses. Every module file `modules/mod_<id>.blood` provides the")
    o.append("// same four functions; the contract is documented at the top of `engine.blood`.")
    o.append("")
    o.append("pub struct Modules {")
    for m in mods:
        o.append(f"    pub {m['id']}: example.rack.mod_{m['id']}.State")
    o.append("}")
    o.append("")
    o.append("/// Allocates every module state for `sample_rate`. Off the audio thread only.")
    o.append("pub fn Modules.new(sample_rate: f64) -> Modules {")
    o.append("    Modules {")
    for m in mods:
        o.append(f"        {m['id']}: example.rack.mod_{m['id']}.State.new(sample_rate)")
    o.append("    }")
    o.append("}")
    o.append("")
    o.append("/// Returns module `ty` to its initial state and re-seeds its random generators. RT-safe.")
    o.append("pub fn Modules.reset(mut m: Modules, ty: u64, seed: u32) {")
    o.append("    match ty {")
    for m in mods:
        o.append(f"        {m['idx']}u64 => m.{m['id']}.reset(seed)")
    o.append("        _ => {}")
    o.append("    }")
    o.append("}")
    o.append("")
    o.append("/// Advances module `ty` by one sample. RT-safe.")
    o.append("pub fn Modules.step(mut m: Modules, ty: u64, mut io: example.rack.engine.Io) {")
    o.append("    match ty {")
    for m in mods:
        o.append(f"        {m['idx']}u64 => m.{m['id']}.step(mut io)")
    o.append("        _ => {}")
    o.append("    }")
    o.append("}")
    o.append("")
    o.append("/// Display state of module `ty` (four slots, meaning defined by the module). RT-safe.")
    o.append("pub fn Modules.display(m: Modules, ty: u64) -> [f32; 4] {")
    o.append("    match ty {")
    for m in mods:
        o.append(f"        {m['idx']}u64 => m.{m['id']}.display()")
    o.append("        _ => [0.0f32; 4]")
    o.append("    }")
    o.append("}")
    o.append("")
    return "\n".join(o)


def fmt_num(x) -> str:
    return str(int(x)) if float(x) == int(x) else str(x)


def emit_stub(m: dict) -> str:
    spec_file, section = SPEC_FILE_OF[m["id"]]
    p = const_name(m["id"])
    o = [f"namespace example.rack.mod_{m['id']}", ""]
    o.append(f"// {m['name']} ({m['blood']}) · {m['sub']}")
    o.append(f"// {m['purpose']}")
    o.append("//")
    o.append(f"// TODO(spec: docs/design/rack/{spec_file} § {section})")
    o.append("// STUB: compiles, has the final signature, writes 0 V to every output.")
    o.append("// Module contract: header of `examples/rack/engine.blood`. Shared DSP helpers: `examples/rack/dsp.blood`.")
    o.append(f"// Tests for this module go in `examples/rack/modules/mod_{m['id']}_tests.blood`.")
    o.append("//")
    o.append("// Index constants live in `example.rack.tables`:")
    if m["ctls"]:
        o.append("//   controls  io.k[..] panel value (smoothed for knobs), io.u[..] normalised 0..1")
        for c in m["ctls"]:
            rng = f"{fmt_num(c['min'])} .. {fmt_num(c['max'])}{(' ' + c['unit']) if c['unit'] else ''}"
            o.append(f"//     {p}_K_{const_name(c['id']):<8} {c['full']:<10} {KIND_NAMES[c['kind']]:<13} {rng:<16} default {fmt_num(c['def'])}")
    else:
        o.append("//   controls  none")
    if m["ins"]:
        o.append("//   inputs    io.v[..] volts, io.patched(i)")
        for j in m["ins"]:
            o.append(f"//     {p}_IN_{const_name(j['id']):<7} {j['full']:<10} {j['label']:<8} {SIGNALS[j['sig']]}")
    else:
        o.append("//   inputs    none")
    if m["outs"]:
        o.append("//   outputs   io.o[..] volts (the engine applies the ±12 V limit), io.patched_out(i)")
        for j in m["outs"]:
            o.append(f"//     {p}_OUT_{const_name(j['id']):<6} {j['full']:<10} {j['label']:<8} {SIGNALS[j['sig']]}")
    else:
        o.append("//   outputs   none")
    if m["ntrace"]:
        o.append(f"//   traces    io.trace[0..{m['ntrace']}] (the signal the display draws, one value per sample)")
    o.append("")
    o.append("pub struct State {")
    o.append("    pub fs: f64")
    o.append("}")
    o.append("")
    o.append("/// Allocates the module for `sample_rate`. Off the audio thread only.")
    o.append("pub fn State.new(sample_rate: f64) -> State {")
    o.append("    State { fs: sample_rate }")
    o.append("}")
    o.append("")
    o.append("/// Initial state of the spec; re-seeds random generators from the patch seed. RT-safe.")
    o.append("pub fn State.reset(mut s: State, seed: u32) {")
    o.append("    let _ = seed")
    o.append("    s.fs = s.fs")
    o.append("}")
    o.append("")
    o.append("/// One sample. RT-safe: no allocation, no locks, `needs {}`.")
    o.append("pub fn State.step(mut s: State, mut io: example.rack.engine.Io) {")
    o.append("    let _ = s.fs")
    o.append("    let _ = io.run")
    o.append("}")
    o.append("")
    o.append("/// Display state for the UI (four free slots, published at telemetry rate). RT-safe.")
    o.append("pub fn State.display(s: State) -> [f32; 4] {")
    o.append("    let _ = s.fs")
    o.append("    [0.0f32; 4]")
    o.append("}")
    o.append("")
    return "\n".join(o)


def emit_params(md: dict) -> list:
    hd = md["hd"]
    params = [
        {"id": P_TEMPO, "symbol": "rack_tempo", "name": "RACK TEMPO", "module": "RACK",
         "min": float(hd["hd.bpm"][4]), "max": float(hd["hd.bpm"][5]), "default": float(hd["hd.bpm"][6])},
        {"id": P_RUN, "symbol": "rack_run", "name": "RACK RUN", "module": "RACK",
         "min": 0.0, "max": 1.0, "default": 0.0, "stepped": True},
    ]
    for c in md["ctls"]:
        m = md["mods"][c["mod"]]
        p = {
            "id": CTL_PARAM_BASE + c["idx"], "symbol": f"{m['id']}_{c['id']}", "name": f"{m['name']} {c['name']}",
            "module": m["name"], "min": float(c["min"]), "max": float(c["max"]), "default": float(c["def"]),
        }
        if c["kind"] != KIND_KNOB:
            p["stepped"] = True
        params.append(p)
    names = [p["symbol"] for p in params]
    if len(set(names)) != len(names):
        raise GenError("duplicate parameter symbols")
    return params


def emit_plugin_json(md: dict, current: str) -> str:
    data = json.loads(current)
    params = emit_params(md)
    data.pop("params", None)
    head = json.dumps(data, indent=2, ensure_ascii=False)
    lines = []
    for p in params:
        lines.append("    " + json.dumps(p, ensure_ascii=False))
    return head[:-2] + ',\n  "params": [\n' + ",\n".join(lines) + "\n  ]\n}\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="verify the generated files are up to date; write nothing")
    args = ap.parse_args()
    try:
        md = build_model()
        plugin_path = OUT_DIR / "plugin.json"
        if not plugin_path.exists():
            raise GenError(f"{plugin_path.relative_to(ROOT)} is missing (the generator only fills its params array)")
        files = {
            OUT_DIR / "tables.blood": emit_tables(md),
            OUT_DIR / "registry.blood": emit_registry(md),
            plugin_path: emit_plugin_json(md, plugin_path.read_text(encoding="utf-8")),
        }
        stubs = {MOD_DIR / f"mod_{m['id']}.blood": emit_stub(m) for m in md["mods"]}
    except GenError as e:
        print(f"gen_rack_tables FAILED: {e}", file=sys.stderr)
        return 1

    stale = [p for p, text in files.items() if not p.exists() or p.read_text(encoding="utf-8") != text]
    missing = [p for p in stubs if not p.exists()]
    if args.check:
        for p in stale:
            print(f"stale: {p.relative_to(ROOT)}", file=sys.stderr)
        for p in missing:
            print(f"missing module file: {p.relative_to(ROOT)}", file=sys.stderr)
        if stale or missing:
            print("run `just rack-tables`", file=sys.stderr)
            return 1
        print(f"gen_rack_tables OK: {len(files)} generated files up to date, {len(stubs)} module files present")
        return 0

    MOD_DIR.mkdir(parents=True, exist_ok=True)
    for p in stale:
        p.write_text(files[p], encoding="utf-8")
        print(f"wrote {p.relative_to(ROOT)}")
    for p in missing:
        p.write_text(stubs[p], encoding="utf-8")
        print(f"wrote stub {p.relative_to(ROOT)}")
    print(
        f"gen_rack_tables OK: {len(md['mods'])} modules, {len(md['ctls'])} controls, {len(md['ins'])} inputs, "
        f"{len(md['outs'])} outputs, {md['ntraces']} traces, {CTL_PARAM_BASE + len(md['ctls'])} host parameters"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

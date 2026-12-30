#!/usr/bin/env python3
"""Blood DSP — Unified Developer CLI (`blood-dsp`).

Plugin-agnostic zero-FFI scaffolding, automatic C-ABI entry synthesis,
toolchain diagnostics (`doctor`), RT linting, metadata/format codegen, building,
turnkey external bundling, standalone/web preview, headless Retina screenshots,
multi-format validation, local DAW installation, and release packaging for ANY
Blood DSP plugin:
  blood-dsp --version
  blood-dsp doctor [--json]
  blood-dsp update [--version <ref>]
  blood-dsp new <name> --archetype <fx|synth|midi-fx|hw-editor> [--gui] [--dir <path>] [--sdk-tag <tag>|--workspace-deps] [--emit-entry]
  blood-dsp bundle <manifest-or-dir> [--entry-pkg <pkg>] [--auto-entry] [--rt-prefix <pfx>] \\
                   [--name <Name>] [--formats <clap,vst3,auv2,lv2,wasm,wam2,wclap,standalone>] \\
                   [--out-dir <dir>] [--has-gui] [--subtype <4cc>]
  blood-dsp lint-rt [paths...] [--self-test]
  blood-dsp check
  blood-dsp test [--filter <expr>] [--sanitizers]
  blood-dsp install [bundle-or-dir]
  blood-dsp validate [bundle-or-dir]
  blood-dsp preview [plugin | --web [dist-dir]] [--port 8787]
  blood-dsp gen-meta --manifest <plugin.json> [--emit-c-header ...] [--emit-lv2 ...] [--emit-wam2 ...]
  blood-dsp auv3 [--ios [--sdk iphoneos|iphonesimulator] [--min-ios 17.4] [--pkg <pkg>]] \\
                 --name <Name> --slug <slug> --rt-prefix <pfx> [--core <lib.a>] --manifest <plugin.json> [--no-canvas]
  blood-dsp direct-auv2 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json>
  blood-dsp direct-vst3 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json> [--has-gui]
  blood-dsp build [--web]                 # framework repo portfolio
  blood-dsp uninstall                     # framework repo portfolio
  blood-dsp screenshots [--out-dir ...]   # framework repo portfolio
  blood-dsp bench [--plugin <name>]       # framework repo portfolio
  blood-dsp package --installer <tarball|pkg|dmg> [--out-dir ...]
"""

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import gen_entry_blood  # noqa: E402

SDK_VERSION = "0.1.0"
REQUIRED_BLOOD_VERSION = "0.0.26"
DEFAULT_SDK_GIT_URL = "https://github.com/HelgeSverre/blood-dsp.git"
DEFAULT_SDK_TAG = "v0.1.0"
DEFAULT_SDK_BRANCH = ""
FORMAT_ALIASES = {
    "vst3": "direct-vst3",
    "auv2": "direct-auv2",
    "au": "direct-auv2",
}


def _sdk_version_string() -> str:
    ref_file = REPO_ROOT / ".sdk-ref"
    ref = ref_file.read_text(encoding="utf-8").strip() if ref_file.is_file() else "git-checkout"
    return f"blood-dsp {SDK_VERSION} (ref={ref}, Blood {REQUIRED_BLOOD_VERSION}, sdk={REPO_ROOT})"


def _default_blood_cc() -> str:
    env_cc = os.environ.get("BLOOD_CC", "").strip()
    if env_cc:
        return env_cc
    for cand in ("/opt/homebrew/opt/llvm@22/bin/clang", "/usr/local/opt/llvm@22/bin/clang"):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return shutil.which("clang-22") or shutil.which("clang") or "clang"


def _default_wasm_ld() -> str:
    env_ld = os.environ.get("BLOOD_WASM_LD", "").strip()
    if env_ld:
        return env_ld
    found = shutil.which("wasm-ld")
    if found:
        return found
    for cand in ("/opt/homebrew/bin/wasm-ld", "/opt/homebrew/opt/lld/bin/wasm-ld", "/usr/local/bin/wasm-ld"):
        if os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return "wasm-ld"


DEFAULT_BLOOD_CC = _default_blood_cc()
DEFAULT_WASM_LD = _default_wasm_ld()
VALID_BUNDLE_FORMATS = (
    "clap",
    "direct-vst3",
    "direct-auv2",
    "lv2",
    "wasm",
    "wam2",
    "wclap",
    "standalone",
)
DEFAULT_BUNDLE_FORMATS = (
    "clap,direct-vst3,direct-auv2,lv2,wasm,wam2,wclap,standalone"
    if platform.system() == "Darwin"
    else (
        "clap,direct-vst3,wasm,wam2,wclap,standalone"
        if platform.system() == "Windows"
        else "clap,direct-vst3,lv2,wasm,wam2,wclap,standalone"
    )
)


def _write_vst3_moduleinfo(manifest_path: Path, modinfo_path: Path, name: str) -> None:
    """Emit Steinberg VST 3.7.5+ `Contents/Resources/moduleinfo.json` from plugin.json."""
    m = json.loads(manifest_path.read_text(encoding="utf-8"))
    plugins = m["plugins"] if "plugins" in m else [m]
    p0 = plugins[0]
    ver = str(p0.get("version", m.get("version", "0.1.0")))
    vendor = str(p0.get("vendor", m.get("vendor", "Blood DSP")))
    url = str(p0.get("url", m.get("url", "")))
    email = str(p0.get("email", m.get("email", "")))

    def _cid_hex(p: dict) -> str:
        raw = p.get("vst3_cid")
        if isinstance(raw, list) and len(raw) == 16:
            b = bytes(int(x) & 0xFF for x in raw)
        elif isinstance(raw, str) and len(raw.replace("-", "").replace(" ", "")) == 32:
            b = bytes.fromhex(raw.replace("-", "").replace(" ", ""))
        else:
            b = hashlib.sha256(p["id"].encode("utf-8")).digest()[:16]
        return b.hex().upper()

    classes = []
    for p in plugins:
        feats_raw = str(p.get("vst3_features", "Fx"))
        sub_cats = [s.strip() for s in feats_raw.split("|") if s.strip()] or ["Fx"]
        classes.append({
            "CID": _cid_hex(p),
            "Category": "Audio Module Class",
            "Name": p["name"],
            "Vendor": p.get("vendor", vendor),
            "Version": p.get("version", ver),
            "SDKVersion": "VST 3.8.1",
            "Sub Categories": sub_cats,
            "Class Flags": 0,
            "Cardinality": 2147483647,
            "Snapshots": [],
        })

    moduleinfo = {
        "Name": name,
        "Version": ver,
        "Factory Info": {
            "Vendor": vendor,
            "URL": url,
            "E-Mail": email,
            "Flags": {
                "Unicode": True,
                "Classes Discardable": False,
                "Component Non Discardable": False,
            },
        },
        "Classes": classes,
    }
    modinfo_path.parent.mkdir(parents=True, exist_ok=True)
    modinfo_path.write_text(json.dumps(moduleinfo, indent=2) + "\n", encoding="utf-8")


def _ensure_miniaudio(miniaudio_dir: Path) -> Path:
    hdr = miniaudio_dir / "miniaudio.h"
    if not hdr.is_file():
        miniaudio_dir.mkdir(parents=True, exist_ok=True)
        url = "https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h"
        print(f"[FETCH] {url} -> {hdr}")
        urllib.request.urlretrieve(url, str(hdr))
    return hdr


def _win_compiler(blood_cc: str) -> tuple[str, bool]:
    """Return `(compiler_exe, is_msvc_syntax)` for Windows builds."""
    for cand in (blood_cc, shutil.which("cl"), shutil.which("clang-cl"), shutil.which("clang")):
        if not cand:
            continue
        found = cand if os.path.isfile(cand) else shutil.which(cand)
        if found:
            stem = Path(found).stem.lower()
            return found, stem in ("cl", "clang-cl")
    raise RuntimeError(
        "No Windows C/C++ compiler found (run from Visual Studio Developer Prompt for `cl.exe`, "
        "or install LLVM/Clang via `winget install LLVM.LLVM`)."
    )


def _vst3_arch_dir(sys_name: str) -> str:
    mach = platform.machine().lower()
    if sys_name == "Windows":
        return "arm64-win" if ("arm64" in mach or "aarch64" in mach) else "x86_64-win"
    if "aarch64" in mach or "arm64" in mach:
        return "aarch64-linux"
    return "x86_64-linux"


def _cid_from_id(plugin_id: str) -> list[int]:
    return list(hashlib.sha256(plugin_id.encode("utf-8")).digest()[:16])


def _auv2_subtype_from_slug(slug: str, title: str) -> str:
    """Derive a clean 4-char AUv2 subtype with uppercase letter(s) to avoid Apple all-lower restriction."""
    words = [w for w in re.split(r"[^a-zA-Z0-9]+", slug) if w]
    if len(words) >= 2:
        raw = (words[0][:2].capitalize() + words[1][:2].capitalize())
    else:
        raw = title[:4]
    cleaned = re.sub(r"[^a-zA-Z0-9]", "", raw)
    if not cleaned:
        cleaned = "BlDs"
    cleaned = cleaned[0].upper() + cleaned[1:]
    return cleaned[:4].ljust(4, "X")


def _tool_env() -> dict[str, str]:
    env = os.environ.copy()
    env.setdefault("BLOOD_CC", DEFAULT_BLOOD_CC)
    env.setdefault("BLOOD_WASM_LD", DEFAULT_WASM_LD)
    return env


def _run_checked(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print(f"[RUN] {' '.join(cmd)}")
    subprocess.run(cmd, cwd=cwd or REPO_ROOT, env=env or _tool_env(), check=True)


def _find_lv2_include_dir() -> str:
    if platform.system() == "Darwin":
        try:
            pfx = subprocess.check_output(["brew", "--prefix", "lv2"], text=True, stderr=subprocess.DEVNULL).strip()
            cand = Path(pfx) / "include"
            if cand.is_dir():
                return str(cand)
        except Exception:
            pass
    try:
        cflags = subprocess.check_output(["pkg-config", "--cflags-only-I", "lv2"], text=True, stderr=subprocess.DEVNULL).strip()
        for tok in cflags.split():
            if tok.startswith("-I"):
                cand = Path(tok[2:])
                if (cand / "lv2").is_dir():
                    return str(cand)
    except Exception:
        pass
    for cand in (
        Path("/opt/homebrew/opt/lv2/include"),
        Path("/usr/local/opt/lv2/include"),
        Path("/usr/include"),
        Path("/usr/local/include"),
    ):
        if (cand / "lv2").is_dir():
            return str(cand)
    hint = "brew install lv2" if platform.system() == "Darwin" else "sudo apt-get install lv2-dev"
    raise RuntimeError(f"LV2 headers not found (install via `{hint}`)")


def _rewrite_staged_sdk_deps(package_blood_path: Path, sdk_pkg_names: set[str]) -> None:
    """In an isolated build staging copy, point SDK `blood_dsp_*` deps at the staged workspace members."""
    if not package_blood_path.is_file():
        return
    text = package_blood_path.read_text(encoding="utf-8")
    out: list[str] = []
    i = 0
    n = len(text)
    pat = re.compile(r"\bDep\s*\{")
    while i < n:
        m = pat.search(text, i)
        if not m:
            out.append(text[i:])
            break
        out.append(text[i : m.start()])
        depth = 0
        j = m.end() - 1
        while j < n:
            if text[j] == "{":
                depth += 1
            elif text[j] == "}":
                depth -= 1
                if depth == 0:
                    j += 1
                    break
            j += 1
        block = text[m.start() : j]
        m_name = re.search(r'\bname\s*:\s*"([^"]+)"', block)
        if m_name and m_name.group(1) in sdk_pkg_names and re.search(r"\bsource\s*:", block):
            cleaned = re.sub(r"\s*source\s*:\s*\.(?:Git|Path)\s*\{[^}]*\}", "", block, flags=re.DOTALL)
            cleaned = re.sub(r"\n\s*\n", "\n", cleaned)
            out.append(cleaned)
        else:
            out.append(block)
        i = j
    rewritten = "".join(out)
    if rewritten != text:
        package_blood_path.write_text(rewritten, encoding="utf-8")


def _staticlib_has_symbol(lib_path: Path, symbol_substr: str) -> bool:
    try:
        out = subprocess.check_output(["nm", "-g", str(lib_path)], text=True, stderr=subprocess.DEVNULL)
        return symbol_substr in out
    except Exception:
        return False


def _script_supports_flag(script_path: Path, flag: str) -> bool:
    try:
        return flag in script_path.read_text(encoding="utf-8")
    except Exception:
        return False


def _embed_plugin_assets(work: Path, manifest_path: Path, env) -> None:
    """Writes `<work>/blood_plugin_assets.h` from the manifest's `"assets"` list (empty table when absent)."""
    script = REPO_ROOT / "tools" / "embed_assets.py"
    if not script.is_file():
        return
    _run_checked(
        [sys.executable, str(script), str(work / "blood_plugin_assets.h"), str(manifest_path)],
        env=env,
    )


def _resolve_manifest(target: Path, entry_pkg: str | None) -> Path:
    if target.is_file():
        return target.resolve()
    if target.is_dir():
        cand = target / "plugin.json"
        if cand.is_file():
            return cand.resolve()
        if entry_pkg:
            ep = Path(entry_pkg)
            if (ep / "plugin.json").is_file():
                return (ep / "plugin.json").resolve()
            ep2 = target.parent / entry_pkg / "plugin.json"
            if ep2.is_file():
                return ep2.resolve()
    raise FileNotFoundError(f"Could not locate plugin.json under '{target}'")


def _parse_package_blood(pkg_dir: Path) -> tuple[str, list[str]] | None:
    pb = pkg_dir / "package.blood"
    if not pb.is_file():
        return None
    text = pb.read_text(encoding="utf-8")
    m_name = re.search(r'Package\s*\{[^}]*?\bname\s*:\s*"([^"]+)"', text, re.DOTALL)
    if not m_name:
        return None
    pkg_name = m_name.group(1)
    deps = re.findall(r'Dep\s*\{\s*name\s*:\s*"([^"]+)"', text)
    return pkg_name, deps


def _stage_isolated_workspace(
    work_dir: Path,
    manifest_path: Path,
    slug: str,
    entry_pkg_arg: str,
    auto_entry: bool = False,
) -> tuple[Path, str, bool]:
    """Create a self-contained Blood workspace with SDK `packages/` + plugin dep closure.

    When `<slug>_entry/` does not exist alongside `manifest_path.parent` (or when
    `auto_entry=True`), synthesizes an ephemeral `<pkg>_entry/{package.blood,entry.blood}`
    inside the isolated temporary workspace directly from `plugin.json` and the pure
    `caps: []` plugin crate — zero FFI boilerplate on disk!
    """
    plugin_dir = manifest_path.parent.resolve()
    ws_dir = work_dir / "ws"
    ws_dir.mkdir(parents=True, exist_ok=True)

    lock_src = REPO_ROOT / "package.lock"
    if lock_src.is_file():
        shutil.copy2(lock_src, ws_dir / "package.lock")

    toolchain = REQUIRED_BLOOD_VERSION
    repo_ws = REPO_ROOT / "workspace.blood"
    if repo_ws.is_file():
        m_tc = re.search(r'toolchain\s*:\s*"([^"]+)"', repo_ws.read_text(encoding="utf-8"))
        if m_tc:
            toolchain = m_tc.group(1)

    # Copy Blood DSP SDK foundation packages (excludes blood_dsp_test)
    sdk_pkgs_dst = ws_dir / "packages"
    sdk_members: list[str] = []
    sdk_pkg_names: set[str] = set()
    for p in sorted((REPO_ROOT / "packages").iterdir()):
        if not p.is_dir() or p.name == "blood_dsp_test":
            continue
        parsed = _parse_package_blood(p)
        if parsed:
            shutil.copytree(p, sdk_pkgs_dst / p.name)
            sdk_members.append(f"packages/{p.name}")
            sdk_pkg_names.add(parsed[0])

    # Index candidate local plugin packages
    candidates: dict[str, tuple[Path, list[str]]] = {}

    def _register_dir(d: Path, overwrite: bool = False) -> tuple[str, list[str]] | None:
        if not d.is_dir():
            return None
        parsed = _parse_package_blood(d)
        if parsed and parsed[0] not in sdk_pkg_names:
            if overwrite or parsed[0] not in candidates:
                candidates[parsed[0]] = (d.resolve(), parsed[1])
        return parsed

    plugin_parsed = _register_dir(plugin_dir, overwrite=True)
    plugin_pkg_name = plugin_parsed[0] if plugin_parsed else slug

    if plugin_dir.parent.is_dir():
        for sib in sorted(plugin_dir.parent.iterdir()):
            _register_dir(sib)

    explicit_entry = bool(entry_pkg_arg.strip())
    if explicit_entry:
        entry_path_cand = Path(entry_pkg_arg)
        if entry_path_cand.is_dir():
            _register_dir(entry_path_cand, overwrite=True)
        elif (REPO_ROOT / entry_pkg_arg).is_dir():
            _register_dir(REPO_ROOT / entry_pkg_arg, overwrite=True)
        if (REPO_ROOT / "examples").is_dir():
            for ex in sorted((REPO_ROOT / "examples").iterdir()):
                _register_dir(ex)

    # Determine entry package name or synthesize ephemeral entry
    synthesized = False
    entry_name = ""

    if auto_entry:
        synth_name = entry_pkg_arg.strip() if (explicit_entry and "/" not in entry_pkg_arg) else f"{plugin_pkg_name}_entry"
        auto_dir = work_dir / "auto_entry" / synth_name
        gen_entry_blood.generate_entry_package(
            manifest_path=manifest_path,
            plugin_dir=plugin_dir,
            out_entry_dir=auto_dir,
            entry_pkg_name=synth_name,
            plugin_rel_path=f"../{plugin_pkg_name}",
        )
        _register_dir(auto_dir, overwrite=True)
        entry_name = synth_name
        synthesized = True
    elif explicit_entry:
        entry_path_cand = Path(entry_pkg_arg)
        if entry_path_cand.is_dir():
            parsed = _parse_package_blood(entry_path_cand)
            entry_name = parsed[0] if parsed else entry_pkg_arg
        elif (REPO_ROOT / entry_pkg_arg).is_dir():
            parsed = _parse_package_blood(REPO_ROOT / entry_pkg_arg)
            entry_name = parsed[0] if parsed else entry_pkg_arg
        else:
            entry_name = entry_pkg_arg
        if entry_name not in candidates:
            raise FileNotFoundError(
                f"Could not locate Blood entry package '{entry_pkg_arg}' near '{plugin_dir}' "
                "(pass `--auto-entry` to synthesize one from plugin.json)"
            )
    else:
        # Look for sibling `<pkg>_entry` or `<slug>_entry`; otherwise synthesize ephemeral entry!
        for cand_name in (f"{plugin_pkg_name}_entry", f"{slug}_entry"):
            if cand_name in candidates:
                entry_name = cand_name
                break
        if not entry_name:
            synth_name = f"{plugin_pkg_name}_entry"
            auto_dir = work_dir / "auto_entry" / synth_name
            gen_entry_blood.generate_entry_package(
                manifest_path=manifest_path,
                plugin_dir=plugin_dir,
                out_entry_dir=auto_dir,
                entry_pkg_name=synth_name,
                plugin_rel_path=f"../{plugin_pkg_name}",
            )
            _register_dir(auto_dir, overwrite=True)
            entry_name = synth_name
            synthesized = True

    # Compute transitive closure of local non-SDK dependencies from entry_name
    needed: list[str] = []
    visited: set[str] = set()

    def _visit(pname: str) -> None:
        if pname in visited or pname in sdk_pkg_names:
            return
        if pname not in candidates:
            return
        visited.add(pname)
        _, deps = candidates[pname]
        for dep in deps:
            _visit(dep)
        needed.append(pname)

    _visit(entry_name)

    user_members: list[str] = []
    user_root = ws_dir / "user_pkgs"
    user_root.mkdir(parents=True, exist_ok=True)
    for pname in needed:
        src_dir, _ = candidates[pname]
        dst_dir = user_root / pname
        shutil.copytree(src_dir, dst_dir)
        _rewrite_staged_sdk_deps(dst_dir / "package.blood", sdk_pkg_names)
        user_members.append(f"user_pkgs/{pname}")

    all_members = sdk_members + user_members
    members_str = "\n".join(f'        "{m}",' for m in all_members)
    (ws_dir / "workspace.blood").write_text(
        f'Workspace {{\n    members: [\n{members_str}\n    ]\n    toolchain: "{toolchain}"\n}}\n',
        encoding="utf-8",
    )
    return ws_dir, entry_name, synthesized


def cmd_bundle(args: argparse.Namespace) -> int:
    target = Path(args.target)
    if not target.exists():
        repo_rel = REPO_ROOT / args.target
        if repo_rel.exists():
            target = repo_rel
    try:
        manifest_path = _resolve_manifest(target, args.entry_pkg)
    except FileNotFoundError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    raw_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    plugins = raw_manifest["plugins"] if "plugins" in raw_manifest else [raw_manifest]
    p0 = plugins[0]

    raw_slug = args.slug or p0["id"].rsplit(".", 1)[-1]
    slug = re.sub(r"[^a-zA-Z0-9_]", "_", raw_slug).strip("_").lower() or "plugin"
    name = args.name or re.sub(r"[^a-zA-Z0-9_-]", "", p0["name"]) or slug.capitalize()
    rt_prefix = args.rt_prefix or f"blood{re.sub(r'[^a-zA-Z0-9]', '', slug)[:6]}"
    use_gui = bool(args.has_gui or p0.get("has_gui") or p0.get("gui"))

    raw_formats = [f.strip().lower() for f in args.formats.split(",") if f.strip()]
    formats: list[str] = []
    unknown: list[str] = []
    for rf in raw_formats:
        mapped = FORMAT_ALIASES.get(rf, rf)
        if mapped not in VALID_BUNDLE_FORMATS:
            unknown.append(rf)
        elif mapped not in formats:
            formats.append(mapped)
    if unknown:
        print(
            f"ERROR: Unknown format(s): {', '.join(unknown)}. "
            "Valid: clap, vst3 (direct-vst3), auv2/au (direct-auv2), lv2, wasm, wam2, wclap, standalone",
            file=sys.stderr,
        )
        return 2
    if not formats:
        print("ERROR: --formats must specify at least one format.", file=sys.stderr)
        return 2

    sys_name = platform.system()
    is_macos = sys_name == "Darwin"
    is_windows = sys_name == "Windows"
    if not is_macos and "direct-auv2" in formats:
        print(
            "ERROR: Format 'direct-auv2' (Audio Unit) requires macOS.",
            file=sys.stderr,
        )
        return 2
    if is_windows and "lv2" in formats:
        print(
            "ERROR: Format 'lv2' requires macOS or Linux in `blood-dsp bundle`. "
            "On Windows, use `--formats clap,vst3,wasm,wam2,wclap,standalone`.",
            file=sys.stderr,
        )
        return 2

    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    env = _tool_env()
    blood_cc = env["BLOOD_CC"]

    need_native_core = any(f in formats for f in ("clap", "direct-vst3", "direct-auv2", "lv2", "standalone"))
    need_wasm_core = any(f in formats for f in ("wasm", "wam2"))
    need_blood_ws = (need_native_core and not args.core) or need_wasm_core or ("wclap" in formats)
    produced: list[Path] = []

    with tempfile.TemporaryDirectory(prefix=f"blood_bundle_{slug}_") as tmp:
        work = Path(tmp)
        core_lib: Path | None = None
        wasm_file: Path | None = None
        profile_hdr = work / f"{slug}_profile.h"

        ws_cwd = REPO_ROOT
        resolved_entry_pkg = args.entry_pkg or f"{slug}_entry"
        if need_blood_ws:
            try:
                ws_cwd, resolved_entry_pkg, synthesized = _stage_isolated_workspace(
                    work,
                    manifest_path,
                    slug=slug,
                    entry_pkg_arg=args.entry_pkg,
                    auto_entry=bool(args.auto_entry),
                )
                if synthesized:
                    print(
                        f"[AUTO-ENTRY] Synthesized ephemeral C-ABI entry '{resolved_entry_pkg}' "
                        f"from {manifest_path} (zero-FFI pure plugin)"
                    )
            except (FileNotFoundError, ValueError) as exc:
                print(f"ERROR: {exc}", file=sys.stderr)
                return 2

        if need_native_core:
            if args.core:
                core_lib = Path(args.core).resolve()
                if not core_lib.is_file():
                    print(f"ERROR: --core staticlib not found: {core_lib}", file=sys.stderr)
                    return 2
            else:
                core_lib = work / f"lib{slug}_core.a"
                _run_checked(
                    [
                        "blood", "build", resolved_entry_pkg,
                        "--release", "--symbols",
                        "--emit", "staticlib",
                        "--rt-prefix", rt_prefix,
                        "-o", str(core_lib),
                    ],
                    cwd=ws_cwd,
                    env=env,
                )

        if any(f in formats for f in ("clap", "direct-vst3", "direct-auv2", "lv2")):
            _run_checked(
                [
                    sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"),
                    "--manifest", str(manifest_path),
                    "--emit-c-header", str(profile_hdr),
                ],
                env=env,
            )

        if need_wasm_core:
            wasm_dir = out_dir / "wasm" if "wasm" in formats else work
            wasm_dir.mkdir(parents=True, exist_ok=True)
            wasm_file = wasm_dir / f"{slug}_core.wasm"
            _run_checked(
                [
                    "blood", "build", resolved_entry_pkg,
                    "--release",
                    "--target", "wasm32-unknown",
                    "--emit", "cdylib",
                    "--rt-prefix", rt_prefix,
                    "-o", str(wasm_file),
                ],
                cwd=ws_cwd,
                env=env,
            )
            if "wasm" in formats:
                produced.append(wasm_file)

        if "clap" in formats:
            assert core_lib is not None
            fonts_hdr = work / "blood_default_fonts.h"
            if use_gui:
                _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env); _embed_plugin_assets(work, manifest_path, env)
            if is_macos:
                clap_bundle = out_dir / f"{name}.clap"
                macos_dir = clap_bundle / "Contents" / "MacOS"
                res_dir = clap_bundle / "Contents" / "Resources"
                macos_dir.mkdir(parents=True, exist_ok=True)
                res_dir.mkdir(parents=True, exist_ok=True)
                (clap_bundle / "Contents" / "PkgInfo").write_text("BNDL????", encoding="utf-8")
                ver = str(raw_manifest.get("version", p0.get("version", "0.1.0")))
                bid = str(p0.get("id", f"com.example.{slug}"))
                (clap_bundle / "Contents" / "Info.plist").write_text(
                    '<?xml version="1.0" encoding="UTF-8"?>\n'
                    '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" '
                    '"http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
                    '<plist version="1.0"><dict>\n'
                    f'  <key>CFBundleDevelopmentRegion</key><string>English</string>\n'
                    f'  <key>CFBundleExecutable</key><string>{name}</string>\n'
                    f'  <key>CFBundleIdentifier</key><string>{bid}.clap</string>\n'
                    f'  <key>CFBundleName</key><string>{name}</string>\n'
                    f'  <key>CFBundlePackageType</key><string>BNDL</string>\n'
                    f'  <key>CFBundleShortVersionString</key><string>{ver}</string>\n'
                    f'  <key>CFBundleVersion</key><string>{ver}</string>\n'
                    '</dict></plist>\n',
                    encoding="utf-8",
                )
                clap_bin = macos_dir / name
                if use_gui:
                    key_def = "-DBLOOD_UI_KEY_INPUT=1" if _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key") else "-DBLOOD_UI_NO_KEY=1"
                    cmd = [
                        blood_cc, "-O2", "-Wall", "-Wextra", "-Werror", "-fobjc-arc",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-DBLOOD_CLAP_HAS_CANVAS_GUI=1",
                        "-DBLOOD_UI_METAL=1",
                        key_def,
                        "-bundle",
                        "-I", str(work),
                        "-I", str(REPO_ROOT / "shims" / "vendor" / "clap" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "ui_native"),
                        "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "clap_entry_shim.c"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_macos.m"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_macos.m"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_metal.m"),
                        str(core_lib),
                        "-framework", "Cocoa", "-framework", "CoreGraphics", "-framework", "CoreText",
                        "-framework", "Metal", "-framework", "QuartzCore", "-framework", "ImageIO",
                        "-lpthread", "-lm",
                        "-Wl,-exported_symbol,_clap_entry",
                        "-o", str(clap_bin),
                    ]
                else:
                    cmd = [
                        blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-bundle",
                        "-I", str(REPO_ROOT / "shims" / "vendor" / "clap" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "clap_entry_shim.c"),
                        str(core_lib),
                        "-lpthread", "-lm",
                        "-Wl,-exported_symbol,_clap_entry",
                        "-o", str(clap_bin),
                    ]
                _run_checked(cmd, env=env)
                _run_checked(["codesign", "--force", "--sign", "-", "--timestamp=none", str(clap_bundle)], env=env)
                produced.append(clap_bundle)
            elif is_windows:
                win_cc, is_msvc = _win_compiler(blood_cc)
                clap_dll = out_dir / f"{name}.clap"
                has_key = _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key")
                if is_msvc:
                    objs: list[str] = []
                    shim_obj = work / "clap_entry_shim.obj"
                    c_cmd = [
                        win_cc, "/nologo", "/c", "/std:c11", "/O2", "/W3", "/WX",
                        f'/DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"/DBLOOD_RT_PREFIX={rt_prefix}",
                        "/I", str(REPO_ROOT / "shims" / "vendor" / "clap" / "include"),
                        "/I", str(REPO_ROOT / "shims" / "include"),
                        "/I", str(REPO_ROOT / "shims" / "clap_entry"),
                    ]
                    if use_gui:
                        c_cmd.append("/DBLOOD_CLAP_HAS_CANVAS_GUI=1")
                    c_cmd.extend([str(REPO_ROOT / "shims" / "clap_entry" / "clap_entry_shim.c"), f"/Fo:{shim_obj}"])
                    _run_checked(c_cmd, env=env)
                    objs.append(str(shim_obj))
                    libs = ["kernel32.lib"]
                    if use_gui:
                        ui_obj = work / "blood_ui_win32.obj"
                        gui_obj = work / "blood_clap_gui_win32.obj"
                        _run_checked(
                            [
                                win_cc, "/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc",
                                "/I", str(work),
                                "/I", str(REPO_ROOT / "shims" / "include"),
                                "/I", str(REPO_ROOT / "shims" / "ui_native"),
                                str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_win32.cpp"),
                                f"/Fo:{ui_obj}",
                            ],
                            env=env,
                        )
                        gui_cmd = [
                            win_cc, "/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc",
                            f'/DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                            f"/DBLOOD_RT_PREFIX={rt_prefix}",
                            "/I", str(work),
                            "/I", str(REPO_ROOT / "shims" / "include"),
                            "/I", str(REPO_ROOT / "shims" / "ui_native"),
                            "/I", str(REPO_ROOT / "shims" / "clap_entry"),
                        ]
                        if has_key:
                            gui_cmd.append("/DBLOOD_UI_KEY_INPUT=1")
                        gui_cmd.extend([str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_win32.cpp"), f"/Fo:{gui_obj}"])
                        _run_checked(gui_cmd, env=env)
                        objs.extend([str(ui_obj), str(gui_obj)])
                        libs.extend(["user32.lib", "gdi32.lib", "d2d1.lib", "dwrite.lib", "ole32.lib", "windowscodecs.lib"])
                    _run_checked(
                        [win_cc, "/nologo", "/LD", *objs, str(core_lib), *libs, f"/Fe:{clap_dll}"],
                        env=env,
                    )
                else:
                    cmd = [
                        win_cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-I", str(REPO_ROOT / "shims" / "vendor" / "clap" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "clap_entry_shim.c"),
                    ]
                    libs = ["-lkernel32"]
                    if use_gui:
                        cmd.extend([
                            "-DBLOOD_CLAP_HAS_CANVAS_GUI=1",
                            "-I", str(work), "-I", str(REPO_ROOT / "shims" / "ui_native"),
                        ])
                        if has_key:
                            cmd.append("-DBLOOD_UI_KEY_INPUT=1")
                        cmd.extend([
                            str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_win32.cpp"),
                            str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_win32.cpp"),
                        ])
                        libs.extend(["-luser32", "-lgdi32", "-ld2d1", "-ldwrite", "-lole32", "-lwindowscodecs"])
                    cmd.extend([str(core_lib), *libs, "-o", str(clap_dll)])
                    _run_checked(cmd, env=env)
                produced.append(clap_dll)
            else:
                clap_so = out_dir / f"{name}.clap"
                has_key = _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key")
                cmd = [
                    blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                    f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                    f"-DBLOOD_RT_PREFIX={rt_prefix}",
                    "-I", str(REPO_ROOT / "shims" / "vendor" / "clap" / "include"),
                    "-I", str(REPO_ROOT / "shims" / "include"),
                    "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                    str(REPO_ROOT / "shims" / "clap_entry" / "clap_entry_shim.c"),
                ]
                extra_libs = ["-lpthread", "-lm", "-ldl"]
                if use_gui:
                    gui_cflags = subprocess.check_output(["pkg-config", "--cflags", "x11", "cairo", "pangocairo"], text=True).split()
                    gui_libs = subprocess.check_output(["pkg-config", "--libs", "x11", "cairo", "pangocairo"], text=True).split()
                    cmd.extend(["-DBLOOD_CLAP_HAS_CANVAS_GUI=1", "-I", str(work), "-I", str(REPO_ROOT / "shims" / "ui_native"), *gui_cflags])
                    if has_key:
                        cmd.append("-DBLOOD_UI_KEY_INPUT=1")
                    cmd.extend([
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_linux.c"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_linux.c"),
                    ])
                    extra_libs = [*gui_libs, *extra_libs]
                cmd.extend([str(core_lib), *extra_libs, "-o", str(clap_so)])
                _run_checked(cmd, env=env)
                produced.append(clap_so)

        if "direct-vst3" in formats:
            assert core_lib is not None
            if is_macos:
                cmd = [
                    "bash", str(REPO_ROOT / "shims" / "direct_vst3" / "build_direct_vst3.sh"),
                    "--name", name,
                    "--slug", slug,
                    "--rt-prefix", rt_prefix,
                    "--core", str(core_lib),
                    "--manifest", str(manifest_path),
                    "--out-dir", str(out_dir),
                ]
                if use_gui:
                    cmd.append("--has-gui")
                _run_checked(cmd, env=env)
                produced.append(out_dir / f"{name}.vst3")
            elif is_windows:
                win_cc, is_msvc = _win_compiler(blood_cc)
                vst3_bundle = out_dir / f"{name}.vst3"
                arch_dir = vst3_bundle / "Contents" / _vst3_arch_dir(sys_name)
                arch_dir.mkdir(parents=True, exist_ok=True)
                vst3_bin = arch_dir / f"{name}.vst3"
                vst3_email = str(raw_manifest.get("email", p0.get("email", "")))
                has_key = _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key")
                fonts_hdr = work / "blood_default_fonts.h"
                if use_gui:
                    _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env); _embed_plugin_assets(work, manifest_path, env)
                if is_msvc:
                    objs = []
                    shim_obj = work / "direct_vst3_shim.obj"
                    c_cmd = [
                        win_cc, "/nologo", "/c", "/std:c11", "/O2", "/W3", "/WX",
                        f'/DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"/DBLOOD_RT_PREFIX={rt_prefix}",
                        f'/DBLOOD_VST3_EMAIL="{vst3_email}"',
                        "/I", str(REPO_ROOT / "shims" / "include"),
                        "/I", str(REPO_ROOT / "shims" / "direct_vst3"),
                    ]
                    if use_gui:
                        c_cmd.extend(["/DBLOOD_DIRECT_VST3_HAS_GUI=1", "/I", str(REPO_ROOT / "shims" / "clap_entry")])
                    c_cmd.extend([str(REPO_ROOT / "shims" / "direct_vst3" / "direct_vst3_shim.c"), f"/Fo:{shim_obj}"])
                    _run_checked(c_cmd, env=env)
                    objs.append(str(shim_obj))
                    libs = ["kernel32.lib"]
                    if use_gui:
                        ui_obj = work / "vst3_ui_win32.obj"
                        gui_obj = work / "vst3_gui_win32.obj"
                        _run_checked(
                            [
                                win_cc, "/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc",
                                "/I", str(work),
                                "/I", str(REPO_ROOT / "shims" / "include"),
                                "/I", str(REPO_ROOT / "shims" / "ui_native"),
                                str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_win32.cpp"),
                                f"/Fo:{ui_obj}",
                            ],
                            env=env,
                        )
                        gui_cmd = [
                            win_cc, "/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc",
                            f'/DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                            f"/DBLOOD_RT_PREFIX={rt_prefix}",
                            "/I", str(work),
                            "/I", str(REPO_ROOT / "shims" / "include"),
                            "/I", str(REPO_ROOT / "shims" / "ui_native"),
                            "/I", str(REPO_ROOT / "shims" / "clap_entry"),
                        ]
                        if has_key:
                            gui_cmd.append("/DBLOOD_UI_KEY_INPUT=1")
                        gui_cmd.extend([str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_win32.cpp"), f"/Fo:{gui_obj}"])
                        _run_checked(gui_cmd, env=env)
                        objs.extend([str(ui_obj), str(gui_obj)])
                        libs.extend(["user32.lib", "gdi32.lib", "d2d1.lib", "dwrite.lib", "ole32.lib", "windowscodecs.lib"])
                    _run_checked(
                        [win_cc, "/nologo", "/LD", *objs, str(core_lib), *libs, f"/Fe:{vst3_bin}"],
                        env=env,
                    )
                else:
                    cmd = [
                        win_cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        f'-DBLOOD_VST3_EMAIL="{vst3_email}"',
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "direct_vst3"),
                        str(REPO_ROOT / "shims" / "direct_vst3" / "direct_vst3_shim.c"),
                    ]
                    libs = ["-lkernel32"]
                    if use_gui:
                        cmd.extend([
                            "-DBLOOD_DIRECT_VST3_HAS_GUI=1",
                            "-I", str(work),
                            "-I", str(REPO_ROOT / "shims" / "ui_native"),
                            "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        ])
                        if has_key:
                            cmd.append("-DBLOOD_UI_KEY_INPUT=1")
                        cmd.extend([
                            str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_win32.cpp"),
                            str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_win32.cpp"),
                        ])
                        libs.extend(["-luser32", "-lgdi32", "-ld2d1", "-ldwrite", "-lole32", "-lwindowscodecs"])
                    cmd.extend([str(core_lib), *libs, "-o", str(vst3_bin)])
                    _run_checked(cmd, env=env)
                _write_vst3_moduleinfo(manifest_path, vst3_bundle / "Contents" / "Resources" / "moduleinfo.json", name)
                produced.append(vst3_bundle)
            else:
                vst3_bundle = out_dir / f"{name}.vst3"
                arch_dir = vst3_bundle / "Contents" / _vst3_arch_dir(sys_name)
                arch_dir.mkdir(parents=True, exist_ok=True)
                vst3_so = arch_dir / f"{name}.so"
                vst3_email = str(raw_manifest.get("email", p0.get("email", "")))
                has_key = _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key")
                cmd = [
                    blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                    f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                    f"-DBLOOD_RT_PREFIX={rt_prefix}",
                    f'-DBLOOD_VST3_EMAIL="{vst3_email}"',
                    "-I", str(REPO_ROOT / "shims" / "include"),
                    "-I", str(REPO_ROOT / "shims" / "direct_vst3"),
                    str(REPO_ROOT / "shims" / "direct_vst3" / "direct_vst3_shim.c"),
                ]
                extra_libs = ["-lpthread", "-lm", "-ldl"]
                if use_gui:
                    fonts_hdr = work / "blood_default_fonts.h"
                    _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env); _embed_plugin_assets(work, manifest_path, env)
                    gui_cflags = subprocess.check_output(["pkg-config", "--cflags", "x11", "cairo", "pangocairo"], text=True).split()
                    gui_libs = subprocess.check_output(["pkg-config", "--libs", "x11", "cairo", "pangocairo"], text=True).split()
                    cmd.extend([
                        "-DBLOOD_DIRECT_VST3_HAS_GUI=1",
                        "-I", str(work),
                        "-I", str(REPO_ROOT / "shims" / "ui_native"),
                        "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        *gui_cflags,
                    ])
                    if has_key:
                        cmd.append("-DBLOOD_UI_KEY_INPUT=1")
                    cmd.extend([
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_linux.c"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_linux.c"),
                    ])
                    extra_libs = [*gui_libs, *extra_libs]
                cmd.extend([str(core_lib), *extra_libs, "-o", str(vst3_so)])
                _run_checked(cmd, env=env)
                _write_vst3_moduleinfo(manifest_path, vst3_bundle / "Contents" / "Resources" / "moduleinfo.json", name)
                produced.append(vst3_bundle)

        if "direct-auv2" in formats:
            assert core_lib is not None
            auv2_script = REPO_ROOT / "shims" / "direct_auv2" / "build_direct_auv2.sh"
            cmd = [
                "bash", str(auv2_script),
                "--name", name,
                "--slug", slug,
                "--rt-prefix", rt_prefix,
                "--core", str(core_lib),
                "--manifest", str(manifest_path),
                "--out-dir", str(out_dir),
            ]
            if args.subtype:
                cmd.extend(["--subtype", args.subtype])
            if use_gui and _script_supports_flag(auv2_script, "--has-gui"):
                cmd.append("--has-gui")
            _run_checked(cmd, env=env)
            produced.append(out_dir / f"{name}.component")

        if "lv2" in formats:
            assert core_lib is not None
            lv2_bundle = out_dir / f"{name}.lv2"
            lv2_bundle.mkdir(parents=True, exist_ok=True)
            ext = "dylib" if is_macos else "so"
            dylib_name = f"{slug}.{ext}"
            ui_dylib_name = f"{slug}_ui.dylib" if (use_gui and is_macos) else None

            gen_cmd = [
                sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"),
                "--manifest", str(manifest_path),
                "--emit-lv2", str(lv2_bundle),
                "--lv2-binary", dylib_name,
            ]
            if ui_dylib_name:
                gen_cmd.extend(["--lv2-ui-binary", ui_dylib_name])
            _run_checked(gen_cmd, env=env)

            lv2_inc = _find_lv2_include_dir()
            dsp_out = lv2_bundle / dylib_name
            if is_macos:
                _run_checked(
                    [
                        blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-dynamiclib",
                        "-I", lv2_inc,
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        str(REPO_ROOT / "shims" / "lv2" / "lv2_adapter.c"),
                        str(core_lib),
                        "-Wl,-exported_symbol,_lv2_descriptor",
                        "-o", str(dsp_out),
                    ],
                    env=env,
                )
                _run_checked(["codesign", "--force", "--sign", "-", "--timestamp=none", str(dsp_out)], env=env)
            else:
                _run_checked(
                    [
                        blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-shared", "-fPIC",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-I", lv2_inc,
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        str(REPO_ROOT / "shims" / "lv2" / "lv2_adapter.c"),
                        str(core_lib),
                        "-lpthread", "-lm", "-ldl",
                        "-o", str(dsp_out),
                    ],
                    env=env,
                )

            if use_gui and is_macos and ui_dylib_name:
                fonts_hdr = work / "blood_default_fonts.h"
                _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env); _embed_plugin_assets(work, manifest_path, env)
                key_def = "-DBLOOD_UI_KEY_INPUT=1" if _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key") else "-DBLOOD_UI_NO_KEY=1"
                ui_out = lv2_bundle / ui_dylib_name
                _run_checked(
                    [
                        blood_cc, "-O2", "-Wall", "-Wextra", "-Werror", "-fobjc-arc",
                        f'-DBLOOD_PLUGIN_MANIFEST_HEADER="{profile_hdr}"',
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-DBLOOD_UI_METAL=1",
                        key_def,
                        "-dynamiclib",
                        "-I", lv2_inc,
                        "-I", str(work),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "ui_native"),
                        "-I", str(REPO_ROOT / "shims" / "clap_entry"),
                        str(REPO_ROOT / "shims" / "lv2" / "lv2_ui_macos.m"),
                        str(REPO_ROOT / "shims" / "clap_entry" / "blood_clap_gui_macos.m"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_macos.m"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_metal.m"),
                        str(core_lib),
                        "-framework", "Cocoa", "-framework", "CoreGraphics", "-framework", "CoreText",
                        "-framework", "Metal", "-framework", "QuartzCore", "-framework", "ImageIO",
                        "-lpthread", "-lm",
                        "-Wl,-exported_symbol,_lv2ui_descriptor",
                        "-o", str(ui_out),
                    ],
                    env=env,
                )
                _run_checked(["codesign", "--force", "--sign", "-", "--timestamp=none", str(ui_out)], env=env)
            produced.append(lv2_bundle)

        if "wam2" in formats:
            assert wasm_file is not None
            wam2_dir = out_dir / "wam2"
            wam2_dir.mkdir(parents=True, exist_ok=True)
            _run_checked(
                [
                    sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"),
                    "--manifest", str(manifest_path),
                    "--emit-wam2", str(wam2_dir),
                    "--wasm", str(wasm_file),
                ],
                env=env,
            )
            produced.append(wam2_dir)

        if "wclap" in formats:
            wclap_dir = out_dir / "wclap"
            wclap_dir.mkdir(parents=True, exist_ok=True)
            _run_checked(
                [
                    "bash", str(REPO_ROOT / "shims" / "web" / "wclap" / "build_wclap.sh"),
                    "--name", name,
                    "--slug", slug,
                    "--manifest", str(manifest_path),
                    "--pkg", resolved_entry_pkg,
                    "--rt-prefix", rt_prefix,
                    "--out-dir", str(wclap_dir),
                ],
                cwd=ws_cwd,
                env=env,
            )
            produced.append(wclap_dir / f"{name}.wclap.wasm")

        if "standalone" in formats:
            assert core_lib is not None
            miniaudio_dir = REPO_ROOT / "build" / "deps" / "miniaudio"
            _ensure_miniaudio(miniaudio_dir)
            if is_macos:
                exe_out = out_dir / f"{name}_standalone"
                if use_gui:
                    fonts_hdr = work / "blood_default_fonts.h"
                    _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env); _embed_plugin_assets(work, manifest_path, env)
                    in_ch = sum(int(b.get("channels", 2)) for b in p0.get("in_buses", []))
                    out_ch = sum(int(b.get("channels", 2)) for b in p0.get("out_buses", []))
                    cmd = [
                        blood_cc, "-fobjc-arc", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-DBLOOD_UI_CANVAS=1",
                        "-DBLOOD_UI_METAL=1",
                        "-DBLOOD_STANDALONE_AUDIO=1",
                        "-DBLOOD_STANDALONE_PLUGIN_INDEX=0u",
                        f"-DBLOOD_STANDALONE_AUDIO_IN={in_ch}u",
                        f"-DBLOOD_STANDALONE_AUDIO_OUT={out_ch}u",
                        f'-DBLOOD_STANDALONE_TITLE="{p0["name"]}"',
                    ]
                    if _staticlib_has_symbol(core_lib, "blood_dsp_v1_gui_key"):
                        cmd.append("-DBLOOD_UI_KEY_INPUT=1")
                    cmd.extend([
                        "-I", str(work),
                        "-I", str(miniaudio_dir),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        "-I", str(REPO_ROOT / "shims" / "ui_native"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_macos.m"),
                        str(REPO_ROOT / "shims" / "ui_native" / "blood_ui_metal.m"),
                        str(REPO_ROOT / "shims" / "standalone" / "blood_standalone_gui_macos.m"),
                        str(core_lib),
                        "-framework", "Cocoa", "-framework", "CoreGraphics", "-framework", "CoreText",
                        "-framework", "Metal", "-framework", "QuartzCore", "-framework", "ImageIO",
                        "-framework", "CoreAudio", "-framework", "AudioToolbox",
                        "-framework", "CoreMIDI", "-framework", "CoreFoundation",
                        "-lpthread", "-lm",
                        "-o", str(exe_out),
                    ])
                    _run_checked(cmd, env=env)
                else:
                    _run_checked(
                        [
                            blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            f"-DBLOOD_RT_PREFIX={rt_prefix}",
                            "-I", str(miniaudio_dir),
                            "-I", str(REPO_ROOT / "shims" / "include"),
                            str(REPO_ROOT / "shims" / "standalone" / "standalone_main.c"),
                            str(core_lib),
                            "-framework", "CoreAudio", "-framework", "CoreFoundation", "-framework", "AudioToolbox",
                            "-lpthread", "-lm",
                            "-o", str(exe_out),
                        ],
                        env=env,
                    )
                _run_checked(["codesign", "--force", "--sign", "-", "--timestamp=none", str(exe_out)], env=env)
                produced.append(exe_out)
            elif is_windows:
                win_cc, is_msvc = _win_compiler(blood_cc)
                exe_out = out_dir / f"{name}_standalone.exe"
                if is_msvc:
                    _run_checked(
                        [
                            win_cc, "/nologo", "/std:c11", "/O2", "/W3",
                            f"/DBLOOD_RT_PREFIX={rt_prefix}",
                            "/I", str(miniaudio_dir),
                            "/I", str(REPO_ROOT / "shims" / "include"),
                            str(REPO_ROOT / "shims" / "standalone" / "standalone_main.c"),
                            str(core_lib),
                            "ole32.lib", "winmm.lib",
                            f"/Fe:{exe_out}",
                        ],
                        env=env,
                    )
                else:
                    _run_checked(
                        [
                            win_cc, "-std=c11", "-O2", "-Wall", "-Wextra",
                            f"-DBLOOD_RT_PREFIX={rt_prefix}",
                            "-I", str(miniaudio_dir),
                            "-I", str(REPO_ROOT / "shims" / "include"),
                            str(REPO_ROOT / "shims" / "standalone" / "standalone_main.c"),
                            str(core_lib),
                            "-lole32", "-lwinmm",
                            "-o", str(exe_out),
                        ],
                        env=env,
                    )
                produced.append(exe_out)
            else:
                exe_out = out_dir / f"{name}_standalone"
                _run_checked(
                    [
                        blood_cc, "-std=c11", "-O2", "-Wall", "-Wextra",
                        f"-DBLOOD_RT_PREFIX={rt_prefix}",
                        "-I", str(miniaudio_dir),
                        "-I", str(REPO_ROOT / "shims" / "include"),
                        str(REPO_ROOT / "shims" / "standalone" / "standalone_main.c"),
                        str(core_lib),
                        "-lpthread", "-lm", "-ldl",
                        "-o", str(exe_out),
                    ],
                    env=env,
                )
                produced.append(exe_out)

    print(f"\n[OK] Bundled '{name}' ({', '.join(formats)}) -> {out_dir}")
    for p in produced:
        print(f"  - {p}")
    return 0


def _scaffold_archetype_files(
    archetype: str,
    slug: str,
    title: str,
    vendor: str,
    url: str,
) -> tuple[dict, str]:
    """Return `(plugin_json_dict, pure_blood_source)` for zero-FFI `caps: []` plugin."""
    plugin_id = f"com.example.{slug}"
    subt = _auv2_subtype_from_slug(slug, title)

    if archetype == "fx":
        manifest = {
            "vendor": vendor,
            "url": url,
            "email": "mailto:dev@example.com",
            "license": "https://spdx.org/licenses/MIT",
            "project_uri": f"https://example.com/projects/{slug}",
            "project_name": title,
            "version": "0.1.0",
            "auv2_manufacturer": "BlDs",
            "id": plugin_id,
            "name": title,
            "desc": f"{title} stereo audio effect written in pure Blood DSP (zero-FFI)",
            "vst3_features": "Fx|Tools",
            "vst3_cid": _cid_from_id(plugin_id),
            "auv2_type": "aufx",
            "auv2_subt": subt,
            "in_buses": [{"id": 0, "symbol": "in", "name": "Main Input", "channels": 2, "is_main": True}],
            "out_buses": [{"id": 1, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": True}],
            "has_note_in": False,
            "has_note_out": False,
            "clap_features": ["audio-effect", "stereo"],
            "lv2_uri": f"https://example.com/plugins/{slug}",
            "lv2_class": "lv2:UtilityPlugin",
            "params": [
                {"id": 0, "symbol": "gain", "name": "Gain", "module": "Main", "min": 0.0, "max": 2.0, "default": 1.0},
                {"id": 1, "symbol": "mix", "name": "Mix", "module": "Main", "min": 0.0, "max": 100.0, "default": 100.0, "units": "%"},
            ],
        }
        src = (
            f"namespace {slug}\n\n"
            f"// Pure `caps: []` Blood DSP stereo FX — zero FFI boilerplate!\n"
            f"// Bundle directly with `blood-dsp bundle <this_dir>`.\n\n"
            f"pub const PARAM_GAIN: u32 = 0u32\n"
            f"pub const PARAM_MIX: u32 = 1u32\n"
            f"pub const PARAM_COUNT: u32 = 2u32\n"
            f"pub const STATE_SCHEMA_VER: u32 = 1u32\n\n"
            f"pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {{\n"
            f'    if id == PARAM_GAIN {{\n'
            f'        return blood_dsp_params.spec.ParamSpec.linear(0u32, "gain", "Gain", "Main", 0.0, 2.0, 1.0, blood_dsp_params.spec.UnitKind.None)\n'
            f'    }}\n'
            f'    blood_dsp_params.spec.ParamSpec.linear(1u32, "mix", "Mix", "Main", 0.0, 100.0, 100.0, blood_dsp_params.spec.UnitKind.Percent)\n'
            f"}}\n\n"
            f"pub linear struct {title}Shared {{\n"
            f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
            f"}}\n\n"
            f"pub linear struct {title}Audio {{\n"
            f"    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>\n"
            f"    pub last_gen: u64\n"
            f"    pub sample_rate: f64\n"
            f"    pub gain: f32\n"
            f"    pub mix: f32\n"
            f"    pub scratch_l: Vec<f32>\n"
            f"    pub scratch_r: Vec<f32>\n"
            f"}}\n\n"
            f"pub fn create_pair() -> ({title}Shared, {title}Audio) {{\n"
            f"    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())\n"
            f"    let i = 0u32\n"
            f"    while i < PARAM_COUNT {{\n"
            f"        let spec = param_spec_of(i)\n"
            f"        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()\n"
            f"        store.set_normalized_from(i.to_u64(), norm, .StateRestore)\n"
            f"        i = i + 1u32\n"
            f"    }}\n"
            f"    let st = std.sync.Shared.new(move store)\n"
            f"    let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}\n"
            f"    let au = {title}Audio {{\n"
            f"        store: .Some(move st)\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        gain: 1.0f32\n"
            f"        mix: 1.0f32\n"
            f"        scratch_l: Vec.filled<f32>(4096u64, 0.0f32)\n"
            f"        scratch_r: Vec.filled<f32>(4096u64, 0.0f32)\n"
            f"    }}\n"
            f"    (move sh, move au)\n"
            f"}}\n\n"
            f"pub fn {title}Audio.empty_sentinel() -> {title}Audio {{\n"
            f"    {title}Audio {{\n"
            f"        store: .None\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        gain: 1.0f32\n"
            f"        mix: 1.0f32\n"
            f"        scratch_l: Vec.new<f32>()\n"
            f"        scratch_r: Vec.new<f32>()\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
            f"    let {title}Shared {{ store }} = move s\n"
            f"    store.release()\n"
            f"}}\n\n"
            f"pub fn {title}Audio.destroy(move a: {title}Audio) {{\n"
            f"    let {title}Audio {{ store, last_gen: _, sample_rate: _, gain: _, mix: _, scratch_l, scratch_r }} = move a\n"
            f"    match move store {{ .Some(s) => s.release(), .None => {{}} }}\n"
            f"    let _ = move scratch_l\n"
            f"    let _ = move scratch_r\n"
            f"}}\n\n"
            f"pub fn {title}Audio.prepare(mut a: {title}Audio, sample_rate: f64, max_block: u32) {{\n"
            f"    a.sample_rate = if sample_rate > 1000.0 {{ sample_rate }} else {{ 48000.0 }}\n"
            f"    let cap = if max_block > 4096u32 {{ max_block.to_u64() }} else {{ 4096u64 }}\n"
            f"    if a.scratch_l.len() < cap {{\n"
            f"        a.scratch_l = Vec.filled<f32>(cap, 0.0f32)\n"
            f"        a.scratch_r = Vec.filled<f32>(cap, 0.0f32)\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.reset(mut a: {title}Audio) {{\n"
            f"    let _ = a\n"
            f"}}\n\n"
            f"pub fn {title}Audio.set_param(mut a: {title}Audio, id: u32, plain: f64) {{\n"
            f"    if id == PARAM_GAIN {{\n"
            f"        a.gain = blood_dsp_core.math.clamp_f64(plain, 0.0, 2.0).to_f32()\n"
            f"    }} else if id == PARAM_MIX {{\n"
            f"        a.mix = (blood_dsp_core.math.clamp_f64(plain, 0.0, 100.0) * 0.01).to_f32()\n"
            f"    }}\n"
            f"}}\n\n"
            f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
            f"pub fn {title}Audio.process_stereo(a: {title}Audio, in_l: f32, in_r: f32) -> (f32, f32) {{\n"
            f"    let dry = 1.0f32 - a.mix\n"
            f"    let wl = blood_dsp_core.math.flush_denormal_f32(in_l * a.gain)\n"
            f"    let wr = blood_dsp_core.math.flush_denormal_f32(in_r * a.gain)\n"
            f"    let yl = blood_dsp_core.math.safe_output_f32(in_l * dry + wl * a.mix, 4.0f32)\n"
            f"    let yr = blood_dsp_core.math.safe_output_f32(in_r * dry + wr * a.mix, 4.0f32)\n"
            f"    (yl, yr)\n"
            f"}}\n"
        )
        return manifest, src

    if archetype == "synth":
        manifest = {
            "vendor": vendor,
            "url": url,
            "email": "mailto:dev@example.com",
            "license": "https://spdx.org/licenses/MIT",
            "project_uri": f"https://example.com/projects/{slug}",
            "project_name": title,
            "version": "0.1.0",
            "auv2_manufacturer": "BlDs",
            "id": plugin_id,
            "name": title,
            "desc": f"{title} synthesizer written in pure Blood DSP (zero-FFI)",
            "vst3_features": "Instrument|Synth",
            "vst3_cid": _cid_from_id(plugin_id),
            "auv2_type": "aumu",
            "auv2_subt": subt,
            "in_buses": [],
            "out_buses": [{"id": 0, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": True}],
            "has_note_in": True,
            "has_note_out": False,
            "clap_features": ["instrument", "synthesizer", "stereo"],
            "lv2_uri": f"https://example.com/plugins/{slug}",
            "lv2_class": "lv2:InstrumentPlugin",
            "voice_count": 1,
            "params": [
                {"id": 0, "symbol": "cutoff", "name": "Cutoff", "module": "Filter", "min": 100.0, "max": 12000.0, "default": 2400.0, "units": "Hz"},
                {"id": 1, "symbol": "gain", "name": "Output", "module": "Out", "min": 0.0, "max": 1.0, "default": 0.5},
            ],
        }
        src = (
            f"namespace {slug}\n\n"
            f"// Pure `caps: []` Blood DSP stereo synthesizer — zero FFI boilerplate!\n"
            f"// Bundle directly with `blood-dsp bundle <this_dir>`.\n\n"
            f"pub const PARAM_CUTOFF: u32 = 0u32\n"
            f"pub const PARAM_GAIN: u32 = 1u32\n"
            f"pub const PARAM_COUNT: u32 = 2u32\n"
            f"pub const STATE_SCHEMA_VER: u32 = 1u32\n\n"
            f"pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {{\n"
            f"    if id == PARAM_CUTOFF {{\n"
            f'        return blood_dsp_params.spec.ParamSpec.linear(0u32, "cutoff", "Cutoff", "Filter", 100.0, 12000.0, 2400.0, blood_dsp_params.spec.UnitKind.Hertz)\n'
            f"    }}\n"
            f'    blood_dsp_params.spec.ParamSpec.linear(1u32, "gain", "Output", "Out", 0.0, 1.0, 0.5, blood_dsp_params.spec.UnitKind.None)\n'
            f"}}\n\n"
            f"pub linear struct {title}Shared {{\n"
            f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
            f"}}\n\n"
            f"pub linear struct {title}Audio {{\n"
            f"    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>\n"
            f"    pub last_gen: u64\n"
            f"    pub sample_rate: f64\n"
            f"    pub cutoff_hz: f32\n"
            f"    pub gain: f32\n"
            f"    pub phase: f32\n"
            f"    pub freq_hz: f32\n"
            f"    pub active_key: i32\n"
            f"    pub gate: bool\n"
            f"    pub velocity: f32\n"
            f"    pub env: f32\n"
            f"    pub lp_state: f32\n"
            f"}}\n\n"
            f"pub fn create_pair() -> ({title}Shared, {title}Audio) {{\n"
            f"    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())\n"
            f"    let i = 0u32\n"
            f"    while i < PARAM_COUNT {{\n"
            f"        let spec = param_spec_of(i)\n"
            f"        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()\n"
            f"        store.set_normalized_from(i.to_u64(), norm, .StateRestore)\n"
            f"        i = i + 1u32\n"
            f"    }}\n"
            f"    let st = std.sync.Shared.new(move store)\n"
            f"    let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}\n"
            f"    let au = {title}Audio {{\n"
            f"        store: .Some(move st)\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        cutoff_hz: 2400.0f32\n"
            f"        gain: 0.5f32\n"
            f"        phase: 0.0f32\n"
            f"        freq_hz: 261.6256f32\n"
            f"        active_key: -1i32\n"
            f"        gate: false\n"
            f"        velocity: 0.0f32\n"
            f"        env: 0.0f32\n"
            f"        lp_state: 0.0f32\n"
            f"    }}\n"
            f"    (move sh, move au)\n"
            f"}}\n\n"
            f"pub fn {title}Audio.empty_sentinel() -> {title}Audio {{\n"
            f"    {title}Audio {{\n"
            f"        store: .None\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        cutoff_hz: 2400.0f32\n"
            f"        gain: 0.5f32\n"
            f"        phase: 0.0f32\n"
            f"        freq_hz: 261.6256f32\n"
            f"        active_key: -1i32\n"
            f"        gate: false\n"
            f"        velocity: 0.0f32\n"
            f"        env: 0.0f32\n"
            f"        lp_state: 0.0f32\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
            f"    let {title}Shared {{ store }} = move s\n"
            f"    store.release()\n"
            f"}}\n\n"
            f"pub fn {title}Audio.destroy(move a: {title}Audio) {{\n"
            f"    let {title}Audio {{\n"
            f"        store, last_gen: _, sample_rate: _, cutoff_hz: _, gain: _,\n"
            f"        phase: _, freq_hz: _, active_key: _, gate: _, velocity: _, env: _, lp_state: _\n"
            f"    }} = move a\n"
            f"    match move store {{ .Some(s) => s.release(), .None => {{}} }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.prepare(mut a: {title}Audio, sample_rate: f64) {{\n"
            f"    a.sample_rate = if sample_rate > 1000.0 {{ sample_rate }} else {{ 48000.0 }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.reset(mut a: {title}Audio) {{\n"
            f"    a.phase = 0.0f32\n"
            f"    a.active_key = -1i32\n"
            f"    a.gate = false\n"
            f"    a.env = 0.0f32\n"
            f"    a.lp_state = 0.0f32\n"
            f"}}\n\n"
            f"pub fn {title}Audio.set_param(mut a: {title}Audio, id: u32, plain: f64) {{\n"
            f"    if id == PARAM_CUTOFF {{\n"
            f"        a.cutoff_hz = blood_dsp_core.math.clamp_f64(plain, 100.0, 12000.0).to_f32()\n"
            f"    }} else if id == PARAM_GAIN {{\n"
            f"        a.gain = blood_dsp_core.math.clamp_f64(plain, 0.0, 1.0).to_f32()\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.note_on(mut a: {title}Audio, _ch: u8, key: u8, vel: f32) {{\n"
            f"    a.active_key = key.to_i32()\n"
            f"    a.freq_hz = blood_dsp_core.math.midi_note_to_hz_f64(key.to_f64()).to_f32()\n"
            f"    a.velocity = blood_dsp_core.math.clamp_f32(vel, 0.05f32, 1.0f32)\n"
            f"    a.gate = true\n"
            f"}}\n\n"
            f"pub fn {title}Audio.note_off(mut a: {title}Audio, _ch: u8, key: u8) {{\n"
            f"    if a.active_key == key.to_i32() {{\n"
            f"        a.gate = false\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.all_notes_off(mut a: {title}Audio) {{\n"
            f"    a.gate = false\n"
            f"    a.active_key = -1i32\n"
            f"}}\n\n"
            f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
            f"pub fn {title}Audio.render_stereo(mut a: {title}Audio) -> (f32, f32) {{\n"
            f"    let target = if a.gate {{ a.velocity }} else {{ 0.0f32 }}\n"
            f"    let rate = if a.gate {{ 0.008f32 }} else {{ 0.0008f32 }}\n"
            f"    a.env = blood_dsp_core.math.flush_denormal_f32(a.env + (target - a.env) * rate)\n"
            f"    if a.env <= 0.00001f32 && !a.gate {{\n"
            f"        a.env = 0.0f32\n"
            f"        a.lp_state = 0.0f32\n"
            f"        return (0.0f32, 0.0f32)\n"
            f"    }}\n"
            f"    let sr = if a.sample_rate > 1000.0 {{ a.sample_rate.to_f32() }} else {{ 48000.0f32 }}\n"
            f"    let dt = blood_dsp_core.math.clamp_f32(a.freq_hz / sr, 0.0001f32, 0.45f32)\n"
            f"    let saw = 2.0f32 * a.phase - 1.0f32 - blood_dsp_core.math.poly_blep_f32(a.phase, dt)\n"
            f"    a.phase = a.phase + dt\n"
            f"    if a.phase >= 1.0f32 {{ a.phase = a.phase - 1.0f32 }}\n"
            f"    let alpha = blood_dsp_core.math.clamp_f32((6.2831853f32 * a.cutoff_hz) / (6.2831853f32 * a.cutoff_hz + sr), 0.002f32, 0.95f32)\n"
            f"    a.lp_state = blood_dsp_core.math.flush_denormal_f32(a.lp_state + alpha * (saw - a.lp_state))\n"
            f"    let y = blood_dsp_core.math.safe_output_f32(a.lp_state * a.env * a.gain, 2.0f32)\n"
            f"    (y, y)\n"
            f"}}\n"
        )
        return manifest, src

    if archetype == "midi-fx":
        manifest = {
            "vendor": vendor,
            "url": url,
            "email": "mailto:dev@example.com",
            "license": "https://spdx.org/licenses/MIT",
            "project_uri": f"https://example.com/projects/{slug}",
            "project_name": title,
            "version": "0.1.0",
            "auv2_manufacturer": "BlDs",
            "id": plugin_id,
            "name": title,
            "desc": f"{title} MIDI note effect written in pure Blood DSP (zero-FFI)",
            "vst3_features": "Fx|Tools",
            "vst3_cid": _cid_from_id(plugin_id),
            "auv2_type": "aumi",
            "auv2_subt": subt,
            "in_buses": [],
            "out_buses": [],
            "has_note_in": True,
            "has_note_out": True,
            "clap_features": ["note-effect", "utility"],
            "lv2_uri": f"https://example.com/plugins/{slug}",
            "lv2_class": "lv2:UtilityPlugin",
            "params": [
                {"id": 0, "symbol": "transpose", "name": "Transpose", "module": "MIDI", "min": -24.0, "max": 24.0, "default": 0.0, "stepped": True, "units": "st"},
                {"id": 1, "symbol": "velocity", "name": "Velocity", "module": "MIDI", "min": 0.0, "max": 200.0, "default": 100.0, "units": "%"},
            ],
        }
        src = (
            f"namespace {slug}\n\n"
            f"// Pure `caps: []` Blood DSP 0->0 MIDI note effect — zero FFI boilerplate!\n"
            f"// Bundle directly with `blood-dsp bundle <this_dir>`.\n\n"
            f"pub const PARAM_TRANSPOSE: u32 = 0u32\n"
            f"pub const PARAM_VELOCITY: u32 = 1u32\n"
            f"pub const PARAM_COUNT: u32 = 2u32\n"
            f"pub const STATE_SCHEMA_VER: u32 = 1u32\n\n"
            f"@derive(Copy, Eq)\n"
            f"pub struct MidiOutSlot {{\n"
            f"    pub offset: u32\n"
            f"    pub status: u8\n"
            f"    pub d1: u8\n"
            f"    pub d2: u8\n"
            f"}}\n\n"
            f"pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {{\n"
            f"    if id == PARAM_TRANSPOSE {{\n"
            f'        let s = blood_dsp_params.spec.ParamSpec.linear(0u32, "transpose", "Transpose", "MIDI", -24.0, 24.0, 0.0, blood_dsp_params.spec.UnitKind.Semitones)\n'
            f"        s.scale = .Stepped\n"
            f"        s.decimals = 0u8\n"
            f"        return s\n"
            f"    }}\n"
            f'    blood_dsp_params.spec.ParamSpec.linear(1u32, "velocity", "Velocity", "MIDI", 0.0, 200.0, 100.0, blood_dsp_params.spec.UnitKind.Percent)\n'
            f"}}\n\n"
            f"pub linear struct {title}Shared {{\n"
            f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
            f"}}\n\n"
            f"pub linear struct {title}Audio {{\n"
            f"    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>\n"
            f"    pub last_gen: u64\n"
            f"    pub sample_rate: f64\n"
            f"    pub transpose: i32\n"
            f"    pub vel_scale: f32\n"
            f"    pub out_q: [MidiOutSlot; 64]\n"
            f"    pub out_head: u64\n"
            f"    pub out_count: u64\n"
            f"}}\n\n"
            f"priv fn empty_slot() -> MidiOutSlot {{\n"
            f"    MidiOutSlot {{ offset: 0u32, status: 0u8, d1: 0u8, d2: 0u8 }}\n"
            f"}}\n\n"
            f"pub fn create_pair() -> ({title}Shared, {title}Audio) {{\n"
            f"    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())\n"
            f"    let i = 0u32\n"
            f"    while i < PARAM_COUNT {{\n"
            f"        let spec = param_spec_of(i)\n"
            f"        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()\n"
            f"        store.set_normalized_from(i.to_u64(), norm, .StateRestore)\n"
            f"        i = i + 1u32\n"
            f"    }}\n"
            f"    let st = std.sync.Shared.new(move store)\n"
            f"    let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}\n"
            f"    let au = {title}Audio {{\n"
            f"        store: .Some(move st)\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        transpose: 0i32\n"
            f"        vel_scale: 1.0f32\n"
            f"        out_q: [empty_slot(); 64]\n"
            f"        out_head: 0u64\n"
            f"        out_count: 0u64\n"
            f"    }}\n"
            f"    (move sh, move au)\n"
            f"}}\n\n"
            f"pub fn {title}Audio.empty_sentinel() -> {title}Audio {{\n"
            f"    {title}Audio {{\n"
            f"        store: .None\n"
            f"        last_gen: 0u64\n"
            f"        sample_rate: 48000.0\n"
            f"        transpose: 0i32\n"
            f"        vel_scale: 1.0f32\n"
            f"        out_q: [empty_slot(); 64]\n"
            f"        out_head: 0u64\n"
            f"        out_count: 0u64\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
            f"    let {title}Shared {{ store }} = move s\n"
            f"    store.release()\n"
            f"}}\n\n"
            f"pub fn {title}Audio.destroy(move a: {title}Audio) {{\n"
            f"    let {title}Audio {{ store, last_gen: _, sample_rate: _, transpose: _, vel_scale: _, out_q: _, out_head: _, out_count: _ }} = move a\n"
            f"    match move store {{ .Some(s) => s.release(), .None => {{}} }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.prepare(mut a: {title}Audio, sample_rate: f64) {{\n"
            f"    a.sample_rate = if sample_rate > 1000.0 {{ sample_rate }} else {{ 48000.0 }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.reset(mut a: {title}Audio) {{\n"
            f"    a.out_head = 0u64\n"
            f"    a.out_count = 0u64\n"
            f"}}\n\n"
            f"pub fn {title}Audio.set_param(mut a: {title}Audio, id: u32, plain: f64) {{\n"
            f"    if id == PARAM_TRANSPOSE {{\n"
            f"        a.transpose = std.f64.round(blood_dsp_core.math.clamp_f64(plain, -24.0, 24.0)).to_i32()\n"
            f"    }} else if id == PARAM_VELOCITY {{\n"
            f"        a.vel_scale = (blood_dsp_core.math.clamp_f64(plain, 0.0, 200.0) * 0.01).to_f32()\n"
            f"    }}\n"
            f"}}\n\n"
            f"priv fn enqueue_midi(mut a: {title}Audio, offset: u32, status: u8, d1: u8, d2: u8) {{\n"
            f"    if a.out_count >= 64u64 {{ return }}\n"
            f"    let idx = (a.out_head + a.out_count) & 63u64\n"
            f"    a.out_q[idx] = MidiOutSlot {{ offset, status, d1, d2 }}\n"
            f"    a.out_count = a.out_count + 1u64\n"
            f"}}\n\n"
            f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
            f"pub fn {title}Audio.on_midi1(mut a: {title}Audio, sample_offset: u32, status: u8, d1: u8, d2: u8) {{\n"
            f"    let hi = status & 0xF0u8\n"
            f"    if hi == 0x90u8 || hi == 0x80u8 {{\n"
            f"        let k = (d1 & 0x7Fu8).to_i32() + a.transpose\n"
            f"        let kc = if k < 0i32 {{ 0u8 }} else if k > 127i32 {{ 127u8 }} else {{ k.to_u8() }}\n"
            f"        let v = if hi == 0x90u8 && d2 > 0u8 {{\n"
            f"            blood_dsp_core.math.clamp_f32(d2.to_f32() * a.vel_scale, 1.0f32, 127.0f32).to_u8()\n"
            f"        }} else {{\n"
            f"            d2\n"
            f"        }}\n"
            f"        enqueue_midi(mut a, sample_offset, status, kc, v)\n"
            f"    }} else {{\n"
            f"        enqueue_midi(mut a, sample_offset, status, d1, d2)\n"
            f"    }}\n"
            f"}}\n\n"
            f"pub fn {title}Audio.tick_midi(mut a: {title}Audio, _frames: u32) {{\n"
            f"    let _ = a\n"
            f"}}\n\n"
            f"pub fn {title}Audio.pop_midi_out(mut a: {title}Audio) -> Option<(u32, u8, u8, u8)> {{\n"
            f"    if a.out_count == 0u64 {{ return .None }}\n"
            f"    let item = a.out_q[a.out_head]\n"
            f"    a.out_head = (a.out_head + 1u64) & 63u64\n"
            f"    a.out_count = a.out_count - 1u64\n"
            f"    .Some((item.offset, item.status, item.d1, item.d2))\n"
            f"}}\n"
        )
        return manifest, src

    # archetype == "hw-editor" (0->2 hardware synth editor + MIDI CC output + audio preview)
    manifest = {
        "vendor": vendor,
        "url": url,
        "email": "mailto:dev@example.com",
        "license": "https://spdx.org/licenses/MIT",
        "project_uri": f"https://example.com/projects/{slug}",
        "project_name": title,
        "version": "0.1.0",
        "auv2_manufacturer": "BlDs",
        "id": plugin_id,
        "name": title,
        "desc": f"{title} hardware synth editor & MIDI CC controller written in pure Blood DSP (zero-FFI)",
        "vst3_features": "Instrument|Synth",
        "vst3_cid": _cid_from_id(plugin_id),
        "auv2_type": "aumu",
        "auv2_subt": subt,
        "in_buses": [],
        "out_buses": [{"id": 0, "symbol": "out", "name": "Preview Output", "channels": 2, "is_main": True}],
        "has_note_in": True,
        "has_note_out": True,
        "clap_features": ["instrument", "synthesizer", "utility", "stereo"],
        "lv2_uri": f"https://example.com/plugins/{slug}",
        "lv2_class": "lv2:InstrumentPlugin",
        "voice_count": 1,
        "params": [
            {"id": 0, "symbol": "cutoff_cc", "name": "Cutoff CC", "module": "Synth", "min": 0.0, "max": 127.0, "default": 64.0, "stepped": True},
            {"id": 1, "symbol": "res_cc", "name": "Resonance CC", "module": "Synth", "min": 0.0, "max": 127.0, "default": 32.0, "stepped": True},
            {"id": 2, "symbol": "preview_gain", "name": "Preview", "module": "Out", "min": 0.0, "max": 1.0, "default": 0.35},
        ],
    }
    src = (
        f"namespace {slug}\n\n"
        f"// Pure `caps: []` Blood DSP hardware synth editor & MIDI controller — zero FFI boilerplate!\n"
        f"// Bundle directly with `blood-dsp bundle <this_dir>`.\n\n"
        f"pub const PARAM_CUTOFF_CC: u32 = 0u32\n"
        f"pub const PARAM_RES_CC: u32 = 1u32\n"
        f"pub const PARAM_PREVIEW: u32 = 2u32\n"
        f"pub const PARAM_COUNT: u32 = 3u32\n"
        f"pub const STATE_SCHEMA_VER: u32 = 1u32\n\n"
        f"@derive(Copy, Eq)\n"
        f"pub struct MidiOutSlot {{\n"
        f"    pub offset: u32\n"
        f"    pub status: u8\n"
        f"    pub d1: u8\n"
        f"    pub d2: u8\n"
        f"}}\n\n"
        f"pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {{\n"
        f"    if id == PARAM_CUTOFF_CC {{\n"
        f'        let s = blood_dsp_params.spec.ParamSpec.linear(0u32, "cutoff_cc", "Cutoff CC", "Synth", 0.0, 127.0, 64.0, blood_dsp_params.spec.UnitKind.None)\n'
        f"        s.scale = .Stepped; s.decimals = 0u8\n"
        f"        return s\n"
        f"    }}\n"
        f"    if id == PARAM_RES_CC {{\n"
        f'        let s = blood_dsp_params.spec.ParamSpec.linear(1u32, "res_cc", "Resonance CC", "Synth", 0.0, 127.0, 32.0, blood_dsp_params.spec.UnitKind.None)\n'
        f"        s.scale = .Stepped; s.decimals = 0u8\n"
        f"        return s\n"
        f"    }}\n"
        f'    blood_dsp_params.spec.ParamSpec.linear(2u32, "preview_gain", "Preview", "Out", 0.0, 1.0, 0.35, blood_dsp_params.spec.UnitKind.None)\n'
        f"}}\n\n"
        f"pub linear struct {title}Shared {{\n"
        f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
        f"}}\n\n"
        f"pub linear struct {title}Audio {{\n"
        f"    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>\n"
        f"    pub last_gen: u64\n"
        f"    pub sample_rate: f64\n"
        f"    pub cutoff_cc: u8\n"
        f"    pub res_cc: u8\n"
        f"    pub preview_gain: f32\n"
        f"    pub phase: f32\n"
        f"    pub freq_hz: f32\n"
        f"    pub active_key: i32\n"
        f"    pub gate: bool\n"
        f"    pub env: f32\n"
        f"    pub lp_state: f32\n"
        f"    pub out_q: [MidiOutSlot; 64]\n"
        f"    pub out_head: u64\n"
        f"    pub out_count: u64\n"
        f"}}\n\n"
        f"priv fn empty_slot() -> MidiOutSlot {{\n"
        f"    MidiOutSlot {{ offset: 0u32, status: 0u8, d1: 0u8, d2: 0u8 }}\n"
        f"}}\n\n"
        f"pub fn create_pair() -> ({title}Shared, {title}Audio) {{\n"
        f"    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())\n"
        f"    let i = 0u32\n"
        f"    while i < PARAM_COUNT {{\n"
        f"        let spec = param_spec_of(i)\n"
        f"        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()\n"
        f"        store.set_normalized_from(i.to_u64(), norm, .StateRestore)\n"
        f"        i = i + 1u32\n"
        f"    }}\n"
        f"    let st = std.sync.Shared.new(move store)\n"
        f"    let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}\n"
        f"    let au = {title}Audio {{\n"
        f"        store: .Some(move st)\n"
        f"        last_gen: 0u64\n"
        f"        sample_rate: 48000.0\n"
        f"        cutoff_cc: 64u8\n"
        f"        res_cc: 32u8\n"
        f"        preview_gain: 0.35f32\n"
        f"        phase: 0.0f32\n"
        f"        freq_hz: 261.6256f32\n"
        f"        active_key: -1i32\n"
        f"        gate: false\n"
        f"        env: 0.0f32\n"
        f"        lp_state: 0.0f32\n"
        f"        out_q: [empty_slot(); 64]\n"
        f"        out_head: 0u64\n"
        f"        out_count: 0u64\n"
        f"    }}\n"
        f"    (move sh, move au)\n"
        f"}}\n\n"
        f"pub fn {title}Audio.empty_sentinel() -> {title}Audio {{\n"
        f"    {title}Audio {{\n"
        f"        store: .None\n"
        f"        last_gen: 0u64\n"
        f"        sample_rate: 48000.0\n"
        f"        cutoff_cc: 64u8\n"
        f"        res_cc: 32u8\n"
        f"        preview_gain: 0.35f32\n"
        f"        phase: 0.0f32\n"
        f"        freq_hz: 261.6256f32\n"
        f"        active_key: -1i32\n"
        f"        gate: false\n"
        f"        env: 0.0f32\n"
        f"        lp_state: 0.0f32\n"
        f"        out_q: [empty_slot(); 64]\n"
        f"        out_head: 0u64\n"
        f"        out_count: 0u64\n"
        f"    }}\n"
        f"}}\n\n"
        f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
        f"    let {title}Shared {{ store }} = move s\n"
        f"    store.release()\n"
        f"}}\n\n"
        f"pub fn {title}Audio.destroy(move a: {title}Audio) {{\n"
        f"    let {title}Audio {{\n"
        f"        store, last_gen: _, sample_rate: _, cutoff_cc: _, res_cc: _, preview_gain: _,\n"
        f"        phase: _, freq_hz: _, active_key: _, gate: _, env: _, lp_state: _,\n"
        f"        out_q: _, out_head: _, out_count: _\n"
        f"    }} = move a\n"
        f"    match move store {{ .Some(s) => s.release(), .None => {{}} }}\n"
        f"}}\n\n"
        f"pub fn {title}Audio.prepare(mut a: {title}Audio, sample_rate: f64) {{\n"
        f"    a.sample_rate = if sample_rate > 1000.0 {{ sample_rate }} else {{ 48000.0 }}\n"
        f"}}\n\n"
        f"pub fn {title}Audio.reset(mut a: {title}Audio) {{\n"
        f"    a.phase = 0.0f32\n"
        f"    a.active_key = -1i32\n"
        f"    a.gate = false\n"
        f"    a.env = 0.0f32\n"
        f"    a.lp_state = 0.0f32\n"
        f"    a.out_head = 0u64\n"
        f"    a.out_count = 0u64\n"
        f"}}\n\n"
        f"priv fn enqueue_midi(mut a: {title}Audio, offset: u32, status: u8, d1: u8, d2: u8) {{\n"
        f"    if a.out_count >= 64u64 {{ return }}\n"
        f"    let idx = (a.out_head + a.out_count) & 63u64\n"
        f"    a.out_q[idx] = MidiOutSlot {{ offset, status, d1, d2 }}\n"
        f"    a.out_count = a.out_count + 1u64\n"
        f"}}\n\n"
        f"pub fn {title}Audio.set_param(mut a: {title}Audio, id: u32, plain: f64) {{\n"
        f"    if id == PARAM_CUTOFF_CC {{\n"
        f"        let v = std.f64.round(blood_dsp_core.math.clamp_f64(plain, 0.0, 127.0)).to_u8()\n"
        f"        if v != a.cutoff_cc {{\n"
        f"            a.cutoff_cc = v\n"
        f"            enqueue_midi(mut a, 0u32, 0xB0u8, 74u8, v)\n"
        f"        }}\n"
        f"    }} else if id == PARAM_RES_CC {{\n"
        f"        let v = std.f64.round(blood_dsp_core.math.clamp_f64(plain, 0.0, 127.0)).to_u8()\n"
        f"        if v != a.res_cc {{\n"
        f"            a.res_cc = v\n"
        f"            enqueue_midi(mut a, 0u32, 0xB0u8, 71u8, v)\n"
        f"        }}\n"
        f"    }} else if id == PARAM_PREVIEW {{\n"
        f"        a.preview_gain = blood_dsp_core.math.clamp_f64(plain, 0.0, 1.0).to_f32()\n"
        f"    }}\n"
        f"}}\n\n"
        f"pub fn {title}Audio.on_midi1(mut a: {title}Audio, sample_offset: u32, status: u8, d1: u8, d2: u8) {{\n"
        f"    let hi = status & 0xF0u8\n"
        f"    if hi == 0x90u8 && d2 > 0u8 {{\n"
        f"        a.active_key = (d1 & 0x7Fu8).to_i32()\n"
        f"        a.freq_hz = blood_dsp_core.math.midi_note_to_hz_f64((d1 & 0x7Fu8).to_f64()).to_f32()\n"
        f"        a.gate = true\n"
        f"    }} else if hi == 0x80u8 || (hi == 0x90u8 && d2 == 0u8) {{\n"
        f"        if a.active_key == (d1 & 0x7Fu8).to_i32() {{ a.gate = false }}\n"
        f"    }} else if hi == 0xB0u8 && (d1 == 120u8 || d1 == 123u8) {{\n"
        f"        a.gate = false\n"
        f"        a.active_key = -1i32\n"
        f"    }}\n"
        f"    enqueue_midi(mut a, sample_offset, status, d1, d2)\n"
        f"}}\n\n"
        f"pub fn {title}Audio.all_notes_off(mut a: {title}Audio) {{\n"
        f"    a.gate = false\n"
        f"    a.active_key = -1i32\n"
        f"}}\n\n"
        f"pub fn {title}Audio.pop_midi_out(mut a: {title}Audio) -> Option<(u32, u8, u8, u8)> {{\n"
        f"    if a.out_count == 0u64 {{ return .None }}\n"
        f"    let item = a.out_q[a.out_head]\n"
        f"    a.out_head = (a.out_head + 1u64) & 63u64\n"
        f"    a.out_count = a.out_count - 1u64\n"
        f"    .Some((item.offset, item.status, item.d1, item.d2))\n"
        f"}}\n\n"
        f"@budget(max_heap_allocs: 0, max_buffer_copies: 0)\n"
        f"pub fn {title}Audio.render_stereo(mut a: {title}Audio) -> (f32, f32) {{\n"
        f"    let target = if a.gate {{ 1.0f32 }} else {{ 0.0f32 }}\n"
        f"    let rate = if a.gate {{ 0.01f32 }} else {{ 0.001f32 }}\n"
        f"    a.env = blood_dsp_core.math.flush_denormal_f32(a.env + (target - a.env) * rate)\n"
        f"    if a.env <= 0.00001f32 && !a.gate {{\n"
        f"        a.env = 0.0f32\n"
        f"        a.lp_state = 0.0f32\n"
        f"        return (0.0f32, 0.0f32)\n"
        f"    }}\n"
        f"    let sr = if a.sample_rate > 1000.0 {{ a.sample_rate.to_f32() }} else {{ 48000.0f32 }}\n"
        f"    let dt = blood_dsp_core.math.clamp_f32(a.freq_hz / sr, 0.0001f32, 0.45f32)\n"
        f"    let saw = 2.0f32 * a.phase - 1.0f32 - blood_dsp_core.math.poly_blep_f32(a.phase, dt)\n"
        f"    a.phase = a.phase + dt\n"
        f"    if a.phase >= 1.0f32 {{ a.phase = a.phase - 1.0f32 }}\n"
        f"    let fc = 150.0f32 + (a.cutoff_cc.to_f32() / 127.0f32) * 8000.0f32\n"
        f"    let alpha = blood_dsp_core.math.clamp_f32((6.2831853f32 * fc) / (6.2831853f32 * fc + sr), 0.002f32, 0.95f32)\n"
        f"    a.lp_state = blood_dsp_core.math.flush_denormal_f32(a.lp_state + alpha * (saw - a.lp_state))\n"
        f"    let y = blood_dsp_core.math.safe_output_f32(a.lp_state * a.env * a.preview_gain, 2.0f32)\n"
        f"    (y, y)\n"
        f"}}\n"
    )
    return manifest, src


def _scaffold_gui_file(slug: str, title: str, archetype: str) -> str:
    """Return a clean pure-Blood `Canvas2D` starter UI (`ui.blood`) wired to ParamStore + UndoStack."""
    sub_map = {
        "fx": "STEREO AUDIO EFFECT · BLOOD DSP",
        "synth": "SYNTHESIZER · BLOOD DSP",
        "midi-fx": "MIDI NOTE EFFECT · BLOOD DSP",
        "hw-editor": "HARDWARE SYNTH EDITOR · BLOOD DSP",
    }
    subtitle = sub_map.get(archetype, "BLOOD DSP PLUGIN")
    return (
        f"namespace {slug}.ui\n\n"
        f"// Pure `caps: []` Tier-2 Canvas2D starter GUI — renders via Metal GPU / CoreGraphics,\n"
        f"// Direct2D, Cairo/Pango, UIKit (iOS AUv3), and HTML5 Canvas2D.\n\n"
        f"pub const GUI_W: u32 = 520u32\n"
        f"pub const GUI_H: u32 = 280u32\n"
        f"const PI_F32: f32 = 3.14159265f32\n"
        f"const KNOB_R: f32 = 34.0f32\n"
        f"const KNOB_Y: f32 = 152.0f32\n\n"
        f"pub struct {title}UiState {{\n"
        f"    pub canvas: blood_dsp_ui.canvas.Canvas2D\n"
        f"    pub undo: blood_dsp_params.undo.UndoStack\n"
        f"    pub fmt_buf: Vec<u8>\n"
        f"    pub drag_param: i32\n"
        f"    pub drag_start_y: f32\n"
        f"    pub drag_start_norm: f32\n"
        f"    pub hover_param: i32\n"
        f"    pub last_gen: u64\n"
        f"    pub dirty: bool\n"
        f"}}\n\n"
        f"pub fn {title}UiState.new() -> {title}UiState {{\n"
        f"    {title}UiState {{\n"
        f"        canvas: blood_dsp_ui.canvas.Canvas2D.new(GUI_W, GUI_H)\n"
        f"        undo: blood_dsp_params.undo.UndoStack.new(64u64)\n"
        f"        fmt_buf: Vec.with_capacity<u8>(64u64)\n"
        f"        drag_param: -1i32\n"
        f"        drag_start_y: 0.0f32\n"
        f"        drag_start_norm: 0.0f32\n"
        f"        hover_param: -1i32\n"
        f"        last_gen: 0u64\n"
        f"        dirty: true\n"
        f"    }}\n"
        f"}}\n\n"
        f"pub fn knob_center(param_id: u32) -> (f32, f32) {{\n"
        f"    let count = {slug}.PARAM_COUNT\n"
        f"    let span = GUI_W.to_f32() - 80.0f32\n"
        f"    let step = span / (if count > 0u32 {{ count.to_f32() }} else {{ 1.0f32 }})\n"
        f"    let cx = 40.0f32 + step * (param_id.to_f32() + 0.5f32)\n"
        f"    (cx, KNOB_Y)\n"
        f"}}\n\n"
        f"priv fn hit_knob(x: f32, y: f32) -> i32 {{\n"
        f"    let i = 0u32\n"
        f"    while i < {slug}.PARAM_COUNT {{\n"
        f"        let (cx, cy) = knob_center(i)\n"
        f"        let dx = x - cx\n"
        f"        let dy = y - cy\n"
        f"        if dx * dx + dy * dy <= (KNOB_R + 12.0f32) * (KNOB_R + 12.0f32) {{\n"
        f"            return i.to_i32()\n"
        f"        }}\n"
        f"        i = i + 1u32\n"
        f"    }}\n"
        f"    -1i32\n"
        f"}}\n\n"
        f"pub fn {title}UiState.handle_pointer(\n"
        f"    mut u: {title}UiState,\n"
        f"    store: std.sync.Shared<blood_dsp_params.store.ParamStore>,\n"
        f"    kind: u32,\n"
        f"    x: f32,\n"
        f"    y: f32,\n"
        f"    delta: f32,\n"
        f"    modifiers: u32,\n"
        f") {{\n"
        f"    if kind == blood_dsp_ui.canvas.PTR_DOWN {{\n"
        f"        let hit = hit_knob(x, y)\n"
        f"        u.drag_param = hit\n"
        f"        u.drag_start_y = y\n"
        f"        if hit >= 0i32 {{\n"
        f"            let pid = hit.to_u32()\n"
        f"            let spec = {slug}.param_spec_of(pid)\n"
        f"            let n = std.sync.Shared.with(store, {{ st => st.get_normalized(pid.to_u64()) }})\n"
        f"            u.drag_start_norm = n\n"
        f"            let plain = blood_dsp_params.spec.denormalize_norm(spec, n.to_f64())\n"
        f"            u.undo.begin_gesture(pid, plain)\n"
        f"            u.dirty = true\n"
        f"        }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_DRAG {{\n"
        f"        if u.drag_param >= 0i32 {{\n"
        f"            let pid = u.drag_param.to_u32()\n"
        f"            let sens = if (modifiers & 1u32) != 0u32 {{ 0.0012f32 }} else {{ 0.0055f32 }}\n"
        f"            let next = blood_dsp_core.math.clamp_f32(u.drag_start_norm + (u.drag_start_y - y) * sens, 0.0f32, 1.0f32)\n"
        f"            std.sync.Shared.with(store, {{ st => st.set_normalized_from(pid.to_u64(), next, .PluginUi) }})\n"
        f"            let spec = {slug}.param_spec_of(pid)\n"
        f"            let plain = blood_dsp_params.spec.denormalize_norm(spec, next.to_f64())\n"
        f"            u.undo.update_gesture(pid, plain)\n"
        f"            u.dirty = true\n"
        f"        }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_UP {{\n"
        f"        if u.drag_param >= 0i32 {{\n"
        f"            let spec = {slug}.param_spec_of(u.drag_param.to_u32())\n"
        f"            u.undo.commit_gesture(spec.name)\n"
        f"            u.drag_param = -1i32\n"
        f"            u.dirty = true\n"
        f"        }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_DOUBLE_CLICK {{\n"
        f"        let hit = hit_knob(x, y)\n"
        f"        if hit >= 0i32 {{\n"
        f"            let pid = hit.to_u32()\n"
        f"            let spec = {slug}.param_spec_of(pid)\n"
        f"            let old_n = std.sync.Shared.with(store, {{ st => st.get_normalized(pid.to_u64()) }})\n"
        f"            let old_p = blood_dsp_params.spec.denormalize_norm(spec, old_n.to_f64())\n"
        f"            let def_n = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()\n"
        f"            std.sync.Shared.with(store, {{ st => st.set_normalized_from(pid.to_u64(), def_n, .PluginUi) }})\n"
        f"            u.undo.push_single(spec.name, pid, old_p, spec.default_plain)\n"
        f"            u.dirty = true\n"
        f"        }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_SCROLL {{\n"
        f"        let hit = hit_knob(x, y)\n"
        f"        if hit >= 0i32 {{\n"
        f"            let pid = hit.to_u32()\n"
        f"            let cur = std.sync.Shared.with(store, {{ st => st.get_normalized(pid.to_u64()) }})\n"
        f"            let step = if (modifiers & 1u32) != 0u32 {{ 0.004f32 }} else {{ 0.02f32 }}\n"
        f"            let next = blood_dsp_core.math.clamp_f32(cur + delta * step, 0.0f32, 1.0f32)\n"
        f"            std.sync.Shared.with(store, {{ st => st.set_normalized_from(pid.to_u64(), next, .PluginUi) }})\n"
        f"            u.dirty = true\n"
        f"        }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_MOVE {{\n"
        f"        let h = hit_knob(x, y)\n"
        f"        if h != u.hover_param {{ u.hover_param = h; u.dirty = true }}\n"
        f"    }} else if kind == blood_dsp_ui.canvas.PTR_LEAVE {{\n"
        f"        if u.hover_param != -1i32 {{ u.hover_param = -1i32; u.dirty = true }}\n"
        f"    }}\n"
        f"}}\n\n"
        f"priv fn apply_undo_deltas(\n"
        f"    store: std.sync.Shared<blood_dsp_params.store.ParamStore>,\n"
        f"    deltas: Vec<blood_dsp_params.undo.ParamDelta>,\n"
        f"    redo: bool,\n"
        f") {{\n"
        f"    let i = 0u64\n"
        f"    while i < deltas.len() {{\n"
        f"        let d = deltas[i]\n"
        f"        let spec = {slug}.param_spec_of(d.param_id)\n"
        f"        let plain = if redo {{ d.new_plain }} else {{ d.old_plain }}\n"
        f"        let norm = blood_dsp_params.spec.normalize_plain(spec, plain).to_f32()\n"
        f"        std.sync.Shared.with(store, {{ st => st.set_normalized_from(d.param_id.to_u64(), norm, .PluginUi) }})\n"
        f"        i = i + 1u64\n"
        f"    }}\n"
        f"}}\n\n"
        f"pub fn {title}UiState.handle_key(\n"
        f"    mut u: {title}UiState,\n"
        f"    store: std.sync.Shared<blood_dsp_params.store.ParamStore>,\n"
        f"    kind: u32,\n"
        f"    codepoint: u32,\n"
        f"    modifiers: u32,\n"
        f") -> bool {{\n"
        f"    let has_cmd_or_ctrl = (modifiers & (blood_dsp_ui.scene.MOD_CMD | blood_dsp_ui.scene.MOD_CTRL)) != 0u32\n"
        f"    let has_shift = (modifiers & blood_dsp_ui.scene.MOD_SHIFT) != 0u32\n"
        f"    if kind == blood_dsp_ui.canvas.KEY_CHAR && has_cmd_or_ctrl {{\n"
        f"        let is_z = codepoint == 122u32 || codepoint == 90u32 || codepoint == 26u32\n"
        f"        let is_y = codepoint == 121u32 || codepoint == 89u32 || codepoint == 25u32\n"
        f"        if is_z && !has_shift {{\n"
        f"            match u.undo.undo_entry() {{\n"
        f"                .Some(entry) => {{\n"
        f"                    apply_undo_deltas(store, entry.deltas, false)\n"
        f"                    u.dirty = true\n"
        f"                    return true\n"
        f"                }}\n"
        f"                .None => return false,\n"
        f"            }}\n"
        f"        }}\n"
        f"        if (is_z && has_shift) || is_y {{\n"
        f"            match u.undo.redo_entry() {{\n"
        f"                .Some(entry) => {{\n"
        f"                    apply_undo_deltas(store, entry.deltas, true)\n"
        f"                    u.dirty = true\n"
        f"                    return true\n"
        f"                }}\n"
        f"                .None => return false,\n"
        f"            }}\n"
        f"        }}\n"
        f"    }}\n"
        f"    false\n"
        f"}}\n\n"
        f"pub fn {title}UiState.build_canvas(\n"
        f"    mut u: {title}UiState,\n"
        f"    store: std.sync.Shared<blood_dsp_params.store.ParamStore>,\n"
        f") -> bool {{\n"
        f"    let gen = std.sync.Shared.with(store, {{ st => st.generation() }})\n"
        f"    if !u.dirty && gen == u.last_gen {{ return false }}\n"
        f"    u.last_gen = gen\n"
        f"    u.dirty = false\n\n"
        f"    let bg_top = blood_dsp_ui.scene.Color.rgb(24u8, 27u8, 36u8)\n"
        f"    let bg_bot = blood_dsp_ui.scene.Color.rgb(14u8, 16u8, 22u8)\n"
        f"    let panel_bg = blood_dsp_ui.scene.Color.rgb(20u8, 23u8, 31u8)\n"
        f"    let border = blood_dsp_ui.scene.Color.rgb(44u8, 51u8, 68u8)\n"
        f"    let accent = blood_dsp_ui.scene.Color.rgb(220u8, 31u8, 58u8)\n"
        f"    let cap_top = blood_dsp_ui.scene.Color.rgb(54u8, 60u8, 76u8)\n"
        f"    let cap_bot = blood_dsp_ui.scene.Color.rgb(28u8, 32u8, 42u8)\n"
        f"    let track = blood_dsp_ui.scene.Color.rgb(40u8, 46u8, 60u8)\n"
        f"    let txt_hi = blood_dsp_ui.scene.Color.rgb(238u8, 241u8, 247u8)\n"
        f"    let txt_lo = blood_dsp_ui.scene.Color.rgb(148u8, 160u8, 182u8)\n\n"
        f"    u.canvas.clear(GUI_W, GUI_H)\n"
        f"    u.canvas.cursor = if u.drag_param >= 0i32 || u.hover_param >= 0i32 {{\n"
        f"        blood_dsp_ui.canvas.CURSOR_UP_DOWN\n"
        f"    }} else {{\n"
        f"        blood_dsp_ui.canvas.CURSOR_ARROW\n"
        f"    }}\n\n"
        f"    // Chassis & header\n"
        f"    u.canvas.fill_rrect_vgrad(blood_dsp_ui.scene.Rect.new(0.0f32, 0.0f32, GUI_W.to_f32(), GUI_H.to_f32()), bg_top, bg_bot, 0.0f32)\n"
        f"    u.canvas.fill_rrect(blood_dsp_ui.scene.Rect.new(0.0f32, 0.0f32, GUI_W.to_f32(), 3.0f32), accent, 0.0f32)\n"
        f'    u.canvas.text(24.0f32, 26.0f32, "{title}", 20.0f32, txt_hi, blood_dsp_ui.canvas.FONT_CHAKRA_BOLD, blood_dsp_ui.canvas.ALIGN_LEFT, blood_dsp_ui.canvas.VALIGN_MIDDLE, 0.8f32)\n'
        f'    u.canvas.text(24.0f32, 46.0f32, "{subtitle}", 10.0f32, txt_lo, blood_dsp_ui.canvas.FONT_JBMONO_MEDIUM, blood_dsp_ui.canvas.ALIGN_LEFT, blood_dsp_ui.canvas.VALIGN_MIDDLE, 1.1f32)\n'
        f"    u.canvas.fill_rrect(blood_dsp_ui.scene.Rect.new(18.0f32, 66.0f32, GUI_W.to_f32() - 36.0f32, GUI_H.to_f32() - 84.0f32), panel_bg, 12.0f32)\n"
        f"    u.canvas.stroke_rrect(blood_dsp_ui.scene.Rect.new(18.0f32, 66.0f32, GUI_W.to_f32() - 36.0f32, GUI_H.to_f32() - 84.0f32), border, 12.0f32, 1.2f32)\n\n"
        f"    // Parameter rotary knobs\n"
        f"    let start_ang = 0.75f32 * PI_F32\n"
        f"    let sweep = 1.5f32 * PI_F32\n"
        f"    let i = 0u32\n"
        f"    while i < {slug}.PARAM_COUNT {{\n"
        f"        let spec = {slug}.param_spec_of(i)\n"
        f"        let norm = blood_dsp_core.math.clamp_f32(\n"
        f"            std.sync.Shared.with(store, {{ st => st.get_normalized(i.to_u64()) }}),\n"
        f"            0.0f32, 1.0f32,\n"
        f"        )\n"
        f"        let plain = blood_dsp_params.spec.denormalize_norm(spec, norm.to_f64())\n"
        f"        let (cx, cy) = knob_center(i)\n"
        f"        let active = u.drag_param == i.to_i32() || u.hover_param == i.to_i32()\n"
        f"        let val_ang = start_ang + norm * sweep\n\n"
        f"        u.canvas.arc(cx, cy, KNOB_R + 7.0f32, start_ang, start_ang + sweep, track, 4.0f32)\n"
        f"        if norm > 0.004f32 {{\n"
        f"            u.canvas.arc(cx, cy, KNOB_R + 7.0f32, start_ang, val_ang, accent, 4.0f32)\n"
        f"        }}\n"
        f"        u.canvas.fill_circle_vgrad(cx, cy, KNOB_R - 2.0f32, cap_top, cap_bot)\n"
        f"        u.canvas.stroke_circle(cx, cy, KNOB_R - 2.0f32, if active {{ accent }} else {{ border }}, if active {{ 1.8f32 }} else {{ 1.2f32 }})\n"
        f"        let px0 = cx + std.f32.cos(val_ang) * 8.0f32\n"
        f"        let py0 = cy + std.f32.sin(val_ang) * 8.0f32\n"
        f"        let px1 = cx + std.f32.cos(val_ang) * (KNOB_R - 6.0f32)\n"
        f"        let py1 = cy + std.f32.sin(val_ang) * (KNOB_R - 6.0f32)\n"
        f"        u.canvas.line_round(px0, py0, px1, py1, txt_hi, 2.6f32)\n\n"
        f"        u.canvas.text(cx, cy - KNOB_R - 24.0f32, spec.name, 12.0f32, txt_hi, blood_dsp_ui.canvas.FONT_CHAKRA_SEMIBOLD, blood_dsp_ui.canvas.ALIGN_CENTER, blood_dsp_ui.canvas.VALIGN_MIDDLE, 0.8f32)\n"
        f"        blood_dsp_params.format.format_plain_bytes(spec, plain, mut u.fmt_buf)\n"
        f"        u.canvas.text_bytes_slice(cx, cy + KNOB_R + 26.0f32, u.fmt_buf.view_of(), 12.0f32, txt_lo, blood_dsp_ui.canvas.FONT_JBMONO_MEDIUM, blood_dsp_ui.canvas.ALIGN_CENTER, blood_dsp_ui.canvas.VALIGN_MIDDLE, 0.4f32)\n"
        f"        i = i + 1u32\n"
        f"    }}\n"
        f"    true\n"
        f"}}\n"
    )


def _scaffold_tests_file(archetype: str, slug: str, title: str, has_gui: bool) -> str:
    """Return a passing starter `<slug>_tests.blood` suite for `blood test --release`."""
    if archetype == "fx":
        dsp_test = (
            f'test "fx_processes_finite_stereo" {{\n'
            f"    let (sh, au) = {slug}.create_pair()\n"
            f"    au.prepare(48000.0, 128u32)\n"
            f"    au.set_param({slug}.PARAM_GAIN, 0.5)\n"
            f"    au.set_param({slug}.PARAM_MIX, 100.0)\n"
            f"    let (yl, yr) = au.process_stereo(0.8f32, -0.4f32)\n"
            f"    assert(yl > 0.39f32 && yl < 0.41f32)\n"
            f"    assert(yr > -0.21f32 && yr < -0.19f32)\n"
            f"    sh.destroy()\n"
            f"    au.destroy()\n"
            f"}}\n"
        )
    elif archetype == "synth":
        dsp_test = (
            f'test "synth_renders_note_audio" {{\n'
            f"    let (sh, au) = {slug}.create_pair()\n"
            f"    au.prepare(48000.0)\n"
            f"    au.note_on(0u8, 60u8, 0.9f32)\n"
            f"    let peak = 0.0f32\n"
            f"    let i = 0u32\n"
            f"    while i < 256u32 {{\n"
            f"        let (yl, yr) = au.render_stereo()\n"
            f"        assert(yl == yl && yr == yr)\n"
            f"        let a = if yl < 0.0f32 {{ -yl }} else {{ yl }}\n"
            f"        if a > peak {{ peak = a }}\n"
            f"        i = i + 1u32\n"
            f"    }}\n"
            f"    assert(peak > 0.01f32)\n"
            f"    sh.destroy()\n"
            f"    au.destroy()\n"
            f"}}\n"
        )
    elif archetype == "midi-fx":
        dsp_test = (
            f'test "midi_fx_transposes_notes" {{\n'
            f"    let (sh, au) = {slug}.create_pair()\n"
            f"    au.prepare(48000.0)\n"
            f"    au.set_param({slug}.PARAM_TRANSPOSE, 7.0)\n"
            f"    au.on_midi1(12u32, 0x90u8, 60u8, 100u8)\n"
            f"    match au.pop_midi_out() {{\n"
            f"        .Some((off, st, d1, d2)) => {{\n"
            f"            assert(off == 12u32 && st == 0x90u8 && d1 == 67u8 && d2 == 100u8)\n"
            f"        }}\n"
            f"        .None => assert(false)\n"
            f"    }}\n"
            f"    sh.destroy()\n"
            f"    au.destroy()\n"
            f"}}\n"
        )
    else:
        dsp_test = (
            f'test "hw_editor_emits_cc_and_preview" {{\n'
            f"    let (sh, au) = {slug}.create_pair()\n"
            f"    au.prepare(48000.0)\n"
            f"    au.set_param({slug}.PARAM_CUTOFF_CC, 96.0)\n"
            f"    match au.pop_midi_out() {{\n"
            f"        .Some((_, st, cc, val)) => assert(st == 0xB0u8 && cc == 74u8 && val == 96u8)\n"
            f"        .None => assert(false)\n"
            f"    }}\n"
            f"    au.on_midi1(0u32, 0x90u8, 60u8, 100u8)\n"
            f"    let peak = 0.0f32\n"
            f"    let i = 0u32\n"
            f"    while i < 256u32 {{\n"
            f"        let (yl, _) = au.render_stereo()\n"
            f"        let a = if yl < 0.0f32 {{ -yl }} else {{ yl }}\n"
            f"        if a > peak {{ peak = a }}\n"
            f"        i = i + 1u32\n"
            f"    }}\n"
            f"    assert(peak > 0.01f32)\n"
            f"    sh.destroy()\n"
            f"    au.destroy()\n"
            f"}}\n"
        )

    gui_test = ""
    if has_gui:
        gui_test = (
            f'\ntest "gui_renders_handles_drag_and_undo_redo" {{\n'
            f"    let (sh, au) = {slug}.create_pair()\n"
            f"    assert(sh.gui_build_canvas())\n"
            f"    assert(sh.ui.len() == 1u64 && sh.ui[0].canvas.cmds.len() > 8u64)\n"
            f"    let (kx, ky) = {slug}.ui.knob_center(0u32)\n"
            f"    let before = std.sync.Shared.with(sh.store, {{ st => st.get_normalized(0u64) }})\n"
            f"    sh.gui_pointer(blood_dsp_ui.canvas.PTR_DOWN, kx, ky, 0.0f32, 0u32)\n"
            f"    sh.gui_pointer(blood_dsp_ui.canvas.PTR_DRAG, kx, ky - 40.0f32, 0.0f32, 0u32)\n"
            f"    sh.gui_pointer(blood_dsp_ui.canvas.PTR_UP, kx, ky - 40.0f32, 0.0f32, 0u32)\n"
            f"    let after = std.sync.Shared.with(sh.store, {{ st => st.get_normalized(0u64) }})\n"
            f"    assert(after > before)\n"
            f"    assert(sh.gui_key(blood_dsp_ui.canvas.KEY_CHAR, 122u32, blood_dsp_ui.scene.MOD_CMD))\n"
            f"    let undone = std.sync.Shared.with(sh.store, {{ st => st.get_normalized(0u64) }})\n"
            f"    assert(std.f32.abs(undone - before) < 0.001f32)\n"
            f"    assert(sh.gui_key(blood_dsp_ui.canvas.KEY_CHAR, 122u32, blood_dsp_ui.scene.MOD_CMD | blood_dsp_ui.scene.MOD_SHIFT))\n"
            f"    let redone = std.sync.Shared.with(sh.store, {{ st => st.get_normalized(0u64) }})\n"
            f"    assert(std.f32.abs(redone - after) < 0.001f32)\n"
            f"    assert(sh.gui_key(blood_dsp_ui.canvas.KEY_CHAR, 122u32, blood_dsp_ui.scene.MOD_CTRL))\n"
            f"    assert(sh.gui_key(blood_dsp_ui.canvas.KEY_CHAR, 121u32, blood_dsp_ui.scene.MOD_CTRL))\n"
            f"    assert(sh.gui_build_canvas())\n"
            f"    sh.destroy()\n"
            f"    au.destroy()\n"
            f"}}\n"
        )

    return (
        f"namespace {slug}.tests\n\n"
        f'test "default_params_within_spec" {{\n'
        f"    let i = 0u32\n"
        f"    while i < {slug}.PARAM_COUNT {{\n"
        f"        let spec = {slug}.param_spec_of(i)\n"
        f"        assert(spec.default_plain >= spec.min && spec.default_plain <= spec.max)\n"
        f"        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain)\n"
        f"        let back = blood_dsp_params.spec.denormalize_norm(spec, norm)\n"
        f"        assert(std.f64.abs(back - spec.default_plain) < 1.0e-5)\n"
        f"        i = i + 1u32\n"
        f"    }}\n"
        f"}}\n\n"
        f"{dsp_test}"
        f"{gui_test}"
    )


def _wire_gui_into_dsp_src(dsp_src: str, slug: str, title: str) -> str:
    """Attach `pub ui: Vec<...>` and Canvas2D hooks to a scaffolded pure plugin."""
    src = dsp_src.replace(
        f"pub linear struct {title}Shared {{\n"
        f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
        f"}}",
        f"pub linear struct {title}Shared {{\n"
        f"    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>\n"
        f"    pub ui: Vec<{slug}.ui.{title}UiState>\n"
        f"}}",
        1,
    )
    src = src.replace(
        f"let sh = {title}Shared {{ store: std.sync.Shared.share(st) }}",
        f"let sh = {title}Shared {{ store: std.sync.Shared.share(st), ui: Vec.new<{slug}.ui.{title}UiState>() }}",
        1,
    )
    src = src.replace(
        f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
        f"    let {title}Shared {{ store }} = move s\n"
        f"    store.release()\n"
        f"}}",
        f"pub fn {title}Shared.destroy(move s: {title}Shared) {{\n"
        f"    let {title}Shared {{ store, ui }} = move s\n"
        f"    store.release()\n"
        f"    let _ = move ui\n"
        f"}}\n\n"
        f"pub fn {title}Shared.gui_build_canvas(mut s: {title}Shared) -> bool {{\n"
        f"    if s.ui.len() == 0u64 {{ s.ui.push({slug}.ui.{title}UiState.new()) }}\n"
        f"    s.ui[0].build_canvas(s.store)\n"
        f"}}\n\n"
        f"pub fn {title}Shared.gui_pointer(\n"
        f"    mut s: {title}Shared,\n"
        f"    kind: u32,\n"
        f"    x: f32,\n"
        f"    y: f32,\n"
        f"    delta: f32,\n"
        f"    modifiers: u32,\n"
        f") {{\n"
        f"    if s.ui.len() == 0u64 {{ s.ui.push({slug}.ui.{title}UiState.new()) }}\n"
        f"    s.ui[0].handle_pointer(s.store, kind, x, y, delta, modifiers)\n"
        f"}}\n\n"
        f"pub fn {title}Shared.gui_key(\n"
        f"    mut s: {title}Shared,\n"
        f"    kind: u32,\n"
        f"    codepoint: u32,\n"
        f"    modifiers: u32,\n"
        f") -> bool {{\n"
        f"    if s.ui.len() == 0u64 {{ s.ui.push({slug}.ui.{title}UiState.new()) }}\n"
        f"    s.ui[0].handle_key(s.store, kind, codepoint, modifiers)\n"
        f"}}",
        1,
    )
    return src


def cmd_new(args: argparse.Namespace) -> int:
    slug = re.sub(r"[^a-zA-Z0-9_]", "_", args.name.lower().replace("-", "_").replace(" ", "_")).strip("_")
    if not slug:
        print("ERROR: Plugin name must contain at least one alphanumeric character.", file=sys.stderr)
        return 2
    title = "".join(w.capitalize() for w in slug.split("_") if w)
    out = Path(args.dir) / slug
    out.mkdir(parents=True, exist_ok=True)
    has_gui = bool(args.gui)

    manifest, dsp_src = _scaffold_archetype_files(
        archetype=args.archetype,
        slug=slug,
        title=title,
        vendor=args.vendor,
        url=args.url,
    )
    if has_gui:
        manifest["has_gui"] = True
        manifest["gui"] = {"width": 520, "height": 280}
        dsp_src = _wire_gui_into_dsp_src(dsp_src, slug, title)

    manifest_path = out / "plugin.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    dep_names = ["blood_dsp_core", "blood_dsp_params"]
    if args.archetype in ("midi-fx", "hw-editor"):
        dep_names.append("blood_dsp_midi")
    if has_gui:
        dep_names.append("blood_dsp_ui")

    if args.workspace_deps:
        dep_lines = "\n".join(f'        Dep {{ name: "{d}" }}' for d in dep_names)
    else:
        if args.sdk_branch:
            ref_field = f'branch: "{args.sdk_branch}"'
        else:
            ref_field = f'tag: "{args.sdk_tag or DEFAULT_SDK_TAG}"'
        dep_lines = "\n".join(
            f'        Dep {{\n'
            f'            name: "{d}"\n'
            f'            source: .Git {{\n'
            f'                url: "{args.sdk_url}"\n'
            f'                {ref_field}\n'
            f'                path: "packages/{d}"\n'
            f'            }}\n'
            f'        }}'
            for d in dep_names
        )

    (out / "package.blood").write_text(
        f'Package {{\n'
        f'    name: "{slug}"\n'
        f'    version: "0.1.0"\n'
        f'    caps: []\n'
        f'    deps: [\n'
        f'{dep_lines}\n'
        f'    ]\n'
        f'}}\n',
        encoding="utf-8",
    )
    (out / f"{slug}.blood").write_text(dsp_src, encoding="utf-8")
    (out / f"{slug}_tests.blood").write_text(
        _scaffold_tests_file(args.archetype, slug, title, has_gui),
        encoding="utf-8",
    )
    file_count = 4
    if has_gui:
        (out / "ui.blood").write_text(_scaffold_gui_file(slug, title, args.archetype), encoding="utf-8")
        file_count = 5

    if args.emit_entry:
        entry_out = Path(args.dir) / f"{slug}_entry"
        gen_entry_blood.generate_entry_package(
            manifest_path=manifest_path,
            plugin_dir=out,
            out_entry_dir=entry_out,
            entry_pkg_name=f"{slug}_entry",
            plugin_rel_path=f"../{slug}",
        )
        print(
            f"[OK] Scaffolded {args.archetype} plugin '{title}' at {out} "
            f"and custom C-ABI entry at {entry_out}"
        )
    else:
        gui_note = " + Canvas2D GUI" if has_gui else ""
        print(f"[OK] Scaffolded zero-FFI {args.archetype} plugin '{title}'{gui_note} at {out} (pure caps: [], {file_count} files)")
        print("Next steps:")
        if not args.workspace_deps:
            print(f"  cd {out} && blood pkg lock && blood test --release")
        print(f"  blood-dsp lint-rt {out}")
        print(f"  blood-dsp bundle {out} --out-dir dist")
    return 0


# ============================================================================
# `blood-dsp doctor` — Toolchain & Validator Environment Diagnostics
# ============================================================================

def _probe_cmd_output(cmd: list[str], timeout: float = 5.0) -> tuple[int, str]:
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=timeout,
        )
        return proc.returncode, (proc.stdout or "").strip()
    except Exception as exc:
        return -1, str(exc)


def _find_binary(candidates: list[str | Path | None]) -> str | None:
    for cand in candidates:
        if not cand:
            continue
        s = str(cand)
        if os.path.sep in s:
            p = Path(s).expanduser()
            if p.is_file() and os.access(p, os.X_OK):
                return str(p)
        else:
            found = shutil.which(s)
            if found:
                return found
    return None


def _macos_version_str() -> str:
    if platform.system() != "Darwin":
        return platform.platform()
    rc, out = _probe_cmd_output(["sw_vers", "-productVersion"])
    return f"macOS {out}" if rc == 0 and out else "macOS"


def _run_doctor_checks() -> list[dict[str, str]]:
    checks: list[dict[str, str]] = []
    home = Path.home()
    sys_name = platform.system()
    is_macos = sys_name == "Darwin"
    is_windows = sys_name == "Windows"
    mac_ver = _macos_version_str()

    # 1. blood (required 0.0.26)
    blood_path = _find_binary(["blood", home / ".blood" / "bin" / "blood", home / ".local" / "bin" / "blood"])
    if not blood_path:
        checks.append({
            "name": "blood",
            "status": "FAIL",
            "path": "",
            "version": "",
            "detail": f"not found; install Blood {REQUIRED_BLOOD_VERSION} (https://github.com/anomalyco/blood)",
        })
    else:
        rc, out = _probe_cmd_output([blood_path, "--version"])
        first = out.splitlines()[0] if out else ""
        m_ver = re.search(r"\b(\d+\.\d+\.\d+)\b", first)
        ver_num = m_ver.group(1) if m_ver else ""
        if rc != 0:
            status, detail = "FAIL", f"failed to query version: {first}"
        elif ver_num == REQUIRED_BLOOD_VERSION:
            status, detail = "PASS", f"verified Blood {REQUIRED_BLOOD_VERSION}"
        else:
            status, detail = "WARN", f"expected {REQUIRED_BLOOD_VERSION}, found {ver_num or 'unknown'}"
        checks.append({
            "name": "blood",
            "status": status,
            "path": blood_path,
            "version": first,
            "detail": detail,
        })

    # 2. BLOOD_CC (Clang 22 / 23.1.8+ / MSVC cl on Windows; avoid Clang 23.1.1 loop-vectorization miscompile)
    env_cc = os.environ.get("BLOOD_CC", "").strip()
    cc_path = _find_binary([
        env_cc if env_cc else None,
        "/opt/homebrew/opt/llvm@22/bin/clang" if is_macos else None,
        "/usr/local/opt/llvm@22/bin/clang" if is_macos else None,
        "clang-22",
        "clang",
        "cl" if is_windows else None,
    ])
    if is_macos:
        cc_install_hint = "install via `brew install llvm@22` and export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang"
    elif is_windows:
        cc_install_hint = "install LLVM/Clang (`winget install LLVM.LLVM`) or Visual Studio C++ Build Tools (`cl.exe`)"
    else:
        cc_install_hint = "install via `sudo apt-get install clang` (Clang 18+ or Clang 22; avoid 23.1.1)"
    if not cc_path:
        checks.append({
            "name": "BLOOD_CC",
            "status": "FAIL",
            "path": env_cc,
            "version": "",
            "detail": f"C compiler not found; {cc_install_hint}",
        })
    elif is_windows and Path(cc_path).stem.lower() == "cl":
        rc, out = _probe_cmd_output([cc_path])
        first = out.splitlines()[0] if out else "MSVC cl.exe"
        checks.append({
            "name": "BLOOD_CC",
            "status": "PASS",
            "path": cc_path,
            "version": first,
            "detail": "MSVC C/C++ compiler ready for Windows Direct2D/CLAP/VST3 shims",
        })
    else:
        rc, out = _probe_cmd_output([cc_path, "--version"])
        first = out.splitlines()[0] if out else ""
        m_cl = re.search(r"clang version (\d+)\.(\d+)\.(\d+)", first, re.IGNORECASE)
        major = int(m_cl.group(1)) if m_cl else 0
        ver_tuple = (int(m_cl.group(1)), int(m_cl.group(2)), int(m_cl.group(3))) if m_cl else (0, 0, 0)
        is_apple = "apple clang" in first.lower()
        if rc != 0:
            status, detail = "FAIL", f"failed to execute compiler: {first}"
        elif ver_tuple == (23, 1, 1):
            status = "FAIL"
            detail = "Clang 23.1.1 has a known Blood 0.0.26 loop-vectorization miscompile; use Clang 22 or 23.1.8+"
        elif is_apple:
            status = "WARN"
            detail = "Apple Clang detected; install Homebrew Clang 22 (`brew install llvm@22`)"
        elif major == 22 or ver_tuple >= (23, 1, 8):
            status = "PASS"
            detail = f"Clang {ver_tuple[0]}.{ver_tuple[1]}.{ver_tuple[2]} verified" + (" via BLOOD_CC" if env_cc else "")
        elif not is_macos and major >= 18 and major < 23:
            status = "PASS"
            detail = f"Clang {ver_tuple[0]}.{ver_tuple[1]}.{ver_tuple[2]} verified ({sys_name} Clang)"
        elif major >= 23:
            status = "WARN"
            detail = f"Clang {ver_tuple[0]}.{ver_tuple[1]}.{ver_tuple[2]} detected; prefer Clang 22 or 23.1.8+"
        else:
            status = "WARN"
            detail = f"Clang {major or 'unknown'} detected; {cc_install_hint}"
        checks.append({
            "name": "BLOOD_CC",
            "status": status,
            "path": cc_path,
            "version": first,
            "detail": detail,
        })

    # 3. wasm-ld
    wasm_ld_path = _find_binary([
        os.environ.get("BLOOD_WASM_LD"),
        "wasm-ld",
        "/opt/homebrew/bin/wasm-ld" if is_macos else None,
        "/opt/homebrew/opt/lld/bin/wasm-ld" if is_macos else None,
        "/usr/local/bin/wasm-ld",
    ])
    if is_macos:
        wasm_hint = "install via `brew install lld`"
    elif is_windows:
        wasm_hint = "install via `winget install LLVM.LLVM`"
    else:
        wasm_hint = "install via `sudo apt-get install lld`"
    if not wasm_ld_path:
        checks.append({
            "name": "wasm-ld",
            "status": "WARN" if is_windows else "FAIL",
            "path": "",
            "version": "",
            "detail": f"missing; {wasm_hint} (required for wasm/wam2/wclap)",
        })
    else:
        rc, out = _probe_cmd_output([wasm_ld_path, "--version"])
        first = out.splitlines()[0] if out else ""
        checks.append({
            "name": "wasm-ld",
            "status": "PASS" if rc == 0 else "WARN",
            "path": wasm_ld_path,
            "version": first,
            "detail": "ready for wasm32 / WAM 2.0 / WCLAP32 linking" if rc == 0 else f"version probe failed: {first}",
        })

    # Helper for standard --version / -v tools
    def _check_simple(
        name: str,
        candidates: list[str | Path | None],
        ver_args: list[str],
        missing_status: str,
        missing_hint: str,
        ok_detail: str,
    ) -> None:
        p = _find_binary(candidates)
        if not p:
            checks.append({
                "name": name,
                "status": missing_status,
                "path": "",
                "version": "",
                "detail": missing_hint,
            })
            return
        rc, out = _probe_cmd_output([p, *ver_args])
        first = out.splitlines()[0] if out else ""
        checks.append({
            "name": name,
            "status": "PASS" if rc == 0 else "WARN",
            "path": p,
            "version": first,
            "detail": ok_detail if rc == 0 else f"returned exit {rc}: {first}",
        })

    # 4. cmake & 5. ninja (optional — only needed for framework clap-wrapper repo builds)
    _check_simple(
        "cmake", ["cmake"], ["--version"], "SKIP" if not (REPO_ROOT / "justfile").is_file() else "WARN",
        "optional (only needed for framework clap-wrapper CMake builds)",
        "ready for CMake / clap-wrapper builds",
    )
    _check_simple(
        "ninja", ["ninja"], ["--version"], "SKIP" if not (REPO_ROOT / "justfile").is_file() else "WARN",
        "optional (only needed for framework clap-wrapper Ninja builds)",
        "ready for Ninja builds",
    )
    # 6. clap-validator
    _check_simple(
        "clap-validator",
        ["clap-validator", home / ".local" / "bin" / "clap-validator"],
        ["--version"],
        "WARN",
        "optional; install clap-validator for CLAP host conformance validation",
        "ready for CLAP strict validation",
    )
    # 7. pluginval
    _check_simple(
        "pluginval",
        [
            os.environ.get("PLUGINVAL"),
            "pluginval",
            "/Applications/pluginval.app/Contents/MacOS/pluginval" if is_macos else None,
            (home / "Applications" / "pluginval.app" / "Contents" / "MacOS" / "pluginval") if is_macos else None,
        ],
        ["--version"],
        "WARN",
        "optional; install pluginval for VST3/AU strictness-10 validation",
        "ready for VST3/AU strictness-10 validation",
    )

    # 8. auval (macOS only)
    if not is_macos:
        checks.append({
            "name": "auval",
            "status": "SKIP",
            "path": "",
            "version": "",
            "detail": f"macOS only (not required on {sys_name})",
        })
    else:
        auval_path = _find_binary(["auval", "/usr/bin/auval"])
        if not auval_path:
            checks.append({
                "name": "auval",
                "status": "WARN",
                "path": "",
                "version": "",
                "detail": "missing (macOS Audio Unit validation tool)",
            })
        else:
            _, out = _probe_cmd_output([auval_path, "-h"])
            m_av = re.search(r"Version:\s*([0-9.]+)", out)
            ver = f"AU Validation Tool {m_av.group(1)}" if m_av else f"auval ({mac_ver})"
            checks.append({
                "name": "auval",
                "status": "PASS",
                "path": auval_path,
                "version": ver,
                "detail": "ready for AUv2 `-strict` validation",
            })

    # 9. sord_validate & 10. lv2lint
    if is_windows:
        checks.append({"name": "sord_validate", "status": "SKIP", "path": "", "version": "", "detail": "optional LV2 Turtle validator (Linux/macOS)"})
        checks.append({"name": "lv2lint", "status": "SKIP", "path": "", "version": "", "detail": "optional LV2 runtime linter (Linux/macOS)"})
    else:
        _check_simple(
            "sord_validate",
            ["sord_validate", "/opt/homebrew/bin/sord_validate" if is_macos else None],
            ["-v"],
            "WARN",
            "missing; install via `brew install sord lv2`" if is_macos else "missing; install via `sudo apt-get install sordi lv2-dev`",
            "ready for LV2 RDF/Turtle schema validation",
        )
        _check_simple(
            "lv2lint",
            [os.environ.get("LV2LINT"), "lv2lint", home / ".local" / "bin" / "lv2lint", "/opt/homebrew/bin/lv2lint" if is_macos else None],
            ["-v"],
            "WARN",
            "optional; install lv2lint for LV2 runtime/spec linting",
            "ready for LV2 runtime linting",
        )

    # 11. node
    node_hint = (
        "missing; install Node.js (`brew install node`)"
        if is_macos
        else ("missing; install Node.js (`winget install OpenJS.NodeJS.LTS`)" if is_windows else "missing; install Node.js (`sudo apt-get install nodejs`)")
    )
    _check_simple(
        "node", ["node"], ["--version"], "WARN",
        node_hint,
        "ready for WAM 2.0 / WCLAP32 / Web runtime checks",
    )

    # 12–14. macOS signing & installer tools
    if not is_macos:
        for tool_name, desc in (
            ("codesign", f"macOS only (not required on {sys_name})"),
            ("pkgbuild", f"macOS only (not required on {sys_name})"),
            ("hdiutil", f"macOS only (not required on {sys_name})"),
        ):
            checks.append({
                "name": tool_name,
                "status": "SKIP",
                "path": "",
                "version": "",
                "detail": desc,
            })
    else:
        codesign_path = _find_binary(["codesign", "/usr/bin/codesign"])
        checks.append({
            "name": "codesign",
            "status": "PASS" if codesign_path else "FAIL",
            "path": codesign_path or "",
            "version": mac_ver if codesign_path else "",
            "detail": "ready for ad-hoc / Developer ID bundle signing" if codesign_path else "missing (macOS code signing tool)",
        })

        pkgbuild_path = _find_binary(["pkgbuild", "/usr/bin/pkgbuild"])
        checks.append({
            "name": "pkgbuild",
            "status": "PASS" if pkgbuild_path else "WARN",
            "path": pkgbuild_path or "",
            "version": mac_ver if pkgbuild_path else "",
            "detail": "ready for macOS .pkg installer packaging" if pkgbuild_path else "missing (macOS .pkg installer builder)",
        })

        hdiutil_path = _find_binary(["hdiutil", "/usr/bin/hdiutil"])
        if not hdiutil_path:
            checks.append({
                "name": "hdiutil",
                "status": "WARN",
                "path": "",
                "version": "",
                "detail": "missing (macOS .dmg disk image builder)",
            })
        else:
            rc, out = _probe_cmd_output([hdiutil_path, "info"])
            m_fw = re.search(r"framework\s*:\s*(\S+)", out)
            ver = f"framework {m_fw.group(1)}" if m_fw else mac_ver
            checks.append({
                "name": "hdiutil",
                "status": "PASS" if rc == 0 else "WARN",
                "path": hdiutil_path,
                "version": ver,
                "detail": "ready for macOS .dmg packaging" if rc == 0 else f"probe returned exit {rc}",
            })

    return checks


def cmd_doctor(args: argparse.Namespace) -> int:
    checks = _run_doctor_checks()
    n_pass = sum(1 for c in checks if c["status"] == "PASS")
    n_warn = sum(1 for c in checks if c["status"] == "WARN")
    n_skip = sum(1 for c in checks if c["status"] == "SKIP")
    n_fail = sum(1 for c in checks if c["status"] == "FAIL")

    if args.json:
        payload = {
            "ok": n_fail == 0,
            "summary": {"pass": n_pass, "warn": n_warn, "skip": n_skip, "fail": n_fail},
            "checks": checks,
        }
        print(json.dumps(payload, indent=2))
        return 0 if n_fail == 0 else 1

    print("Blood DSP Doctor — Toolchain & Validation Check")
    print("=" * 78)
    for c in checks:
        st = c["status"]
        nm = c["name"].ljust(16)
        ver = c["version"] or ("(skipped)" if st == "SKIP" else "(not found)")
        path = c["path"] or "-"
        print(f"[{st:<4}] {nm} {ver}")
        print(f"       path:   {path}")
        if c["detail"]:
            print(f"       detail: {c['detail']}")
    print("=" * 78)
    skip_str = f", {n_skip} SKIP" if n_skip else ""
    print(f"Summary: {n_pass} PASS, {n_warn} WARN{skip_str}, {n_fail} FAIL")
    return 0 if n_fail == 0 else 1


def cmd_bench(args: argparse.Namespace) -> int:
    cmd = [sys.executable, str(REPO_ROOT / "tools" / "audio_bench.py")]
    if args.plugin:
        cmd.extend(["--plugin", args.plugin])
    if args.markdown:
        cmd.extend(["--markdown", args.markdown])
    if args.json:
        cmd.append("--json")
    return subprocess.call(cmd, env=_tool_env())


def cmd_auv3(args: argparse.Namespace, rest: list[str]) -> int:
    def _abs_if_exists(p: str) -> str:
        cand = Path(p)
        if cand.is_absolute():
            return str(cand)
        if cand.exists():
            return str(cand.resolve())
        return p

    if args.ios:
        cmd = ["bash", str(REPO_ROOT / "shims" / "auv3" / "build_auv3_ios.sh")]
        if args.name:
            cmd.extend(["--name", args.name])
        if args.slug:
            cmd.extend(["--slug", args.slug])
        pkg = args.pkg or (f"{args.slug}_entry" if args.slug else "")
        if pkg:
            cmd.extend(["--pkg", pkg])
        if args.rt_prefix:
            cmd.extend(["--rt-prefix", args.rt_prefix])
        if args.core:
            cmd.extend(["--core", _abs_if_exists(args.core)])
        if args.manifest:
            cmd.extend(["--manifest", _abs_if_exists(args.manifest)])
        out_dir = args.out_dir if args.out_dir else "output/auv3_ios"
        if args.out_dir and not Path(args.out_dir).is_absolute() and Path.cwd().resolve() != REPO_ROOT.resolve():
            out_dir = str((Path.cwd() / args.out_dir).resolve())
        cmd.extend(["--out-dir", out_dir])
        cmd.extend(["--sdk", args.sdk, "--min-ios", args.min_ios])
        if args.target:
            cmd.extend(["--target", args.target])
        if args.subtype:
            cmd.extend(["--subtype", args.subtype])
        if args.no_canvas:
            cmd.append("--no-canvas")
        if args.rebuild_core:
            cmd.append("--rebuild-core")
        cmd.extend(rest)
        return subprocess.call(cmd, cwd=REPO_ROOT, env=_tool_env())

    cmd = ["bash", str(REPO_ROOT / "shims" / "auv3" / "build_auv3.sh")]
    if args.name:
        cmd.extend(["--name", args.name])
    if args.slug:
        cmd.extend(["--slug", args.slug])
    if args.rt_prefix:
        cmd.extend(["--rt-prefix", args.rt_prefix])
    if args.core:
        cmd.extend(["--core", args.core])
    if args.manifest:
        cmd.extend(["--manifest", args.manifest])
    if args.out_dir:
        cmd.extend(["--out-dir", args.out_dir])
    if args.subtype:
        cmd.extend(["--subtype", args.subtype])
    if args.no_canvas:
        cmd.append("--no-canvas")
    cmd.extend(rest)
    return subprocess.call(cmd, env=_tool_env())


def _is_framework_repo() -> bool:
    return (REPO_ROOT / "justfile").is_file() and (REPO_ROOT / "examples").is_dir()


def _require_repo(cmd_name: str, consumer_hint: str) -> bool:
    if _is_framework_repo():
        return True
    print(
        f"ERROR: `blood-dsp {cmd_name}` operates on the blood-dsp framework repository (not an installed SDK).\n"
        f"  For your own plugin, use: {consumer_hint}\n"
        f"  To work on the framework portfolio itself, clone https://github.com/HelgeSverre/blood-dsp",
        file=sys.stderr,
    )
    return False


def _discover_bundles(target: Path) -> list[Path]:
    exts = (".clap", ".vst3", ".component", ".lv2")
    if target.suffix.lower() in exts and target.exists():
        return [target.resolve()]
    if not target.is_dir():
        return []
    found: list[Path] = []
    for child in sorted(target.iterdir()):
        if child.suffix.lower() in exts:
            found.append(child.resolve())
    return found


def cmd_install(args: argparse.Namespace) -> int:
    if not args.target:
        if not _require_repo("install", "blood-dsp install ./dist"):
            return 2
        return run_just("install")

    target = Path(args.target).resolve()
    bundles = _discover_bundles(target)
    if not bundles:
        print(f"ERROR: No .clap, .vst3, .component, or .lv2 bundles found at '{target}'.", file=sys.stderr)
        return 2

    sys_name = platform.system()
    home = Path.home()
    if sys_name == "Darwin":
        dest_map = {
            ".clap": home / "Library" / "Audio" / "Plug-Ins" / "CLAP",
            ".vst3": home / "Library" / "Audio" / "Plug-Ins" / "VST3",
            ".component": home / "Library" / "Audio" / "Plug-Ins" / "Components",
            ".lv2": home / "Library" / "Audio" / "Plug-Ins" / "LV2",
        }
    elif sys_name == "Windows":
        local_app = Path(os.environ.get("LOCALAPPDATA", str(home / "AppData" / "Local")))
        roaming_app = Path(os.environ.get("APPDATA", str(home / "AppData" / "Roaming")))
        dest_map = {
            ".clap": local_app / "Programs" / "Common" / "CLAP",
            ".vst3": local_app / "Programs" / "Common" / "VST3",
            ".lv2": roaming_app / "LV2",
        }
    else:
        dest_map = {
            ".clap": home / ".clap",
            ".vst3": home / ".vst3",
            ".lv2": home / ".lv2",
        }

    installed_au = False
    installed_count = 0
    for b in bundles:
        ext = b.suffix.lower()
        dest_root = dest_map.get(ext)
        if not dest_root:
            print(f"[SKIP] {b.name} (not supported on {sys_name})")
            continue
        dest_root.mkdir(parents=True, exist_ok=True)
        dst = dest_root / b.name
        if dst.exists():
            if dst.is_dir():
                shutil.rmtree(dst)
            else:
                dst.unlink()
        if b.is_dir():
            shutil.copytree(b, dst)
        else:
            shutil.copy2(b, dst)
        print(f"[OK] Installed {b.name} -> {dst}")
        installed_count += 1
        if ext == ".component":
            installed_au = True

    if installed_au and sys_name == "Darwin":
        subprocess.run(["killall", "-9", "AudioComponentRegistrar"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        print("[OK] Refreshed macOS AudioComponentRegistrar")
    if installed_count == 0:
        return 1
    return 0


def cmd_validate(args: argparse.Namespace) -> int:
    if not args.target:
        if not _require_repo("validate", "blood-dsp validate ./dist"):
            return 2
        return run_just("validate")

    target = Path(args.target).resolve()
    bundles = _discover_bundles(target)
    if not bundles:
        print(f"ERROR: No .clap, .vst3, .component, or .lv2 bundles found at '{target}'.", file=sys.stderr)
        return 2

    home = Path.home()
    is_macos = platform.system() == "Darwin"
    clap_val = _find_binary(["clap-validator", home / ".local" / "bin" / "clap-validator"])
    pluginval = _find_binary([
        os.environ.get("PLUGINVAL"),
        "pluginval",
        "/Applications/pluginval.app/Contents/MacOS/pluginval" if is_macos else None,
        (home / "Applications" / "pluginval.app" / "Contents" / "MacOS" / "pluginval") if is_macos else None,
    ])
    sord_val = _find_binary(["sord_validate", "/opt/homebrew/bin/sord_validate" if is_macos else None])

    lv2_specs: list[str] = []
    if sord_val:
        lv2_dirs: list[Path] = []
        if is_macos:
            try:
                pfx = subprocess.check_output(["brew", "--prefix", "lv2"], text=True, stderr=subprocess.DEVNULL).strip()
                lv2_dirs.append(Path(pfx) / "lib" / "lv2")
            except Exception:
                pass
        lv2_dirs.extend([Path("/usr/lib/lv2"), Path("/usr/local/lib/lv2")])
        for d in lv2_dirs:
            if d.is_dir():
                lv2_specs = sorted(str(p) for p in d.glob("*/*.ttl"))
                if lv2_specs:
                    break

    failures = 0
    ran = 0
    for b in bundles:
        ext = b.suffix.lower()
        if ext == ".clap":
            if not clap_val:
                print(f"[SKIP] {b.name}: clap-validator not installed")
                continue
            print(f"[VALIDATE] {b.name} (clap-validator)")
            rc = subprocess.call([clap_val, "validate", str(b)])
            ran += 1
            if rc != 0:
                failures += 1
        elif ext == ".vst3":
            if not pluginval:
                print(f"[SKIP] {b.name}: pluginval not installed")
                continue
            print(f"[VALIDATE] {b.name} (pluginval strictness 10)")
            rc = subprocess.call([pluginval, "--strictness-level", "10", "--validate-in-process", str(b)])
            ran += 1
            if rc != 0:
                failures += 1
        elif ext == ".component":
            if not is_macos:
                print(f"[SKIP] {b.name}: Audio Unit validation requires macOS")
                continue
            import plistlib
            plist_path = b / "Contents" / "Info.plist"
            if not plist_path.is_file():
                print(f"[FAIL] {b.name}: missing Contents/Info.plist", file=sys.stderr)
                ran += 1
                failures += 1
                continue
            try:
                plist = plistlib.loads(plist_path.read_bytes())
            except Exception as exc:
                print(f"[FAIL] {b.name}: invalid Info.plist ({exc})", file=sys.stderr)
                ran += 1
                failures += 1
                continue
            comps = plist.get("AudioComponents", [])
            plist_ok = bool(comps) and all(c.get("sandboxSafe") in (True, 1) and "resourceUsage" not in c for c in comps)
            if not plist_ok:
                print(f"[FAIL] {b.name}: AudioComponents missing sandboxSafe=true or contains forbidden resourceUsage", file=sys.stderr)
                ran += 1
                failures += 1
                continue
            installed_dirs = (
                (home / "Library" / "Audio" / "Plug-Ins" / "Components").resolve(),
                Path("/Library/Audio/Plug-Ins/Components").resolve(),
            )
            is_registered = b.parent.resolve() in installed_dirs
            if not is_registered:
                print(f"[PASS] {b.name} (Info.plist sandboxSafe=true verified; run `blood-dsp install` to run auval/pluginval)")
                ran += 1
                continue
            auval = _find_binary(["auval", "/usr/bin/auval"])
            if auval:
                for c in comps:
                    ty, sub, manu = c.get("type", ""), c.get("subtype", ""), c.get("manufacturer", "")
                    if ty and sub and manu:
                        print(f"[VALIDATE] {b.name} (auval -v {ty} {sub} {manu} -strict)")
                        rc = subprocess.call([auval, "-v", ty, sub, manu, "-strict"])
                        ran += 1
                        if rc != 0:
                            failures += 1
            if pluginval:
                print(f"[VALIDATE] {b.name} (pluginval strictness 10)")
                rc = subprocess.call([pluginval, "--strictness-level", "10", "--validate-in-process", str(b)])
                ran += 1
                if rc != 0:
                    failures += 1
        elif ext == ".lv2":
            if not sord_val:
                print(f"[SKIP] {b.name}: sord_validate not installed")
                continue
            ttls = sorted(str(p) for p in b.glob("*.ttl"))
            print(f"[VALIDATE] {b.name} (sord_validate)")
            rc = subprocess.call([sord_val, *lv2_specs, *ttls])
            ran += 1
            if rc != 0:
                failures += 1

    if ran == 0:
        print("[WARN] No matching validators were installed for the bundles found (run `blood-dsp doctor`).")
        return 0
    if failures:
        print(f"[FAIL] {failures}/{ran} validation check(s) failed.", file=sys.stderr)
        return 1
    print(f"[OK] {ran}/{ran} validation check(s) passed.")
    return 0


def cmd_update(args: argparse.Namespace) -> int:
    if (REPO_ROOT / ".git").exists():
        print(
            f"Running from a git checkout ({REPO_ROOT}). Update with:\n"
            f"  git -C {REPO_ROOT} pull --ff-only"
        )
        return 0
    if platform.system() == "Windows":
        ps1 = REPO_ROOT / "scripts" / "install.ps1"
        if not ps1.is_file():
            print("ERROR: scripts/install.ps1 not found.", file=sys.stderr)
            return 1
        cmd = ["powershell", "-ExecutionPolicy", "Bypass", "-File", str(ps1)]
        if args.version:
            cmd.extend(["-Version", args.version])
        return subprocess.call(cmd)
    sh_script = REPO_ROOT / "scripts" / "install.sh"
    if not sh_script.is_file():
        print("ERROR: scripts/install.sh not found.", file=sys.stderr)
        return 1
    cmd = ["sh", str(sh_script)]
    if args.version:
        cmd.extend(["--version", args.version])
    return subprocess.call(cmd)


def run_blood(subargs: list[str], cwd: Path | None = None) -> int:
    return subprocess.call(["blood", *subargs], cwd=cwd or REPO_ROOT, env=_tool_env())


def _project_cwd() -> Path:
    cwd = Path.cwd().resolve()
    if (cwd / "package.blood").is_file() or (cwd / "workspace.blood").is_file():
        return cwd
    return REPO_ROOT


def run_just(*recipes: str) -> int:
    return subprocess.call(["just", *recipes], cwd=REPO_ROOT, env=_tool_env())


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="blood-dsp", description="Blood DSP developer CLI")
    ap.add_argument("-V", "--version", action="version", version=_sdk_version_string())
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_doc = sub.add_parser("doctor", help="Check Blood 0.0.26, Clang/MSVC, wasm-ld, validators, and packaging tools")
    p_doc.add_argument("--json", action="store_true", help="Emit machine-readable JSON report")
    p_doc.set_defaults(func=cmd_doctor)

    p_upd = sub.add_parser("update", help="Update the installed Blood DSP CLI & SDK to the latest release or ref")
    p_upd.add_argument("--version", default="", help="Optional git tag or branch (e.g. v0.1.0 or main)")
    p_upd.set_defaults(func=cmd_update)

    p_new = sub.add_parser("new", help="Scaffold a compile-ready pure Blood DSP plugin (zero-FFI default)")
    p_new.add_argument("name")
    p_new.add_argument("--archetype", choices=["fx", "synth", "midi-fx", "hw-editor"], default="fx")
    p_new.add_argument("--gui", action="store_true", help="Include a starter Canvas2D GUI (`ui.blood`) wired to ParamStore + UndoStack")
    p_new.add_argument("--dir", default=".")
    p_new.add_argument("--vendor", default="Example Audio")
    p_new.add_argument("--url", default="https://example.com")
    p_new.add_argument("--sdk-url", default=DEFAULT_SDK_GIT_URL, help="Git URL for Blood DSP packages")
    p_new.add_argument("--sdk-tag", default=DEFAULT_SDK_TAG, help=f"Git tag for Blood DSP packages (default: {DEFAULT_SDK_TAG})")
    p_new.add_argument("--sdk-branch", default=DEFAULT_SDK_BRANCH, help="Optional Git branch override instead of --sdk-tag (e.g. main)")
    p_new.add_argument(
        "--workspace-deps",
        action="store_true",
        help="Emit bare workspace Dep entries instead of .Git sources (for plugins inside the blood-dsp repo)",
    )
    p_new.add_argument(
        "--emit-entry",
        action="store_true",
        help="Also emit an editable <slug>_entry/ C-ABI package (opt-in; omitted by default in zero-FFI mode)",
    )
    p_new.set_defaults(func=cmd_new)

    p_bun = sub.add_parser(
        "bundle",
        help="Turnkey compile & package ANY plugin directory or plugin.json into signed bundles",
    )
    p_bun.add_argument("target", help="Path to plugin directory (containing plugin.json) or plugin.json file")
    p_bun.add_argument("--entry-pkg", default="", help="Optional Blood C-ABI entry package name or directory")
    p_bun.add_argument(
        "--auto-entry",
        action="store_true",
        help="Force ephemeral <slug>_entry synthesis inside the temp build workspace even if <slug>_entry/ exists",
    )
    p_bun.add_argument("--rt-prefix", default="", help="Unique Blood runtime symbol prefix (default: blood<slug>)")
    p_bun.add_argument("--name", default="", help="Output bundle display name (default: from plugin.json)")
    p_bun.add_argument("--slug", default="", help="Output binary/artifact slug (default: from plugin.json id)")
    p_bun.add_argument(
        "--formats",
        default=DEFAULT_BUNDLE_FORMATS,
        help="Comma-separated formats: clap,vst3,auv2,lv2,wasm,wam2,wclap,standalone (aliases: direct-vst3,direct-auv2,au)",
    )
    p_bun.add_argument("--out-dir", default="output/bundle", help="Output directory for generated bundles")
    p_bun.add_argument("--has-gui", action="store_true", help="Include 2x Retina Canvas2D GUI in CLAP/VST3/LV2/Standalone")
    p_bun.add_argument("--subtype", default="", help="Optional 4-char AUv2 subtype override for direct-auv2")
    p_bun.add_argument("--core", default="", help="Optional prebuilt native staticlib (.a) to reuse")
    p_bun.set_defaults(func=cmd_bundle)

    sub.add_parser("lint-rt", add_help=False, help="Run static RT-safety linter on your plugin path(s) or framework packages")
    sub.add_parser("check", help="Type-check the current Blood plugin/workspace (or framework repo)")

    p_test = sub.add_parser("test", help="Run release unit + @budget(0) tests in current project (or framework repo)")
    p_test.add_argument("-k", "--filter", default="", help="Optional test name filter")
    p_test.add_argument("--sanitizers", action="store_true", help="Run ASan, TSan, and UBSan passes")

    p_inst = sub.add_parser("install", help="Install plugin bundle(s) from a dir/bundle (or all repo plugins if omitted)")
    p_inst.add_argument("target", nargs="?", default="", help="Path to dist/ directory or bundle (.clap/.vst3/.component/.lv2)")
    p_inst.set_defaults(func=cmd_install)

    p_val = sub.add_parser("validate", help="Validate plugin bundle(s) from a dir/bundle (or all repo plugins if omitted)")
    p_val.add_argument("target", nargs="?", default="", help="Path to dist/ directory or bundle (.clap/.vst3/.component/.lv2)")
    p_val.set_defaults(func=cmd_validate)

    p_prev = sub.add_parser("preview", help="Preview a consumer Web bundle (--web <dist>) or repo standalone/playground")
    p_prev.add_argument("target", nargs="?", default="", help="Plugin dist/ directory (with --web) or repo plugin recipe (bloody, rack, ...)")
    p_prev.add_argument("--web", action="store_true", help="Serve an interactive COOP/COEP WebAssembly preview")
    p_prev.add_argument("--port", default="8787", help="Port for --web server")

    p_build = sub.add_parser("build", help="[repo] Build all framework reference plugin bundles (and optional Web targets)")
    p_build.add_argument("--web", action="store_true", help="Also build WAM 2.0 and zero-import WCLAP32 bundles")

    sub.add_parser("uninstall", help="[repo] Uninstall reference bundles from ~/Library/Audio/Plug-Ins/")

    p_ss = sub.add_parser("screenshots", help="[repo] Capture headless 2x Retina PNG snapshots for all reference GUI plugins")
    p_ss.add_argument("--out-dir", "--out", dest="out_dir", default="probes", help="Output directory for PNG snapshots")
    p_ss.add_argument("--scale", default="2", help="Retina scale factor (default 2)")

    p_bench = sub.add_parser(
        "bench",
        help="[repo] Run portfolio audio quality, LUFS, headroom & CPU benchmark suite (tools/audio_bench.py)",
    )
    p_bench.add_argument("--plugin", help="Run only one named plugin (case-insensitive, e.g. gain, awakth, bloody)")
    p_bench.add_argument("--markdown", metavar="PATH", help="Write Markdown benchmark report to PATH")
    p_bench.add_argument("--json", action="store_true", help="Emit full JSON benchmark report to stdout")
    p_bench.set_defaults(func=cmd_bench)

    p_auv3 = sub.add_parser(
        "auv3",
        help="Build signed macOS or iOS/iPadOS (--ios) AUv3 .appex + host .app",
    )
    p_auv3.add_argument("--ios", action="store_true", help="Cross-compile iOS / iPadOS AUv3 via build_auv3_ios.sh")
    p_auv3.add_argument(
        "--sdk",
        choices=["iphoneos", "iphonesimulator"],
        default="iphoneos",
        help="Apple iOS SDK for --ios builds (default: iphoneos)",
    )
    p_auv3.add_argument("--min-ios", default="17.4", help="Minimum iOS deployment target for --ios builds (default: 17.4)")
    p_auv3.add_argument("--no-canvas", action="store_true", help="Build headless AUv3 without Canvas2D GUI")
    p_auv3.add_argument("--pkg", default="", help="Blood entry package for --ios builds (default: <slug>_entry)")
    p_auv3.add_argument("--name", default="", help="Bundle display & executable name")
    p_auv3.add_argument("--slug", default="", help="Plugin slug (used for generated headers and default --pkg)")
    p_auv3.add_argument("--rt-prefix", default="", help="Unique Blood runtime symbol prefix")
    p_auv3.add_argument("--core", default="", help="Prebuilt Blood staticlib (.a) path")
    p_auv3.add_argument("--manifest", default="", help="Path to plugin.json manifest")
    p_auv3.add_argument("--subtype", default="", help="Optional 4-char AU subtype override")
    p_auv3.add_argument("--out-dir", default="", help="Output directory (default: output/auv3, or output/auv3_ios with --ios)")
    p_auv3.add_argument("--target", default="", help="Optional Blood target triple override (--ios only)")
    p_auv3.add_argument("--rebuild-core", action="store_true", help="Force rebuild of iOS staticlib (--ios only)")

    sub.add_parser("direct-auv2", add_help=False, help="Build Phase-2 zero-C++ Direct C11 AUv2 component")
    sub.add_parser("direct-vst3", add_help=False, help="Build Phase-2 zero-C++ Direct C11 VST3 bundle")
    sub.add_parser("gen-meta", add_help=False, help="Generate C profile header, LV2 TTLs, or WAM 2.0 bundle")
    sub.add_parser("package", add_help=False, help="[repo] Package staged plugins into tarball/pkg/dmg")

    args, rest = ap.parse_known_args()
    if args.cmd in ("doctor", "update", "new", "bundle", "install", "validate"):
        if rest:
            ap.error(f"unrecognized arguments: {' '.join(rest)}")
        return args.func(args)
    if args.cmd == "bench":
        if rest:
            ap.error(f"unrecognized arguments: {' '.join(rest)}")
        if not _require_repo("bench", "blood-dsp test"):
            return 2
        return args.func(args)
    if args.cmd == "lint-rt":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "lint_rt.py"), *rest])
    if args.cmd == "check":
        return run_blood(["check"], cwd=_project_cwd())
    if args.cmd == "test":
        if args.sanitizers:
            proj = _project_cwd()
            if proj != REPO_ROOT or not _is_framework_repo():
                for flag in ("--asan", "--tsan", "--ubsan"):
                    rc = run_blood(["test", flag], cwd=proj)
                    if rc != 0:
                        return rc
                return 0
            return run_just("sanitizers")
        cmd = ["test", "--release"]
        if args.filter:
            cmd.extend(["-k", args.filter])
        return run_blood(cmd, cwd=_project_cwd())
    if args.cmd == "build":
        if not _require_repo("build", "blood-dsp bundle . --out-dir dist"):
            return 2
        rc = run_just("build")
        if rc == 0 and args.web:
            rc = run_just("build-web")
        return rc
    if args.cmd == "uninstall":
        if not _require_repo("uninstall", "remove installed plugin bundles from ~/Library/Audio/Plug-Ins/ or ~/.clap"):
            return 2
        return run_just("uninstall")
    if args.cmd == "preview":
        if args.web:
            cmd = [sys.executable, str(REPO_ROOT / "tools" / "serve_web_demo.py"), "--port", str(args.port)]
            if args.target:
                cmd.extend(["--plugin-dir", args.target])
            elif not _is_framework_repo():
                print(
                    "ERROR: Pass your plugin's dist/ directory when previewing outside the framework repo:\n"
                    "  blood-dsp preview --web ./dist",
                    file=sys.stderr,
                )
                return 2
            return subprocess.call(cmd)
        if not _require_repo("preview", "blood-dsp preview --web ./dist (or run ./dist/<Name>_standalone)"):
            return 2
        return run_just(args.target or "bloody")
    if args.cmd == "screenshots":
        if not _require_repo("screenshots", "./dist/<Name>_standalone --snapshot out.png"):
            return 2
        out_dir = Path(args.out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
        bins = [
            "bloody", "awakth", "jt4000_editor",
            "nineohnine", "reverberb", "pathogen_fx", "pathogen_arp", "spectral_afterimage", "rack",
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
    if args.cmd == "auv3":
        return cmd_auv3(args, rest)
    if args.cmd == "direct-auv2":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_auv2" / "build_direct_auv2.sh"), *rest], env=_tool_env())
    if args.cmd == "direct-vst3":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_vst3" / "build_direct_vst3.sh"), *rest], env=_tool_env())
    if args.cmd == "gen-meta":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"), *rest], env=_tool_env())
    if args.cmd == "package":
        if not _require_repo("package", "blood-dsp bundle . --out-dir dist"):
            return 2
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "package_release.py"), *rest], env=_tool_env())
    return 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Blood DSP — Unified Developer CLI (`blood-dsp`).

Plugin-agnostic zero-FFI scaffolding, automatic C-ABI entry synthesis,
toolchain diagnostics (`doctor`), RT linting, metadata/format codegen, building,
turnkey external bundling, standalone/web preview, headless Retina screenshots,
multi-format validation, local DAW installation, and release packaging for ANY
Blood DSP plugin:
  blood-dsp doctor [--json]
  blood-dsp new <name> --archetype <fx|synth|midi-fx|hw-editor> [--dir <path>] [--sdk-tag <tag>|--workspace-deps] [--emit-entry]
  blood-dsp bundle <manifest-or-dir> [--entry-pkg <pkg>] [--auto-entry] [--rt-prefix <pfx>] \\
                   [--name <Name>] [--formats <clap,direct-vst3,direct-auv2,lv2,wasm,wam2,wclap,standalone>] \\
                   [--out-dir <dir>] [--has-gui] [--subtype <4cc>]
  blood-dsp lint-rt [paths...] [--self-test]
  blood-dsp check
  blood-dsp test [--filter <expr>] [--sanitizers]
  blood-dsp gen-meta --manifest <plugin.json> [--emit-c-header ...] [--emit-lv2 ...] [--emit-wam2 ...]
  blood-dsp auv3 [--ios [--sdk iphoneos|iphonesimulator] [--min-ios 17.4] [--pkg <pkg>]] \\
                 --name <Name> --slug <slug> --rt-prefix <pfx> [--core <lib.a>] --manifest <plugin.json> [--no-canvas]
  blood-dsp direct-auv2 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json>
  blood-dsp direct-vst3 --name <Name> --slug <slug> --rt-prefix <pfx> --core <lib.a> --manifest <plugin.json> [--has-gui]
  blood-dsp build [--web]                 # framework repo portfolio
  blood-dsp install | uninstall           # framework repo portfolio
  blood-dsp preview <plugin> | --web      # framework repo portfolio
  blood-dsp screenshots [--out-dir ...]   # framework repo portfolio
  blood-dsp validate                      # framework repo portfolio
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
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import gen_entry_blood  # noqa: E402

REQUIRED_BLOOD_VERSION = "0.0.26"
DEFAULT_SDK_GIT_URL = "https://github.com/HelgeSverre/blood-dsp.git"
DEFAULT_SDK_BRANCH = "main"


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
    else "clap,lv2,wasm,wam2,wclap"
)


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

    formats = [f.strip().lower() for f in args.formats.split(",") if f.strip()]
    unknown = [f for f in formats if f not in VALID_BUNDLE_FORMATS]
    if unknown:
        print(
            f"ERROR: Unknown format(s): {', '.join(unknown)}. Valid: {', '.join(VALID_BUNDLE_FORMATS)}",
            file=sys.stderr,
        )
        return 2
    if not formats:
        print("ERROR: --formats must specify at least one format.", file=sys.stderr)
        return 2

    is_macos = platform.system() == "Darwin"
    if not is_macos:
        macos_only = [f for f in formats if f in ("direct-auv2", "direct-vst3", "standalone")]
        if macos_only:
            print(
                f"ERROR: Format(s) {', '.join(macos_only)} currently require macOS in `blood-dsp bundle`. "
                "On Linux, use `--formats clap,lv2,wasm,wam2,wclap` (or CMake in `shims/clap_wrapper` for VST3).",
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
                _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env)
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
            else:
                clap_so = out_dir / f"{name}.clap"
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
                _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env)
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
            if not (miniaudio_dir / "miniaudio.h").is_file():
                miniaudio_dir.mkdir(parents=True, exist_ok=True)
                _run_checked(
                    [
                        "curl", "-fsSL",
                        "https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h",
                        "-o", str(miniaudio_dir / "miniaudio.h"),
                    ],
                    env=env,
                )
            exe_out = out_dir / f"{name}_standalone"
            if use_gui:
                fonts_hdr = work / "blood_default_fonts.h"
                _run_checked([sys.executable, str(REPO_ROOT / "tools" / "embed_fonts.py"), str(fonts_hdr)], env=env)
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


def cmd_new(args: argparse.Namespace) -> int:
    slug = re.sub(r"[^a-zA-Z0-9_]", "_", args.name.lower().replace("-", "_").replace(" ", "_")).strip("_")
    if not slug:
        print("ERROR: Plugin name must contain at least one alphanumeric character.", file=sys.stderr)
        return 2
    title = "".join(w.capitalize() for w in slug.split("_") if w)
    out = Path(args.dir) / slug
    out.mkdir(parents=True, exist_ok=True)

    manifest, dsp_src = _scaffold_archetype_files(
        archetype=args.archetype,
        slug=slug,
        title=title,
        vendor=args.vendor,
        url=args.url,
    )
    manifest_path = out / "plugin.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    dep_names = ["blood_dsp_core", "blood_dsp_params"]
    if args.archetype in ("midi-fx", "hw-editor"):
        dep_names.append("blood_dsp_midi")

    if args.workspace_deps:
        dep_lines = "\n".join(f'        Dep {{ name: "{d}" }}' for d in dep_names)
    else:
        ref_field = f'tag: "{args.sdk_tag}"' if args.sdk_tag else f'branch: "{args.sdk_branch}"'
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
        print(f"[OK] Scaffolded zero-FFI {args.archetype} plugin '{title}' at {out} (pure caps: [], 3 files)")
        print("Next steps:")
        if not args.workspace_deps:
            print(f"  cd {out} && blood pkg lock && blood check")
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
    is_macos = platform.system() == "Darwin"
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

    # 2. BLOOD_CC (Clang 22 / 23.1.8+; avoid Clang 23.1.1 loop-vectorization miscompile)
    env_cc = os.environ.get("BLOOD_CC", "").strip()
    cc_path = _find_binary([
        env_cc if env_cc else None,
        "/opt/homebrew/opt/llvm@22/bin/clang" if is_macos else None,
        "/usr/local/opt/llvm@22/bin/clang" if is_macos else None,
        "clang-22",
        "clang",
    ])
    cc_install_hint = (
        "install via `brew install llvm@22` and export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang"
        if is_macos
        else "install via `sudo apt-get install clang` (Clang 18+ or Clang 22; avoid 23.1.1)"
    )
    if not cc_path:
        checks.append({
            "name": "BLOOD_CC",
            "status": "FAIL",
            "path": env_cc,
            "version": "",
            "detail": f"clang not found; {cc_install_hint}",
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
            detail = f"Clang {ver_tuple[0]}.{ver_tuple[1]}.{ver_tuple[2]} verified (Linux system Clang)"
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
    wasm_hint = "install via `brew install lld`" if is_macos else "install via `sudo apt-get install lld`"
    if not wasm_ld_path:
        checks.append({
            "name": "wasm-ld",
            "status": "FAIL",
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

    # 4. cmake
    _check_simple(
        "cmake", ["cmake"], ["--version"], "WARN",
        "missing; install via `brew install cmake`" if is_macos else "missing; install via `sudo apt-get install cmake`",
        "ready for CMake / clap-wrapper builds",
    )
    # 5. ninja
    _check_simple(
        "ninja", ["ninja"], ["--version"], "WARN",
        "missing; install via `brew install ninja`" if is_macos else "missing; install via `sudo apt-get install ninja-build`",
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
            "detail": "macOS only (Audio Unit validation not required on Linux)",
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

    # 9. sord_validate
    _check_simple(
        "sord_validate",
        ["sord_validate", "/opt/homebrew/bin/sord_validate" if is_macos else None],
        ["-v"],
        "WARN",
        "missing; install via `brew install sord lv2`" if is_macos else "missing; install via `sudo apt-get install sordi lv2-dev`",
        "ready for LV2 RDF/Turtle schema validation",
    )

    # 10. lv2lint
    _check_simple(
        "lv2lint",
        [os.environ.get("LV2LINT"), "lv2lint", home / ".local" / "bin" / "lv2lint", "/opt/homebrew/bin/lv2lint" if is_macos else None],
        ["-v"],
        "WARN",
        "optional; install lv2lint for LV2 runtime/spec linting",
        "ready for LV2 runtime linting",
    )

    # 11. node
    _check_simple(
        "node", ["node"], ["--version"], "WARN",
        "missing; install Node.js (`brew install node`)" if is_macos else "missing; install Node.js (`sudo apt-get install nodejs`)",
        "ready for WAM 2.0 / WCLAP32 / Web runtime checks",
    )

    # 12–14. macOS signing & installer tools
    if not is_macos:
        for tool_name, desc in (
            ("codesign", "macOS only (bundle code signing)"),
            ("pkgbuild", "macOS only (.pkg installer builder)"),
            ("hdiutil", "macOS only (.dmg disk image builder)"),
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
    ap = argparse.ArgumentParser(prog="blood-dsp", description="Blood DSP developer CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_doc = sub.add_parser("doctor", help="Check Blood 0.0.26, Clang 22, wasm-ld, validators, and packaging tools")
    p_doc.add_argument("--json", action="store_true", help="Emit machine-readable JSON report")
    p_doc.set_defaults(func=cmd_doctor)

    p_new = sub.add_parser("new", help="Scaffold a compile-ready pure Blood DSP plugin (zero-FFI default)")
    p_new.add_argument("name")
    p_new.add_argument("--archetype", choices=["fx", "synth", "midi-fx", "hw-editor"], default="fx")
    p_new.add_argument("--dir", default=".")
    p_new.add_argument("--vendor", default="Example Audio")
    p_new.add_argument("--url", default="https://example.com")
    p_new.add_argument("--sdk-url", default=DEFAULT_SDK_GIT_URL, help="Git URL for Blood DSP packages")
    p_new.add_argument("--sdk-branch", default=DEFAULT_SDK_BRANCH, help="Git branch for Blood DSP packages (default: main)")
    p_new.add_argument("--sdk-tag", default="", help="Pin Blood DSP packages to a specific Git tag (e.g. v0.1.0)")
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
        help="Comma-separated formats: clap,direct-vst3,direct-auv2,lv2,wasm,wam2,wclap,standalone",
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

    p_build = sub.add_parser("build", help="[repo] Build all framework reference plugin bundles (and optional Web targets)")
    p_build.add_argument("--web", action="store_true", help="Also build WAM 2.0 and zero-import WCLAP32 bundles")

    sub.add_parser("install", help="[repo] Install built reference bundles to ~/Library/Audio/Plug-Ins/")
    sub.add_parser("uninstall", help="[repo] Uninstall reference bundles from ~/Library/Audio/Plug-Ins/")

    p_prev = sub.add_parser("preview", help="[repo] Launch a reference standalone GUI or browser Web Demo (--web)")
    p_prev.add_argument("plugin", nargs="?", default="bloody", help="Plugin recipe (bloody, awakth, nineohnine, rack, ...)")
    p_prev.add_argument("--web", action="store_true", help="Serve the interactive Web Demo")
    p_prev.add_argument("--port", default="8787", help="Port for --web server")

    p_ss = sub.add_parser("screenshots", help="[repo] Capture headless 2x Retina PNG snapshots for all reference GUI plugins")
    p_ss.add_argument("--out-dir", "--out", dest="out_dir", default="probes", help="Output directory for PNG snapshots")
    p_ss.add_argument("--scale", default="2", help="Retina scale factor (default 2)")

    sub.add_parser("validate", help="[repo] Run clap-validator, pluginval, auval, sord_validate, and lv2lint")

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
    if args.cmd in ("doctor", "new", "bundle", "bench"):
        if rest:
            ap.error(f"unrecognized arguments: {' '.join(rest)}")
        return args.func(args)
    if args.cmd == "lint-rt":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "lint_rt.py"), *rest])
    if args.cmd == "check":
        return run_blood(["check"], cwd=_project_cwd())
    if args.cmd == "test":
        if args.sanitizers:
            proj = _project_cwd()
            if proj != REPO_ROOT:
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
    if args.cmd == "validate":
        return run_just("validate")
    if args.cmd == "auv3":
        return cmd_auv3(args, rest)
    if args.cmd == "direct-auv2":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_auv2" / "build_direct_auv2.sh"), *rest], env=_tool_env())
    if args.cmd == "direct-vst3":
        return subprocess.call(["bash", str(REPO_ROOT / "shims" / "direct_vst3" / "build_direct_vst3.sh"), *rest], env=_tool_env())
    if args.cmd == "gen-meta":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "gen_plugin_meta.py"), *rest], env=_tool_env())
    if args.cmd == "package":
        return subprocess.call([sys.executable, str(REPO_ROOT / "tools" / "package_release.py"), *rest], env=_tool_env())
    return 1


if __name__ == "__main__":
    sys.exit(main())

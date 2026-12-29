#!/usr/bin/env python3
"""Blood DSP — Release Packager (`--installer tarball|pkg|dmg`).

Packages any staged plugins found under `--input-dir` (default: `output/`) into
distributable release archives or macOS installers, plus `SHA256SUMS.txt` and a
machine-readable release `manifest.json` SBOM/inventory.
"""

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def discover_bundles(in_dir: Path):
    bundles = {
        "clap": sorted(in_dir.glob("*.clap")),
        "vst3": sorted(in_dir.glob("*.vst3")),
        "auv2": sorted(in_dir.glob("*.component")),
        "lv2":  sorted(in_dir.glob("*.lv2")),
    }
    return bundles


def package_tarball(in_dir: Path, out_dir: Path, name: str, version: str, bundles: dict) -> Path:
    plat = f"{platform.system().lower()}-{platform.machine().lower()}"
    archive = out_dir / f"{name}-{version}-{plat}.tar.gz"
    with tarfile.open(archive, "w:gz") as tf:
        for fmt, paths in bundles.items():
            for p in paths:
                tf.add(p, arcname=f"{name}-{version}/{fmt}/{p.name}")
        for extra in ("wam2", "wclap"):
            ed = in_dir / extra
            if ed.is_dir():
                tf.add(ed, arcname=f"{name}-{version}/{extra}")
        lic = REPO_ROOT / "LICENSE"
        if lic.exists():
            tf.add(lic, arcname=f"{name}-{version}/LICENSE")
    return archive


def package_macos_pkg(out_dir: Path, name: str, version: str, bundles: dict, identifier: str) -> Path:
    if platform.system() != "Darwin":
        raise RuntimeError("--installer pkg is only supported on macOS")
    install_locs = {
        "clap": "/Library/Audio/Plug-Ins/CLAP",
        "vst3": "/Library/Audio/Plug-Ins/VST3",
        "auv2": "/Library/Audio/Plug-Ins/Components",
        "lv2":  "/Library/Audio/Plug-Ins/LV2",
    }
    comp_pkgs = []
    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = Path(tmp)
        for fmt, paths in bundles.items():
            if not paths:
                continue
            stage = tmp_p / f"root_{fmt}"
            stage.mkdir(parents=True)
            for p in paths:
                shutil.copytree(p, stage / p.name, symlinks=True)
            cpkg = tmp_p / f"{name}_{fmt}.pkg"
            subprocess.run([
                "pkgbuild",
                "--root", str(stage),
                "--identifier", f"{identifier}.{fmt}",
                "--version", version,
                "--install-location", install_locs[fmt],
                str(cpkg),
            ], check=True)
            comp_pkgs.append(cpkg)

        if not comp_pkgs:
            raise RuntimeError("No plugin bundles found to package into .pkg")

        out_pkg = out_dir / f"{name}-{version}-macos-{platform.machine().lower()}.pkg"
        cmd = ["productbuild"]
        for cpkg in comp_pkgs:
            cmd.extend(["--package", str(cpkg)])
        cmd.append(str(out_pkg))
        subprocess.run(cmd, check=True)
    return out_pkg


def package_macos_dmg(out_dir: Path, name: str, version: str, bundles: dict) -> Path:
    if platform.system() != "Darwin":
        raise RuntimeError("--installer dmg is only supported on macOS")
    out_dmg = out_dir / f"{name}-{version}-macos-{platform.machine().lower()}.dmg"
    if out_dmg.exists():
        out_dmg.unlink()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / f"{name}-{version}"
        root.mkdir()
        for fmt, paths in bundles.items():
            if not paths:
                continue
            fdir = root / fmt.upper()
            fdir.mkdir()
            for p in paths:
                shutil.copytree(p, fdir / p.name, symlinks=True)
        subprocess.run([
            "hdiutil", "create", "-volname", f"{name} {version}",
            "-srcfolder", str(root), "-ov", "-format", "UDZO", str(out_dmg),
        ], check=True)
    return out_dmg


def main() -> int:
    ap = argparse.ArgumentParser(description="Blood DSP release packager")
    ap.add_argument("--installer", choices=["tarball", "pkg", "dmg"], default="tarball")
    ap.add_argument("--input-dir", default=str(REPO_ROOT / "output"))
    ap.add_argument("--out-dir", default=str(REPO_ROOT / "output" / "dist"))
    ap.add_argument("--name", default="blood-dsp")
    ap.add_argument("--version", default="0.1.0")
    ap.add_argument("--identifier", default="com.helgesverre.blood-dsp")
    args = ap.parse_args()

    in_dir = Path(args.input_dir)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    bundles = discover_bundles(in_dir)
    total = sum(len(v) for v in bundles.values())
    if total == 0:
        print(f"ERROR: No plugin bundles found in {in_dir}", file=sys.stderr)
        return 1

    if args.installer == "tarball":
        artifact = package_tarball(in_dir, out_dir, args.name, args.version, bundles)
    elif args.installer == "pkg":
        artifact = package_macos_pkg(out_dir, args.name, args.version, bundles, args.identifier)
    else:
        artifact = package_macos_dmg(out_dir, args.name, args.version, bundles)

    digest = sha256_file(artifact)
    (out_dir / "SHA256SUMS.txt").write_text(f"{digest}  {artifact.name}\n", encoding="utf-8")

    sbom = {
        "schema": "blood-dsp-release-v1",
        "name": args.name,
        "version": args.version,
        "installer": args.installer,
        "artifact": {
            "filename": artifact.name,
            "bytes": artifact.stat().st_size,
            "sha256": digest,
        },
        "bundles": {fmt: [p.name for p in paths] for fmt, paths in bundles.items()},
    }
    (out_dir / "manifest.json").write_text(json.dumps(sbom, indent=2) + "\n", encoding="utf-8")
    print(f"[OK] Packaged {total} bundle(s) -> {artifact} ({artifact.stat().st_size} bytes, sha256={digest[:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

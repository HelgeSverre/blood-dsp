#!/usr/bin/env python3
"""Blood DSP — Release Packager (`--installer tarball|pkg|dmg`).

Packages any staged plugins found under `--input-dir` (default: `output/`) into
distributable release archives or macOS installers, verifies LV2 DSP + UI dylib
completeness, and maintains `SHA256SUMS.txt` plus a machine-readable release
`manifest.json` SBOM/inventory.
"""

import argparse
import hashlib
import json
import platform
import plistlib
import re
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


def discover_bundles(in_dir: Path) -> dict[str, list[Path]]:
    return {
        "clap": sorted(p for p in in_dir.glob("*.clap") if p.is_dir()),
        "vst3": sorted(p for p in in_dir.glob("*.vst3") if p.is_dir()),
        "auv2": sorted(p for p in in_dir.glob("*.component") if p.is_dir()),
        "lv2":  sorted(p for p in in_dir.glob("*.lv2") if p.is_dir()),
    }


def verify_lv2_bundles(lv2_paths: list[Path]) -> dict[str, list[str]]:
    """Verify every LV2 bundle contains manifest.ttl and all declared DSP + UI binaries."""
    inventory: dict[str, list[str]] = {}
    for p in lv2_paths:
        manifest_ttl = p / "manifest.ttl"
        if not manifest_ttl.is_file():
            raise RuntimeError(f"LV2 bundle '{p}' is missing manifest.ttl")
        text = manifest_ttl.read_text(encoding="utf-8")
        # Extract all `lv2:binary <foo.dylib>` and `ui:binary <foo_ui.dylib>` targets
        referenced = re.findall(r"(?:lv2:binary|ui:binary|rdfs:seeAlso)\s+<([^>]+)>", text)
        for rel in referenced:
            if not (p / rel).is_file():
                raise RuntimeError(f"LV2 bundle '{p.name}' references missing file '{rel}' in manifest.ttl")
        files = sorted(str(f.relative_to(p)) for f in p.rglob("*") if f.is_file())
        inventory[p.name] = files
    return inventory


def package_tarball(in_dir: Path, out_dir: Path, name: str, version: str, bundles: dict[str, list[Path]]) -> Path:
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


def package_macos_pkg(out_dir: Path, name: str, version: str, bundles: dict[str, list[Path]], identifier: str) -> Path:
    if platform.system() != "Darwin":
        raise RuntimeError("--installer pkg is only supported on macOS")
    install_locs = {
        "clap": "/Library/Audio/Plug-Ins/CLAP",
        "vst3": "/Library/Audio/Plug-Ins/VST3",
        "auv2": "/Library/Audio/Plug-Ins/Components",
        "lv2":  "/Library/Audio/Plug-Ins/LV2",
    }
    comp_pkgs: list[Path] = []
    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = Path(tmp)
        for fmt, paths in bundles.items():
            if not paths:
                continue
            stage = tmp_p / f"root_{fmt}"
            stage.mkdir(parents=True)
            for p in paths:
                shutil.copytree(p, stage / p.name, symlinks=True)

            # Generate component plist with BundleIsRelocatable=False for macOS bundle formats
            # (prevents Installer.app from relocating plugins onto build directories)
            cplist = tmp_p / f"{name}_{fmt}_components.plist"
            subprocess.run(["pkgbuild", "--analyze", "--root", str(stage), str(cplist)], check=True)
            with cplist.open("rb") as f:
                entries = plistlib.load(f)

            pkg_cmd = [
                "pkgbuild",
                "--root", str(stage),
                "--identifier", f"{identifier}.{fmt}",
                "--version", version,
                "--install-location", install_locs[fmt],
            ]
            if isinstance(entries, list) and len(entries) > 0:
                for entry in entries:
                    if isinstance(entry, dict):
                        entry["BundleIsRelocatable"] = False
                with cplist.open("wb") as f:
                    plistlib.dump(entries, f)
                pkg_cmd.extend(["--component-plist", str(cplist)])

            cpkg = tmp_p / f"{name}_{fmt}.pkg"
            pkg_cmd.append(str(cpkg))
            subprocess.run(pkg_cmd, check=True)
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


def package_macos_dmg(out_dir: Path, name: str, version: str, bundles: dict[str, list[Path]]) -> Path:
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
        lic = REPO_ROOT / "LICENSE"
        if lic.exists():
            shutil.copy2(lic, root / "LICENSE")
        subprocess.run([
            "hdiutil", "create", "-volname", f"{name} {version}",
            "-srcfolder", str(root), "-ov", "-format", "UDZO", str(out_dmg),
        ], check=True)
    return out_dmg


def update_sha256sums(out_dir: Path, artifact: Path, digest: str) -> dict[str, str]:
    sums_path = out_dir / "SHA256SUMS.txt"
    entries: dict[str, str] = {}
    if sums_path.is_file():
        for line in sums_path.read_text(encoding="utf-8").splitlines():
            parts = line.strip().split(None, 1)
            if len(parts) == 2:
                h, fname = parts[0], parts[1].lstrip("*")
                if (out_dir / fname).is_file():
                    entries[fname] = h
    entries[artifact.name] = digest
    lines = [f"{entries[fn]}  {fn}" for fn in sorted(entries)]
    sums_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return entries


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

    lv2_inventory = verify_lv2_bundles(bundles["lv2"])

    if args.installer == "tarball":
        artifact = package_tarball(in_dir, out_dir, args.name, args.version, bundles)
    elif args.installer == "pkg":
        artifact = package_macos_pkg(out_dir, args.name, args.version, bundles, args.identifier)
    else:
        artifact = package_macos_dmg(out_dir, args.name, args.version, bundles)

    digest = sha256_file(artifact)
    all_sums = update_sha256sums(out_dir, artifact, digest)

    artifacts_list = []
    for fn, h in sorted(all_sums.items()):
        ap_path = out_dir / fn
        if ap_path.is_file():
            artifacts_list.append({
                "filename": fn,
                "bytes": ap_path.stat().st_size,
                "sha256": h,
            })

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
        "artifacts": artifacts_list,
        "bundles": {fmt: [p.name for p in paths] for fmt, paths in bundles.items()},
        "lv2_inventory": lv2_inventory,
    }
    (out_dir / "manifest.json").write_text(json.dumps(sbom, indent=2) + "\n", encoding="utf-8")
    print(f"[OK] Packaged {total} bundle(s) -> {artifact} ({artifact.stat().st_size} bytes, sha256={digest[:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

// Assemble one platform from a clean checkout. Only the assets directory is published.
import { execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, renameSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import assert from "node:assert/strict";

import { windowsSuite } from "./windows.mjs";
import { macSuite } from "./macos.mjs";
import { macSigning, signPayloads, notarizeInstaller } from "./sign-macos.mjs";
import { catalog, download, payloads, target, version } from "./catalog.mjs";

const win = process.platform === "win32",
  mac = process.platform === "darwin";
const signing = process.argv.includes("--sign-macos") ? macSigning() : null;
const exe = win ? ".exe" : "";
const cli = resolve("build/bin/blood-dsp" + exe);
const tag = "v" + version;
assert.equal(process.argv[2], tag, "release tag must match CLI package");
assert(execFileSync(cli, ["--version"], { encoding: "utf8" }).startsWith("blood-dsp " + version + " "));
const root = resolve("build/release", target);
const bundles = join(root, "plugins"),
  assets = join(root, "assets"),
  sdk = join(root, "sdk");
const run = (bin, ...args) => execFileSync(bin, args, { stdio: "inherit" });
const archive = (name, dir, entries) =>
  run(
    win ? join(process.env.SystemRoot, "System32", "tar.exe") : "tar",
    win ? "-acf" : "-czf",
    join(assets, name + (win ? ".zip" : ".tar.gz")),
    "-C",
    dir,
    ...entries,
  );
const sdkName = "blood-dsp-sdk-" + target;
const pluginName = "blood-dsp-plugins";
const registry = execFileSync(cli, ["examples", "plugins"], { encoding: "utf8" })
  .trim()
  .split(/\r?\n/)
  .map((line) => line.split("\t"));
assert(registry.length > 0);
if (!process.argv.includes("--package-only")) {
  mkdirSync(root, { recursive: true });
  mkdirSync(bundles); // never pick up stale binaries
  for (const [name, slug, manifest, , prefix, , ui, entry] of registry) {
    const formats = ["clap", "vst3", "lv2"];
    if (mac) formats.push("auv2");
    if (ui !== "none") formats.push("standalone");
    const args = [
      "bundle",
      manifest,
      "--name",
      name,
      "--slug",
      slug,
      "--entry-pkg",
      entry,
      "--rt-prefix",
      prefix,
      "--formats",
      formats.join(","),
      "--out-dir",
      bundles,
    ];
    if (ui !== "none") args.push("--has-gui");
    if (!win) {
      const core = join(root, slug + ".a");
      run(
        "blood",
        "build",
        entry,
        "--release",
        "--symbols",
        "--emit",
        "staticlib",
        "--rt-prefix",
        prefix,
        "-o",
        core,
      );
      args.push("--core", core);
    }
    run(cli, ...args);
    // The macOS app already contains its executable.
    if (mac && ui !== "none")
      renameSync(join(bundles, name + "_standalone"), join(root, name + "_standalone"));
  }
}
assert.deepEqual(
  registry.map(([name, slug]) => [name, slug]),
  catalog.map((p) => [p.bundle, p.slug]),
);
const files = payloads(process.platform);
for (const { name } of files) assert(existsSync(join(bundles, name)), "missing " + name);
if (process.argv.includes("--stage-only")) {
  assert(
    !signing && !process.argv.includes("--package-only"),
    "Cannot stage and package separately in one invocation",
  );
  process.exit(0);
}
mkdirSync(assets);
if (signing) signPayloads(root, files, cli, signing);
for (const { slug } of catalog) {
  const entries = files.filter((f) => f.slug === slug).map((f) => f.name);
  const path = join(assets, download(slug, target));
  if (mac) execFileSync("zip", ["-qry", path, ...entries], { cwd: bundles });
  else
    run(
      win ? join(process.env.SystemRoot, "System32", "tar.exe") : "tar",
      win ? "-acf" : "-czf",
      path,
      "-C",
      bundles,
      ...entries,
    );
}
mkdirSync(join(sdk, "bin"), { recursive: true });
for (const path of [
  "packages",
  "shims",
  "scripts",
  "assets/fonts",
  "LICENSE",
  "package.lock",
  "cli/blood_dsp",
])
  cpSync(path, join(sdk, path), { recursive: true });
cpSync(cli, join(sdk, "bin", "blood-dsp" + exe));
writeFileSync(join(sdk, ".sdk-ref"), tag + "\n");
archive(sdkName, root, ["sdk"]);
const suite = [pluginName, version, target].join("-");
if (mac) {
  const pkg = join(assets, suite + ".pkg");
  macSuite(root, pkg, signing?.installer);
  if (signing) notarizeInstaller(pkg, signing);
}
if (win) {
  windowsSuite(root, suite);
  archive(suite, root, ["plugins"]);
} else {
  const kind = mac ? "dmg" : "deb";
  const dest = join(root, kind);
  const inputDir = mac ? bundles : join(root, "deb-plugins");
  if (!mac) {
    // A DEB is a fixed installation. Only the interactive suite can opt into apps.
    mkdirSync(inputDir);
    for (const { name, format } of files)
      if (format !== "standalone") cpSync(join(bundles, name), join(inputDir, name), { recursive: true });
    cpSync("scripts/release/install-plugins.sh", join(root, "install.sh"));
    writeFileSync(
      join(root, "plugins.tsv"),
      catalog.map((p) => [p.slug, p.bundle, p.label].join("\t") + "\n").join(""),
    );
    archive(suite, root, ["plugins", "plugins.tsv", "install.sh"]);
  }
  run(
    cli,
    "package",
    "--installer",
    kind,
    "--input-dir",
    inputDir,
    "--out-dir",
    dest,
    "--name",
    pluginName,
    "--version",
    version,
    ...(signing ? ["--sign-identity", signing.application] : []),
  );
  const installers = readdirSync(dest).filter((f) => f.endsWith("." + kind));
  assert.equal(installers.length, 1, "missing installer for " + kind);
  const input = join(dest, installers[0]);
  const output = join(assets, installers[0]);
  if (kind === "deb") {
    // Resolve runtime dependencies from the actual ELF files for this architecture.
    const tree = join(dest, "tree");
    run("dpkg-deb", "--raw-extract", input, tree);
    const control = join(tree, "DEBIAN/control");
    mkdirSync(join(dest, "debian"));
    writeFileSync(join(dest, "debian/control"), "Source: blood-dsp-plugins\n");
    const elf = readdirSync(tree, { recursive: true }).filter((f) => /\.so$|\.clap$/.test(f));
    assert(elf.length);
    const deps = execFileSync("dpkg-shlibdeps", ["-O", ...elf.map((f) => join(tree, f))], {
      cwd: dest,
      encoding: "utf8",
    }).trim();
    assert(deps.startsWith("shlibs:Depends=") && deps.includes("libc6"), deps);
    writeFileSync(
      control,
      readFileSync(control, "utf8").trimEnd() + "\nDepends: " + deps.split("shlibs:Depends=")[1] + "\n",
    );
    run("dpkg-deb", "--build", "-Zgzip", "--root-owner-group", tree, output);
  } else {
    cpSync(input, output);
    if (signing) notarizeInstaller(output, signing);
  }
}
const sums = readdirSync(assets)
  .sort()
  .map(
    (file) =>
      createHash("sha256")
        .update(readFileSync(join(assets, file)))
        .digest("hex") +
      "  " +
      file,
  );
writeFileSync(join(assets, "SHA256SUMS.txt"), sums.join("\n") + "\n");
console.log(sums.join("\n"));

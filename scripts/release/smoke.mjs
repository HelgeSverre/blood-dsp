// With no asset path, exercise the public release exactly as a new consumer would.
import { execFileSync, spawnSync } from "node:child_process";
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readdirSync,
  rmSync,
  writeFileSync,
} from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { buildHost } from "../verify/audio/build-host.mjs";
import assert from "node:assert/strict";

const win = process.platform === "win32";
const [tag, assets] = process.argv.slice(2);
assert.match(tag, /^v\d+\.\d+\.\d+$/);
const cwd = mkdtempSync(join(process.env.RUNNER_TEMP || tmpdir(), "blood-release-"));
const home = join(cwd, "home"),
  bin = join(cwd, "bin");
const env = { ...process.env, BLOOD_DSP_HOME: home, BLOOD_DSP_BIN: bin };
for (const key of ["BLOOD_DSP_REF", "BLOOD_DSP_SDK_ROOT", "BLOOD_DSP_RELEASE_DIR", "BLOOD_DSP_REPO"])
  delete env[key];
if (assets) env.BLOOD_DSP_RELEASE_DIR = resolve(assets);
const cli = join(bin, "blood-dsp" + (win ? ".exe" : ""));
const shell = win ? "pwsh" : "sh";
const args = win
  ? ["-NoProfile", "-NonInteractive", "-File", resolve("scripts/install.ps1"), "-NoPath"]
  : [resolve("scripts/install.sh")];
const explicit = [win ? "-Version" : "--version", tag];
const project = join(cwd, "smoke");
const run = (cmd, ...argv) => execFileSync(cmd, argv, { cwd, env, stdio: "inherit" });
const check = () => {
  const version = execFileSync(cli, ["--version"], { cwd, env, encoding: "utf8" }).trim();
  console.log(version);
  assert(version.startsWith("blood-dsp " + tag.slice(1) + " (ref=" + tag + ","));
  assert.equal(readFileSync(join(home, "sdk", ".sdk-ref"), "utf8").trim(), tag);
};
try {
  run(shell, ...args, ...explicit);
  check();
  assert(
    readFileSync(cli).equals(readFileSync(join(home, "sdk", "bin", win ? "blood-dsp.exe" : "blood-dsp"))),
  );
  if (assets)
    assert(readFileSync(cli).equals(readFileSync(resolve("build/bin", win ? "blood-dsp.exe" : "blood-dsp"))));
  // The installers' default moves to the next version in the commit that prepares it. Until that
  // version is published, a run against the public release cannot install the default.
  const fallback = readFileSync(resolve("scripts/install.sh"), "utf8").match(/BLOOD_DSP_REF:-(v[\d.]+)\}/)?.[1];
  if (assets || fallback === tag) {
    run(shell, ...args);
    check();
  } else {
    console.log("Skipped the default install: the installers default to " + fallback + ", checked here is " + tag);
  }
  if (assets) {
    const bad = join(cwd, "damaged");
    mkdirSync(bad);
    const sum = "SHA256SUMS.txt";
    writeFileSync(join(bad, sum), readFileSync(join(assets, sum)));
    const sdk = readdirSync(assets).find((f) => f.startsWith("blood-dsp-sdk-"));
    writeFileSync(join(bad, sdk), "truncated");
    const attempt = spawnSync(shell, [...args, ...explicit], {
      cwd,
      env: { ...env, BLOOD_DSP_RELEASE_DIR: bad },
      encoding: "utf8",
    });
    assert.notEqual(attempt.status, 0);
    assert.match(attempt.stderr, /checksum mismatch/i);
    check();
  }
  run(cli, "doctor");
  const source = [];
  // Before a public tag exists, resolve that exact tag against this checkout's commit.
  if (process.argv.includes("--rehearse")) {
    const repo = join(cwd, "source.git");
    run("git", "clone", "--bare", "--depth=1", "--no-tags", pathToFileURL(resolve(".")).href, repo);
    run("git", "--git-dir=" + repo, "tag", tag, "HEAD");
    env.BLOOD_PKG_ALLOW_LOCAL = "1";
    source.push("--sdk-url", pathToFileURL(repo).href);
  }
  run(cli, "new", "smoke", "--archetype", "fx", ...source);
  const manifest = readFileSync(join(project, "package.blood"), "utf8");
  assert.equal(manifest.split('tag: "' + tag + '"').length, 3);
  assert(!manifest.includes("branch:"));
  const options = { cwd: project, env, stdio: "inherit" };
  execFileSync("blood", ["pkg", "lock"], options);
  const locked = readFileSync(join(project, "package.lock"), "utf8")
    .split("LockedDep {")
    .filter((s) => s.includes('name: "blood_dsp_'));
  assert(locked.length >= 2);
  const commit = assets ? execFileSync("git", ["rev-parse", "HEAD"], { encoding: "utf8" }).trim() : null;
  for (const dep of locked) {
    assert(dep.includes('ref: "refs/tags/' + tag + '"'), dep);
    if (commit) assert(dep.includes('commit: "' + commit + '"'), dep);
  }
  execFileSync("blood", ["test", "--release"], options);
  run(cli, "bundle", "smoke", "--formats", "clap,vst3", "--out-dir", "dist");
  const host = join(cwd, win ? "render.exe" : "render");
  buildHost(host);
  const clap = join(cwd, "dist", "Smoke.clap", process.platform === "darwin" ? "Contents/MacOS/Smoke" : "");
  // Analytical oracle for the generated effect. Mute at frame 8, go fully dry at 90.
  writeFileSync(join(cwd, "scene.txt"), "128 4 7 5 0 1 8 5 0 0 89 5 1 100 90 5 1 0\n");
  const input = new Float32Array(256).fill(0.5, 0, 128).fill(-0.25, 128);
  writeFileSync(join(cwd, "in.f32"), input);
  for (const format of ["clap", "vst3", "vst3-reversed"]) {
    const vst = join(cwd, "dist", "Smoke.vst3", "Contents");
    const arch = readdirSync(vst).find((f) => f === "MacOS" || f.endsWith(win ? "-win" : "-linux"));
    const binary =
      format === "clap"
        ? clap
        : join(vst, arch, "Smoke" + (win ? ".vst3" : process.platform === "darwin" ? "" : ".so"));
    run(host, format, binary, "1", "scene.txt", "in.f32", "out.f32");
    const output = readFileSync(join(cwd, "out.f32"));
    assert.equal(output.length, input.byteLength);
    for (let i = 0; i < input.length; i++) {
      const frame = i % 128;
      assert.equal(
        output.readFloatLE(4 * i),
        frame >= 8 && frame < 90 ? 0 : input[i],
        format + " at frame " + frame,
      );
    }
  }
  run(shell, ...args, win ? "-Uninstall" : "--uninstall");
  assert(!existsSync(cli) && !existsSync(join(home, "sdk")));
  console.log("PASS stable install, upgrade, scaffold, test, bundle and uninstall", tag);
} finally {
  rmSync(cwd, { recursive: true, force: true, maxRetries: 3 });
}

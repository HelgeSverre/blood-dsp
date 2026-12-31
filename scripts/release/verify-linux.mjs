import { execFileSync } from "node:child_process";
import assert from "node:assert/strict";
import { join } from "node:path";
import { existsSync, mkdirSync, readFileSync, readdirSync } from "node:fs";

export function verifyLinux(root, archive, compare) {
  const dir = join(root, "linux-suite");
  mkdirSync(dir);
  execFileSync("tar", ["-xzf", archive, "-C", dir]);
  const names = readdirSync(join(root, "plugins")).filter((n) => /\.(clap|lv2|vst3)$/.test(n));
  const apps = readdirSync(join(root, "plugins")).filter((n) => n.endsWith("_standalone"));
  const files = (home) => readdirSync(home, { recursive: true });
  function install(label, input) {
    const home = join(root, label + " home");
    mkdirSync(home);
    execFileSync(join(dir, "install.sh"), [], { input, env: { ...process.env, HOME: home } });
    return home;
  }
  const defaults = install("default", "\n\n\n");
  for (const name of names)
    compare(join(root, "plugins", name), join(defaults, "." + name.split(".").pop(), name));
  assert(!existsSync(join(defaults, ".local")), "Unexpected standalone files in default installation");
  const custom = install("custom", "jt4000_editor\nvst3\nn\n");
  assert.deepEqual(readdirSync(custom), [".vst3"]);
  assert.deepEqual(readdirSync(join(custom, ".vst3")), ["JT4000Editor.vst3"]);
  const ids = readFileSync(join(dir, "plugins.tsv"), "utf8")
    .trimEnd()
    .split("\n")
    .map((line) => line.split("\t")[0]);
  const choices = ["gain", "jt4000_editor"].map((slug) => ids.indexOf(slug) + 1);
  const one = install("numeric choice", choices.join(",") + "\nclap,lv2\ny\n");
  for (const format of ["clap", "lv2"]) {
    assert.deepEqual(readdirSync(join(one, "." + format)).sort(), [
      "Gain." + format,
      "JT4000Editor." + format,
    ]);
  }
  assert.deepEqual(readdirSync(join(one, ".local/bin")), ["JT4000Editor_standalone"]);
  const full = install("apps", "\nnone\ny\n");
  assert.deepEqual(readdirSync(full), [".local"]);
  const launchers = files(full)
    .filter((f) => f.endsWith(".desktop"))
    .map((f) => readFileSync(join(full, f), "utf8"));
  assert.equal(launchers.length, apps.length);
  for (const name of apps) {
    const bin = join(full, ".local/bin", name);
    compare(join(root, "plugins", name), bin);
    const launcher = launchers.find((s) => s.includes('Exec="' + bin + '"'));
    assert(launcher, "Missing launcher for " + name);
    if (name === "JT4000Editor_standalone") assert.match(launcher, /^Name=JT-4000 Micro Editor$/m);
    const icon = launcher.match(/^Icon=(.+)$/m)[1];
    if (icon !== "audio-x-generic")
      assert(existsSync(join(full, ".local/share/icons/hicolor/128x128/apps", icon + ".png")));
  }
  console.log("PASS Linux menu default, VST3 only and standalone only");
}

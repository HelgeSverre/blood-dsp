// Validate every packaged bundle against the build, then render the extracted binaries.
import { execFileSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync } from "node:fs";
import { join, resolve, extname } from "node:path";
import assert from "node:assert/strict";

const root = resolve(process.argv[2]);
const assets = join(root, "assets"),
  build = join(root, "plugins");
const extracted = join(root, "payload"),
  verified = join(root, "verified");
const win = process.platform === "win32",
  mac = process.platform === "darwin";
const run = (cmd, ...args) => execFileSync(cmd, args, { stdio: "inherit", timeout: 180000 });
const asset = (suffix) =>
  join(
    assets,
    readdirSync(assets).find((f) => f.endsWith(suffix)),
  );
const flags = ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/SP-"];
const common = process.env.CommonProgramFiles;
const dirs = {
  ".clap": "CLAP",
  ".lv2": "LV2",
  ".vst3": "VST3",
  ".component": "Components",
  ".app": "Applications",
};
function installed(name) {
  const suffix = extname(name);
  if (win) return join(suffix === ".exe" ? extracted : join(common, dirs[suffix]), name);
  if (mac) {
    const kind = suffix === ".component" ? "auv2" : suffix.slice(1);
    const pkg = join(extracted, "blood-dsp-plugins_" + kind + ".pkg");
    const dest = suffix === ".app" ? "/Applications" : "/Library/Audio/Plug-Ins/" + dirs[suffix];
    assert(readFileSync(join(pkg, "PackageInfo"), "utf8").includes('install-location="' + dest + '"'));
    return join(pkg, "Payload", name);
  }
  return join(extracted, "usr", suffix ? "lib/" + suffix.slice(1) : "bin", name);
}
function compare(a, b) {
  if (statSync(a).isDirectory()) {
    for (const f of readdirSync(a)) compare(join(a, f), join(b, f));
  } else {
    assert(readFileSync(a).equals(readFileSync(b)), "Installed file differs: " + b);
    if (!win && statSync(a).mode & 0o111) assert(statSync(b).mode & 0o111, "Lost execute permission: " + b);
  }
}
const names = readdirSync(build).filter((f) => dirs[extname(f)] || /_standalone(\.exe)?$/.test(f));
mkdirSync(verified);
if (win) {
  assert(
    process.env.RUNNER_ENVIRONMENT === "github-hosted",
    "Only run the system installer on a disposable hosted runner",
  );
  for (const name of names) assert(!existsSync(installed(name)), "Already installed: " + name);
  run(asset("-setup.exe"), ...flags, "/DIR=" + extracted);
} else if (mac) {
  run("hdiutil", "verify", asset(".dmg"));
  run("pkgutil", "--expand-full", asset(".pkg"), extracted);
} else {
  run("dpkg-deb", "--info", asset(".deb"));
  if (process.env.RUNNER_ENVIRONMENT === "github-hosted") {
    run("sudo", "apt-get", "install", "--no-install-recommends", "-y", asset(".deb"));
    run("sudo", "dpkg", "--verify", "blood-dsp-plugins");
    run("sudo", "dpkg", "--remove", "blood-dsp-plugins");
  }
  run("dpkg-deb", "--extract", asset(".deb"), extracted);
}
try {
  const launchers = new Set();
  if (!mac && !win) {
    const apps = join(extracted, "usr/share/applications");
    for (const file of readdirSync(apps).filter((f) => f.endsWith(".desktop"))) {
      const entry = readFileSync(join(apps, file), "utf8");
      launchers.add(entry.match(/^Exec=(.+)$/m)[1]);
    }
  }
  for (const name of names) {
    if (name.endsWith("_standalone")) assert(launchers.has(name), "Missing desktop launcher for " + name);
    if (win && name.endsWith("_standalone.exe")) {
      const shortcut = join(
        process.env.ProgramData,
        "Microsoft/Windows/Start Menu/Programs",
        "blood-dsp-plugins",
        name.replace(/_standalone\.exe$/, ".lnk"),
      );
      assert(existsSync(shortcut), "Missing Start menu shortcut " + shortcut);
    }
    const source = installed(name);
    compare(join(build, name), source);
    if (mac && !name.endsWith(".lv2")) run("codesign", "--verify", "--deep", source);
    cpSync(source, join(verified, name), { recursive: true });
  }
  console.log("PASS installer payload", names.length, "bundles and apps");
} finally {
  if (win) {
    run(join(extracted, "unins000.exe"), ...flags);
    for (const name of names) assert(!existsSync(installed(name)), "Uninstall left " + name);
  }
}

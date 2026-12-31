// Validate every packaged bundle against the build, then render the extracted binaries.
import { execFileSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync } from "node:fs";
import { join, resolve, extname } from "node:path";
import assert from "node:assert/strict";

import { verifyLinux } from "./verify-linux.mjs";
import { catalog, download, target, suiteFiles } from "./catalog.mjs";
import { verifyChoices } from "./verify-macos.mjs";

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
    const kind = suffix === ".app" ? "standalone" : suffix === ".component" ? "auv2" : suffix.slice(1);
    const { slug } = catalog.find((p) => name === p.bundle + suffix);
    const pkg = join(extracted, slug + "." + kind + ".pkg");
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
// Extract each download separately. A subscriber to one plugin must never get
// another plugin, the SDK, or a launcher for software they didn't download.
for (const { slug, bundle, app } of catalog) {
  const expected = [bundle + ".clap", bundle + ".vst3", bundle + ".lv2"];
  if (mac) expected.push(bundle + ".component");
  if (app) expected.push(bundle + (mac ? ".app" : win ? "_standalone.exe" : "_standalone"));
  const archive = download(slug, target);
  assert(existsSync(join(assets, archive)), "Missing individual download for " + slug);
  const dir = join(root, "downloads", slug);
  mkdirSync(dir, { recursive: true });
  run(
    win ? join(process.env.SystemRoot, "System32", "tar.exe") : "tar",
    "-xf",
    join(assets, archive),
    "-C",
    dir,
  );
  assert.deepEqual(readdirSync(dir).sort(), expected.sort(), archive);
  for (const name of expected) compare(join(build, name), join(dir, name));
}
console.log("PASS individual downloads", catalog.length);
function shortcut(title) {
  return join(
    process.env.ProgramData,
    "Microsoft/Windows/Start Menu/Programs",
    "blood-dsp-plugins",
    title + ".lnk",
  );
}
function uninstall() {
  run(join(extracted, "unins000.exe"), ...flags);
  for (const name of names) assert(!existsSync(installed(name)), "Uninstall left " + name);
  for (const { label } of catalog)
    assert(!existsSync(shortcut(label)), "Uninstall left a shortcut for " + label);
}
mkdirSync(verified);
if (win) {
  assert(
    process.env.RUNNER_ENVIRONMENT === "github-hosted",
    "Only run the system installer on a disposable hosted runner",
  );
  for (const name of names) assert(!existsSync(installed(name)), "Already installed: " + name);
  const install = (...args) => run(asset("-setup.exe"), ...flags, "/DIR=" + extracted, ...args);
  for (const [components, keep] of [
    [[], (name) => !name.endsWith(".exe")],
    [["/COMPONENTS=plugins\\jt4000_editor,formats\\vst3"], (name) => name === "JT4000Editor.vst3"],
  ]) {
    install(...components);
    try {
      for (const name of names) {
        assert.equal(existsSync(installed(name)), keep(name), "Wrong Windows selection: " + name);
        if (keep(name)) compare(join(build, name), installed(name));
      }
      assert(!existsSync(shortcut("JT-4000 Micro Editor")));
    } finally {
      uninstall();
    }
  }
  install("/TYPE=full");
} else if (mac) {
  verifyChoices(root, asset(".pkg"));
  run("hdiutil", "verify", asset(".dmg"));
  run("pkgutil", "--expand-full", asset(".pkg"), extracted);
} else {
  verifyLinux(root, join(assets, suiteFiles(target)[0]), compare);
  run("dpkg-deb", "--info", asset(".deb"));
  if (process.env.RUNNER_ENVIRONMENT === "github-hosted") {
    run("sudo", "apt-get", "install", "--no-install-recommends", "-y", asset(".deb"));
    run("sudo", "dpkg", "--verify", "blood-dsp-plugins");
    run("sudo", "dpkg", "--remove", "blood-dsp-plugins");
  }
  run("dpkg-deb", "--extract", asset(".deb"), extracted);
}
try {
  if (!mac && !win) assert(!existsSync(join(extracted, "usr/share/applications")));
  for (const name of names) {
    if (name.endsWith("_standalone")) {
      assert(!existsSync(installed(name)), "DEB installed a standalone app");
      continue;
    }
    if (win && name.endsWith(".exe")) {
      const { label } = catalog.find((p) => p.bundle + "_standalone.exe" === name);
      assert(existsSync(shortcut(label)), "Missing shortcut for " + label);
    }
    const source = installed(name);
    compare(join(build, name), source);
    if (mac && name === "JT4000Editor.app") {
      assert.equal(
        execFileSync(
          "plutil",
          ["-extract", "CFBundleDisplayName", "raw", join(source, "Contents/Info.plist")],
          { encoding: "utf8" },
        ).trim(),
        "JT-4000 Micro Editor",
      );
    }
    if (mac && !name.endsWith(".lv2")) run("codesign", "--verify", "--deep", source);
    cpSync(source, join(verified, name), { recursive: true });
  }
  console.log("PASS installer payload", names.length, "bundles and apps");
} finally {
  if (win) uninstall();
}

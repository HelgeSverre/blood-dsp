// Validate every packaged bundle against the build, then render the extracted binaries.
import { execFileSync } from "node:child_process";
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync } from "node:fs";
import { join, resolve, extname } from "node:path";
import assert from "node:assert/strict";

import { verifyLinux } from "./verify-linux.mjs";
import { catalog, download, target, suiteFiles } from "./catalog.mjs";
import { verifyChoices, verifyEditor } from "./verify-macos.mjs";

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
    assert.deepEqual(readdirSync(b).sort(), readdirSync(a).sort(), "Unexpected files in " + b);
    for (const f of readdirSync(a)) compare(join(a, f), join(b, f));
  } else {
    assert(readFileSync(a).equals(readFileSync(b)), "Installed file differs: " + b);
    if (!win && statSync(a).mode & 0o111) assert(statSync(b).mode & 0o111, "Lost execute permission: " + b);
  }
}
const names = readdirSync(build).filter((f) => dirs[extname(f)] || /_standalone(\.exe)?$/.test(f));
// Check membership separately from the archive builder. Each download contains one bundle.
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
function windowsSetup(program, step, ...options) {
  const log = join(root, step + ".log");
  console.log("Windows setup", step);
  try {
    run(program, ...flags, "/LOG=" + log, ...options);
  } catch (error) {
    if (existsSync(log)) console.error(readFileSync(log, "utf8").slice(-3000));
    throw error;
  }
}
async function uninstall() {
  const binary = join(extracted, "unins000.exe");
  windowsSetup(binary, "uninstall");
  // Inno returns before its helper removes the running uninstaller. Reusing
  // the directory early can leave us running the previous uninstaller.
  for (let i = 0; i < 100 && existsSync(binary); ++i)
    await new Promise((resolve) => setTimeout(resolve, 100));
  assert(!existsSync(binary), "Uninstaller did not finish cleaning up");
  for (const name of names) assert(!existsSync(installed(name)), "Uninstall left " + name);
  for (const { label } of catalog)
    assert(!existsSync(shortcut(label)), "Uninstall left a shortcut for " + label);
}
mkdirSync(verified);
if (win) {
  const suiteZip = join(assets, suiteFiles(target)[1]);
  if (existsSync(suiteZip)) {
    const suiteDir = join(root, "windows-suite");
    mkdirSync(suiteDir, { recursive: true });
    run(join(process.env.SystemRoot, "System32", "tar.exe"), "-xf", suiteZip, "-C", suiteDir);
    assert.deepEqual(readdirSync(suiteDir).sort(), ["plugins"], suiteZip);
    assert.deepEqual(readdirSync(join(suiteDir, "plugins")).sort(), names.slice().sort(), suiteZip);
    for (const name of names) compare(join(build, name), join(suiteDir, "plugins", name));
    console.log("PASS Windows suite ZIP", names.length);
  }
  assert(
    process.env.RUNNER_ENVIRONMENT === "github-hosted",
    "Only run the system installer on a disposable hosted runner",
  );
  for (const name of names) assert(!existsSync(installed(name)), "Already installed: " + name);
  const install = (step, ...args) => windowsSetup(asset("-setup.exe"), step, "/DIR=" + extracted, ...args);
  install("defaults");
  for (const name of names) {
    const plugin = !name.endsWith(".exe");
    assert.equal(existsSync(installed(name)), plugin, "Wrong default selection: " + name);
    if (plugin) compare(join(build, name), installed(name));
  }
  for (const { label } of catalog) assert(!existsSync(shortcut(label)), "Unexpected shortcut for " + label);
  await uninstall();
  install("custom", "/COMPONENTS=plugins\\jt4000_editor,formats\\vst3");
  for (const name of names)
    assert.equal(
      existsSync(installed(name)),
      name === "JT4000Editor.vst3",
      "Wrong custom selection: " + name,
    );
  compare(join(build, "JT4000Editor.vst3"), installed("JT4000Editor.vst3"));
  await uninstall();
  install("full", "/TYPE=full");
} else if (mac) {
  run("hdiutil", "verify", asset(".dmg"));
  run("pkgutil", "--expand-full", asset(".pkg"), extracted);
  verifyChoices(root, asset(".pkg"));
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
    if (mac && name.endsWith(".lv2")) {
      for (const binary of readdirSync(source).filter((n) => n.endsWith(".dylib")))
        run("codesign", "--verify", join(source, binary));
    } else if (mac) run("codesign", "--verify", "--deep", source);
    cpSync(source, join(verified, name), { recursive: true });
  }
  if (mac) verifyEditor(verified);
  console.log("PASS installer payload", readdirSync(verified).length, "bundles and apps");
} finally {
  if (win) await uninstall();
}

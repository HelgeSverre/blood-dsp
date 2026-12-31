// Sign the common payload once. The individual ZIPs, PKG and DMG must ship the same code.
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { readdirSync, rmSync } from "node:fs";
import { basename, join } from "node:path";

const run = (cmd, ...args) => execFileSync(cmd, args, { stdio: "inherit" });
const read = (cmd, ...args) => execFileSync(cmd, args, { encoding: "utf8" });

export function macSigning() {
  assert.equal(process.platform, "darwin", "--sign-macos requires macOS");
  const {
    APPLE_APPLICATION_SIGNING_IDENTITY: application,
    APPLE_INSTALLER_SIGNING_IDENTITY: installer,
    APPLE_TEAM_ID: team,
    APPLE_NOTARY_PROFILE: profile,
  } = process.env;
  assert(team && profile, "Set APPLE_TEAM_ID and APPLE_NOTARY_PROFILE");
  const identities = read("security", "find-identity", "-v");
  for (const [name, identity] of [
    ["Application", application],
    ["Installer", installer],
  ]) {
    assert(
      identity?.startsWith("Developer ID " + name + ": ") &&
        identity.endsWith("(" + team + ")") &&
        identities.includes('"' + identity + '"'),
      "Missing valid Developer ID " + name + " identity for " + team,
    );
  }
  return { application, installer, profile, team };
}

function notarize(path, profile, signedCode) {
  console.log("Submitting", basename(path), "to Apple");
  const keychain = process.env.APPLE_SIGNING_KEYCHAIN;
  const auth = ["--keychain-profile", profile, ...(keychain ? ["--keychain", keychain] : [])];
  const result = JSON.parse(
    read(
      "xcrun",
      "notarytool",
      "submit",
      path,
      ...auth,
      "--wait",
      "--timeout",
      "30m",
      "--output-format",
      "json",
    ),
  );
  console.log(basename(path), result.id, result.status);
  if (result.status !== "Accepted" && result.id) {
    try {
      console.error(read("xcrun", "notarytool", "log", result.id, ...auth));
    } catch (err) {
      console.error("Failed to fetch notarytool log for", result.id, err.message);
    }
  }
  assert.equal(result.status, "Accepted", "Check notarytool log for " + result.id);
  if (signedCode) {
    const log = JSON.parse(read("xcrun", "notarytool", "log", result.id, ...auth));
    const tickets = new Set(log.ticketContents.map((entry) => entry.cdhash));
    for (const [file, hash] of signedCode) assert(tickets.has(hash), "No Apple ticket for " + file);
  }
}

function staple(path) {
  run("xcrun", "stapler", "staple", "-q", path);
  run("xcrun", "stapler", "validate", "-q", path);
}

function verifyCode(path, signing, runtime = true) {
  run("codesign", "--verify", "--deep", "--strict", path);
  const { status, stderr } = spawnSync("codesign", ["-dvvv", path], { encoding: "utf8" });
  assert.equal(status, 0, stderr);
  for (const expected of [
    "Authority=" + signing.application,
    "TeamIdentifier=" + signing.team,
    "Timestamp=",
    ...(runtime ? ["(runtime)"] : []),
  ])
    assert(stderr.includes(expected), "Missing " + expected + " on " + path);
  return stderr.match(/^CDHash=([0-9a-f]+)$/m)?.[1];
}

export function signPayloads(root, files, cli, signing) {
  const dir = join(root, "plugins");
  const signedCode = new Map();
  const sign = (path, ...options) => {
    run(
      "codesign",
      "--force",
      "--timestamp",
      "--options",
      "runtime",
      "--sign",
      signing.application,
      ...options,
      path,
    );
    signedCode.set(path, verifyCode(path, signing));
  };
  sign(cli, "--identifier", "com.helgesverre.blood-dsp.cli");
  for (const { name, format } of files) {
    const path = join(dir, name);
    if (format === "lv2") {
      const libs = readdirSync(path).filter((f) => f.endsWith(".dylib"));
      assert(libs.length, "No LV2 library in " + name);
      for (const lib of libs) sign(join(path, lib));
    } else sign(path);
  }

  // Apple accepts one ZIP containing all the code. Only executable bundles
  // support stapling. Loose libraries and the CLI get online tickets.
  const zip = join(root, "notarization.zip");
  rmSync(zip, { force: true });
  execFileSync("zip", ["-qry", zip, ...files.map((f) => f.name)], { cwd: dir });
  run("zip", "-qj", zip, cli);
  notarize(zip, signing.profile, signedCode);
  rmSync(zip);
  for (const { name, format } of files) {
    if (format === "lv2") continue;
    const path = join(dir, name);
    staple(path);
    verifyCode(path, signing);
    if (format === "standalone") run("spctl", "--assess", "--type", "execute", path);
  }
}

export function notarizeInstaller(path, signing) {
  const pkg = path.endsWith(".pkg");
  if (pkg) assert(read("pkgutil", "--check-signature", path).includes(signing.installer), "Wrong PKG signer");
  else verifyCode(path, signing, false);
  notarize(path, signing.profile);
  staple(path);
  const assessment = pkg ? ["install"] : ["open", "--context", "context:primary-signature"];
  run("spctl", "--assess", "--verbose=4", "--type", ...assessment, path);
}

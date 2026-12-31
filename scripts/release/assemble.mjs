// Recheck each platform's manifest before making a single release directory.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

const [input, output] = process.argv.slice(2);
const files = new Map();
for (const target of ["macos-arm64", "linux-arm64", "linux-x86_64", "windows-x86_64"]) {
  const dir = join(input, "release-" + target);
  const manifest = readFileSync(join(dir, "SHA256SUMS.txt"), "utf8").trimEnd().split(/\r?\n/);
  const report = "audio-equivalence-" + target + ".json";
  const names = [];
  for (const line of manifest) {
    // sha256sum uses " *" for binary mode on Windows and "  " for text mode on Unix.
    const match = /^([0-9a-f]{64}) [ *]([a-zA-Z0-9][a-zA-Z0-9._-]*)$/.exec(line);
    assert(match, "Invalid checksum line: " + line);
    const [, hash, name] = match;
    assert(!files.has(name), "Duplicate release asset: " + name);
    const path = join(dir, name);
    const bytes = readFileSync(path);
    assert(bytes.length > 0, "Empty release asset: " + name);
    assert.equal(createHash("sha256").update(bytes).digest("hex"), hash, name);
    if (name === report) {
      const results = JSON.parse(bytes);
      assert(results.length && results.every((row) => row.pass === true), "Failed comparison: " + name);
    }
    names.push(name);
    files.set(name, { path, hash });
  }
  assert(names.includes(report), "Missing " + report);
  assert(names.includes("blood-dsp-sdk-" + target + (target.startsWith("windows") ? ".zip" : ".tar.gz")));
  assert.equal(names.filter((name) => name.startsWith("blood-dsp-plugins")).length, 2);
  assert.equal(names.length, 4, target);
}

mkdirSync(output);
const sums = [];
for (const name of [...files.keys()].sort()) {
  const { path, hash } = files.get(name);
  copyFileSync(path, join(output, name));
  sums.push(hash + "  " + name);
}
writeFileSync(join(output, "SHA256SUMS.txt"), sums.join("\n") + "\n");
console.log("Verified and collected", files.size, "release files");

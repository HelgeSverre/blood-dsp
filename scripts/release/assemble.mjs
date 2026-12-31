// Recheck each platform's manifest before making a single release directory.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";

import { catalog, download, suiteFiles, targets, version } from "./catalog.mjs";

const [input, output, notes] = process.argv.slice(2);
const files = new Map();
for (const target of targets) {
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
  const plugins = [...suiteFiles(target), ...catalog.map((p) => download(p.slug, target))];
  for (const name of plugins) assert(names.includes(name), "Missing " + name);
  assert.equal(names.length, plugins.length + 2, target);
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

if (notes) {
  const link = (text, name) => {
    assert(files.has(name), "Missing download " + name);
    return (
      "[" +
      text +
      "](https://github.com/HelgeSverre/blood-dsp/releases/download/v" +
      version +
      "/" +
      name +
      ")"
    );
  };
  const index = catalog
    .map((p) =>
      [
        p.label,
        ...targets.map((t) => link(t.startsWith("linux") ? "tar.gz" : "ZIP", download(p.slug, t))),
      ].join(" | "),
    )
    .join("\n");
  const labels = [
    ["macOS Apple silicon", "PKG", "DMG"],
    ["Windows x64", "Setup EXE", "ZIP"],
    ["Linux x86-64", "tar.gz", "DEB"],
    ["Linux ARM64", "tar.gz", "DEB"],
  ];
  const suites = targets
    .map((t, i) => [labels[i][0], ...suiteFiles(t).map((f, j) => link(labels[i][j + 1], f))].join(" | "))
    .join("\n");
  writeFileSync(
    notes,
    readFileSync("docs/release-notes.md", "utf8")
      .replaceAll("{{version}}", version)
      .replace("{{suites}}", suites)
      .replace("{{plugins}}", index),
  );
}

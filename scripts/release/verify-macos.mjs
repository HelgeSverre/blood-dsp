import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import assert from "node:assert/strict";
import { catalog, formats, payloads } from "./catalog.mjs";

// Ask Installer which packages it attributes to each row, including the actual sizes.
// Checking the XML source alone would miss disabled checkboxes and ignored expressions.
export function verifyChoices(root, pkg) {
  const read = (...args) =>
    JSON.parse(
      execFileSync("plutil", ["-convert", "json", "-o", "-", "-"], {
        input: execFileSync("/usr/sbin/installer", [...args, "-pkg", pkg, "-target", "/"]),
      }),
    );
  const groups = read("-showChoicesXML")[0].childItems.filter((c) => c.choiceIsVisible);
  assert.deepEqual(
    groups.map((c) => c.choiceTitle),
    ["Plugin Formats", "Plugins"],
  );
  const options = groups.flatMap((g) => g.childItems);
  assert(
    options.some((c) => c.choiceTitle === "JT-4000 Micro Editor"),
    "Missing JT-4000 Micro Editor checkbox",
  );
  for (const c of [...groups, ...options]) {
    assert(
      c.choiceIsVisible && c.choiceIsEnabled && c.choiceDescription?.trim(),
      "Missing selectable row or description for " + c.choiceIdentifier,
    );
  }
  const formatIds = Object.keys(formats("darwin"));
  const pluginIds = catalog.map((p) => p.slug);
  const visible = [...pluginIds, ...formatIds];
  const products = payloads("darwin");
  const sizes = new Map(
    products.map(({ slug, format }) => {
      const name = slug + "." + format + ".pkg";
      const info = readFileSync(join(root, "payload", name, "PackageInfo"), "utf8");
      const kb = Number(info.match(/<payload [^>]*installKBytes="(\d+)"/)?.[1]);
      assert(kb > 0, "Missing package size for " + name);
      return [name, kb];
    }),
  );
  // Each group describes the same installation, viewed along a different axis.
  for (const [group, ids, key] of [
    [groups[0], formatIds, "format"],
    [groups[1], pluginIds, "slug"],
  ]) {
    assert.deepEqual(group.childItems.map((c) => c.choiceIdentifier).sort(), ids.sort());
    for (const item of group.childItems) {
      const expected = products
        .filter((p) => p[key] === item.choiceIdentifier && p.format !== "standalone")
        .map((p) => p.slug + "." + p.format + ".pkg");
      const active = item.pathsOfActivePackagesInChoice.map((url) => url.split("#").at(-1));
      assert.deepEqual(active.sort(), expected.sort(), item.choiceTitle);
      assert.equal(
        item.choiceSizeInKilobytes,
        expected.reduce((sum, name) => sum + sizes.get(name), 0),
        item.choiceTitle,
      );
    }
  }
  const changes = join(root, "selection.plist");
  // Hosted runners can also exercise real installs. Start with a narrow choice,
  // then add the default set and finally the standalone app(s) on the same VM.
  const hosted = process.env.GITHUB_ACTIONS === "true" && process.env.RUNNER_ENVIRONMENT === "github-hosted";
  const destinations = { clap: "CLAP", vst3: "VST3", lv2: "LV2", auv2: "Components" };
  const paths = new Map(
    payloads("darwin").map(({ slug, format, name }) => [
      slug + "." + format,
      join(
        format === "standalone" ? "/Applications" : "/Library/Audio/Plug-Ins/" + destinations[format],
        name,
      ),
    ]),
  );
  const installed = new Set();
  if (hosted) for (const path of paths.values()) assert(!existsSync(path), "Already installed: " + path);
  for (const selection of [
    ["jt4000_editor", "vst3"],
    null,
    ["jt4000_editor", "gain", "standalone"],
    visible,
  ]) {
    const enabled = selection ?? visible.filter((id) => id !== "standalone");
    const values = visible.map((choiceIdentifier) => ({
      choiceIdentifier,
      choiceAttribute: "selected",
      attributeSetting: Number(enabled.includes(choiceIdentifier)),
    }));
    writeFileSync(
      changes,
      execFileSync("plutil", ["-convert", "xml1", "-o", "-", "-"], { input: JSON.stringify(values) }),
    );
    const states = selection
      ? read("-showChoicesAfterApplyingChangesXML", changes)
      : read("-showChoiceChangesXML");
    const active = states
      .filter((c) => c.choiceAttribute === "selected" && c.attributeSetting === 1)
      .map((c) => c.choiceIdentifier);
    assert.deepEqual(
      active.filter((id) => visible.includes(id)).sort(),
      [...enabled].sort(),
      "Incorrect macOS installation choices",
    );
    const expected = products
      .filter((p) => enabled.includes(p.slug) && enabled.includes(p.format))
      .map((p) => p.slug + "." + p.format);
    if (hosted) {
      const apply = selection ? ["-applyChoiceChangesXML", changes] : [];
      execFileSync("sudo", ["/usr/sbin/installer", "-pkg", pkg, "-target", "/", ...apply], {
        stdio: "inherit",
        timeout: 180000,
      });
      for (const id of expected) installed.add(id);
      for (const [id, path] of paths)
        assert.equal(existsSync(path), installed.has(id), "Unexpected install state for " + path);
    }
  }
  console.log("PASS macOS default, VST3 only, standalone only and full selections");
}

export function verifyEditor(dir) {
  for (const format of ["vst3", "clap", "component", "app"]) {
    const plist = join(dir, "JT4000Editor." + format, "Contents/Info.plist");
    const value = (key) =>
      execFileSync("plutil", ["-extract", key, "raw", plist], { encoding: "utf8" }).trim();
    assert.equal(value("CFBundleName"), "JT-4000 Micro Editor", format);
    if (format === "component")
      assert.equal(value("AudioComponents.0.name"), "Helge Sverre: JT-4000 Micro Editor");
    if (format === "app") assert.equal(value("CFBundleDisplayName"), "JT-4000 Micro Editor");
  }
}

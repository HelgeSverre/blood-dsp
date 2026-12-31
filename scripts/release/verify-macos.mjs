import { execFileSync } from "node:child_process";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import assert from "node:assert/strict";
import { catalog, formats, payloads } from "./catalog.mjs";

// Ask Installer to resolve the product, including the hidden payload choices.
// Checking the XML source alone would miss disabled checkboxes and ignored expressions.
export function verifyChoices(root, pkg) {
  const read = (...args) =>
    JSON.parse(
      execFileSync("plutil", ["-convert", "json", "-o", "-", "-"], {
        input: execFileSync("/usr/sbin/installer", [...args, "-pkg", pkg, "-target", "/"]),
      }),
    );
  const options = read("-showChoicesXML")[0].childItems.filter((c) => c.choiceIsVisible && c.choiceIsEnabled);
  assert(
    options.some((c) => c.choiceTitle === "JT-4000 Micro Editor"),
    "Missing JT-4000 Micro Editor checkbox",
  );
  const formatIds = Object.keys(formats("darwin"));
  const visible = [...catalog.map((p) => p.slug), ...formatIds];
  assert.deepEqual(options.map((c) => c.choiceIdentifier).sort(), visible.sort());
  const changes = join(root, "selection.plist");
  for (const selection of [
    null,
    ["jt4000_editor", "vst3"],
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
    const expected = payloads("darwin")
      .filter((p) => enabled.includes(p.slug) && enabled.includes(p.format))
      .map((p) => p.slug + "." + p.format);
    assert.deepEqual(active.sort(), [...enabled, ...expected].sort(), "Incorrect macOS installation choices");
  }
  console.log("PASS macOS default, VST3 only, standalone only and full selections");
}

import { execFileSync } from "node:child_process";
import { mkdirSync, cpSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { catalog, payloads, version } from "./catalog.mjs";

const locations = {
  clap: "/Library/Audio/Plug-Ins/CLAP",
  vst3: "/Library/Audio/Plug-Ins/VST3",
  lv2: "/Library/Audio/Plug-Ins/LV2",
  auv2: "/Library/Audio/Plug-Ins/Components",
  standalone: "/Applications",
};
const escape = (s) => s.replaceAll("&", "&amp;").replaceAll('"', "&quot;").replaceAll("<", "&lt;");

export function macSuite(root, output) {
  const dir = join(root, "pkg");
  mkdirSync(dir);
  const choices = [],
    refs = [],
    lines = [];
  function choice(id, attrs, body = "") {
    lines.push('<line choice="' + id + '"/>');
    choices.push('<choice id="' + id + '" ' + attrs + ">" + body + "</choice>");
  }
  for (const [id, label] of Object.entries({
    vst3: "VST3",
    auv2: "Audio Units",
    clap: "CLAP",
    lv2: "LV2",
    standalone: "Standalone apps",
  })) {
    choice(id, 'title="' + label + '" start_selected="' + (id !== "standalone") + '"');
  }
  for (const { slug, label } of catalog) choice(slug, 'title="' + escape(label) + '" start_selected="true"');

  // One package per intersection. The two sets of visible controls stay independent.
  for (const { slug, name, format } of payloads("darwin")) {
    const key = slug + "." + format;
    const id = "com.helgesverre.blood-dsp." + key.replaceAll("_", "-");
    const stage = join(dir, key);
    const plist = stage + ".plist";
    mkdirSync(stage);
    cpSync(join(root, "plugins", name), join(stage, name), { recursive: true });
    // Never relocate a plugin to a copy in Downloads or an existing dev build.
    execFileSync("pkgbuild", ["--analyze", "--root", stage, plist]);
    const components = JSON.parse(execFileSync("plutil", ["-convert", "json", "-o", "-", plist]));
    for (const c of components) c.BundleIsRelocatable = false;
    execFileSync("plutil", ["-convert", "xml1", "-o", plist, "-"], { input: JSON.stringify(components) });
    execFileSync("pkgbuild", [
      "--root",
      stage,
      "--identifier",
      id,
      "--version",
      version,
      "--install-location",
      locations[format],
      "--component-plist",
      plist,
      stage + ".pkg",
    ]);
    choice(
      key,
      `visible="false" selected="choices['${slug}'].selected &amp;&amp; choices['${format}'].selected"`,
      `<pkg-ref id="${id}"/>`,
    );
    refs.push(`<pkg-ref id="${id}" version="${version}">#${key}.pkg</pkg-ref>`);
  }
  const dist = join(dir, "distribution.xml");
  writeFileSync(
    dist,
    `<installer-gui-script minSpecVersion="2">
<title>Blood DSP Plugins</title>
<options customize="always" hostArchitectures="arm64"/>
<choices-outline>
${lines.join("\n")}
</choices-outline>
${choices.join("\n")}
${refs.join("\n")}
</installer-gui-script>\n`,
  );
  execFileSync("productbuild", ["--distribution", dist, "--package-path", dir, output], { stdio: "inherit" });
}

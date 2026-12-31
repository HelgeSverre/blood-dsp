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

export function macSuite(root, output, installerIdentity) {
  const dir = join(root, "pkg");
  mkdirSync(dir);
  const products = payloads("darwin").map((p) => ({
    ...p,
    key: p.slug + "." + p.format,
    id: "com.helgesverre.blood-dsp." + p.slug.replaceAll("_", "-") + "." + p.format,
  }));
  const choices = [],
    refs = [],
    lines = [];
  function group(id, title, description, rows) {
    lines.push(`<line choice="${id}">`);
    choices.push(`<choice id="${id}" title="${escape(title)}" description="${escape(description)}"/>`);
    for (const [key, label, detail] of rows) {
      lines.push(`  <line choice="${key}"/>`);
      const packages = products.filter((p) => (id === "formats" ? p.format : p.slug) === key);
      choices.push(
        `<choice id="${key}" title="${escape(label)}" description="${escape(detail)}" start_selected="${key !== "standalone"}">`,
        ...packages.map((p) => `  <pkg-ref id="${p.id}"/>`),
        "</choice>",
      );
    }
    lines.push("</line>");
  }
  group(
    "formats",
    "Plugin Formats",
    "Choose the formats your music software supports. Each format applies to every selected plugin.",
    [
      [
        "vst3",
        "VST3",
        "For hosts such as Cubase, Ableton Live and REAPER. Installs in " + locations.vst3 + ".",
      ],
      [
        "auv2",
        "Audio Units",
        "For Logic Pro, GarageBand and other Audio Unit hosts. Installs in " + locations.auv2 + ".",
      ],
      ["clap", "CLAP", "For CLAP hosts such as Bitwig Studio. Installs in " + locations.clap + "."],
      ["lv2", "LV2", "For LV2 hosts such as Ardour. Installs in " + locations.lv2 + "."],
      [
        "standalone",
        "Standalone apps",
        "Run selected plugins directly from Applications without opening a host. Gain has no standalone app.",
      ],
    ],
  );
  group(
    "plugins",
    "Plugins",
    "Choose which plugins to install in the selected formats. Both groups show the same files. Space Required counts each file once.",
    catalog.map((p) => [p.slug, p.label, p.description]),
  );

  // Both rows point to the same package so Installer can calculate sizes by
  // format and by plugin. Only activate a package when both rows are selected.
  for (const { slug, name, format, key, id } of products) {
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
    const active = `choices['${slug}'].selected &amp;&amp; choices['${format}'].selected`;
    refs.push(`<pkg-ref id="${id}" version="${version}" active="${active}">#${key}.pkg</pkg-ref>`);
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
  const signature = installerIdentity ? ["--sign", installerIdentity, "--timestamp"] : [];
  execFileSync("productbuild", ["--distribution", dist, "--package-path", dir, ...signature, output], {
    stdio: "inherit",
  });
}

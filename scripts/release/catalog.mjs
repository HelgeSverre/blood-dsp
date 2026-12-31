// One release unit per native bundle. A multi-plugin binary (Pathogen) stays together.
import { readFileSync } from "node:fs";

export const version = readFileSync("cli/blood_dsp/package.blood", "utf8").match(/version: "([^"]+)"/)[1];
export const catalog = JSON.parse(readFileSync("examples/examples.json", "utf8"))
  .examples.filter((e) => !e.dev)
  .map(({ slug, bundle, ui, plugins, install_description }) => ({
    slug,
    bundle,
    app: ui !== "none",
    description: install_description ?? plugins.map((p) => p.web?.blurb ?? p.title).join(". ") + ".",
    label: plugins.map((p) => p.web?.name ?? p.title).join(" + "),
  }));

export function download(slug, target) {
  const ext = target.startsWith("linux") ? ".tar.gz" : ".zip";
  return "blood-dsp-" + slug.replaceAll("_", "-") + "-" + version + "-" + target + ext;
}

export function formats(platform) {
  return {
    clap: ".clap",
    vst3: ".vst3",
    lv2: ".lv2",
    ...(platform === "darwin" ? { auv2: ".component" } : {}),
    standalone: platform === "darwin" ? ".app" : platform === "win32" ? "_standalone.exe" : "_standalone",
  };
}

export function payloads(platform) {
  return catalog.flatMap(({ slug, label, bundle, app }) =>
    Object.entries(formats(platform))
      .filter(([format]) => app || format !== "standalone")
      .map(([format, suffix]) => ({ slug, label, format, name: bundle + suffix })),
  );
}

export const targets = ["macos-arm64", "windows-x86_64", "linux-x86_64", "linux-arm64"];
export const target = [
  process.platform === "darwin" ? "macos" : process.platform === "win32" ? "windows" : "linux",
  process.arch === "arm64" ? "arm64" : "x86_64",
].join("-");

export function suiteFiles(platform) {
  const base = "blood-dsp-plugins-" + version + "-" + platform;
  if (platform.startsWith("macos")) return [base + ".pkg", base + ".dmg"];
  if (platform.startsWith("windows")) return [base + "-setup.exe", base + ".zip"];
  const arch = platform.endsWith("arm64") ? "arm64" : "amd64";
  return [base + ".tar.gz", "blood-dsp-plugins_" + version + "_" + arch + ".deb"];
}

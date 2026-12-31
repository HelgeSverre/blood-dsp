import { execFileSync } from "node:child_process";
import { existsSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { catalog, payloads, version } from "./catalog.mjs";

export function windowsSuite(root, base) {
  const components = [
    'Name: "formats"; Description: "Formats"; Types: plugins full',
    ...["CLAP", "VST3", "LV2"].map(
      (f) => 'Name: "formats\\' + f.toLowerCase() + '"; Description: "' + f + '"; Types: plugins full',
    ),
    'Name: "formats\\standalone"; Description: "Standalone apps"; Types: full; Flags: dontinheritcheck',
    'Name: "plugins"; Description: "Plugins"; Types: plugins full',
    ...catalog.map(
      ({ slug, label }) => 'Name: "plugins\\' + slug + '"; Description: "' + label + '"; Types: plugins full',
    ),
  ];
  const files = [],
    shortcuts = [];
  for (const { slug, label, format, name } of payloads("win32")) {
    const when = "Components: plugins\\" + slug + " and formats\\" + format;
    const folder = format === "lv2" || format === "vst3";
    const source = join(root, "plugins", name) + (folder ? "\\*" : "");
    const dest =
      format === "standalone"
        ? "{app}"
        : "{commoncf64}\\" + format.toUpperCase() + (folder ? "\\" + name : "");
    files.push(
      'Source: "' +
        source +
        '"; DestDir: "' +
        dest +
        '"; Flags: ignoreversion' +
        (folder ? " recursesubdirs createallsubdirs" : "") +
        "; " +
        when,
    );
    if (format === "standalone")
      shortcuts.push('Name: "{group}\\' + label + '"; Filename: "{app}\\' + name + '"; ' + when);
  }
  const iss = join(root, "suite.iss");
  writeFileSync(
    iss,
    `[Setup]
AppId=blood-dsp-plugins
AppName=Blood DSP Plugins
AppVersion=${version}
DefaultDirName={autopf}\\blood-dsp-plugins
DefaultGroupName=blood-dsp-plugins
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UsePreviousSetupType=no
OutputDir=${join(root, "assets")}
OutputBaseFilename=${base}-setup
Compression=lzma2
SolidCompression=yes

[Types]
Name: "plugins"; Description: "All plugins, no standalone apps"
Name: "full"; Description: "All plugins and standalone apps"
Name: "custom"; Description: "Custom selection"; Flags: iscustom

[Components]
${components.join("\n")}

[Files]
${files.join("\n")}

[Icons]
${shortcuts.join("\n")}
`,
  );
  const dirs = [process.env["ProgramFiles(x86)"], process.env.ProgramFiles].filter(Boolean);
  const compiler = dirs
    .flatMap((d) => ["7", "6"].map((v) => join(d, "Inno Setup " + v, "ISCC.exe")))
    .find(existsSync);
  execFileSync(compiler ?? "iscc.exe", [iss], { stdio: "inherit" });
}

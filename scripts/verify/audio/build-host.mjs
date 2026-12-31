import { execFileSync } from "node:child_process";

export function buildHost(host) {
  const mac = process.platform === "darwin",
    win = process.platform === "win32";
  const run = (bin, ...args) => execFileSync(bin, args, { stdio: "inherit" });
  run(
    process.env.BLOOD_CC || "clang",
    "-O2",
    "-std=c11",
    "-Ishims/include",
    "-Ishims/direct_vst3",
    "-Ishims/vendor/clap/include",
    "-Ishims/vendor/lv2/include",
    "scripts/verify/audio/render.c",
    "scripts/verify/audio/vst3.c",
    "-o",
    host,
    ...(mac
      ? ["scripts/verify/audio/au.c", "-framework", "CoreFoundation", "-framework", "AudioToolbox"]
      : win
        ? ["-luser32"]
        : ["-ldl", "-lpthread"]),
  );
}

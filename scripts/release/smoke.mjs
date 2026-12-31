// With no asset path, exercise the public release exactly as a new consumer would.
import { execFileSync, spawnSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import assert from "node:assert/strict";

const win = process.platform === "win32";
const [tag, assets] = process.argv.slice(2);
assert.match(tag, /^v\d+\.\d+\.\d+$/);
const cwd = mkdtempSync(join(tmpdir(), "blood-release-"));
const home = join(cwd, "home"), bin = join(cwd, "bin");
const env = {...process.env, BLOOD_DSP_HOME: home, BLOOD_DSP_BIN: bin};
for (const key of ["BLOOD_DSP_REF", "BLOOD_DSP_SDK_ROOT", "BLOOD_DSP_RELEASE_DIR", "BLOOD_DSP_REPO"]) delete env[key];
if (assets) env.BLOOD_DSP_RELEASE_DIR = resolve(assets);
const cli = join(bin, "blood-dsp" + (win ? ".exe" : ""));
const shell = win ? "pwsh" : "sh";
const args = win ? ["-NoProfile", "-NonInteractive", "-File", resolve("scripts/install.ps1"), "-NoPath"] : [resolve("scripts/install.sh")];
const explicit = [win ? "-Version" : "--version", tag];
const project = join(cwd, "smoke");
const run = (cmd, ...argv) => execFileSync(cmd, argv, {cwd, env, stdio: "inherit"});
const check = () => {
    const version = execFileSync(cli, ["--version"], {cwd, env, encoding:"utf8"}).trim();
    console.log(version);
    assert(version.startsWith("blood-dsp "+tag.slice(1)+" (ref="+tag+","));
    assert.equal(readFileSync(join(home,"sdk",".sdk-ref"),"utf8").trim(),tag);
};
try {
    run(shell, ...args, ...explicit);
    check();
    run(shell, ...args);
    check();
    if (assets) {
        const bad = join(cwd,"damaged");
        mkdirSync(bad);
        const sum = "SHA256SUMS.txt";
        writeFileSync(join(bad,sum),readFileSync(join(assets,sum)));
        const sdk = readdirSync(assets).find(f=>f.startsWith("blood-dsp-sdk-"));
        writeFileSync(join(bad,sdk),"truncated");
        const attempt = spawnSync(shell,[...args,...explicit],{cwd,env:{...env,BLOOD_DSP_RELEASE_DIR:bad},encoding:"utf8"});
        assert.notEqual(attempt.status,0);
        assert.match(attempt.stderr,/checksum mismatch/i);
        check();
    }
    run(cli, "doctor");
    const source = [];
    // Before a public tag exists, resolve that exact tag against this checkout's commit.
    if (process.argv.includes("--rehearse")) {
        const repo = join(cwd, "source.git");
        run("git", "clone", "--bare", "--depth=1", "--no-tags", pathToFileURL(resolve(".")).href, repo);
        run("git", "--git-dir="+repo, "tag", tag, "HEAD");
        env.BLOOD_PKG_ALLOW_LOCAL = "1";        source.push("--sdk-url", pathToFileURL(repo).href);
    }
    run(cli, "new", "smoke", "--archetype", "fx", ...source);
    const manifest = readFileSync(join(project,"package.blood"), "utf8");
    assert.equal(manifest.split('tag: "' + tag + '"').length, 3);
    assert(!manifest.includes("branch:"));
    const options = {cwd:project,env,stdio:"inherit"};
    execFileSync("blood",["pkg","lock"],options);
    execFileSync("blood",["test","--release"],options);
    run(cli,"bundle","smoke","--formats","clap","--out-dir","dist");
    assert(readdirSync(join(cwd,"dist")).some(f=>f.endsWith(".clap")));
    run(shell,...args,win ? "-Uninstall" : "--uninstall");
    assert(!existsSync(cli) && !existsSync(join(home,"sdk")));
    console.log("PASS stable install, upgrade, scaffold, test, bundle and uninstall", tag);
} finally {
    rmSync(cwd,{recursive:true,force:true,maxRetries:3});
}

# Blood DSP - Windows check that a MIDI thru plugin passes every message unchanged.
#
# Run on a Windows machine with Visual Studio Build Tools (MSVC x64 and a Windows SDK), Git for
# Windows and LLVM (clang); see common.ps1 for how they are found. Windows PowerShell 5.1 or
# PowerShell 7:
#
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify-midi.ps1
#
# What it does:
#   1. finds MSVC, git, clang and the Blood toolchain (downloaded when `blood` is missing), builds
#      the CLI
#   2. compiles the MIDI-carrying C shims against the Bloodwork manifest with the CI flags
#      (cl /std:c11 /O2 /W3 /WX)
#   3. bundles examples\bloodwork as CLAP, VST3 and standalone (the standalone and the editors
#      link the Windows clipboard and save dialog code of the editor export)
#   4. builds and runs the host stubs of scripts\verify\midi:
#        clap_thru   notes, MIDI and SysEx events; 1500 messages in a block; no audio ports
#        vst3_thru   notes, poly pressure and SysEx as events; controllers, channel pressure,
#                    pitch bend and program change as parameter changes through IMidiMapping
#
# Not covered here: the C ABI stub, LV2, and the web path (scripts/verify/midi/run.sh on macOS
# and Linux runs those).
#
# Exit code 0 when every check passed.

param([string]$BloodVersion = "0.0.28")

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
Set-Location $root
$script:fail = 0
function Say($msg) { Write-Host ""; Write-Host "== $msg" }
function Must($what) { if ($LASTEXITCODE -ne 0) { Write-Host "$what failed (exit $LASTEXITCODE)"; exit 1 } }
function Run($label, $exe, [string[]]$exeArgs) {
    Say $label
    & $exe @exeArgs
    if ($LASTEXITCODE -ne 0) { $script:fail++; Write-Host "FAILED: $label" }
}

Say "Toolchains"
. (Join-Path $PSScriptRoot "common.ps1")
Initialize-BloodToolchains $BloodVersion

Say "Build the CLI"
New-Item -ItemType Directory -Force -Path build\bin, build\gen, build\verify-midi\bundle | Out-Null
$env:BLOOD_DSP_SDK_ROOT = $root
Push-Location cli\blood_dsp
try {
    & blood build --release -o ..\..\build\bin\blood-dsp.exe
    Must "CLI build"
} finally { Pop-Location }
$cli = Join-Path $root "build\bin\blood-dsp.exe"
$out = Join-Path $root "build\verify-midi"

Say "Compile the MIDI-carrying shims against the Bloodwork manifest (/W3 /WX)"
& $cli gen-meta --manifest examples\bloodwork\plugin.json --emit-c-header build\gen\bloodwork_profile.h
Must "gen-meta"
$mdef = New-ManifestDefine "build\gen\bloodwork_profile.h" "build\verify-midi\manifest_define.h"
$shims = @(
    @("shims/clap_entry/clap_entry_shim.c", "/I", "shims/vendor/clap/include", "/I", "shims/clap_entry"),
    @("shims/direct_vst3/direct_vst3_shim.c", "/I", "shims/direct_vst3"),
    @("shims/lv2/lv2_adapter.c", "/I", "shims/vendor/lv2/include")
)
$n = 0
foreach ($s in $shims) {
    $n++
    $clArgs = @("/nologo", "/c", "/std:c11", "/O2", "/W3", "/WX") + $mdef + @("/DBLOOD_RT_PREFIX=bloodblwk", "/I", "shims/include") + $s + @("/Fo:build/verify-midi/shim$n.obj")
    & cl @clArgs
    if ($LASTEXITCODE -ne 0) { $script:fail++; Write-Host ("FAILED: cl /W3 /WX " + $s[0]) } else { Write-Host ("PASS  cl /W3 /WX " + ($s -join " ")) }
}

Say "Bundle Bloodwork (CLAP, VST3, standalone)"
& $cli bundle examples\bloodwork --formats clap,vst3,standalone --entry-pkg bloodwork_entry --rt-prefix bloodblwk --out-dir "$out\bundle"
Must "bloodwork bundle"
function Binary-Of([string]$pattern) {
    $hit = Get-ChildItem -Path "$out\bundle" -Filter $pattern | Select-Object -First 1
    if (-not $hit) { Write-Host "missing bundle: $pattern"; exit 1 }
    if (-not $hit.PSIsContainer) { return $hit.FullName }
    return (Get-ChildItem -Path $hit.FullName -Recurse -File | Where-Object { $_.Extension -in ".vst3", ".clap", ".dll" } | Select-Object -First 1).FullName
}
$clap = Binary-Of "*Bloodwork*.clap"
$vst3 = Binary-Of "*Bloodwork*.vst3"

Say "Build the host stubs"
& cl /nologo /std:c11 /O2 /W3 /WX /I shims\vendor\clap\include scripts\verify\midi\clap_thru.c "/Fo:$out\clap_thru.obj" "/Fe:$out\clap_thru.exe"
Must "clap_thru"
& cl /nologo /std:c11 /O2 /W3 /WX /I shims\direct_vst3 scripts\verify\midi\vst3_thru.c "/Fo:$out\vst3_thru.obj" "/Fe:$out\vst3_thru.exe" user32.lib
Must "vst3_thru"

Run "CLAP: MIDI thru" "$out\clap_thru.exe" @($clap)
Run "VST3: MIDI thru, controllers through IMidiMapping" "$out\vst3_thru.exe" @($vst3)

Say "Result: $script:fail check(s) failed"
if ($script:fail -ne 0) { exit 1 }
exit 0

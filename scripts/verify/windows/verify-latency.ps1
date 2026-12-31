# Blood DSP - Windows check that plugins tell the host when latency (and tail) change while running.
#
# Run from the repository root on a Windows machine with Visual Studio Build Tools (MSVC x64 and a
# Windows SDK). Windows PowerShell 5.1 or PowerShell 7:
#
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify-latency.ps1
#
# What it does:
#   1. finds MSVC and the Blood toolchain (downloads it when `blood` is missing), builds the CLI
#   2. compiles the changed C shims with the CI flags (cl /std:c11 /O2 /W3 /WX)
#   3. bundles examples\tourniquet (look-ahead parameter 9 changes the latency) as CLAP and VST3,
#      and examples\relapse (feedback parameter 1 changes the tail) as CLAP
#   4. builds and runs the host stubs of scripts\verify\latency:
#        clap_latency_host   request_callback -> request_restart -> latency.changed in activate;
#                            tail.changed during process
#        vst3_latency_host   restartComponent(kLatencyChanged) on the main thread. On Windows the
#                            plugin's timer is a message-only window (shims\include\blood_main_timer.h),
#                            and the stub pumps messages
#
# Exit code 0 when every check passed.

param([string]$BloodVersion = "0.0.26")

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
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { Write-Host "vswhere.exe not found: install Visual Studio Build Tools"; exit 1 }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { Write-Host "no MSVC x64 toolset installed"; exit 1 }
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
    cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
}
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { Write-Host "cl.exe still not on PATH"; exit 1 }
if (-not (Get-Command blood.exe -ErrorAction SilentlyContinue)) {
    $zip = Join-Path $env:TEMP "blood.zip"
    $bloodRoot = Join-Path $env:USERPROFILE ".local\blood"
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -Uri "https://github.com/anomalyco/blood/releases/download/v$BloodVersion/blood-$BloodVersion-windows-x86_64.zip" -OutFile $zip -UseBasicParsing
    New-Item -ItemType Directory -Force -Path $bloodRoot | Out-Null
    Expand-Archive -Path $zip -DestinationPath $bloodRoot -Force
    $bloodBin = (Get-ChildItem -Path $bloodRoot -Recurse -Filter blood.exe | Select-Object -First 1).DirectoryName
    $env:PATH = "$bloodBin;$env:PATH"
}
& blood --version
Must "blood --version"

Say "Build the CLI"
New-Item -ItemType Directory -Force -Path build\bin, build\gen, build\verify-latency\bundle | Out-Null
$env:BLOOD_DSP_SDK_ROOT = $root
Push-Location cli\blood_dsp
try {
    & blood build --release -o ..\..\build\bin\blood-dsp.exe
    Must "CLI build"
} finally { Pop-Location }
$cli = Join-Path $root "build\bin\blood-dsp.exe"
$out = Join-Path $root "build\verify-latency"

Say "Compile the changed shims with the CI flags (/W3 /WX)"
& $cli gen-meta --manifest examples\tourniquet\plugin.json --emit-c-header build\gen\tourniquet_profile.h
Must "gen-meta"
$hdr = (Resolve-Path build\gen\tourniquet_profile.h).Path -replace '\\', '/'
$mdef = "/DBLOOD_PLUGIN_MANIFEST_HEADER=`"$hdr`""
$shims = @(
    @("shims/clap_entry/clap_entry_shim.c", "/I", "shims/vendor/clap/include", "/I", "shims/clap_entry"),
    @("shims/direct_vst3/direct_vst3_shim.c", "/I", "shims/direct_vst3"),
    @("shims/direct_vst3/direct_vst3_shim.c", "/DBLOOD_DIRECT_VST3_HAS_GUI=1", "/I", "shims/direct_vst3", "/I", "shims/clap_entry"),
    @("shims/lv2/lv2_adapter.c", "/I", "shims/vendor/lv2/include")
)
$n = 0
foreach ($s in $shims) {
    $n++
    $clArgs = @("/nologo", "/c", "/std:c11", "/O2", "/W3", "/WX", $mdef, "/DBLOOD_RT_PREFIX=bloodtrnq", "/I", "shims/include") + $s + @("/Fo:build/verify-latency/shim$n.obj")
    & cl @clArgs
    if ($LASTEXITCODE -ne 0) { $script:fail++; Write-Host ("FAILED: cl /W3 /WX " + $s[0]) } else { Write-Host ("PASS  cl /W3 /WX " + ($s -join " ")) }
}

Say "Bundle the test plugins"
& $cli bundle examples\tourniquet --formats clap,vst3 --entry-pkg tourniquet_entry --rt-prefix bloodtrnq --out-dir "$out\bundle"
Must "tourniquet bundle"
& $cli bundle examples\relapse --formats clap --entry-pkg relapse_entry --rt-prefix bloodrlps --out-dir "$out\bundle"
Must "relapse bundle"
function Binary-Of([string]$pattern) {
    $hit = Get-ChildItem -Path "$out\bundle" -Filter $pattern | Select-Object -First 1
    if (-not $hit) { Write-Host "missing bundle: $pattern"; exit 1 }
    if (-not $hit.PSIsContainer) { return $hit.FullName }
    return (Get-ChildItem -Path $hit.FullName -Recurse -File | Where-Object { $_.Extension -in ".vst3", ".clap", ".dll" } | Select-Object -First 1).FullName
}
$clapTrnq = Binary-Of "*Tourniquet*.clap"
$clapRlps = Binary-Of "*Relapse*.clap"
$vst3Trnq = Binary-Of "*Tourniquet*.vst3"

Say "Build the host stubs"
& cl /nologo /std:c11 /O2 /W3 /WX /I shims\vendor\clap\include scripts\verify\latency\clap_latency_host.c "/Fo:$out\clap_host.obj" "/Fe:$out\clap_latency_host.exe"
Must "clap_latency_host"
& cl /nologo /std:c11 /O2 /W3 /WX /I shims\direct_vst3 scripts\verify\latency\vst3_latency_host.c "/Fo:$out\vst3_host.obj" "/Fe:$out\vst3_latency_host.exe" user32.lib
Must "vst3_latency_host"

Run "CLAP: latency (Tourniquet, look-ahead)" "$out\clap_latency_host.exe" @($clapTrnq, "--param", "9", "--value", "2", "--back", "0")
Run "CLAP: tail (Relapse, feedback)" "$out\clap_latency_host.exe" @($clapRlps, "--param", "1", "--value", "0.9", "--expect", "tail")
Run "VST3: latency (Tourniquet, look-ahead)" "$out\vst3_latency_host.exe" @($vst3Trnq, "--param", "9", "--value", "2", "--back", "0")

Say "Result: $script:fail check(s) failed"
if ($script:fail -ne 0) { exit 1 }
exit 0

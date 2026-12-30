# Blood DSP - Windows check of file input (drop, open dialog, --file).
#
# Run from the repository root on a Windows machine with Visual Studio Build Tools (MSVC x64 and a
# Windows SDK). Windows PowerShell 5.1 or PowerShell 7:
#
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify.ps1 -Interactive
#
# What it does:
#   1. finds MSVC (vswhere + vcvars64) and the Blood toolchain (downloads it when `blood` is missing)
#   2. builds the CLI, then compiles the Windows editor and standalone shims with the CI flags
#      (cl /std:c++17 /O2 /W3 /WX /EHsc), once for a plugin with file_types and once without
#   3. builds the standalone of examples\file_probe and of examples\reverberb (no file_types)
#   4. runs the standalone with BLOOD_FILE_LOG=1 and checks the log lines for --file, a posted
#      WM_DROPFILES (--drop), the registered IDropTarget with a shell data object (--ole-drop), and
#      an open-dialog request answered from BLOOD_FILE_DIALOG_RESULT (--click on LOAD)
#   5. with -Interactive (needs a desktop session, e.g. RDP): opens the real IFileOpenDialog and
#      types the path into it
#
# Not covered here: a drag from Explorer with the mouse, and any plugin host.
#
# Exit code 0 when every check passed.

param(
    [switch]$Interactive,
    [string]$BloodVersion = "0.0.26"
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
Set-Location $root
$script:pass = 0
$script:fail = 0

function Say($msg) { Write-Host ""; Write-Host "== $msg" }
function Ok($name) { $script:pass++; Write-Host "PASS  $name" }
function Bad($name) { $script:fail++; Write-Host "FAIL  $name" }
function Check($name, [bool]$cond) { if ($cond) { Ok $name } else { Bad $name } }
function Must($what) { if ($LASTEXITCODE -ne 0) { Write-Host "$what failed (exit $LASTEXITCODE)"; exit 1 } }

# ---------------------------------------------------------------------------------------------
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
Write-Host ("cl: " + (Get-Command cl.exe).Source)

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

# ---------------------------------------------------------------------------------------------
Say "Build the CLI"
New-Item -ItemType Directory -Force -Path build\bin, build\gen, build\verify | Out-Null
$env:BLOOD_DSP_SDK_ROOT = $root
Push-Location cli\blood_dsp
try {
    & blood build --release -o ..\..\build\bin\blood-dsp.exe
    Must "CLI build"
} finally { Pop-Location }
$cli = Join-Path $root "build\bin\blood-dsp.exe"
& $cli --version
Must "blood-dsp --version"

# ---------------------------------------------------------------------------------------------
Say "Build the standalones (also fetches miniaudio)"
& $cli bundle examples\file_probe --formats standalone --entry-pkg file_probe_entry --rt-prefix bloodfprb
Must "file_probe standalone"
& $cli bundle examples\reverberb --formats standalone --entry-pkg reverberb_entry --rt-prefix bloodrvrb
Must "reverberb standalone"
$app = Get-ChildItem -Path output -Recurse -Filter "*File Probe*standalone*.exe" | Select-Object -First 1
$vit = Get-ChildItem -Path output -Recurse -Filter "*everberb*standalone*.exe" | Select-Object -First 1
if (-not $app) { Write-Host "no File Probe standalone under output\"; exit 1 }
Write-Host ("standalone: " + $app.FullName)
Check "reverberb standalone exists" ($null -ne $vit)

# ---------------------------------------------------------------------------------------------
Say "Compile the shims with the CI flags (/W3 /WX)"
& $cli embed-fonts build\gen\blood_default_fonts.h
Must "embed-fonts"
New-Item -ItemType Directory -Force -Path build\gen\assets\file_probe | Out-Null
& $cli embed-assets build\gen\assets\file_probe\blood_plugin_assets.h examples\file_probe\plugin.json
Must "embed-assets"
& $cli gen-meta --manifest examples\file_probe\plugin.json --emit-c-header build\gen\file_probe_profile.h
Must "gen-meta"
Check "assets header enables file input" ((Get-Content build\gen\assets\file_probe\blood_plugin_assets.h -Raw) -match '#define BLOOD_PLUGIN_FILE_TYPES "wav,wave"')

$hdr = (Resolve-Path build\gen\file_probe_profile.h).Path -replace '\\', '/'
$mdef = "/DBLOOD_PLUGIN_MANIFEST_HEADER=`"$hdr`""
$common = @("/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc", $mdef, "/DBLOOD_RT_PREFIX=bloodfprb",
            "/I", "build/gen", "/I", "build/deps/miniaudio", "/I", "shims/include", "/I", "shims/ui_native", "/I", "shims/clap_entry")
$withFile = @("/I", "build/gen/assets/file_probe")
foreach ($variant in @(@{ name = "with file_types"; extra = $withFile; tag = "file" }, @{ name = "without file_types"; extra = @(); tag = "plain" })) {
    foreach ($src in @("shims/clap_entry/blood_clap_gui_win32.cpp", "shims/standalone/blood_standalone_gui_win32.cpp", "shims/lv2/lv2_ui_win32.cpp")) {
        $obj = "build/verify/" + [IO.Path]::GetFileNameWithoutExtension($src) + "_" + $variant.tag + ".obj"
        $clArgs = $common + $variant.extra + @("/I", "shims/vendor/lv2/include", $src, "/Fo:$obj")
        & cl @clArgs
        Check ("cl /W3 /WX " + $src + " (" + $variant.name + ")") ($LASTEXITCODE -eq 0)
    }
}

# ---------------------------------------------------------------------------------------------
Say "Test files"
$tmp = Join-Path $root "build\verify\files"
New-Item -ItemType Directory -Force -Path (Join-Path $tmp "dir with space") | Out-Null
$frames = 48000
$pcm = New-Object byte[] ($frames * 4)
for ($i = 0; $i -lt $frames; $i++) {
    $v = [int16](12000 * [Math]::Sin(2 * [Math]::PI * 440 * $i / 44100))
    $b = [BitConverter]::GetBytes($v)
    $pcm[$i * 4] = $b[0]; $pcm[$i * 4 + 1] = $b[1]; $pcm[$i * 4 + 2] = $b[0]; $pcm[$i * 4 + 3] = $b[1]
}
$ms = New-Object IO.MemoryStream
$bw = New-Object IO.BinaryWriter($ms)
$bw.Write([Text.Encoding]::ASCII.GetBytes("RIFF")); $bw.Write([uint32](36 + $pcm.Length))
$bw.Write([Text.Encoding]::ASCII.GetBytes("WAVEfmt ")); $bw.Write([uint32]16)
$bw.Write([uint16]1); $bw.Write([uint16]2); $bw.Write([uint32]44100); $bw.Write([uint32](44100 * 4)); $bw.Write([uint16]4); $bw.Write([uint16]16)
$bw.Write([Text.Encoding]::ASCII.GetBytes("data")); $bw.Write([uint32]$pcm.Length); $bw.Write($pcm)
$bw.Flush()
$oslash = [char]0x00F8
$wav = Join-Path $tmp "tone.wav"
$wavOdd = Join-Path $tmp ("dir with space\tone 440 " + $oslash + ".wav")
[IO.File]::WriteAllBytes($wav, $ms.ToArray())
[IO.File]::WriteAllBytes($wavOdd, $ms.ToArray())
$junk = Join-Path $tmp "junk.wav"
[IO.File]::WriteAllBytes($junk, [byte[]](,37 * 900))
$txt = Join-Path $tmp "notes.txt"
[IO.File]::WriteAllText($txt, "not audio")
$missing = Join-Path $tmp "missing.wav"

# Runs the standalone and returns its stderr. Arguments are quoted for CreateProcess here, because
# Start-Process joins them with spaces and does not quote.
function Run-App([string]$exe, [string[]]$appArgs, [hashtable]$envVars = @{}) {
    $log = Join-Path $root "build\verify\run.log"
    $out = Join-Path $root "build\verify\run.out"
    Remove-Item $log, $out -ErrorAction SilentlyContinue
    $saved = @{}
    $envVars["BLOOD_FILE_LOG"] = "1"
    foreach ($k in $envVars.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $envVars[$k]) }
    try {
        $line = ($appArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join " "
        $p = Start-Process -FilePath $exe -ArgumentList $line -NoNewWindow -PassThru -RedirectStandardError $log -RedirectStandardOutput $out
        $null = $p.Handle # keeps ExitCode readable after the process ends
        if (-not $p.WaitForExit(30000)) { $p.Kill(); Write-Host "      timed out: $line" }
        $script:lastExit = $p.ExitCode
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    $text = ""
    if (Test-Path $log) { $text = [IO.File]::ReadAllText($log, [Text.Encoding]::UTF8) }
    return $text
}
function Expect($name, [string]$log, [string]$needle) {
    if ($log.Contains($needle)) { Ok $name } else { Bad "$name (missing: $needle)"; Write-Host ("      log: " + ($log -replace "\r?\n", " | ")) }
}
function ExpectNot($name, [string]$log, [string]$needle) {
    if ($log.Contains($needle)) { Bad "$name (unexpected: $needle)" } else { Ok $name }
}
$exe = $app.FullName
$quit = @("--quit-after-ms", "2500")
$oddName = "tone 440 " + $oslash + ".wav"

# ---------------------------------------------------------------------------------------------
Say "--file"
$log = Run-App $exe (@("--file", $wav) + $quit)
Expect "--file accepts a WAV" $log 'via=cli name="tone.wav" bytes=192044 result=accepted'
Check "exit code 0" ($script:lastExit -eq 0)
$log = Run-App $exe (@("--file", $wavOdd) + $quit)
Expect "--file with spaces and a non-ASCII name" $log ('via=cli name="' + $oddName + '" bytes=192044 result=accepted')
$log = Run-App $exe (@("--file", $junk) + $quit)
Expect "--file reports a rejected file" $log 'name="junk.wav" bytes=900 result=rejected'
$log = Run-App $exe (@("--file", $txt) + $quit)
Expect "--file refuses another extension" $log 'name="notes.txt" bytes=0 result=bad-type'
$log = Run-App $exe (@("--file", $missing) + $quit)
Expect "--file reports a missing file" $log 'name="missing.wav" bytes=0 result=unreadable'

Say "Drop target registration"
$log = Run-App $exe $quit
Expect "IDropTarget registered on the editor window" $log 'drop-target: ole=1 registered=1 wm_dropfiles=0'

Say "WM_DROPFILES route (--drop)"
$log = Run-App $exe (@("--drop", $wavOdd) + $quit)
Expect "posted HDROP is delivered" $log ('via=drop name="' + $oddName + '" bytes=192044 result=accepted')
$log = Run-App $exe (@("--drop", $junk, "--drop", $wav) + $quit)
Expect "undecodable file reaches the plugin" $log 'via=drop name="junk.wav" bytes=900 result=rejected'
Expect "a later drop still works" $log 'via=drop name="tone.wav" bytes=192044 result=accepted'
$log = Run-App $exe (@("--drop", $txt) + $quit)
Expect "other extension is refused" $log 'via=drop name="notes.txt" bytes=0 result=bad-type'

Say "IDropTarget route with a shell data object (--ole-drop)"
$log = Run-App $exe (@("--ole-drop", $wavOdd) + $quit)
Expect "IDropTarget::Drop delivers the file" $log ('via=drop name="' + $oddName + '" bytes=192044 result=accepted')
Expect "DragEnter and Drop report COPY" $log 'ole-drop: enter_effect=1 drop_effect=1'
$log = Run-App $exe (@("--ole-drop", $txt) + $quit)
Expect "DragEnter refuses another extension" $log 'ole-drop: enter_effect=0 drop_effect=0'
ExpectNot "refused drag delivers nothing" $log 'via=drop'
$log = Run-App $exe (@("--ole-drop", $junk) + $quit)
Expect "undecodable file: Drop reports NONE" $log 'ole-drop: enter_effect=1 drop_effect=0'

Say "Open dialog request answered from BLOOD_FILE_DIALOG_RESULT (--click on LOAD)"
$log = Run-App $exe (@("--click", "72,256") + $quit) @{ BLOOD_FILE_DIALOG_RESULT = $wavOdd }
Expect "LOAD click delivers the override path" $log ('via=dialog name="' + $oddName + '" bytes=192044 result=accepted')

Say "A plugin without file_types"
if ($vit) {
    $log = Run-App $vit.FullName (@("--file", $wav, "--drop", $wav, "--ole-drop", $wav) + $quit)
    Expect "--file is ignored with a warning" $log 'the plugin declares no file_types'
    ExpectNot "no file delivery" $log '[blood-file] via='
    Check "exit code 0" ($script:lastExit -eq 0)
}

# ---------------------------------------------------------------------------------------------
if ($Interactive) {
    Say "Real IFileOpenDialog (needs a desktop session)"
    Add-Type -AssemblyName System.Windows.Forms
    $log2 = Join-Path $root "build\verify\dialog.log"
    Remove-Item $log2 -ErrorAction SilentlyContinue
    $env:BLOOD_FILE_LOG = "1"
    $p = Start-Process -FilePath $exe -ArgumentList '--click 72,256 --quit-after-ms 20000' -PassThru -RedirectStandardError $log2
    Start-Sleep -Seconds 4
    [System.Windows.Forms.SendKeys]::SendWait($wav)
    Start-Sleep -Milliseconds 500
    [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
    Start-Sleep -Seconds 3
    if (-not $p.HasExited) { $p.Kill() }
    $text = ""
    if (Test-Path $log2) { $text = [IO.File]::ReadAllText($log2, [Text.Encoding]::UTF8) }
    Expect "path typed into the dialog is delivered" $text 'via=dialog name="tone.wav" bytes=192044 result=accepted'
} else {
    Write-Host ""
    Write-Host "Skipped: the real IFileOpenDialog (rerun with -Interactive in a desktop session, or start"
    Write-Host "  `"$exe`""
    Write-Host "by hand, press LOAD, pick a .wav; then drag a .wav from Explorer onto the window)."
}

Say "Result: $script:pass passed, $script:fail failed"
if ($script:fail -ne 0) { exit 1 }
exit 0

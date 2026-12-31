# Blood DSP - Windows check of file input (drop, open dialog, --file) and editor export
# (clipboard text, save dialog).
#
# Run on a Windows machine with Visual Studio Build Tools (MSVC x64 and a Windows SDK), Git for
# Windows and LLVM (clang); see common.ps1 for how they are found. Windows PowerShell 5.1 or
# PowerShell 7:
#
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\verify\windows\verify.ps1 -SkipRealDialog
#
# What it does:
#   1. finds MSVC, git and clang (sets BLOOD_GIT and BLOOD_CC) and the Blood toolchain (downloaded
#      when `blood` is missing)
#   2. builds the CLI, then compiles the Windows editor and standalone shims with the CI flags
#      (cl /std:c++17 /O2 /W3 /WX /EHsc), once for a plugin with file_types and once without
#   3. builds the standalone of examples\file_probe and of examples\reverberb (no file_types)
#   4. runs the standalone with BLOOD_FILE_LOG=1 and checks the log lines for --file, a posted
#      WM_DROPFILES (--drop), the registered IDropTarget with a shell data object (--ole-drop), and
#      an open-dialog request answered from BLOOD_FILE_DIALOG_RESULT (--click on LOAD)
#      and the editor export: --click on COPY and SAVE with BLOOD_EXPORT_LOG=1, answered from
#      BLOOD_EXPORT_CLIPBOARD_FILE and BLOOD_EXPORT_SAVE_RESULT (the system clipboard is not touched)
#   5. opens the real IFileOpenDialog with a click on LOAD and answers it through window messages
#      (file name field, Open button); this also works without a desktop session, e.g. over SSH
#
# Not covered here: a drag from Explorer with the mouse, the real clipboard, the real
# IFileSaveDialog, and any plugin host.
#
# Exit code 0 when every check passed.

param(
    [switch]$SkipRealDialog,
    [string]$BloodVersion = "0.0.28"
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
. (Join-Path $PSScriptRoot "common.ps1")
Initialize-BloodToolchains $BloodVersion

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
Check "assets header enables editor export" ((Get-Content build\gen\assets\file_probe\blood_plugin_assets.h -Raw) -match '#define BLOOD_PLUGIN_EXPORT 1')

$mdef = New-ManifestDefine "build\gen\file_probe_profile.h" "build\verify\manifest_define.h"
$common = @("/nologo", "/c", "/std:c++17", "/O2", "/W3", "/WX", "/EHsc") + $mdef + @("/DBLOOD_RT_PREFIX=bloodfprb",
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

Say "Editor export answered from BLOOD_EXPORT_CLIPBOARD_FILE and BLOOD_EXPORT_SAVE_RESULT (--click on COPY and SAVE)"
$clipOut = Join-Path $tmp "export-clip.txt"
$saveOut = Join-Path $tmp ("dir with space\export " + $oslash + ".txt")
Remove-Item $clipOut, $saveOut -ErrorAction SilentlyContinue
$log = Run-App $exe (@("--click", "260,245", "--click", "260,267") + $quit) @{ BLOOD_EXPORT_LOG = "1"; BLOOD_EXPORT_CLIPBOARD_FILE = $clipOut; BLOOD_EXPORT_SAVE_RESULT = $saveOut }
Expect "COPY is logged" $log 'kind=clipboard name="" bytes=8 result=copied'
Expect "SAVE is logged" $log 'kind=save name="file-probe.txt" bytes=8 result=saved'
Check "COPY text written to the override file" ((Test-Path $clipOut) -and ([IO.File]::ReadAllText($clipOut) -eq "no file`n"))
Check "SAVE wrote the report to a path with spaces and a non-ASCII name" ((Test-Path $saveOut) -and ([IO.File]::ReadAllText($saveOut) -eq "no file`n"))
$log = Run-App $exe (@("--click", "260,267") + $quit) @{ BLOOD_EXPORT_LOG = "1"; BLOOD_EXPORT_SAVE_RESULT = (Join-Path $tmp "no-such-dir\x.txt") }
Expect "an unwritable path is reported as failed" $log 'kind=save name="file-probe.txt" bytes=8 result=failed'
Check "exit code 0" ($script:lastExit -eq 0)

Say "A plugin without file_types"
if ($vit) {
    $log = Run-App $vit.FullName (@("--file", $wav, "--drop", $wav, "--ole-drop", $wav) + $quit)
    Expect "--file is ignored with a warning" $log 'the plugin declares no file_types'
    ExpectNot "no file delivery" $log '[blood-file] via='
    Check "no editor-export code in the binary" (-not ([IO.File]::ReadAllText($vit.FullName, [Text.Encoding]::GetEncoding(28591)).Contains("[blood-export]")))
    Check "exit code 0" ($script:lastExit -eq 0)
}

# ---------------------------------------------------------------------------------------------
if ($SkipRealDialog) {
    Write-Host ""
    Write-Host "Skipped: the real IFileOpenDialog (-SkipRealDialog)."
} else {
    Say "Real IFileOpenDialog, driven with window messages"
    # The dialog is opened by a click on LOAD and answered the way a user would, but through window
    # messages (WM_SETTEXT on the file name field, BM_CLICK on Open), so it needs no keyboard focus
    # and also runs in a session without a desktop (SSH, a service).
    Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class BloodDlg {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr dlg, int id);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendText(IntPtr hwnd, uint msg, IntPtr wp, string lp, uint flags, uint ms, out IntPtr res);
    [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW")]
    public static extern IntPtr Send(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp, uint flags, uint ms, out IntPtr res);
    public static string ClassOf(IntPtr h) { var sb = new StringBuilder(256); GetClassName(h, sb, 256); return sb.ToString(); }
    public static IntPtr FindDialog(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, lp) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid && ClassOf(h) == "#32770") { found = h; return false; } return true; }, IntPtr.Zero);
        return found;
    }
    public static bool HasChildOfClass(IntPtr dlg, string cls) {
        bool hit = false;
        EnumChildWindows(dlg, (h, lp) => { if (ClassOf(h) == cls) { hit = true; return false; } return true; }, IntPtr.Zero);
        return hit;
    }
    public static IntPtr FindFileNameEdit(IntPtr dlg) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(dlg, (h, lp) => {
            if (ClassOf(h) == "Edit" && ClassOf(GetParent(h)) == "ComboBox" && ClassOf(GetParent(GetParent(h))) == "ComboBoxEx32") { found = h; return false; }
            return true; }, IntPtr.Zero);
        return found;
    }
}
"@
    $log2 = Join-Path $root "build\verify\dialog.log"
    $out2 = Join-Path $root "build\verify\dialog.out"
    Remove-Item $log2, $out2 -ErrorAction SilentlyContinue
    $env:BLOOD_FILE_LOG = "1"
    $p = Start-Process -FilePath $exe -ArgumentList '--click 72,256 --quit-after-ms 30000' -NoNewWindow -PassThru -RedirectStandardError $log2 -RedirectStandardOutput $out2
    $dlg = [IntPtr]::Zero
    $edit = [IntPtr]::Zero
    for ($i = 0; $i -lt 150; $i++) {
        Start-Sleep -Milliseconds 100
        if ($dlg -eq [IntPtr]::Zero) { $dlg = [BloodDlg]::FindDialog([uint32]$p.Id) }
        # The file name field exists once the dialog has built its DirectUI content.
        if ($dlg -ne [IntPtr]::Zero -and [BloodDlg]::HasChildOfClass($dlg, "DirectUIHWND")) {
            $edit = [BloodDlg]::FindFileNameEdit($dlg)
            if ($edit -ne [IntPtr]::Zero) { break }
        }
    }
    Check "the open dialog appeared (owned by the standalone)" ($dlg -ne [IntPtr]::Zero)
    Check "it is the IFileOpenDialog layout with a file name field" ($edit -ne [IntPtr]::Zero)
    if ($edit -ne [IntPtr]::Zero) {
        Start-Sleep -Milliseconds 500
        $r = [IntPtr]::Zero
        [void][BloodDlg]::SendText($edit, 0x000C, [IntPtr]::Zero, $wavOdd, 2, 5000, [ref]$r)   # WM_SETTEXT
        Start-Sleep -Milliseconds 300
        $open = [BloodDlg]::GetDlgItem($dlg, 1)                                                 # IDOK
        [void][BloodDlg]::Send($open, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero, 2, 10000, [ref]$r) # BM_CLICK
        for ($i = 0; $i -lt 50 -and [BloodDlg]::IsWindow($dlg); $i++) { Start-Sleep -Milliseconds 100 }
        Check "the dialog closed after Open" (-not [BloodDlg]::IsWindow($dlg))
    }
    Start-Sleep -Seconds 2
    if (-not $p.HasExited) { $p.Kill() }
    [void]$p.WaitForExit(10000) # the log stays locked until the process is gone
    $text = ""
    if (Test-Path $log2) { $text = [IO.File]::ReadAllText($log2, [Text.Encoding]::UTF8) }
    Expect "the plugin's request opened IFileOpenDialog" $text 'dialog: IFileOpenDialog'
    Expect "the chosen path, with spaces and a non-ASCII name, is delivered" $text ('via=dialog name="' + $oddName + '" bytes=192044 result=accepted')
}

Say "Result: $script:pass passed, $script:fail failed"
if ($script:fail -ne 0) { exit 1 }
exit 0

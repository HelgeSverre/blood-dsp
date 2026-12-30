# Blood DSP CLI and SDK Installer for Windows (PowerShell 5.1 / 7+)
#
# Installs the `blood-dsp` CLI, C/C++/JS format shims, and Blood SDK packages
# into `$env:BLOOD_DSP_HOME` (default: "$HOME\.blood-dsp") and places a
# `blood-dsp.cmd` launcher into `$env:BLOOD_DSP_BIN` (default: "$HOME\.local\bin").
#
# Usage:
#   irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.ps1 | iex
#   .\install.ps1 -Version v0.1.0
#   .\install.ps1 -Uninstall
param(
    [string]$Version = "",
    [string]$Repo    = "",
    [string]$HomeDir = "",
    [string]$BinDir  = "",
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$userHome = if ($HOME) { $HOME } elseif ($env:USERPROFILE) { $env:USERPROFILE } else { "C:\ProgramData" }
if (-not $Version) { $Version = if ($env:BLOOD_DSP_REF) { $env:BLOOD_DSP_REF } else { "main" } }
if (-not $Repo)    { $Repo    = if ($env:BLOOD_DSP_REPO) { $env:BLOOD_DSP_REPO } else { "HelgeSverre/blood-dsp" } }
if (-not $HomeDir) { $HomeDir = if ($env:BLOOD_DSP_HOME) { $env:BLOOD_DSP_HOME } else { Join-Path $userHome ".blood-dsp" } }
if (-not $BinDir)  { $BinDir  = if ($env:BLOOD_DSP_BIN)  { $env:BLOOD_DSP_BIN }  else { Join-Path $userHome ".local\bin" } }

if ($Uninstall) {
    if (Test-Path $HomeDir) { Remove-Item -Recurse -Force $HomeDir }
    $cmdPath = Join-Path $BinDir "blood-dsp.cmd"
    if (Test-Path $cmdPath) { Remove-Item -Force $cmdPath }
    Write-Host "[OK] Uninstalled Blood DSP from $HomeDir and $cmdPath"
    exit 0
}

$pyExe = $null
foreach ($cand in @("python", "python3", "py")) {
    $cmd = Get-Command $cand -ErrorAction SilentlyContinue
    if ($cmd) { $pyExe = $cand; break }
}
if (-not $pyExe) {
    Write-Error "Python 3 not found in PATH. Install Python 3 (e.g. 'winget install Python.Python.3.12') and retry."
    exit 1
}

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("blood-dsp-install-" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

try {
    $zipPath = Join-Path $tmpDir "blood-dsp.zip"
    $urlTag  = "https://github.com/$Repo/archive/refs/tags/$Version.zip"
    $urlHead = "https://github.com/$Repo/archive/refs/heads/$Version.zip"
    $urlSha  = "https://github.com/$Repo/archive/$Version.zip"

    Write-Host "[..] Downloading Blood DSP ($Repo @ $Version)..."
    $downloaded = $false
    foreach ($u in @($urlTag, $urlHead, $urlSha)) {
        try {
            Invoke-WebRequest -Uri $u -OutFile $zipPath -UseBasicParsing
            $downloaded = $true
            break
        } catch {
            continue
        }
    }
    if (-not $downloaded) {
        throw "Failed to download Blood DSP ref '$Version' from https://github.com/$Repo"
    }

    Expand-Archive -Path $zipPath -DestinationPath $tmpDir -Force
    $srcDir = Get-ChildItem -Path $tmpDir -Directory | Select-Object -First 1
    if (-not $srcDir -or -not (Test-Path (Join-Path $srcDir.FullName "tools\blood_dsp_cli.py"))) {
        throw "Downloaded archive did not contain tools\blood_dsp_cli.py"
    }

    $sdkDir   = Join-Path $HomeDir "sdk"
    $stageDir = Join-Path $HomeDir (".sdk.staging." + $PID)
    if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
    New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "assets"), $BinDir | Out-Null

    foreach ($dir in @("tools", "shims", "scripts", "packages")) {
        Copy-Item -Recurse -Force (Join-Path $srcDir.FullName $dir) (Join-Path $stageDir $dir)
    }
    $fontsSrc = Join-Path $srcDir.FullName "assets\fonts"
    if (Test-Path $fontsSrc) {
        Copy-Item -Recurse -Force $fontsSrc (Join-Path $stageDir "assets\fonts")
    }
    foreach ($f in @("workspace.blood", "package.lock", "LICENSE")) {
        $fp = Join-Path $srcDir.FullName $f
        if (Test-Path $fp) { Copy-Item -Force $fp (Join-Path $stageDir $f) }
    }
    Set-Content -Path (Join-Path $stageDir ".sdk-ref") -Value $Version -NoNewline -Encoding ASCII

    if (Test-Path $sdkDir) { Remove-Item -Recurse -Force $sdkDir }
    Move-Item -Force $stageDir $sdkDir

    $pyCmd = if ($pyExe -eq "py") { "py -3" } else { $pyExe }
    $launcherPath = Join-Path $BinDir "blood-dsp.cmd"
    $launcherBody = "@echo off`r`nsetlocal`r`nset `"PYTHONUTF8=1`"`r`nif defined BLOOD_DSP_HOME (set `"_BDSP=%BLOOD_DSP_HOME%`") else (set `"_BDSP=$HomeDir`")`r`n$pyCmd `"%_BDSP%\sdk\tools\blood_dsp_cli.py`" %*`r`n"
    Set-Content -Path $launcherPath -Value $launcherBody -Encoding ASCII

    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $parts = if ($userPath) { $userPath.Split(";") } else { @() }
    if ($parts -notcontains $BinDir) {
        $newPath = if ($userPath) { "$BinDir;$userPath" } else { $BinDir }
        [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
        $env:Path = "$BinDir;$env:Path"
        Write-Host "[OK] Added $BinDir to your User PATH"
    }

    Write-Host "[OK] Installed Blood DSP SDK ($Version) -> $sdkDir"
    Write-Host "[OK] Installed CLI launcher            -> $launcherPath"
    Write-Host ""
    Write-Host "Verify your toolchain:"
    Write-Host "  blood-dsp doctor"
} finally {
    if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue }
}

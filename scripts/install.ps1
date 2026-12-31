# Blood DSP CLI and SDK Installer for Windows (PowerShell 5.1 / 7+)
#
# Installs the pure-Blood `blood-dsp` CLI, C/C++/JS format shims, and Blood SDK packages
# into `$env:BLOOD_DSP_HOME` (default: "$HOME\.blood-dsp"), downloads the native
# `blood-dsp.exe` binary built with Blood 0.0.28 (zero Python required!), and installs it into
# `$env:BLOOD_DSP_BIN` (default: "$HOME\.local\bin").
#
# Usage:
#   irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.ps1 | iex
#   .\install.ps1 -Version v0.3.0
#   .\install.ps1 -Uninstall
param(
    [string]$Version = "",
    [string]$Repo    = "",
    [string]$HomeDir = "",
    [string]$BinDir  = "",
    [switch]$NoPath,
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$userHome = if ($env:USERPROFILE) { $env:USERPROFILE } elseif ($HOME) { $HOME } else { "C:\ProgramData" }
if (-not $Version) { $Version = if ($env:BLOOD_DSP_REF) { $env:BLOOD_DSP_REF } else { "v0.3.0" } }
if (-not $Repo)    { $Repo    = if ($env:BLOOD_DSP_REPO) { $env:BLOOD_DSP_REPO } else { "HelgeSverre/blood-dsp" } }
if (-not $HomeDir) { $HomeDir = if ($env:BLOOD_DSP_HOME) { $env:BLOOD_DSP_HOME } else { Join-Path $userHome ".blood-dsp" } }
if (-not $BinDir)  { $BinDir  = if ($env:BLOOD_DSP_BIN)  { $env:BLOOD_DSP_BIN }  else { Join-Path $userHome ".local\bin" } }

if ($Uninstall) {
    if (Test-Path (Join-Path $HomeDir "sdk\.sdk-ref")) { Remove-Item -Recurse -Force (Join-Path $HomeDir "sdk") }
    foreach ($f in @("blood-dsp.exe", "blood-dsp.exe.old", "blood-dsp.cmd")) {
        $p = Join-Path $BinDir $f
        if (Test-Path $p) { Remove-Item -Force $p }
    }
    Write-Host "[OK] Uninstalled Blood DSP from $HomeDir and $BinDir"
    return
}

$bloodCmd = Get-Command blood -ErrorAction SilentlyContinue
$bloodExe = if ($bloodCmd) { $bloodCmd.Source } else { $null }
if (-not $bloodExe) {
    foreach ($cand in @(
        (Join-Path $userHome ".blood\bin\blood.exe"),
        (Join-Path $userHome ".local\bin\blood.exe")
    )) {
        if (Test-Path $cand) { $bloodExe = $cand; break }
    }
}
if (-not $bloodExe) {
    throw "Blood compiler ('blood.exe' 0.0.28) not found in PATH. Install Blood first: https://github.com/anomalyco/blood"
}

# Auto-discover clang.exe (required by Blood 0.0.28 for BLOOD_CC on Windows) and git.exe.
# Prefer official LLVM (includes wasm32 backend) ahead of VS Build Tools' bundled clang.exe.
if (-not $env:BLOOD_CC) {
    if (Test-Path "C:\Program Files\LLVM\bin\clang.exe") {
        $env:BLOOD_CC = "C:\Program Files\LLVM\bin\clang.exe"
    } else {
        $clangCmd = Get-Command clang.exe -ErrorAction SilentlyContinue
        if ($clangCmd) {
            $env:BLOOD_CC = $clangCmd.Source
        } else {
            foreach ($cand in @(
                "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin\clang.exe",
                "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin\clang.exe",
                "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\Llvm\x64\bin\clang.exe",
                "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin\clang.exe"
            )) {
                if (Test-Path $cand) { $env:BLOOD_CC = $cand; break }
            }
        }
    }
}
if (-not $env:BLOOD_GIT) {
    $gitCmd = Get-Command git.exe -ErrorAction SilentlyContinue
    if ($gitCmd) {
        $env:BLOOD_GIT = $gitCmd.Source
    } elseif (Test-Path "C:\Program Files\Git\cmd\git.exe") {
        $env:BLOOD_GIT = "C:\Program Files\Git\cmd\git.exe"
    }
}

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("blood-dsp-install-" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$stageDir = $null
$extractDir = $null

function Get-ReleaseAsset([string]$Name) {
    $dest = Join-Path $tmpDir $Name
    if ($env:BLOOD_DSP_RELEASE_DIR) {
        Copy-Item -LiteralPath (Join-Path $env:BLOOD_DSP_RELEASE_DIR $Name) -Destination $dest
    } else {
        Invoke-WebRequest -Uri "https://github.com/$Repo/releases/download/$Version/$Name" -OutFile $dest -UseBasicParsing
    }
    return $dest
}

try {
    New-Item -ItemType Directory -Force -Path $HomeDir, $BinDir | Out-Null
    $HomeDir = (Resolve-Path $HomeDir).Path
    $BinDir = (Resolve-Path $BinDir).Path

    $sdkDir = Join-Path $HomeDir "sdk"
    $stageDir = Join-Path $HomeDir (".sdk.staging." + [System.Guid]::NewGuid().ToString("N"))
    $extractDir = "$stageDir.extract"
    $backup = "$stageDir.previous"
    $builtExe = Join-Path $stageDir "bin\blood-dsp.exe"
    $installedExe = Join-Path $BinDir "blood-dsp.exe"
    $oldExe = "$installedExe.old"

    if ($Version -match '^v[0-9]') {
        $asset = "blood-dsp-sdk-windows-x86_64.zip"
        $sumFile = Get-ReleaseAsset "SHA256SUMS.txt"
        $line = @(Get-Content $sumFile | Where-Object { $_ -match "^[0-9a-fA-F]{64} [ *]$([regex]::Escape($asset))$" })
        if ($line.Count -ne 1) { throw "Missing or duplicate checksum for $asset" }
        $zip = Get-ReleaseAsset $asset
        if ((Get-FileHash -Path $zip -Algorithm SHA256).Hash -ne $line[0].Substring(0, 64)) {
            throw "Checksum mismatch for $asset"
        }
        New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
        Expand-Archive -Path $zip -DestinationPath $extractDir -Force
        Move-Item (Join-Path $extractDir "sdk") $stageDir
        if ((Get-Content (Join-Path $stageDir ".sdk-ref") -Raw).Trim() -cne $Version) {
            throw "Incorrect SDK ref for $Version"
        }
    } else {
        $zip = Join-Path $tmpDir "source.zip"
        Invoke-WebRequest -Uri "https://github.com/$Repo/archive/$Version.zip" -OutFile $zip -UseBasicParsing
        Expand-Archive -Path $zip -DestinationPath $tmpDir -Force
        $src = Get-ChildItem -Path $tmpDir -Directory | Select-Object -First 1
        if (-not $src -or -not (Test-Path (Join-Path $src.FullName "cli\blood_dsp\package.blood"))) {
            throw "No native CLI source for $Version"
        }
        New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "assets"), (Join-Path $stageDir "bin") | Out-Null
        foreach ($item in @("cli", "shims", "scripts", "packages", "assets\fonts", "package.lock", "LICENSE")) {
            Copy-Item -Recurse -Force (Join-Path $src.FullName $item) (Join-Path $stageDir $item)
        }
        Set-Content -Path (Join-Path $stageDir ".sdk-ref") -Value $Version -NoNewline -Encoding ASCII
        Push-Location (Join-Path $stageDir "cli\blood_dsp")
        try {
            & $bloodExe build --release -o $builtExe
            if ($LASTEXITCODE -ne 0) { throw "CLI build failed" }
        } finally { Pop-Location }
    }
    foreach ($item in @("shims\include\blood_dsp_v1.h", "packages\blood_dsp_core\package.blood")) {
        if (-not (Test-Path (Join-Path $stageDir $item))) { throw "Incomplete SDK" }
    }
    $savedRoot = $env:BLOOD_DSP_SDK_ROOT
    try {
        $env:BLOOD_DSP_SDK_ROOT = $stageDir
        $info = & $builtExe --version
        if ($LASTEXITCODE -ne 0 -or ($Version -match '^v[0-9]' -and
            -not $info.StartsWith("blood-dsp $($Version.Substring(1)) (ref=$Version,"))) {
            throw "CLI version mismatch for $Version"
        }
    } finally { $env:BLOOD_DSP_SDK_ROOT = $savedRoot }

    # A running executable can be renamed but cannot be overwritten on Windows.
    if (Test-Path $oldExe) { Remove-Item -Force $oldExe }
    if (Test-Path $sdkDir) { Move-Item $sdkDir $backup }
    try {
        Move-Item $stageDir $sdkDir
        if (Test-Path $installedExe) { Move-Item $installedExe $oldExe }
        Copy-Item (Join-Path $sdkDir "bin\blood-dsp.exe") $installedExe
    } catch {
        if (Test-Path $oldExe) { Move-Item -Force $oldExe $installedExe }
        if (Test-Path $sdkDir) { Move-Item $sdkDir $stageDir }
        if (Test-Path $backup) { Move-Item $backup $sdkDir }
        throw
    }
    if (Test-Path $backup) { Remove-Item -Recurse -Force $backup }
    if (Test-Path $oldExe) { Remove-Item -Force $oldExe -ErrorAction SilentlyContinue }
    if ($NoPath) { return }

    $defaultHome = Join-Path $userHome ".blood-dsp"
    if ($HomeDir -ne $defaultHome) {
        [Environment]::SetEnvironmentVariable("BLOOD_DSP_HOME", $HomeDir, "User")
        $env:BLOOD_DSP_HOME = $HomeDir
        Write-Host "[OK] Set User BLOOD_DSP_HOME = $HomeDir"
    }

    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $parts = if ($userPath) { $userPath.Split(";") } else { @() }
    if ($parts -notcontains $BinDir) {
        $newPath = if ($userPath) { "$BinDir;$userPath" } else { $BinDir }
        [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
        $env:Path = "$BinDir;$env:Path"
        Write-Host "[OK] Added $BinDir to your User PATH"
    }

    Write-Host "[OK] Installed Blood DSP SDK ($Version) -> $sdkDir"
    Write-Host "[OK] Installed native CLI binary       -> $installedExe"
    Write-Host ""
    Write-Host "Verify your toolchain:"
    Write-Host "  blood-dsp doctor"
} finally {
    if ($extractDir -and (Test-Path $extractDir)) { Remove-Item -Recurse -Force $extractDir -ErrorAction SilentlyContinue }
    if ($stageDir -and (Test-Path $stageDir)) { Remove-Item -Recurse -Force $stageDir -ErrorAction SilentlyContinue }
    if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue }
}

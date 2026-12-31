# Blood DSP CLI and SDK Installer for Windows (PowerShell 5.1 / 7+)
#
# Installs the pure-Blood `blood-dsp` CLI, C/C++/JS format shims, and Blood SDK packages
# into `$env:BLOOD_DSP_HOME` (default: "$HOME\.blood-dsp"), compiles the native
# `blood-dsp.exe` binary with Blood 0.0.26 (zero Python required!), and installs it into
# `$env:BLOOD_DSP_BIN` (default: "$HOME\.local\bin").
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

$userHome = if ($env:USERPROFILE) { $env:USERPROFILE } elseif ($HOME) { $HOME } else { "C:\ProgramData" }
if (-not $Version) { $Version = if ($env:BLOOD_DSP_REF) { $env:BLOOD_DSP_REF } else { "main" } }
if (-not $Repo)    { $Repo    = if ($env:BLOOD_DSP_REPO) { $env:BLOOD_DSP_REPO } else { "HelgeSverre/blood-dsp" } }
if (-not $HomeDir) { $HomeDir = if ($env:BLOOD_DSP_HOME) { $env:BLOOD_DSP_HOME } else { Join-Path $userHome ".blood-dsp" } }
if (-not $BinDir)  { $BinDir  = if ($env:BLOOD_DSP_BIN)  { $env:BLOOD_DSP_BIN }  else { Join-Path $userHome ".local\bin" } }

if ($Uninstall) {
    if (Test-Path $HomeDir) { Remove-Item -Recurse -Force $HomeDir }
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
    throw "Blood compiler ('blood.exe' 0.0.26) not found in PATH. Install Blood first: https://github.com/anomalyco/blood"
}

# Auto-discover clang.exe (required by Blood 0.0.26 for BLOOD_CC on Windows) and git.exe.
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
    if (-not $srcDir -or -not (Test-Path (Join-Path $srcDir.FullName "cli\blood_dsp\package.blood"))) {
        throw "Downloaded archive did not contain cli\blood_dsp\package.blood"
    }

    $sdkDir   = Join-Path $HomeDir "sdk"
    $stageDir = Join-Path $HomeDir (".sdk.staging." + $PID)
    if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
    New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "assets"), $BinDir | Out-Null

    foreach ($dir in @("cli", "shims", "scripts", "packages")) {
        Copy-Item -Recurse -Force (Join-Path $srcDir.FullName $dir) (Join-Path $stageDir $dir)
    }
    $fontsSrc = Join-Path $srcDir.FullName "assets\fonts"
    if (Test-Path $fontsSrc) {
        Copy-Item -Recurse -Force $fontsSrc (Join-Path $stageDir "assets\fonts")
    }
    foreach ($f in @("package.lock", "LICENSE")) {
        $fp = Join-Path $srcDir.FullName $f
        if (Test-Path $fp) { Copy-Item -Force $fp (Join-Path $stageDir $f) }
    }
    Set-Content -Path (Join-Path $stageDir ".sdk-ref") -Value $Version -NoNewline -Encoding ASCII

    if (Test-Path $sdkDir) { Remove-Item -Recurse -Force $sdkDir }
    Move-Item -Force $stageDir $sdkDir

    $sdkBinDir = Join-Path $sdkDir "bin"
    New-Item -ItemType Directory -Force -Path $sdkBinDir | Out-Null
    $builtExe = Join-Path $sdkBinDir "blood-dsp.exe"

    $prebuiltOk = $false
    if ($Version -like "v*") {
        $asset = "blood-dsp-windows-x86_64.zip"
        $preUrl = "https://github.com/$Repo/releases/download/$Version/$asset"
        $preZip = Join-Path $tmpDir $asset
        try {
            Invoke-WebRequest -Uri $preUrl -OutFile $preZip -UseBasicParsing
            $sumOk = $true
            try {
                $sumFile = Join-Path $tmpDir "SHA256SUMS.txt"
                Invoke-WebRequest -Uri "https://github.com/$Repo/releases/download/$Version/SHA256SUMS.txt" -OutFile $sumFile -UseBasicParsing
                $line = Get-Content $sumFile | Where-Object { $_ -match "\s+$asset$" } | Select-Object -First 1
                if ($line) {
                    $exp = ($line -split "\s+")[0].ToLowerInvariant()
                    $act = (Get-FileHash -Path $preZip -Algorithm SHA256).Hash.ToLowerInvariant()
                    if ($act -ne $exp) {
                        Write-Warning "SHA-256 mismatch for $asset; falling back to source build."
                        $sumOk = $false
                    }
                }
            } catch { }
            if ($sumOk) {
                Expand-Archive -Path $preZip -DestinationPath $sdkBinDir -Force
                if (Test-Path $builtExe) {
                    & $builtExe --version | Out-Null
                    if ($LASTEXITCODE -eq 0) {
                        $prebuiltOk = $true
                        Write-Host "[OK] Downloaded prebuilt native 'blood-dsp.exe' ($Version)"
                    }
                }
            }
        } catch { }
    }

    if (-not $prebuiltOk) {
        Write-Host "[..] Compiling native pure-Blood 'blood-dsp.exe' CLI..."
        Push-Location (Join-Path $sdkDir "cli\blood_dsp")
        try {
            & $bloodExe build --release -o $builtExe
            if ($LASTEXITCODE -ne 0) {
                throw "Failed to compile cli\blood_dsp with exit code $LASTEXITCODE"
            }
        } finally {
            Pop-Location
        }
    }

    $legacyCmd = Join-Path $BinDir "blood-dsp.cmd"
    if (Test-Path $legacyCmd) { Remove-Item -Force $legacyCmd }
    $installedExe = Join-Path $BinDir "blood-dsp.exe"
    $oldExe = Join-Path $BinDir "blood-dsp.exe.old"
    if (Test-Path $oldExe) { Remove-Item -Force $oldExe -ErrorAction SilentlyContinue }
    # Windows locks running executables against overwrite, but allows renaming them first.
    if (Test-Path $installedExe) {
        try {
            Move-Item -Force $installedExe $oldExe
        } catch { }
    }
    Copy-Item -Force $builtExe $installedExe
    if (Test-Path $oldExe) { Remove-Item -Force $oldExe -ErrorAction SilentlyContinue }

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
    if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue }
}

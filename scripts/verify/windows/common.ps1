# Shared by verify.ps1 and verify-latency.ps1: finds the toolchains and fails early, with the name
# of what is missing, before any build starts.
#
# Needed on the machine:
#   Visual Studio Build Tools  MSVC x64 toolset and a Windows SDK (cl.exe compiles the shims)
#   Git for Windows            Blood fetches package dependencies with git      -> BLOOD_GIT
#   LLVM (clang.exe)           Blood's C compiler; MSVC's cl.exe does not work  -> BLOOD_CC
#   Blood                      downloaded when `blood` is not on PATH
#
# BLOOD_GIT and BLOOD_CC are used as set; otherwise git.exe and clang.exe are taken from PATH or
# from their default install folders.

function Find-Tool([string]$exe, [string[]]$defaultDirs) {
    $cmd = Get-Command $exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($d in $defaultDirs) {
        $p = Join-Path $d $exe
        if (Test-Path $p) { return $p }
    }
    return $null
}

function Initialize-BloodToolchains([string]$BloodVersion) {
    $missing = @()

    # MSVC: import the x64 developer environment when cl.exe is not already there.
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
        if (Test-Path $vswhere) {
            $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
            if ($vs) {
                $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
                cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
                    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
                }
            }
        }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $missing += "MSVC (cl.exe): install Visual Studio Build Tools with 'Desktop development with C++' (MSVC x64 and a Windows SDK)"
    }

    # Git: Blood resolves package.lock with it.
    if (-not $env:BLOOD_GIT) {
        $git = Find-Tool "git.exe" @("$env:ProgramFiles\Git\cmd", "${env:ProgramFiles(x86)}\Git\cmd")
        if ($git) { $env:BLOOD_GIT = $git }
    }
    if (-not $env:BLOOD_GIT -or -not (Test-Path $env:BLOOD_GIT)) {
        $missing += "Git (git.exe): install Git for Windows, or set BLOOD_GIT to the full path of git.exe"
    }

    # clang: Blood's C compiler. After vcvars Blood would otherwise pick MSVC's cl.exe and fail.
    if (-not $env:BLOOD_CC) {
        $clang = Find-Tool "clang.exe" @("$env:ProgramFiles\LLVM\bin", "${env:ProgramFiles(x86)}\LLVM\bin")
        if ($clang) { $env:BLOOD_CC = $clang }
    }
    if (-not $env:BLOOD_CC -or -not (Test-Path $env:BLOOD_CC)) {
        $missing += "LLVM (clang.exe): install LLVM, or set BLOOD_CC to the full path of clang.exe"
    }

    if ($missing.Count -gt 0) {
        Write-Host "Missing prerequisites:"
        foreach ($m in $missing) { Write-Host "  - $m" }
        exit 1
    }
    # The bundler also runs git and the LLVM tools by name.
    $env:PATH = "$env:PATH;" + (Split-Path $env:BLOOD_GIT) + ";" + (Split-Path $env:BLOOD_CC)

    if (-not (Get-Command blood.exe -ErrorAction SilentlyContinue)) {
        $zip = Join-Path $env:TEMP "blood.zip"
        $bloodRoot = Join-Path $env:USERPROFILE ".local\blood"
        $existing = Get-ChildItem -Path $bloodRoot -Recurse -Filter blood.exe -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $existing) {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -Uri "https://github.com/anomalyco/blood/releases/download/v$BloodVersion/blood-$BloodVersion-windows-x86_64.zip" -OutFile $zip -UseBasicParsing
            New-Item -ItemType Directory -Force -Path $bloodRoot | Out-Null
            Expand-Archive -Path $zip -DestinationPath $bloodRoot -Force
            $existing = Get-ChildItem -Path $bloodRoot -Recurse -Filter blood.exe | Select-Object -First 1
        }
        $env:PATH = "$($existing.DirectoryName);$env:PATH"
    }

    Write-Host ("cl:    " + (Get-Command cl.exe).Source)
    Write-Host ("git:   " + $env:BLOOD_GIT)
    Write-Host ("clang: " + $env:BLOOD_CC)
    & blood --version
    if ($LASTEXITCODE -ne 0) { Write-Host "blood --version failed"; exit 1 }
}

# cl needs BLOOD_PLUGIN_MANIFEST_HEADER defined as a quoted path. A /D with embedded quotes does not
# survive every PowerShell version (5.1 drops the quotes, 7.3 keeps them), so the define goes into a
# small header that is force-included with /FI. Returns the cl arguments.
function New-ManifestDefine([string]$profileHeader, [string]$outHeader) {
    $path = (Resolve-Path $profileHeader).Path -replace '\\', '/'
    $text = "#ifndef BLOOD_PLUGIN_MANIFEST_HEADER`r`n#define BLOOD_PLUGIN_MANIFEST_HEADER `"$path`"`r`n#endif`r`n"
    [IO.File]::WriteAllText($outHeader, $text, (New-Object Text.ASCIIEncoding))
    return @("/FI", ((Resolve-Path $outHeader).Path -replace '\\', '/'))
}

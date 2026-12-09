<#
.SYNOPSIS
    Automated dependency check, download, build, test, and install script for Ghostty Union on Windows 10/11.
.DESCRIPTION
    Checks and installs Git, CMake (>= 3.24), Visual Studio 2022 C++ Build Tools, Qt 6.8+ (via aqtinstall),
    the exact official Zig version required by ghostty's build.zig.zon, and libghostty-vt, then builds,
    tests, deploys Qt runtime DLLs (windeployqt), installs ghostty-union.exe, updates User PATH, and
    creates a Start Menu shortcut.

    Compatible with both Windows PowerShell 5.1 and PowerShell 7+.
    Supports both local checkout execution (.\scripts\install.ps1) and standalone `irm ... | iex`.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\ghostty-union"),
    [string]$DepsDir = (Join-Path $env:LOCALAPPDATA "ghostty-union-deps"),
    [string]$RepoUrl = "https://github.com/AndrewK4758/ghostty-union.git",
    [string]$Ref = "main",
    [string]$QtVersion = "6.8.3",
    [string]$QtPrefix = "",
    [string]$GhosttyVtPrefix = "",
    [switch]$SkipTests,
    [switch]$SkipShortcut,
    [switch]$NoPath,
    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12 -bor [Net.SecurityProtocolType]::Tls13
} catch {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
}

function Write-Info {
    param([string]$Message)
    Write-Host "[ghostty-union] $Message"
}

function Write-WarnMsg {
    param([string]$Message)
    Write-Warning "[ghostty-union] $Message"
}

function Refresh-SessionPath {
    $machinePath = [Environment]::GetEnvironmentVariable("Path", "Machine")
    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $parts = @()
    if (-not [string]::IsNullOrWhiteSpace($machinePath)) { $parts += $machinePath }
    if (-not [string]::IsNullOrWhiteSpace($userPath)) { $parts += $userPath }
    $env:Path = ($parts -join ";")
}

function Test-VersionGe {
    param(
        [string]$Actual,
        [string]$Required
    )
    $aClean = ($Actual -replace '[^0-9.].*$', '')
    $rClean = ($Required -replace '[^0-9.].*$', '')
    if ([string]::IsNullOrWhiteSpace($aClean) -or [string]::IsNullOrWhiteSpace($rClean)) {
        return $false
    }
    try {
        return ([version]$aClean -ge [version]$rClean)
    } catch {
        return $false
    }
}

function Test-VersionSameMinorGe {
    param(
        [string]$Actual,
        [string]$Required
    )
    $aParts = ($Actual -replace '[^0-9.].*$', '').Split('.')
    $rParts = ($Required -replace '[^0-9.].*$', '').Split('.')
    if ($aParts.Count -lt 2 -or $rParts.Count -lt 2) {
        return $false
    }
    $aMaj = [int]$aParts[0]; $aMin = [int]$aParts[1]
    $aPat = if ($aParts.Count -ge 3 -and -not [string]::IsNullOrWhiteSpace($aParts[2])) { [int]$aParts[2] } else { 0 }
    $rMaj = [int]$rParts[0]; $rMin = [int]$rParts[1]
    $rPat = if ($rParts.Count -ge 3 -and -not [string]::IsNullOrWhiteSpace($rParts[2])) { [int]$rParts[2] } else { 0 }
    return ($aMaj -eq $rMaj -and $aMin -eq $rMin -and $aPat -ge $rPat)
}

function Ensure-Winget {
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        throw "winget is required to install missing dependencies automatically. Install 'App Installer' from Microsoft Store or install prerequisites manually (see README.md)."
    }
}

function Invoke-WingetInstall {
    param(
        [string]$Id,
        [string]$OverrideArgs = ""
    )
    Ensure-Winget
    $wingetArgs = @("install", "--id", $Id, "-e", "--accept-package-agreements", "--accept-source-agreements")
    if (-not [string]::IsNullOrWhiteSpace($OverrideArgs)) {
        $wingetArgs += @("--override", $OverrideArgs)
    }
    if ($DryRun) {
        Write-Host ("[dry-run] winget " + ($wingetArgs -join " "))
        return
    }
    Write-Info "Installing $Id via winget..."
    & winget @wingetArgs
    if ($LASTEXITCODE -ne 0) {
        throw "winget install $Id failed with exit code $LASTEXITCODE"
    }
    Refresh-SessionPath
}

# Detect Windows CPU architecture
$archRaw = $env:PROCESSOR_ARCHITECTURE
if (-not [string]::IsNullOrWhiteSpace($env:PROCESSOR_ARCHITEW6432)) {
    $archRaw = $env:PROCESSOR_ARCHITEW6432
}
$isArm64 = ($archRaw -eq "ARM64")
if ($isArm64) {
    $vsArch = "ARM64"
    $zigArch = "aarch64"
    $vsToolsComponent = "Microsoft.VisualStudio.Component.VC.Tools.ARM64"
    $aqtHost = "windows_arm64"
    $aqtArch = "win64_msvc2022_arm64"
} else {
    $vsArch = "x64"
    $zigArch = "x86_64"
    $vsToolsComponent = "Microsoft.VisualStudio.Component.VC.Tools.x86.x64"
    $aqtHost = "windows"
    $aqtArch = "win64_msvc2022_64"
}
Write-Info "Detected Windows architecture: $vsArch (Zig target: $zigArch-windows)"

# Detect local checkout vs standalone `irm | iex`
$scriptPath = $MyInvocation.MyCommand.Path
$localRepoDir = $null
if (-not [string]::IsNullOrWhiteSpace($scriptPath) -and (Test-Path -LiteralPath $scriptPath)) {
    $candidateDir = Split-Path -Parent (Split-Path -Parent $scriptPath)
    if ((Test-Path (Join-Path $candidateDir "CMakeLists.txt")) -and
        (Test-Path (Join-Path $candidateDir "src\StatsBarWidget.cpp"))) {
        $localRepoDir = $candidateDir
    }
}

# 1. Check / Install Git
if (Get-Command git -ErrorAction SilentlyContinue) {
    Write-Info ("Found Git: " + ((& git --version) -join " "))
} else {
    Invoke-WingetInstall -Id "Git.Git"
    if (-not $DryRun -and -not (Get-Command git -ErrorAction SilentlyContinue)) {
        throw "Git was installed but 'git' is still not on PATH. Open a new PowerShell window and re-run."
    }
}

# 2. Check / Install CMake >= 3.24
function Find-CMakeExe {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $stdPath = Join-Path $env:ProgramFiles "CMake\bin\cmake.exe"
    if (Test-Path -LiteralPath $stdPath) {
        $env:Path = (Split-Path -Parent $stdPath) + ";" + $env:Path
        return $stdPath
    }
    return $null
}

$cmakeExe = Find-CMakeExe
$cmakeOk = $false
if ($cmakeExe) {
    $verLine = (& $cmakeExe --version | Select-Object -First 1)
    if ($verLine -match '([0-9]+\.[0-9]+\.[0-9]+)') {
        if (Test-VersionGe -Actual $Matches[1] -Required "3.24.0") {
            Write-Info "Found CMake $($Matches[1]) ($cmakeExe)"
            $cmakeOk = $true
        } else {
            Write-WarnMsg "Found CMake $($Matches[1]), which is older than required 3.24.0."
        }
    }
}
if (-not $cmakeOk) {
    Invoke-WingetInstall -Id "Kitware.CMake"
    if (-not $DryRun) {
        $cmakeExe = Find-CMakeExe
        if (-not $cmakeExe) {
            throw "CMake was installed but cmake.exe could not be found in PATH."
        }
    }
}

# 3. Check / Install Visual Studio 2022 C++ Build Tools (MSVC)
function Get-VsInstallation {
    $vswhereCandidates = @(
        (Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"),
        (Join-Path $env:ProgramFiles "Microsoft Visual Studio\Installer\vswhere.exe")
    )
    foreach ($vsw in $vswhereCandidates) {
        if (-not [string]::IsNullOrWhiteSpace($vsw) -and (Test-Path -LiteralPath $vsw)) {
            $ver = & $vsw -latest -products * -requires $vsToolsComponent -property installationVersion 2>$null
            $path = & $vsw -latest -products * -requires $vsToolsComponent -property installationPath 2>$null
            if (-not [string]::IsNullOrWhiteSpace($ver) -and -not [string]::IsNullOrWhiteSpace($path)) {
                return @{
                    Version = ($ver | Select-Object -First 1).Trim()
                    Path = ($path | Select-Object -First 1).Trim()
                }
            }
        }
    }
    return $null
}

$vsInfo = Get-VsInstallation
if (-not $vsInfo) {
    $vsOverride = "--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
    if ($isArm64) {
        $vsOverride = "$vsOverride --add Microsoft.VisualStudio.Component.VC.Tools.ARM64"
    }
    Invoke-WingetInstall -Id "Microsoft.VisualStudio.2022.BuildTools" -OverrideArgs $vsOverride
    if (-not $DryRun) {
        $vsInfo = Get-VsInstallation
        if (-not $vsInfo) {
            throw "Visual Studio C++ Build Tools ($vsToolsComponent) were not detected after installation."
        }
    }
}

$cmakeGenerator = "Visual Studio 17 2022"
if ($vsInfo) {
    Write-Info "Found Visual Studio $($vsInfo.Version) at $($vsInfo.Path)"
    if ($vsInfo.Version -match '^18\.') {
        $cmakeGenerator = "Visual Studio 18 2026"
    } elseif ($vsInfo.Version -match '^16\.') {
        $cmakeGenerator = "Visual Studio 16 2019"
    }
}

# 4. Check / Install Qt 6.8+
function Get-QtKitVersion {
    param([string]$PrefixPath)
    if ([string]::IsNullOrWhiteSpace($PrefixPath) -or -not (Test-Path -LiteralPath $PrefixPath)) {
        return $null
    }
    $cfgVer = Join-Path $PrefixPath "lib\cmake\Qt6\Qt6ConfigVersion.cmake"
    if (-not (Test-Path -LiteralPath $cfgVer)) {
        return $null
    }
    $content = Get-Content -LiteralPath $cfgVer -Raw
    if ($content -match 'set\(PACKAGE_VERSION "([0-9]+\.[0-9]+\.[0-9]+)"\)') {
        return $Matches[1]
    }
    return $null
}

function Find-QtPrefix {
    $candidates = @()
    if (-not [string]::IsNullOrWhiteSpace($QtPrefix)) { $candidates += $QtPrefix }
    if (-not [string]::IsNullOrWhiteSpace($env:QT6_DIR)) { $candidates += $env:QT6_DIR }
    if (-not [string]::IsNullOrWhiteSpace($env:Qt6_DIR)) { $candidates += $env:Qt6_DIR }

    $qtRoots = @(
        (Join-Path $DepsDir "qt"),
        "C:\Qt"
    )
    foreach ($root in $qtRoots) {
        if (Test-Path -LiteralPath $root) {
            $verDirs = Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -match '^6\.' } |
                Sort-Object Name -Descending
            foreach ($vd in $verDirs) {
                if ($isArm64) {
                    $candidates += (Join-Path $vd.FullName "msvc2022_arm64")
                } else {
                    $candidates += (Join-Path $vd.FullName "msvc2022_64")
                    $candidates += (Join-Path $vd.FullName "msvc2019_64")
                }
            }
        }
    }

    foreach ($cand in $candidates) {
        $ver = Get-QtKitVersion -PrefixPath $cand
        if ($ver -and (Test-VersionGe -Actual $ver -Required "6.8.0")) {
            return @{ Prefix = $cand; Version = $ver }
        }
    }
    return $null
}

function Find-WorkingPython3 {
    foreach ($pyName in @("python", "python3", "py")) {
        $cmd = Get-Command $pyName -ErrorAction SilentlyContinue
        if (-not $cmd) { continue }
        # Skip Microsoft Store alias stub in WindowsApps
        if ($cmd.Source -like "*\Microsoft\WindowsApps\*") { continue }
        try {
            $pyArgs = if ($pyName -eq "py") { @("-3", "-c", "import sys; print(sys.version_info[0])") } else { @("-c", "import sys; print(sys.version_info[0])") }
            $out = & $cmd.Source @pyArgs 2>$null
            if ($LASTEXITCODE -eq 0 -and ($out -join "").Trim() -eq "3") {
                return @{ Exe = $cmd.Source; IsPyLauncher = ($pyName -eq "py") }
            }
        } catch {
        }
    }
    return $null
}

$qtInfo = Find-QtPrefix
if ($qtInfo) {
    $resolvedQtPrefix = $qtInfo.Prefix
    Write-Info "Found Qt $($qtInfo.Version) at $resolvedQtPrefix"
} else {
    Write-Info "Qt 6.8+ MSVC kit not found; installing Qt $QtVersion ($aqtArch) via aqtinstall..."
    $pyInfo = Find-WorkingPython3
    if (-not $pyInfo) {
        Invoke-WingetInstall -Id "Python.Python.3.12"
        if (-not $DryRun) {
            $pyInfo = Find-WorkingPython3
            if (-not $pyInfo) {
                throw "Python 3 was installed but could not be invoked. Open a new PowerShell window and re-run."
            }
        }
    }

    $qtRootDir = Join-Path $DepsDir "qt"
    $venvDir = Join-Path $DepsDir "aqt-venv"
    $venvPython = Join-Path $venvDir "Scripts\python.exe"
    if ($DryRun) {
        Write-Host "[dry-run] Create Python venv at $venvDir, pip install aqtinstall"
        Write-Host "[dry-run] aqt install-qt $aqtHost desktop $QtVersion $aqtArch -O $qtRootDir"
        $resolvedQtPrefix = Join-Path $qtRootDir "$QtVersion\$(if ($isArm64) { 'msvc2022_arm64' } else { 'msvc2022_64' })"
    } else {
        if (-not (Test-Path -LiteralPath $venvPython)) {
            New-Item -ItemType Directory -Force -Path $DepsDir | Out-Null
            if ($pyInfo.IsPyLauncher) {
                & $pyInfo.Exe -3 -m venv $venvDir
            } else {
                & $pyInfo.Exe -m venv $venvDir
            }
            if ($LASTEXITCODE -ne 0) { throw "Failed to create Python venv for aqtinstall." }
        }
        & $venvPython -m pip install --upgrade pip aqtinstall
        if ($LASTEXITCODE -ne 0) { throw "Failed to install aqtinstall via pip." }

        New-Item -ItemType Directory -Force -Path $qtRootDir | Out-Null
        & $venvPython -m aqt install-qt $aqtHost desktop $QtVersion $aqtArch -O $qtRootDir
        if ($LASTEXITCODE -ne 0) { throw "aqtinstall failed to install Qt $QtVersion ($aqtArch)." }

        $qtInfo = Find-QtPrefix
        if (-not $qtInfo) {
            throw "Qt $QtVersion was installed under $qtRootDir, but Qt6ConfigVersion.cmake was not found."
        }
        $resolvedQtPrefix = $qtInfo.Prefix
        Write-Info "Installed Qt $($qtInfo.Version) at $resolvedQtPrefix"
    }
}

# 5. Check / Build libghostty-vt
function Test-GhosttyVtPrefix {
    param([string]$PrefixPath)
    if ([string]::IsNullOrWhiteSpace($PrefixPath)) { return $false }
    $hdr = Join-Path $PrefixPath "include\ghostty\vt.h"
    if (-not (Test-Path -LiteralPath $hdr)) { return $false }
    $libDir = Join-Path $PrefixPath "lib"
    if (-not (Test-Path -LiteralPath $libDir)) { return $false }
    $libs = Get-ChildItem -LiteralPath $libDir -Filter "*ghostty-vt*.lib" -ErrorAction SilentlyContinue
    return ($null -ne $libs -and @($libs).Count -gt 0)
}

$resolvedGhosttyVtPrefix = $null
foreach ($cand in @($GhosttyVtPrefix, $env:GHOSTTY_VT_PREFIX, (Join-Path $DepsDir "ghostty-vt"), "C:\ghostty-vt")) {
    if (Test-GhosttyVtPrefix -PrefixPath $cand) {
        $resolvedGhosttyVtPrefix = $cand
        break
    }
}

if ($resolvedGhosttyVtPrefix) {
    Write-Info "Found libghostty-vt in $resolvedGhosttyVtPrefix"
} else {
    Write-Info "libghostty-vt not found; preparing to build from ghostty-org/ghostty..."
    $ghosttySrc = Join-Path $DepsDir "src\ghostty"
    $resolvedGhosttyVtPrefix = if (-not [string]::IsNullOrWhiteSpace($GhosttyVtPrefix)) {
        $GhosttyVtPrefix
    } else {
        Join-Path $DepsDir "ghostty-vt"
    }

    if ($DryRun) {
        Write-Host "[dry-run] Clone/update https://github.com/ghostty-org/ghostty.git in $ghosttySrc"
        Write-Host "[dry-run] Parse .minimum_zig_version from build.zig.zon and download official Zig ($zigArch-windows)"
        Write-Host "[dry-run] zig build -Demit-lib-vt -Doptimize=ReleaseFast --prefix $resolvedGhosttyVtPrefix"
    } else {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $ghosttySrc) | Out-Null
        if (Test-Path (Join-Path $ghosttySrc ".git")) {
            Write-Info "Updating ghostty source in $ghosttySrc..."
            & git -C $ghosttySrc fetch --depth 1 origin main
            if ($LASTEXITCODE -ne 0) { throw "Failed to fetch ghostty repository." }
            & git -C $ghosttySrc checkout -f FETCH_HEAD
            if ($LASTEXITCODE -ne 0) { throw "Failed to checkout ghostty main." }
        } else {
            Write-Info "Cloning ghostty-org/ghostty into $ghosttySrc..."
            & git clone --depth 1 https://github.com/ghostty-org/ghostty.git $ghosttySrc
            if ($LASTEXITCODE -ne 0) { throw "Failed to clone ghostty repository." }
        }

        $zonPath = Join-Path $ghosttySrc "build.zig.zon"
        $zonContent = Get-Content -LiteralPath $zonPath -Raw
        if ($zonContent -notmatch '\.minimum_zig_version\s*=\s*"([^"]+)"') {
            throw "Could not parse minimum_zig_version from $zonPath"
        }
        $zigReqVersion = $Matches[1]

        $zigExe = $null
        $sysZig = Get-Command zig -ErrorAction SilentlyContinue
        if ($sysZig) {
            $sysZigVer = ((& $sysZig.Source version 2>$null) -join "").Trim()
            if (Test-VersionSameMinorGe -Actual $sysZigVer -Required $zigReqVersion) {
                $zigExe = $sysZig.Source
                Write-Info "Using system Zig $sysZigVer ($zigExe)"
            }
        }

        if (-not $zigExe) {
            $cachedZigDir = Join-Path $DepsDir "zig-$zigReqVersion"
            $cachedZigExe = Join-Path $cachedZigDir "zig.exe"
            if (Test-Path -LiteralPath $cachedZigExe) {
                $cachedZigVer = ((& $cachedZigExe version 2>$null) -join "").Trim()
                if (Test-VersionSameMinorGe -Actual $cachedZigVer -Required $zigReqVersion) {
                    $zigExe = $cachedZigExe
                    Write-Info "Using cached Zig $cachedZigVer ($zigExe)"
                }
            }
        }

        if (-not $zigExe) {
            Write-Info "Downloading official Zig $zigReqVersion ($zigArch-windows)..."
            $zigUrl = "https://ziglang.org/download/$zigReqVersion/zig-$zigArch-windows-$zigReqVersion.zip"
            $zigSha = ""
            try {
                $index = Invoke-RestMethod -Uri "https://ziglang.org/download/index.json" -UseBasicParsing
                $targetKey = "$zigArch-windows"
                $entry = $null
                $verProp = $index.PSObject.Properties[$zigReqVersion]
                if ($null -ne $verProp -and $null -ne $verProp.Value) {
                    $targetProp = $verProp.Value.PSObject.Properties[$targetKey]
                    if ($null -ne $targetProp) {
                        $entry = $targetProp.Value
                    }
                }
                if ($null -eq $entry) {
                    $reqMajMin = ($zigReqVersion.Split('.')[0..1] -join '.')
                    foreach ($prop in $index.PSObject.Properties) {
                        if ($prop.Name -eq "master" -or $null -eq $prop.Value) { continue }
                        if ($prop.Name.StartsWith("$reqMajMin.")) {
                            $targetProp = $prop.Value.PSObject.Properties[$targetKey]
                            if ($null -ne $targetProp) {
                                $entry = $targetProp.Value
                                break
                            }
                        }
                    }
                }
                if ($null -ne $entry) {
                    $tbProp = $entry.PSObject.Properties["tarball"]
                    $shaProp = $entry.PSObject.Properties["shasum"]
                    if ($null -ne $tbProp -and -not [string]::IsNullOrWhiteSpace($tbProp.Value)) {
                        $zigUrl = $tbProp.Value
                    }
                    if ($null -ne $shaProp) {
                        $zigSha = $shaProp.Value
                    }
                }
            } catch {
                Write-WarnMsg "Could not fetch ziglang index.json; falling back to direct URL: $zigUrl"
            }

            $zigZip = Join-Path $DepsDir "zig-$zigReqVersion.zip"
            $zigExtractTmp = Join-Path $DepsDir "zig-extract-$zigReqVersion"
            $cachedZigDir = Join-Path $DepsDir "zig-$zigReqVersion"
            New-Item -ItemType Directory -Force -Path $DepsDir | Out-Null
            Invoke-WebRequest -Uri $zigUrl -OutFile $zigZip -UseBasicParsing

            if (-not [string]::IsNullOrWhiteSpace($zigSha)) {
                $actualSha = (Get-FileHash -LiteralPath $zigZip -Algorithm SHA256).Hash.ToLowerInvariant()
                if ($actualSha -ne $zigSha.ToLowerInvariant()) {
                    Remove-Item -LiteralPath $zigZip -Force -ErrorAction SilentlyContinue
                    throw "Zig zip SHA256 mismatch! Expected $zigSha, got $actualSha"
                }
            }

            if (Test-Path -LiteralPath $zigExtractTmp) { Remove-Item -LiteralPath $zigExtractTmp -Recurse -Force }
            if (Test-Path -LiteralPath $cachedZigDir) { Remove-Item -LiteralPath $cachedZigDir -Recurse -Force }
            Expand-Archive -LiteralPath $zigZip -DestinationPath $zigExtractTmp -Force
            $innerDir = Get-ChildItem -LiteralPath $zigExtractTmp -Directory | Select-Object -First 1
            if ($innerDir -and (Test-Path (Join-Path $innerDir.FullName "zig.exe"))) {
                Move-Item -LiteralPath $innerDir.FullName -Destination $cachedZigDir
            } else {
                Move-Item -LiteralPath $zigExtractTmp -Destination $cachedZigDir
            }
            Remove-Item -LiteralPath $zigExtractTmp -Recurse -Force -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath $zigZip -Force -ErrorAction SilentlyContinue
            $zigExe = Join-Path $cachedZigDir "zig.exe"
        }

        Write-Info "Building libghostty-vt into $resolvedGhosttyVtPrefix..."
        New-Item -ItemType Directory -Force -Path $resolvedGhosttyVtPrefix | Out-Null
        Push-Location $ghosttySrc
        try {
            & $zigExe build -Demit-lib-vt -Doptimize=ReleaseFast --prefix $resolvedGhosttyVtPrefix
            if ($LASTEXITCODE -ne 0) { throw "zig build libghostty-vt failed with exit code $LASTEXITCODE" }
        } finally {
            Pop-Location
        }
    }
}

# 6. Prepare ghostty-union source checkout
if ($localRepoDir) {
    $srcDir = $localRepoDir
    $buildDir = Join-Path $srcDir "build"
    Write-Info "Building from local checkout: $srcDir"
} else {
    $srcDir = Join-Path $DepsDir "src\ghostty-union"
    $buildDir = Join-Path $DepsDir "build\ghostty-union"
    if ($DryRun) {
        Write-Host "[dry-run] Clone/update $RepoUrl ($Ref) into $srcDir"
    } else {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $srcDir) | Out-Null
        if (Test-Path (Join-Path $srcDir ".git")) {
            Write-Info "Updating ghostty-union ($Ref) in $srcDir..."
            & git -C $srcDir fetch --depth 1 origin $Ref
            if ($LASTEXITCODE -ne 0) { throw "Failed to fetch $RepoUrl ($Ref)." }
            & git -C $srcDir checkout -f FETCH_HEAD
            if ($LASTEXITCODE -ne 0) { throw "Failed to checkout FETCH_HEAD." }
        } else {
            Write-Info "Cloning $RepoUrl ($Ref) into $srcDir..."
            & git clone --depth 1 --branch $Ref $RepoUrl $srcDir
            if ($LASTEXITCODE -ne 0) { throw "Failed to clone $RepoUrl ($Ref)." }
        }
    }
}

# 7. Configure, build, and test ghostty-union
$env:GHOSTTY_VT_PREFIX = $resolvedGhosttyVtPrefix
$cmakePrefixArg = "$resolvedQtPrefix;$resolvedGhosttyVtPrefix"

if ($DryRun) {
    Write-Host "[dry-run] cmake -S $srcDir -B $buildDir -G `"$cmakeGenerator`" -A $vsArch -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=`"$cmakePrefixArg`""
    Write-Host "[dry-run] cmake --build $buildDir --config Release --parallel"
    if (-not $SkipTests) {
        Write-Host "[dry-run] ctest --test-dir $buildDir -C Release --output-on-failure"
    }
    Write-Host "[dry-run] Install ghostty-union.exe to $InstallDir and run windeployqt.exe"
    if (-not $NoPath) { Write-Host "[dry-run] Add $InstallDir to User PATH" }
    if (-not $SkipShortcut) { Write-Host "[dry-run] Create Start Menu shortcut for Ghostty Union" }
    exit 0
}

Write-Info "Configuring ghostty-union ($cmakeGenerator, $vsArch)..."
& $cmakeExe -S $srcDir -B $buildDir -G $cmakeGenerator -A $vsArch `
    -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_PREFIX_PATH="$cmakePrefixArg"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Info "Building ghostty-union (Release)..."
& $cmakeExe --build $buildDir --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

# Prepend Qt & ghostty-vt runtime paths for ctest
$runtimeBins = @(
    (Join-Path $resolvedQtPrefix "bin"),
    (Join-Path $resolvedGhosttyVtPrefix "bin"),
    (Join-Path $resolvedGhosttyVtPrefix "lib")
)
$env:Path = (($runtimeBins | Where-Object { Test-Path -LiteralPath $_ }) -join ";") + ";" + $env:Path

if (-not $SkipTests) {
    Write-Info "Running test suite (ctest)..."
    & ctest --test-dir $buildDir -C Release --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "ctest failed." }
} else {
    Write-Info "Skipping tests (-SkipTests)."
}

# 8. Install binary + bundle DLLs via windeployqt
$runningProc = Get-Process -Name "ghostty-union" -ErrorAction SilentlyContinue
if ($runningProc) {
    throw "ghostty-union.exe is currently running (PID: $(($runningProc | Select-Object -ExpandProperty Id) -join ', ')). Please close Ghostty Union before installing."
}

$builtExe = Join-Path $buildDir "Release\ghostty-union.exe"
if (-not (Test-Path -LiteralPath $builtExe)) {
    $builtExe = Join-Path $buildDir "ghostty-union.exe"
}
if (-not (Test-Path -LiteralPath $builtExe)) {
    throw "Built binary ghostty-union.exe not found under $buildDir."
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
$installedExe = Join-Path $InstallDir "ghostty-union.exe"
Copy-Item -LiteralPath $builtExe -Destination $installedExe -Force

# Copy libghostty-vt DLLs if built dynamically
foreach ($vtSearchDir in @((Join-Path $resolvedGhosttyVtPrefix "bin"), (Join-Path $resolvedGhosttyVtPrefix "lib"))) {
    if (Test-Path -LiteralPath $vtSearchDir) {
        Get-ChildItem -LiteralPath $vtSearchDir -Filter "*ghostty-vt*.dll" -ErrorAction SilentlyContinue | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $InstallDir $_.Name) -Force
        }
    }
}

$windeployqt = Join-Path $resolvedQtPrefix "bin\windeployqt.exe"
if (Test-Path -LiteralPath $windeployqt) {
    Write-Info "Deploying Qt6 runtime dependencies via windeployqt..."
    & $windeployqt --release --no-translations --no-opengl-sw $installedExe
    if ($LASTEXITCODE -ne 0) {
        Write-WarnMsg "windeployqt exited with code $LASTEXITCODE; verify Qt DLLs in $InstallDir."
    }
} else {
    Write-WarnMsg "windeployqt.exe not found at $windeployqt; ensure Qt6 bin directory is in PATH."
}

# 9. Add InstallDir to User PATH idempotently
if (-not $NoPath) {
    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $existingEntries = @()
    if (-not [string]::IsNullOrWhiteSpace($userPath)) {
        $existingEntries = $userPath.Split(';') | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }
    }
    $alreadyInPath = $false
    foreach ($entry in $existingEntries) {
        if ($entry.TrimEnd('\') -ieq $InstallDir.TrimEnd('\')) {
            $alreadyInPath = $true
            break
        }
    }
    if (-not $alreadyInPath) {
        $newPath = ($existingEntries + $InstallDir) -join ";"
        [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
        Refresh-SessionPath
        Write-Info "Added $InstallDir to User PATH."
    } else {
        Write-Info "$InstallDir is already in User PATH."
    }
}

# 10. Create Start Menu shortcut
if (-not $SkipShortcut) {
    try {
        $programsDir = [Environment]::GetFolderPath("Programs")
        $shortcutPath = Join-Path $programsDir "Ghostty Union.lnk"
        $wsh = New-Object -ComObject WScript.Shell
        $sc = $wsh.CreateShortcut($shortcutPath)
        $sc.TargetPath = $installedExe
        $sc.WorkingDirectory = $env:USERPROFILE
        $sc.Description = "Ghostty Union terminal emulator"
        $sc.IconLocation = "$installedExe,0"
        $sc.Save()
        Write-Info "Created Start Menu shortcut: $shortcutPath"
    } catch {
        Write-WarnMsg "Could not create Start Menu shortcut: $_"
    }
}

Write-Info "Successfully installed Ghostty Union to $installedExe"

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
    [switch]$RunTests,
    [switch]$SkipTests,
    [switch]$SkipShortcut,
    [switch]$NoPath,
    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"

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

function Normalize-WinPath {
    param([string]$PathValue)
    if ([string]::IsNullOrWhiteSpace($PathValue)) { return "" }
    $p = $PathValue.Trim().Replace('/', '\')
    if ($p -match '^[A-Za-z]:\\$' -or $p -eq '\\') { return $p }
    return $p.TrimEnd('\')
}

function Invoke-NativeAllowStderr {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$Arguments = @()
    )
    if (-not (Test-Path -LiteralPath $FilePath)) {
        $null = Get-Command -Name $FilePath -ErrorAction Stop
    }
    $prevErrPref = $ErrorActionPreference
    try {
        $global:LASTEXITCODE = 0
        $ErrorActionPreference = "Continue"
        & $FilePath @Arguments 2>&1 | ForEach-Object {
            if ($_ -is [System.Management.Automation.ErrorRecord]) {
                $msg = if ($_.Exception -and $null -ne $_.Exception.Message) { $_.Exception.Message } else { $_.ToString() }
                if ($msg -ne "System.Management.Automation.RemoteException") { $msg }
            } else {
                $_
            }
        } | Out-Host
        return [int]$global:LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevErrPref
    }
}

$InstallDir = Normalize-WinPath $InstallDir
$DepsDir = Normalize-WinPath $DepsDir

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
    $wingetRc = Invoke-NativeAllowStderr -FilePath "winget" -Arguments $wingetArgs
    if ($wingetRc -ne 0) {
        throw "winget install $Id failed with exit code $wingetRc"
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
$scriptPath = $null
if ($null -ne $MyInvocation.MyCommand -and $MyInvocation.MyCommand.PSObject.Properties["Path"]) {
    $scriptPath = $MyInvocation.MyCommand.Path
}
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
            $prevErrPref = $ErrorActionPreference
            try {
                $ErrorActionPreference = "Continue"
                $ver = & $vsw -latest -products * -requires $vsToolsComponent -property installationVersion 2>$null
                $path = & $vsw -latest -products * -requires $vsToolsComponent -property installationPath 2>$null
            } finally {
                $ErrorActionPreference = $prevErrPref
            }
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
    $cfgMain = Join-Path $PrefixPath "lib\cmake\Qt6\Qt6Config.cmake"
    if (-not (Test-Path -LiteralPath $cfgMain)) {
        return $null
    }

    foreach ($verRel in @("lib\cmake\Qt6\Qt6ConfigVersionImpl.cmake", "lib\cmake\Qt6\Qt6ConfigVersion.cmake")) {
        $cfgVer = Join-Path $PrefixPath $verRel
        if (Test-Path -LiteralPath $cfgVer) {
            $content = Get-Content -LiteralPath $cfgVer -Raw
            if ($content -match 'set\(PACKAGE_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"\)') {
                return $Matches[1]
            }
        }
    }

    foreach ($toolSpec in @(
        @{ Rel = "bin\qmake6.exe"; Arg = @("-query", "QT_VERSION") },
        @{ Rel = "bin\qmake.exe"; Arg = @("-query", "QT_VERSION") },
        @{ Rel = "bin\qtpaths6.exe"; Arg = @("--qt-version") },
        @{ Rel = "bin\qtpaths.exe"; Arg = @("--qt-version") }
    )) {
        $toolPath = Join-Path $PrefixPath $toolSpec.Rel
        if (Test-Path -LiteralPath $toolPath) {
            $prevErrPref = $ErrorActionPreference
            try {
                $ErrorActionPreference = "Continue"
                $out = ((& $toolPath @($toolSpec.Arg) 2>$null) -join "").Trim()
                if ($LASTEXITCODE -eq 0 -and $out -match '^([0-9]+\.[0-9]+\.[0-9]+)') {
                    return $Matches[1]
                }
            } catch {
            } finally {
                $ErrorActionPreference = $prevErrPref
            }
        }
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
            $verDirs = @(Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -match '^6\.' } |
                Sort-Object Name -Descending)
            foreach ($vd in $verDirs) {
                if ($isArm64) {
                    $candidates += (Join-Path $vd.FullName "msvc2022_arm64")
                } else {
                    $candidates += (Join-Path $vd.FullName "msvc2022_64")
                    $candidates += (Join-Path $vd.FullName "msvc2019_64")
                }
                $extraMsvcDirs = @(Get-ChildItem -LiteralPath $vd.FullName -Directory -Filter "msvc*" -ErrorAction SilentlyContinue)
                foreach ($ed in $extraMsvcDirs) {
                    if ($candidates -notcontains $ed.FullName) {
                        $candidates += $ed.FullName
                    }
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
        $prevErrPref = $ErrorActionPreference
        try {
            $ErrorActionPreference = "Continue"
            $pyArgs = if ($pyName -eq "py") { @("-3", "-c", "import sys; print(sys.version_info[0])") } else { @("-c", "import sys; print(sys.version_info[0])") }
            $out = & $cmd.Source @pyArgs 2>$null
            if ($LASTEXITCODE -eq 0 -and ($out -join "").Trim() -eq "3") {
                return @{ Exe = $cmd.Source; IsPyLauncher = ($pyName -eq "py") }
            }
        } catch {
        } finally {
            $ErrorActionPreference = $prevErrPref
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
                $venvRc = Invoke-NativeAllowStderr -FilePath $pyInfo.Exe -Arguments @("-3", "-m", "venv", $venvDir)
            } else {
                $venvRc = Invoke-NativeAllowStderr -FilePath $pyInfo.Exe -Arguments @("-m", "venv", $venvDir)
            }
            if ($venvRc -ne 0) { throw "Failed to create Python venv for aqtinstall." }
        }
        $pipRc = Invoke-NativeAllowStderr -FilePath $venvPython -Arguments @("-m", "pip", "install", "--upgrade", "pip", "aqtinstall")
        if ($pipRc -ne 0) { throw "Failed to install aqtinstall via pip." }

        New-Item -ItemType Directory -Force -Path $qtRootDir | Out-Null
        $aqtRc = Invoke-NativeAllowStderr -FilePath $venvPython -Arguments @("-m", "aqt", "install-qt", $aqtHost, "desktop", $QtVersion, $aqtArch, "-O", $qtRootDir)
        if ($aqtRc -ne 0) { throw "aqtinstall failed to install Qt $QtVersion ($aqtArch)." }

        $qtInfo = Find-QtPrefix
        if (-not $qtInfo) {
            throw "Qt $QtVersion was installed under $qtRootDir, but a valid Qt 6.8+ kit (Qt6Config.cmake / version metadata) was not found."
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
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("-C", $ghosttySrc, "fetch", "--depth", "1", "origin", "main")
            if ($rc -ne 0) { throw "Failed to fetch ghostty repository." }
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("-C", $ghosttySrc, "checkout", "-f", "FETCH_HEAD")
            if ($rc -ne 0) { throw "Failed to checkout ghostty main." }
        } else {
            Write-Info "Cloning ghostty-org/ghostty into $ghosttySrc..."
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("clone", "--depth", "1", "https://github.com/ghostty-org/ghostty.git", $ghosttySrc)
            if ($rc -ne 0) { throw "Failed to clone ghostty repository." }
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
            $prevErrPref = $ErrorActionPreference
            try {
                $ErrorActionPreference = "Continue"
                $sysZigVer = ((& $sysZig.Source version 2>$null) -join "").Trim()
            } finally {
                $ErrorActionPreference = $prevErrPref
            }
            if (Test-VersionSameMinorGe -Actual $sysZigVer -Required $zigReqVersion) {
                $zigExe = $sysZig.Source
                Write-Info "Using system Zig $sysZigVer ($zigExe)"
            }
        }

        if (-not $zigExe) {
            $cachedZigDir = Join-Path $DepsDir "zig-$zigReqVersion"
            $cachedZigExe = Join-Path $cachedZigDir "zig.exe"
            if (Test-Path -LiteralPath $cachedZigExe) {
                $prevErrPref = $ErrorActionPreference
                try {
                    $ErrorActionPreference = "Continue"
                    $cachedZigVer = ((& $cachedZigExe version 2>$null) -join "").Trim()
                } finally {
                    $ErrorActionPreference = $prevErrPref
                }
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
            $zigRc = Invoke-NativeAllowStderr -FilePath $zigExe -Arguments @("build", "-Demit-lib-vt", "-Doptimize=ReleaseFast", "--prefix", $resolvedGhosttyVtPrefix)
            if ($zigRc -ne 0) { throw "zig build libghostty-vt failed with exit code $zigRc" }
        } finally {
            Pop-Location
        }
    }
}

function Write-PackagedIcons {
    param(
        [string]$TargetDir,
        [string]$SourceAssetsDir = "",
        [string]$RepoUrl = "",
        [string]$Ref = "main"
    )
    New-Item -ItemType Directory -Force -Path $TargetDir | Out-Null
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)

    $embeddedSvg = @'
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#2D2B36"/>
      <stop offset="100%" stop-color="#17161D"/>
    </linearGradient>
    <linearGradient id="forge" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#FFD300"/>
      <stop offset="55%" stop-color="#FF9800"/>
      <stop offset="100%" stop-color="#FF3D00"/>
    </linearGradient>
  </defs>
  <rect x="4" y="4" width="56" height="56" rx="14" fill="url(#bg)" stroke="url(#forge)" stroke-width="2.6"/>
  <path d="M18 30 L18 24 C18 16.27 24.27 10 32 10 C39.73 10 46 16.27 46 24 L46 47 C46 48.2 44.6 48.9 43.6 48.1 L39.8 45.1 L36.0 48.1 C35.1 48.8 33.9 48.8 33.0 48.1 L32 47.3 L31.0 48.1 C30.1 48.8 28.9 48.8 28.0 48.1 L24.2 45.1 L20.4 48.1 C19.4 48.9 18 48.2 18 47 Z"
        fill="none" stroke="url(#forge)" stroke-width="3.2" stroke-linejoin="round"/>
  <path d="M24.5 23.5 L30.5 28 L24.5 32.5" fill="none" stroke="#FFD300" stroke-width="3.0" stroke-linecap="round" stroke-linejoin="round"/>
  <line x1="33.5" y1="32.5" x2="40.0" y2="32.5" stroke="#89DDF7" stroke-width="3.0" stroke-linecap="round"/>
</svg>
'@
    $svgAppendNl = $true

    $targetSvg = Join-Path $TargetDir "ghostty-union.svg"
    $srcSvg = if (-not [string]::IsNullOrWhiteSpace($SourceAssetsDir)) { Join-Path $SourceAssetsDir "ghostty-union.svg" } else { "" }
    if (-not [string]::IsNullOrWhiteSpace($srcSvg) -and (Test-Path -LiteralPath $srcSvg) -and
        ([System.IO.Path]::GetFullPath($srcSvg) -ine [System.IO.Path]::GetFullPath($targetSvg))) {
        Copy-Item -LiteralPath $srcSvg -Destination $targetSvg -Force
    } else {
        $svgOut = if ($svgAppendNl) { $embeddedSvg + "`n" } else { $embeddedSvg }
        [System.IO.File]::WriteAllText($targetSvg, $svgOut, $utf8NoBom)
    }

    $targetIco = Join-Path $TargetDir "ghostty-union.ico"
    $srcIco = if (-not [string]::IsNullOrWhiteSpace($SourceAssetsDir)) { Join-Path $SourceAssetsDir "ghostty-union.ico" } else { "" }
    if (-not [string]::IsNullOrWhiteSpace($srcIco) -and (Test-Path -LiteralPath $srcIco)) {
        if ([System.IO.Path]::GetFullPath($srcIco) -ine [System.IO.Path]::GetFullPath($targetIco)) {
            Copy-Item -LiteralPath $srcIco -Destination $targetIco -Force
        }
    } elseif (-not (Test-Path -LiteralPath $targetIco) -and
              ($RepoUrl -match '^https://github\.com/([^/]+/[^/.]+?)(?:\.git)?/?$') -and
              (-not [string]::IsNullOrWhiteSpace($Ref))) {
        $rawIcoUrl = "https://raw.githubusercontent.com/$($Matches[1])/$Ref/assets/ghostty-union.ico"
        try {
            Invoke-WebRequest -Uri $rawIcoUrl -OutFile $targetIco -UseBasicParsing
        } catch {
            Write-WarnMsg "Could not download assets/ghostty-union.ico from $rawIcoUrl : $_"
        }
    } elseif (-not (Test-Path -LiteralPath $targetIco)) {
        Write-WarnMsg "assets/ghostty-union.ico not found; continuing without standalone .ico file."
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
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("-C", $srcDir, "fetch", "--depth", "1", "origin", $Ref)
            if ($rc -ne 0) { throw "Failed to fetch $RepoUrl ($Ref)." }
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("-C", $srcDir, "checkout", "-f", "FETCH_HEAD")
            if ($rc -ne 0) { throw "Failed to checkout FETCH_HEAD." }
        } else {
            Write-Info "Cloning $RepoUrl ($Ref) into $srcDir..."
            $rc = Invoke-NativeAllowStderr -FilePath "git" -Arguments @("clone", "--depth", "1", "--branch", $Ref, $RepoUrl, $srcDir)
            if ($rc -ne 0) { throw "Failed to clone $RepoUrl ($Ref)." }
        }
    }
}

# 7. Configure, build, and optionally test ghostty-union
$env:GHOSTTY_VT_PREFIX = $resolvedGhosttyVtPrefix
$cmakePrefixArg = "$resolvedQtPrefix;$resolvedGhosttyVtPrefix"
$shouldRunTests = ($RunTests -and -not $SkipTests)

if ($DryRun) {
    Write-Host "[dry-run] cmake -S $srcDir -B $buildDir -G `"$cmakeGenerator`" -A $vsArch -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=`"$cmakePrefixArg`""
    if ($shouldRunTests) {
        Write-Host "[dry-run] cmake --build $buildDir --config Release --clean-first --parallel"
        Write-Host "[dry-run] ctest --test-dir $buildDir -C Release --timeout 120 --output-on-failure"
    } else {
        Write-Host "[dry-run] cmake --build $buildDir --config Release --target ghostty-union --clean-first --parallel"
    }
    Write-Host "[dry-run] Install ghostty-union.exe, ghostty-union.ico, and ghostty-union.svg to $InstallDir and run windeployqt.exe"
    if (-not $NoPath) { Write-Host "[dry-run] Add $InstallDir to User PATH" }
    if (-not $SkipShortcut) { Write-Host "[dry-run] Create Start Menu shortcut for Ghostty Union (using ghostty-union.ico)" }
    return
}

$srcAssetsDir = Join-Path $srcDir "assets"
if (-not (Test-Path -LiteralPath (Join-Path $srcAssetsDir "ghostty-union.ico"))) {
    Write-Info "Seeding packaged ghostty-union.ico into source assets..."
    Write-PackagedIcons -TargetDir $srcAssetsDir -SourceAssetsDir $srcAssetsDir -RepoUrl $RepoUrl -Ref $Ref
}

Write-Info "Configuring ghostty-union ($cmakeGenerator, $vsArch)..."
$cmakeCfgRc = Invoke-NativeAllowStderr -FilePath $cmakeExe -Arguments @(
    "-S", $srcDir, "-B", $buildDir, "-G", $cmakeGenerator, "-A", $vsArch,
    "-DCMAKE_BUILD_TYPE=Release",
    "-DCMAKE_PREFIX_PATH=$cmakePrefixArg"
)
if ($cmakeCfgRc -ne 0) { throw "CMake configure failed." }

Write-Info "Building ghostty-union (Release, clean build)..."
$cmakeBuildArgs = @("--build", $buildDir, "--config", "Release")
if (-not $shouldRunTests) {
    $cmakeBuildArgs += @("--target", "ghostty-union")
}
$cmakeBuildArgs += @("--clean-first", "--parallel")
$cmakeBuildRc = Invoke-NativeAllowStderr -FilePath $cmakeExe -Arguments $cmakeBuildArgs
if ($cmakeBuildRc -ne 0) { throw "CMake build failed." }

# Prepend Qt & ghostty-vt runtime paths for ctest
$runtimeBins = @(
    (Join-Path $resolvedQtPrefix "bin"),
    (Join-Path $resolvedGhosttyVtPrefix "bin"),
    (Join-Path $resolvedGhosttyVtPrefix "lib")
)
$env:Path = (($runtimeBins | Where-Object { Test-Path -LiteralPath $_ }) -join ";") + ";" + $env:Path

if ($shouldRunTests) {
    Write-Info "Running test suite (ctest)..."
    $ctestRc = Invoke-NativeAllowStderr -FilePath "ctest" -Arguments @(
        "--test-dir", $buildDir, "-C", "Release", "--timeout", "120", "--output-on-failure"
    )
    if ($ctestRc -ne 0) { throw "ctest failed." }
} else {
    Write-Info "Skipping test suite on install (pass -RunTests to run ctest)."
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
Write-PackagedIcons -TargetDir $InstallDir -SourceAssetsDir $srcAssetsDir -RepoUrl $RepoUrl -Ref $Ref

$srcUpdateScript = Join-Path $srcDir "scripts\update.ps1"
if (Test-Path -LiteralPath $srcUpdateScript) {
    Copy-Item -LiteralPath $srcUpdateScript -Destination (Join-Path $InstallDir "update.ps1") -Force
}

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
    $deployRc = Invoke-NativeAllowStderr -FilePath $windeployqt -Arguments @(
        "--release", "--no-translations", "--no-opengl-sw", $installedExe
    )
    if ($deployRc -ne 0) {
        Write-WarnMsg "windeployqt exited with code $deployRc; verify Qt DLLs in $InstallDir."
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
    $normalizedInstallDir = Normalize-WinPath $InstallDir
    $alreadyInPath = $false
    foreach ($entry in $existingEntries) {
        if ((Normalize-WinPath $entry) -ieq $normalizedInstallDir) {
            $alreadyInPath = $true
            break
        }
    }
    if (-not $alreadyInPath) {
        $newPath = ($existingEntries + $normalizedInstallDir) -join ";"
        [Environment]::SetEnvironmentVariable("Path", $newPath, "User")
        Refresh-SessionPath
        Write-Info "Added $normalizedInstallDir to User PATH."
    } else {
        Write-Info "$normalizedInstallDir is already in User PATH."
    }
}

# 10. Create Start Menu shortcut and refresh shell icon cache
if (-not $SkipShortcut) {
    try {
        $programsDir = [Environment]::GetFolderPath("Programs")
        $shortcutPath = Join-Path $programsDir "Ghostty Union.lnk"
        $installedIcon = Join-Path $InstallDir "ghostty-union.ico"
        $iconLoc = if (Test-Path -LiteralPath $installedIcon) { "$installedIcon,0" } else { "$installedExe,0" }
        $wsh = New-Object -ComObject WScript.Shell
        $sc = $wsh.CreateShortcut($shortcutPath)
        $sc.TargetPath = $installedExe
        $sc.WorkingDirectory = $env:USERPROFILE
        $sc.Description = "Ghostty Union terminal emulator"
        $sc.IconLocation = $iconLoc
        $sc.Save()
        Write-Info "Created Start Menu shortcut: $shortcutPath"
    } catch {
        Write-WarnMsg "Could not create Start Menu shortcut: $_"
    }
}

try {
    if (-not ([System.Management.Automation.PSTypeName]'GhosttyUnionShellNotify').Type) {
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class GhosttyUnionShellNotify {
    [DllImport("shell32.dll")]
    public static extern void SHChangeNotify(int wEventId, uint uFlags, IntPtr dwItem1, IntPtr dwItem2);
}
"@
    }
    [GhosttyUnionShellNotify]::SHChangeNotify(0x08000000, 0x0000, [IntPtr]::Zero, [IntPtr]::Zero)
} catch {
    Write-WarnMsg "Could not refresh Windows icon cache: $_"
}

if (-not $DryRun) {
    try {
        $metaDir = Join-Path $env:APPDATA "ghostty-union"
        New-Item -ItemType Directory -Force -Path $metaDir | Out-Null
        $metaPath = Join-Path $metaDir "install-meta.json"
        $metaTmp = "$metaPath.tmp"
        $metaObj = [ordered]@{
            InstallDir = $InstallDir
            DepsDir = $DepsDir
            RepoUrl = $RepoUrl
            QtPrefix = $resolvedQtPrefix
            GhosttyVtPrefix = $resolvedGhosttyVtPrefix
            QtVersion = $QtVersion
        }
        $metaObj | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $metaTmp -Encoding UTF8
        Move-Item -LiteralPath $metaTmp -Destination $metaPath -Force
    } catch {
        Write-WarnMsg "Could not write install metadata: $_"
    }
}

Write-Info "Successfully installed Ghostty Union to $installedExe"

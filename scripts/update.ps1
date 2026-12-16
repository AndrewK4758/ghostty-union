<#
.SYNOPSIS
    Automated update script for Ghostty Union on Windows 10/11.
.DESCRIPTION
    Checks the installed ghostty-union.exe version against the latest GitHub Release tag,
    prompts to confirm (unless -Yes is supplied), waits for running Ghostty Union windows
    to close so Windows EXE/DLL files are unlocked, fetches the target release, and invokes
    scripts\install.ps1 to rebuild and reinstall.

    Compatible with both Windows PowerShell 5.1 and PowerShell 7+.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = "",
    [string]$DepsDir = "",
    [string]$RepoUrl = "",
    [string]$Ref = "",
    [switch]$CheckOnly,
    [switch]$Force,
    [switch]$RunTests,
    [switch]$SkipTests,
    [switch]$Yes,
    [switch]$DryRun,
    [int]$WaitPid = 0,
    [switch]$Relaunch,
    [switch]$PauseOnError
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

function Test-SafeReleaseTag {
    param([string]$Tag)
    if ([string]::IsNullOrWhiteSpace($Tag)) { return $false }
    if ($Tag.StartsWith("-") -or $Tag.Contains("..")) { return $false }
    return ($Tag -match '^v?[0-9]+\.[0-9]+\.[0-9]+([.-][0-9A-Za-z._-]+)?$')
}

function Test-SafeGitRef {
    param([string]$GitRef)
    if ([string]::IsNullOrWhiteSpace($GitRef)) { return $false }
    if ($GitRef.StartsWith("-") -or $GitRef.Contains("..")) { return $false }
    return ($GitRef -match '^[A-Za-z0-9._/-]+$')
}

function Parse-SemVer {
    param([string]$Raw)
    if ([string]::IsNullOrWhiteSpace($Raw)) { return $null }
    $s = $Raw.Trim()
    if ($s.StartsWith("v") -or $s.StartsWith("V")) {
        $s = $s.Substring(1)
    }
    $plusIdx = $s.IndexOf('+')
    if ($plusIdx -ge 0) {
        $s = $s.Substring(0, $plusIdx)
    }
    if ($s -match '^([0-9]+)\.([0-9]+)\.([0-9]+)(?:-([0-9A-Za-z.-]+))?$') {
        return [PSCustomObject]@{
            Major = [int]$Matches[1]
            Minor = [int]$Matches[2]
            Patch = [int]$Matches[3]
            Prerelease = if ($Matches.Count -ge 5 -and $null -ne $Matches[4]) { [string]$Matches[4] } else { "" }
        }
    }
    return $null
}

function Compare-SemVer {
    param(
        [string]$CandidateRaw,
        [string]$InstalledRaw
    )
    $a = Parse-SemVer -Raw $CandidateRaw
    $b = Parse-SemVer -Raw $InstalledRaw
    if ($null -eq $a -or $null -eq $b) {
        return 0
    }
    if ($a.Major -ne $b.Major) { return $(if ($a.Major -gt $b.Major) { 1 } else { -1 }) }
    if ($a.Minor -ne $b.Minor) { return $(if ($a.Minor -gt $b.Minor) { 1 } else { -1 }) }
    if ($a.Patch -ne $b.Patch) { return $(if ($a.Patch -gt $b.Patch) { 1 } else { -1 }) }

    $aPre = -not [string]::IsNullOrEmpty($a.Prerelease)
    $bPre = -not [string]::IsNullOrEmpty($b.Prerelease)
    if (-not $aPre -and -not $bPre) { return 0 }
    if (-not $aPre -and $bPre) { return 1 }
    if ($aPre -and -not $bPre) { return -1 }
    return [string]::Compare($a.Prerelease, $b.Prerelease, [System.StringComparison]::Ordinal)
}

function Get-MetaProperty {
    param(
        [object]$Obj,
        [string]$Name
    )
    if ($null -eq $Obj) { return "" }
    $prop = $Obj.PSObject.Properties[$Name]
    if ($null -eq $prop -or $null -eq $prop.Value) { return "" }
    return [string]$prop.Value
}

function Invoke-GitAllowStderr {
    param(
        [string[]]$Arguments,
        [switch]$Quiet
    )
    $null = Get-Command -Name "git" -ErrorAction Stop
    $prevErrPref = $ErrorActionPreference
    try {
        $global:LASTEXITCODE = 0
        $ErrorActionPreference = "Continue"
        if ($Quiet) {
            & git @Arguments 2>&1 | Out-Null
        } else {
            & git @Arguments 2>&1 | ForEach-Object {
                if ($_ -is [System.Management.Automation.ErrorRecord]) {
                    $msg = if ($_.Exception -and $null -ne $_.Exception.Message) { $_.Exception.Message } else { $_.ToString() }
                    if ($msg -ne "System.Management.Automation.RemoteException") { $msg }
                } else {
                    $_
                }
            } | Out-Host
        }
        return [int]$global:LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevErrPref
    }
}

function Normalize-WinPath {
    param([string]$PathValue)
    if ([string]::IsNullOrWhiteSpace($PathValue)) { return "" }
    $p = $PathValue.Trim().Replace('/', '\')
    if ($p -match '^[A-Za-z]:\\$' -or $p -eq '\\') { return $p }
    return $p.TrimEnd('\')
}

function Test-InteractiveConsole {
    try {
        if (-not [Environment]::UserInteractive) { return $false }
        if ([Console]::IsInputRedirected) { return $false }
        return $true
    } catch {
        return $false
    }
}

if (Test-InteractiveConsole) {
    try {
        if ($Host.UI -and $Host.UI.RawUI) {
            $Host.UI.RawUI.WindowTitle = "Ghostty Union Updater"
        }
    } catch {
    }
}

$logPath = ""
$transcriptStarted = $false
if (-not $CheckOnly -and -not $DryRun) {
    try {
        $logDir = if (-not [string]::IsNullOrWhiteSpace($env:APPDATA)) {
            Join-Path $env:APPDATA "ghostty-union"
        } elseif (-not [string]::IsNullOrWhiteSpace($env:TEMP)) {
            Join-Path $env:TEMP "ghostty-union"
        } else {
            ""
        }
        if (-not [string]::IsNullOrWhiteSpace($logDir)) {
            New-Item -ItemType Directory -Force -Path $logDir | Out-Null
            $logPath = Join-Path $logDir "update.log"
            Start-Transcript -Path $logPath -Force | Out-Null
            $transcriptStarted = $true
        }
    } catch {
        $transcriptStarted = $false
    }
}

try {
if ($transcriptStarted) {
    Write-Info "Update log: $logPath"
}

$metaPath = Join-Path $env:APPDATA "ghostty-union\install-meta.json"
$metaObj = $null
if (Test-Path -LiteralPath $metaPath) {
    try {
        $metaObj = Get-Content -LiteralPath $metaPath -Raw | ConvertFrom-Json
    } catch {
        Write-WarnMsg "Could not parse ${metaPath}: $_"
    }
}

if ([string]::IsNullOrWhiteSpace($InstallDir)) {
    $metaInstallDir = Get-MetaProperty -Obj $metaObj -Name "InstallDir"
    if (-not [string]::IsNullOrWhiteSpace($metaInstallDir)) {
        $InstallDir = $metaInstallDir
    } elseif ($PSScriptRoot -and (Test-Path -LiteralPath (Join-Path $PSScriptRoot "ghostty-union.exe"))) {
        $InstallDir = $PSScriptRoot
    } else {
        $InstallDir = Join-Path $env:LOCALAPPDATA "Programs\ghostty-union"
    }
}

if ([string]::IsNullOrWhiteSpace($DepsDir)) {
    $metaDepsDir = Get-MetaProperty -Obj $metaObj -Name "DepsDir"
    if (-not [string]::IsNullOrWhiteSpace($metaDepsDir)) {
        $DepsDir = $metaDepsDir
    } else {
        $DepsDir = Join-Path $env:LOCALAPPDATA "ghostty-union-deps"
    }
}

$InstallDir = Normalize-WinPath $InstallDir
$DepsDir = Normalize-WinPath $DepsDir

if ([string]::IsNullOrWhiteSpace($RepoUrl)) {
    $metaRepoUrl = Get-MetaProperty -Obj $metaObj -Name "RepoUrl"
    if (-not [string]::IsNullOrWhiteSpace($metaRepoUrl)) {
        $RepoUrl = $metaRepoUrl
    } else {
        $RepoUrl = "https://github.com/AndrewK4758/ghostty-union.git"
    }
}

$qtPrefixMeta = Get-MetaProperty -Obj $metaObj -Name "QtPrefix"
$vtPrefixMeta = Get-MetaProperty -Obj $metaObj -Name "GhosttyVtPrefix"
$qtVersionMeta = Get-MetaProperty -Obj $metaObj -Name "QtVersion"

$installedExe = Join-Path $InstallDir "ghostty-union.exe"
$installedVer = "0.0.0"
if (Test-Path -LiteralPath $installedExe) {
    $prevErrPref = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        $rawVer = (& $installedExe --version 2>$null | Out-String).Trim()
        if ($rawVer -match '([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)') {
            $installedVer = $Matches[1]
        }
    } catch {
        $installedVer = "0.0.0"
    } finally {
        $ErrorActionPreference = $prevErrPref
    }
}

$usedExplicitRef = -not [string]::IsNullOrWhiteSpace($Ref)
if ($usedExplicitRef) {
    if (-not (Test-SafeGitRef -GitRef $Ref)) {
        throw "Invalid -Ref value: $Ref"
    }
    $targetTag = $Ref.Trim()
} else {
    $apiUrl = $env:GHOSTTY_UNION_UPDATE_API_URL
    if ([string]::IsNullOrWhiteSpace($apiUrl)) {
        $slug = $RepoUrl -replace '^(https?://[^/]+/|ssh://[^/]+/|git@[^:]+:)', '' -replace '\.git$', '' -replace '/+$', ''
        if ($slug -match '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$') {
            $apiUrl = "https://api.github.com/repos/$slug/releases/latest"
        } else {
            $apiUrl = "https://api.github.com/repos/AndrewK4758/ghostty-union/releases/latest"
        }
    }

    $headers = @{
        "Accept" = "application/vnd.github+json"
        "User-Agent" = "ghostty-union-updater"
    }
    if (-not [string]::IsNullOrWhiteSpace($env:GITHUB_TOKEN)) {
        $headers["Authorization"] = "Bearer $($env:GITHUB_TOKEN.Trim())"
    }

    $release = Invoke-RestMethod -Uri $apiUrl -Headers $headers -TimeoutSec 20
    if ($null -eq $release) {
        throw "Empty response from $apiUrl"
    }
    $isDraft = ($release.PSObject.Properties['draft'] -and [bool]$release.draft)
    $isPre = ($release.PSObject.Properties['prerelease'] -and [bool]$release.prerelease)
    if ($isDraft -or $isPre) {
        throw "Latest release returned by $apiUrl is draft or prerelease."
    }
    $targetTag = (Get-MetaProperty -Obj $release -Name "tag_name").Trim()
    if (-not (Test-SafeReleaseTag -Tag $targetTag)) {
        throw "Rejected unsafe release tag from API: $targetTag"
    }
}

if (-not $usedExplicitRef -and -not $Force) {
    if ((Compare-SemVer -CandidateRaw $targetTag -InstalledRaw $installedVer) -le 0) {
        Write-Info "Already up to date (installed: $installedVer, latest: $targetTag)."
        exit 0
    }
}

if ($CheckOnly) {
    Write-Info "Update available: $installedVer -> $targetTag"
    exit 10
}

if (-not $Yes) {
    $reply = Read-Host "[ghostty-union] New Ghostty Union release $targetTag is available (installed: $installedVer). Update now? [y/N]"
    if ($reply -notmatch '^(y|yes)$') {
        Write-Info "Update cancelled."
        exit 0
    }
}

if (-not $DryRun) {
    Write-Info "Updating Ghostty Union ($installedVer -> $targetTag) in $InstallDir..."
    if ($WaitPid -gt 0) {
        Write-Info "Waiting for Ghostty Union (PID $WaitPid) to exit..."
        $deadline = (Get-Date).AddSeconds(30)
        while ((Get-Date) -lt $deadline) {
            $proc = Get-Process -Id $WaitPid -ErrorAction SilentlyContinue
            if ($null -eq $proc) {
                break
            }
            Start-Sleep -Milliseconds 250
        }
    }

    $deadlineAll = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadlineAll) {
        $running = @(Get-Process -Name "ghostty-union" -ErrorAction SilentlyContinue)
        if ($running.Count -eq 0) {
            break
        }
        Start-Sleep -Milliseconds 250
    }

    $allowInteractiveClosePrompt = ((-not $Yes) -or $PauseOnError) -and (Test-InteractiveConsole)
    while ($true) {
        $stillRunning = @(Get-Process -Name "ghostty-union" -ErrorAction SilentlyContinue)
        if ($stillRunning.Count -eq 0) {
            break
        }
        $pids = ($stillRunning | Select-Object -ExpandProperty Id) -join ', '
        if (-not $allowInteractiveClosePrompt) {
            throw "ghostty-union.exe is still running (PID: $pids). Close all Ghostty Union windows before updating."
        }
        Write-WarnMsg "ghostty-union.exe is currently running (PID: $pids) and locks files in $InstallDir."
        $null = Read-Host "Please close all other Ghostty Union windows, then press Enter to continue (or Ctrl+C to cancel)"
    }
}

$srcDir = Join-Path $DepsDir "src\ghostty-union"
if ($DryRun) {
    Write-Info "[dry-run] Target release: $targetTag (installed: $installedVer, installDir: $InstallDir)"
    Write-Host "[dry-run] Fetch/clone $RepoUrl ($targetTag) into $srcDir"
} else {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $srcDir) | Out-Null
    if (Test-Path -LiteralPath (Join-Path $srcDir ".git")) {
        Write-Info "Fetching Ghostty Union $targetTag in $srcDir..."
        $fetchRc = Invoke-GitAllowStderr -Arguments @("-C", $srcDir, "fetch", "--depth", "1", "origin", "refs/tags/$targetTag") -Quiet
        if ($fetchRc -ne 0) {
            $fetchRc = Invoke-GitAllowStderr -Arguments @("-C", $srcDir, "fetch", "--depth", "1", "origin", $targetTag)
            if ($fetchRc -ne 0) { throw "Failed to fetch $targetTag from $RepoUrl." }
        }
        $checkoutRc = Invoke-GitAllowStderr -Arguments @("-C", $srcDir, "checkout", "-f", "FETCH_HEAD")
        if ($checkoutRc -ne 0) { throw "Failed to checkout FETCH_HEAD for $targetTag." }
    } else {
        Write-Info "Cloning Ghostty Union ($targetTag) into $srcDir..."
        $cloneRc = Invoke-GitAllowStderr -Arguments @("clone", "--depth", "1", "--branch", $targetTag, $RepoUrl, $srcDir)
        if ($cloneRc -ne 0) { throw "Failed to clone $RepoUrl ($targetTag)." }
    }
}

$installerPath = Join-Path $srcDir "scripts\install.ps1"
if ($DryRun) {
    Write-Host "[dry-run] & $installerPath -InstallDir `"$InstallDir`" -DepsDir `"$DepsDir`" -RepoUrl `"$RepoUrl`" -Ref `"$targetTag`""
    exit 0
}
if (-not (Test-Path -LiteralPath $installerPath)) {
    throw "Installer script not found at $installerPath"
}

$installParams = @{
    InstallDir = $InstallDir
    DepsDir = $DepsDir
    RepoUrl = $RepoUrl
    Ref = $targetTag
}
if (-not [string]::IsNullOrWhiteSpace($qtPrefixMeta)) {
    $installParams["QtPrefix"] = $qtPrefixMeta
}
if (-not [string]::IsNullOrWhiteSpace($vtPrefixMeta)) {
    $installParams["GhosttyVtPrefix"] = $vtPrefixMeta
}
if (-not [string]::IsNullOrWhiteSpace($qtVersionMeta)) {
    $installParams["QtVersion"] = $qtVersionMeta
}
if ($RunTests -and -not $SkipTests) {
    $installParams["RunTests"] = $true
} elseif ($SkipTests) {
    $installParams["SkipTests"] = $true
}

Write-Info "Running Windows installer for $targetTag..."
& $installerPath @installParams

if (Test-Path -LiteralPath $installedExe) {
    $prevErrPref = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        $newVer = (& $installedExe --version 2>$null | Out-String).Trim()
        if (-not [string]::IsNullOrWhiteSpace($newVer)) {
            Write-Info "Update complete ($newVer)."
        }
    } catch {
    } finally {
        $ErrorActionPreference = $prevErrPref
    }
}

if ($Relaunch -and (Test-Path -LiteralPath $installedExe)) {
    Write-Info "Relaunching Ghostty Union..."
    $relaunchWorkDir = if (-not [string]::IsNullOrWhiteSpace($env:USERPROFILE) -and (Test-Path -LiteralPath $env:USERPROFILE)) {
        $env:USERPROFILE
    } else {
        $InstallDir
    }
    Start-Process -FilePath $installedExe -WorkingDirectory $relaunchWorkDir
}
} catch {
    $errMsg = $_.Exception.Message
    Write-Host ""
    Write-Host "[ghostty-union] ERROR: $errMsg" -ForegroundColor Red
    if ($_.ScriptStackTrace) {
        Write-Host $_.ScriptStackTrace -ForegroundColor DarkGray
    }
    if ($transcriptStarted) {
        try { Stop-Transcript | Out-Null } catch {}
        $transcriptStarted = $false
        Write-Host "[ghostty-union] Full update log saved to: $logPath" -ForegroundColor Yellow
    }
    if ($PauseOnError -and (Test-InteractiveConsole)) {
        Write-Host ""
        try {
            $null = Read-Host "Update failed. Press Enter to close this window"
        } catch {
        }
    }
    exit 1
} finally {
    if ($transcriptStarted) {
        try { Stop-Transcript | Out-Null } catch {}
        $transcriptStarted = $false
    }
}

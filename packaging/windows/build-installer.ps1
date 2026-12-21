<#
.SYNOPSIS
    Build, stage, verify, and package Ghostty Union into a PerMachine Inno Setup installer.
.DESCRIPTION
    Supports split CI execution so SignPath Foundation can sign the inner ghostty-union.exe
    (and dynamic *ghostty-vt*.dll if present) before ISCC compiles the outer setup .exe, and
    then sign the outer setup .exe prior to winget manifest hashing.
#>
[CmdletBinding()]
param(
    [string]$SourceDir = "",
    [string]$OutputDir = "",
    [string]$Version = "",
    [string]$EnvFile = "",
    [string]$QtPrefix = "",
    [string]$CacheDir = "",
    [string]$StageDir = "",
    [switch]$StageOnly,
    [switch]$PackageOnly,
    [switch]$InnerSignedVerified,
    [switch]$EvaluateSigningGate,
    [string]$VerifySignedFile = "",
    [ValidateSet("config", "inner", "outer")][string]$SigningStage = "config",
    [switch]$SkipTests
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-SigningGate {
    param([string]$State, [string]$Stage, [string]$Detail = "")
    $seamType = if ($State -eq "fail_closed_error") { "UNSOUND_CONDITION" } else { "RULE_DIVERGENCE" }
    $msg = "seam_type=$seamType release.windows.signing_gate state=$State stage=$Stage"
    if (-not [string]::IsNullOrWhiteSpace($Detail)) { $msg += " $Detail" }
    if ($State -eq "fail_closed_error") {
        [Console]::Error.WriteLine($msg)
    } else {
        Write-Host $msg
    }
}

function Fail-Validation {
    param([string]$Reason, [string]$Message)
    [Console]::Error.WriteLine("seam_type=BOUNDARY_FAULT release.windows.installer_validation_failed reason=${Reason}: $Message")
    exit 1
}

function Test-SigningGate {
    $raw = if ($null -eq $env:SIGNPATH_ENABLED) { "" } else { $env:SIGNPATH_ENABLED.Trim().ToLowerInvariant() }
    if ($raw -eq "" -or $raw -eq "false") {
        Write-SigningGate -State "unsigned_disabled" -Stage "config" -Detail "reason=signpath_not_enabled"
        return $false
    }
    if ($raw -ne "true") {
        Write-SigningGate -State "fail_closed_error" -Stage "config" -Detail "reason=invalid_signpath_enabled_value"
        exit 1
    }
    $missing = @()
    foreach ($name in @("SIGNPATH_API_TOKEN", "SIGNPATH_ORG_ID", "SIGNPATH_PROJECT_SLUG", "SIGNPATH_SIGNING_POLICY_SLUG")) {
        $val = [Environment]::GetEnvironmentVariable($name)
        if ([string]::IsNullOrWhiteSpace($val)) { $missing += $name }
    }
    if ($missing.Count -gt 0) {
        Write-SigningGate -State "fail_closed_error" -Stage "config" -Detail ("reason=missing_inputs missing=" + ($missing -join ","))
        exit 1
    }
    Write-SigningGate -State "signed_verified" -Stage "config" -Detail "reason=inputs_present"
    return $true
}

if ($EvaluateSigningGate) {
    $enabled = Test-SigningGate
    if (-not [string]::IsNullOrWhiteSpace($env:GITHUB_OUTPUT)) {
        $boolStr = if ($enabled) { "true" } else { "false" }
        Add-Content -LiteralPath $env:GITHUB_OUTPUT -Value "enabled=$boolStr"
    }
    exit 0
}

if (-not [string]::IsNullOrWhiteSpace($VerifySignedFile)) {
    if (-not (Test-Path -LiteralPath $VerifySignedFile)) {
        Write-SigningGate -State "fail_closed_error" -Stage $SigningStage -Detail "reason=signed_file_missing"
        exit 1
    }
    $sig = Get-AuthenticodeSignature -LiteralPath $VerifySignedFile
    if ($sig.Status -ne "Valid") {
        Write-SigningGate -State "fail_closed_error" -Stage $SigningStage -Detail "reason=authenticode_status_$($sig.Status)"
        exit 1
    }
    Write-SigningGate -State "signed_verified" -Stage $SigningStage
    exit 0
}

if ([string]::IsNullOrWhiteSpace($SourceDir) -or [string]::IsNullOrWhiteSpace($Version)) {
    [Console]::Error.WriteLine("Error: -SourceDir and -Version are required.")
    exit 2
}
$Version = $Version.TrimStart('v')
if ($Version -notmatch '\A[0-9]+\.[0-9]+\.[0-9]+\z') {
    [Console]::Error.WriteLine("Error: Invalid -Version '$Version' (expected X.Y.Z).")
    exit 2
}

$SourceDir = (Resolve-Path -LiteralPath $SourceDir).Path
if ([string]::IsNullOrWhiteSpace($OutputDir)) { $OutputDir = Join-Path $SourceDir "dist-windows" }
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path
if ([string]::IsNullOrWhiteSpace($StageDir)) { $StageDir = Join-Path $OutputDir "stage" }

if ($PackageOnly) {
    $signEnabled = Test-SigningGate
    if ($signEnabled -and -not $InnerSignedVerified) {
        Write-SigningGate -State "fail_closed_error" -Stage "inner" -Detail "reason=inner_signing_not_verified"
        exit 1
    }
    if (-not (Test-Path -LiteralPath (Join-Path $StageDir "ghostty-union.exe"))) {
        Fail-Validation -Reason "iscc_failed" -Message "Staged ghostty-union.exe missing in $StageDir"
    }
    $iscc = Get-Command iscc.exe -ErrorAction SilentlyContinue
    if (-not $iscc) {
        $cand = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
        if (Test-Path -LiteralPath $cand) { $iscc = @{ Source = $cand } }
    }
    if (-not $iscc) { Fail-Validation -Reason "iscc_failed" -Message "Inno Setup 6 (ISCC.exe) not found." }
    $issPath = Join-Path $SourceDir "packaging\windows\ghostty-union.iss"
    & $iscc.Source "/DAppVersion=$Version" "/DSourceDir=$SourceDir" "/DStageDir=$StageDir" "/DOutputDir=$OutputDir" $issPath
    if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "iscc_failed" -Message "ISCC exited with code $LASTEXITCODE" }
    $setupExe = Join-Path $OutputDir "ghostty-union-$Version-windows-x64-setup.exe"
    if (-not (Test-Path -LiteralPath $setupExe)) { Fail-Validation -Reason "iscc_failed" -Message "Expected installer not produced: $setupExe" }
    Write-Host "[windows] Built $setupExe"
    exit 0
}

if (-not $StageOnly) {
    $signEnabled = Test-SigningGate
    if ($signEnabled) {
        Write-SigningGate -State "fail_closed_error" -Stage "config" -Detail "reason=standalone_cannot_sign"
        exit 1
    }
}

if ([string]::IsNullOrWhiteSpace($EnvFile)) { $EnvFile = Join-Path $SourceDir "packaging\libghostty-vt.env" }
if (-not (Test-Path -LiteralPath $EnvFile)) { Fail-Validation -Reason "pin_missing" -Message "Pin file not found: $EnvFile" }
$pins = @{}
foreach ($line in Get-Content -LiteralPath $EnvFile) {
    if ($line -match '^\s*([A-Z0-9_]+)="([^"]*)"\s*$') { $pins[$Matches[1]] = $Matches[2] }
}
foreach ($k in @("GHOSTTY_COMMIT_SHA", "LIBGHOSTTY_VT_VERSION", "ZIG_VERSION", "ZIG_X86_64_WINDOWS_URL", "ZIG_X86_64_WINDOWS_SHA256")) {
    if (-not $pins.ContainsKey($k) -or [string]::IsNullOrWhiteSpace($pins[$k])) {
        Fail-Validation -Reason "pin_missing" -Message "Required pin $k missing in $EnvFile"
    }
}

if ([string]::IsNullOrWhiteSpace($CacheDir)) { $CacheDir = Join-Path $env:LOCALAPPDATA "ghostty-union-win-cache" }
New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null

# 1. Fetch and SHA-256 verify official Zig zip.
$zigZip = Join-Path $CacheDir "zig-x86_64-windows-$($pins['ZIG_VERSION']).zip"
$zigDir = Join-Path $CacheDir "zig-$($pins['ZIG_VERSION'])"
if (-not (Test-Path -LiteralPath $zigZip)) {
    Invoke-WebRequest -Uri $pins['ZIG_X86_64_WINDOWS_URL'] -OutFile "$zigZip.tmp" -UseBasicParsing
    Move-Item -LiteralPath "$zigZip.tmp" -Destination $zigZip -Force
}
$actualZigSha = (Get-FileHash -LiteralPath $zigZip -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualZigSha -ne $pins['ZIG_X86_64_WINDOWS_SHA256'].ToLowerInvariant()) {
    Remove-Item -LiteralPath $zigZip -Force -ErrorAction SilentlyContinue
    Fail-Validation -Reason "hash_mismatch" -Message "Zig SHA-256 mismatch: expected $($pins['ZIG_X86_64_WINDOWS_SHA256']), got $actualZigSha"
}
$zigExe = Join-Path $zigDir "zig.exe"
if (-not (Test-Path -LiteralPath $zigExe)) {
    $zigTmp = Join-Path $CacheDir "zig-extract-$($pins['ZIG_VERSION'])"
    if (Test-Path -LiteralPath $zigTmp) { Remove-Item -LiteralPath $zigTmp -Recurse -Force }
    if (Test-Path -LiteralPath $zigDir) { Remove-Item -LiteralPath $zigDir -Recurse -Force }
    Expand-Archive -LiteralPath $zigZip -DestinationPath $zigTmp -Force
    $inner = Get-ChildItem -LiteralPath $zigTmp -Directory | Select-Object -First 1
    if ($inner -and (Test-Path (Join-Path $inner.FullName "zig.exe"))) {
        Move-Item -LiteralPath $inner.FullName -Destination $zigDir
        Remove-Item -LiteralPath $zigTmp -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Move-Item -LiteralPath $zigTmp -Destination $zigDir
    }
}

# 2. Fetch pinned ghostty-org/ghostty commit and build libghostty-vt.
$vtPrefix = Join-Path $CacheDir "libghostty-vt-$($pins['GHOSTTY_COMMIT_SHA'].Substring(0,12))-$($pins['LIBGHOSTTY_VT_VERSION'])-nosimd"
$vtLibDir = Join-Path $vtPrefix "lib"
if (-not (Test-Path -LiteralPath (Join-Path $vtPrefix "include\ghostty\vt.h"))) {
    $ghosttySrc = Join-Path $CacheDir "ghostty-$($pins['GHOSTTY_COMMIT_SHA'].Substring(0,12))"
    if (Test-Path -LiteralPath $ghosttySrc) { Remove-Item -LiteralPath $ghosttySrc -Recurse -Force }
    git init -q $ghosttySrc
    git -C $ghosttySrc remote add origin https://github.com/ghostty-org/ghostty.git
    git -C $ghosttySrc fetch --depth 1 origin $pins['GHOSTTY_COMMIT_SHA']
    if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "pin_missing" -Message "Failed to fetch ghostty commit." }
    git -C $ghosttySrc checkout -q --detach FETCH_HEAD
    $actualCommit = (git -C $ghosttySrc rev-parse HEAD).Trim()
    if ($actualCommit -ne $pins['GHOSTTY_COMMIT_SHA']) {
        Fail-Validation -Reason "hash_mismatch" -Message "ghostty commit mismatch: expected $($pins['GHOSTTY_COMMIT_SHA']), got $actualCommit"
    }
    Push-Location $ghosttySrc
    try {
        & $zigExe build -Demit-lib-vt -Doptimize=ReleaseFast -Dcpu=baseline -Dsimd=false "-Dlib-version-string=$($pins['LIBGHOSTTY_VT_VERSION'])" --prefix $vtPrefix
        if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "missing_vt_dll" -Message "zig build libghostty-vt failed." }
    } finally { Pop-Location }
}

# 3. Build ghostty-union (packaged winget mode) and stage flat layout.
if ([string]::IsNullOrWhiteSpace($QtPrefix)) { $QtPrefix = $env:QT_ROOT_DIR }
if ([string]::IsNullOrWhiteSpace($QtPrefix)) { Fail-Validation -Reason "windeployqt_failed" -Message "Qt6 prefix not provided (-QtPrefix or QT_ROOT_DIR)." }

$buildDir = Join-Path $OutputDir "build"
$prefixPath = "$QtPrefix;$vtPrefix"
cmake -S $SourceDir -B $buildDir -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$prefixPath" `
    -DGHOSTTY_UNION_PACKAGED=ON -DGHOSTTY_UNION_PACKAGE_MANAGER=winget
if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "iscc_failed" -Message "CMake configure failed." }
cmake --build $buildDir --config Release --parallel
if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "iscc_failed" -Message "CMake build failed." }

if (-not $SkipTests) {
    $env:Path = "$(Join-Path $QtPrefix 'bin');$(Join-Path $vtPrefix 'bin');$vtLibDir;$env:Path"
    ctest --test-dir $buildDir -C Release --timeout 120 --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        $failedLog = Join-Path $buildDir "Testing\Temporary\LastTestsFailed.log"
        $failedNames = @()
        if (Test-Path -LiteralPath $failedLog) {
            foreach ($line in (Get-Content -LiteralPath $failedLog)) {
                if ($line -match '^\d+:(.+)$') { $failedNames += $Matches[1].Trim() }
            }
        }
        $repDir = Join-Path $OutputDir "ctest-fail-reports"
        New-Item -ItemType Directory -Force -Path $repDir | Out-Null
        $oldQpa = $env:QT_QPA_PLATFORM
        $oldNoUpd = $env:GHOSTTY_UNION_NO_UPDATE_CHECK
        $env:QT_QPA_PLATFORM = "offscreen"
        $env:GHOSTTY_UNION_NO_UPDATE_CHECK = "1"
        foreach ($tName in $failedNames) {
            $exeBase = if ($tName -eq "ghostty_union_smoke") { "ghostty-union-tests" } else { $tName.Replace('_', '-') }
            $exePath = Join-Path $buildDir "Release\$exeBase.exe"
            if (-not (Test-Path -LiteralPath $exePath)) { continue }
            $outFile = Join-Path $repDir "$exeBase.txt"
            & $exePath -o "$outFile,txt"
            Write-Host "=== FAILED QTTEST REPORT: $tName ($exeBase.exe) ==="
            if (Test-Path -LiteralPath $outFile) { Get-Content -LiteralPath $outFile }
        }
        $env:QT_QPA_PLATFORM = $oldQpa
        $env:GHOSTTY_UNION_NO_UPDATE_CHECK = $oldNoUpd
        Fail-Validation -Reason "iscc_failed" -Message "ctest failed."
    }
}

if (Test-Path -LiteralPath $StageDir) { Remove-Item -LiteralPath $StageDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $StageDir | Out-Null
$builtExe = Join-Path $buildDir "Release\ghostty-union.exe"
if (-not (Test-Path -LiteralPath $builtExe)) { $builtExe = Join-Path $buildDir "ghostty-union.exe" }
if (-not (Test-Path -LiteralPath $builtExe)) { Fail-Validation -Reason "iscc_failed" -Message "ghostty-union.exe not found under $buildDir" }

$stagedExe = Join-Path $StageDir "ghostty-union.exe"
Copy-Item -LiteralPath $builtExe -Destination $stagedExe -Force
Copy-Item -LiteralPath (Join-Path $SourceDir "assets\ghostty-union.ico") -Destination (Join-Path $StageDir "ghostty-union.ico") -Force
Copy-Item -LiteralPath (Join-Path $SourceDir "assets\ghostty-union.svg") -Destination (Join-Path $StageDir "ghostty-union.svg") -Force

# Check PE imports for dynamic libghostty-vt DLL requirement.
$dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
if (-not $dumpbin) { Fail-Validation -Reason "missing_vt_dll" -Message "dumpbin.exe not found (initialize MSVC dev env)." }
$depsOut = (& $dumpbin.Source /dependents $stagedExe | Out-String)
if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "missing_vt_dll" -Message "dumpbin /dependents exited with code $LASTEXITCODE" }
if ($depsOut -match '(?i)ghostty-vt[^\s]*\.dll') {
    $vtDlls = @(
        Get-ChildItem -LiteralPath (Join-Path $vtPrefix "bin") -Filter "*ghostty-vt*.dll" -ErrorAction SilentlyContinue
        Get-ChildItem -LiteralPath $vtLibDir -Filter "*ghostty-vt*.dll" -ErrorAction SilentlyContinue
    )
    if ($vtDlls.Count -eq 0) {
        Fail-Validation -Reason "missing_vt_dll" -Message "ghostty-union.exe imports libghostty-vt DLL, but none found under $vtPrefix"
    }
    foreach ($dll in $vtDlls) { Copy-Item -LiteralPath $dll.FullName -Destination (Join-Path $StageDir $dll.Name) -Force }
}

$windeployqt = Join-Path $QtPrefix "bin\windeployqt.exe"
if (-not (Test-Path -LiteralPath $windeployqt)) { Fail-Validation -Reason "windeployqt_failed" -Message "windeployqt.exe not found at $windeployqt" }
& $windeployqt --release --no-translations --no-opengl-sw $stagedExe
if ($LASTEXITCODE -ne 0) { Fail-Validation -Reason "windeployqt_failed" -Message "windeployqt exited with code $LASTEXITCODE" }

# Assert packaged layout hygiene (no update.ps1, no install-meta.json).
if (Test-Path -LiteralPath (Join-Path $StageDir "update.ps1")) { Fail-Validation -Reason "iscc_failed" -Message "Packaged stage unexpectedly contains update.ps1" }
if (-not [string]::IsNullOrWhiteSpace($env:APPDATA) -and (Test-Path -LiteralPath (Join-Path $env:APPDATA "ghostty-union\install-meta.json"))) {
    Write-Host "[windows] Note: pre-existing user install-meta.json detected (not written by packaged build)."
}

# Redirect stdout because WIN32_EXECUTABLE detaches console handles.
$verFile = Join-Path $OutputDir "version-check.txt"
$proc = Start-Process -FilePath $stagedExe -ArgumentList "--version" -RedirectStandardOutput $verFile -Wait -PassThru -NoNewWindow
$rawVer = if (Test-Path -LiteralPath $verFile) { Get-Content -LiteralPath $verFile -Raw } else { $null }
$verText = if ($null -eq $rawVer) { "" } else { $rawVer.Trim() }
if ($proc.ExitCode -ne 0 -or $verText -notmatch [regex]::Escape($Version)) {
    Fail-Validation -Reason "iscc_failed" -Message "Smoke --version failed (exit=$($proc.ExitCode), out='$verText')"
}
Write-Host "[windows] Staged flat layout verified ($verText) at $StageDir"
if ($StageOnly) { exit 0 }

& $MyInvocation.MyCommand.Path -SourceDir $SourceDir -OutputDir $OutputDir -Version $Version -StageDir $StageDir -PackageOnly
exit $LASTEXITCODE

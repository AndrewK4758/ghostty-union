<#
.SYNOPSIS
    Generate multi-file winget manifests (schema 1.28.0) from a finalized Windows installer.
.DESCRIPTION
    Computes InstallerSha256 strictly from the final (post-signing) setup .exe so winget
    hash validation always matches the published GitHub Release asset and SHA256SUMS.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InstallerPath,
    [Parameter(Mandatory = $true)][string]$OutputDir,
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$InstallerUrl,
    [switch]$Validate
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Fail-Manifest {
    param([string]$Reason, [string]$Message)
    [Console]::Error.WriteLine("seam_type=BOUNDARY_FAULT release.windows.installer_validation_failed reason=${Reason}: $Message")
    exit 1
}

$Version = $Version.TrimStart('v')
if ($Version -notmatch '\A[0-9]+\.[0-9]+\.[0-9]+\z') {
    [Console]::Error.WriteLine("Error: Invalid -Version '$Version' (expected X.Y.Z).")
    exit 2
}
if ($InstallerUrl -notmatch '\Ahttps://[A-Za-z0-9._~:/?&=%+-]+\z') {
    [Console]::Error.WriteLine("Error: -InstallerUrl must be a valid https:// URL without quotes, #, or whitespace (got '$InstallerUrl').")
    exit 2
}
if (-not (Test-Path -LiteralPath $InstallerPath)) {
    Fail-Manifest -Reason "hash_mismatch" -Message "Installer file not found: $InstallerPath"
}

New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path -LiteralPath $OutputDir).Path
$InstallerPath = (Resolve-Path -LiteralPath $InstallerPath).Path
$sha256 = (Get-FileHash -LiteralPath $InstallerPath -Algorithm SHA256).Hash.ToUpperInvariant()

$pkgId = "AndrewK4758.GhosttyUnion"
$productCode = "{7B4F8D2E-5C3A-4E91-9A6B-1F8E2C4D7A39}_is1"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$versionYaml = @"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.version.1.28.0.schema.json
# Created using Ghostty Union release automation
PackageIdentifier: $pkgId
PackageVersion: $Version
DefaultLocale: en-US
ManifestType: version
ManifestVersion: 1.28.0
"@

$installerYaml = @"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.installer.1.28.0.schema.json
# Created using Ghostty Union release automation
PackageIdentifier: $pkgId
PackageVersion: $Version
Platform:
  - Windows.Desktop
MinimumOSVersion: 10.0.17763.0
InstallerType: inno
Scope: machine
InstallModes:
  - interactive
  - silent
  - silentWithProgress
UpgradeBehavior: install
ProductCode: '$productCode'
AppsAndFeaturesEntries:
  - DisplayName: Ghostty Union
    Publisher: AndrewK4758
    ProductCode: '$productCode'
    InstallerType: inno
Installers:
  - Architecture: x64
    InstallerUrl: $InstallerUrl
    InstallerSha256: $sha256
    ElevationRequirement: elevatesSelf
ManifestType: installer
ManifestVersion: 1.28.0
"@

$localeYaml = @"
# yaml-language-server: `$schema=https://aka.ms/winget-manifest.defaultLocale.1.28.0.schema.json
# Created using Ghostty Union release automation
PackageIdentifier: $pkgId
PackageVersion: $Version
PackageLocale: en-US
Publisher: AndrewK4758
PublisherUrl: https://github.com/AndrewK4758/ghostty-union
PublisherSupportUrl: https://github.com/AndrewK4758/ghostty-union/issues
PackageName: Ghostty Union
PackageUrl: https://github.com/AndrewK4758/ghostty-union
License: MIT
LicenseUrl: https://github.com/AndrewK4758/ghostty-union/blob/main/LICENSE
ShortDescription: Native Qt6 terminal emulator powered by libghostty-vt
Description: Ghostty Union is a native Qt6 Widgets terminal emulator powered by libghostty-vt, featuring Solar Forge styling, dynamic nested split panes, session restoration, and a live system telemetry cockpit bar.
Tags:
  - terminal
  - emulator
  - qt6
  - ghostty
  - console
ReleaseNotesUrl: https://github.com/AndrewK4758/ghostty-union/releases/tag/v$Version
ManifestType: defaultLocale
ManifestVersion: 1.28.0
"@

if ($installerYaml -match "(?m)^\s*DisplayVersion:\s*$([regex]::Escape($Version))\s*$") {
    Fail-Manifest -Reason "redundant_display_version" -Message "AppsAndFeaturesEntries.DisplayVersion must not duplicate PackageVersion ($Version)."
}

[IO.File]::WriteAllText((Join-Path $OutputDir "$pkgId.yaml"), $versionYaml + "`n", $utf8NoBom)
[IO.File]::WriteAllText((Join-Path $OutputDir "$pkgId.installer.yaml"), $installerYaml + "`n", $utf8NoBom)
[IO.File]::WriteAllText((Join-Path $OutputDir "$pkgId.locale.en-US.yaml"), $localeYaml + "`n", $utf8NoBom)

if ($Validate) {
    $winget = Get-Command winget.exe -ErrorAction SilentlyContinue
    if (-not $winget) {
        Fail-Manifest -Reason "winget_validate_failed" -Message "winget.exe not found on runner."
    }
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $validateOutput = (& $winget.Source validate --manifest $OutputDir 2>&1 | Out-String)
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
    }
    if (-not [string]::IsNullOrWhiteSpace($validateOutput)) {
        Write-Host $validateOutput.TrimEnd()
    }
    if ($exitCode -eq -1978335192) {
        # 0x8A150038 (APPINSTALLER_CLI_ERROR_MANIFEST_VALIDATION_WARNING):
        # Fail-closed: allow ONLY when validation succeeded and every warning is strictly
        # the older-runner schema-header-URL regex warning for schema 1.28.0.
        $lines = $validateOutput -split "\r?\n"
        $hasSuccessHeader = @($lines | Where-Object {
            $_ -match '^\s*Manifest validation succeeded with warnings\.\s*$'
        }).Count -gt 0
        $warningLines = @($lines | Where-Object { $_ -match '^\s*Manifest Warning:' })
        $unexpectedWarnings = @($warningLines | Where-Object {
            $_ -notmatch 'The schema header URL does not match the expected pattern\..*winget-manifest\.(version|installer|defaultLocale)\.1\.28\.0\.schema\.json'
        })
        if ($hasSuccessHeader -and $warningLines.Count -gt 0 -and $unexpectedWarnings.Count -eq 0) {
            $global:LASTEXITCODE = 0
            Write-Host "[winget] Validation succeeded (accepted known runner schema-header URL warning for 1.28.0)."
        } else {
            Fail-Manifest -Reason "winget_validate_failed" -Message "winget validate returned unexpected warnings (exit code $exitCode)"
        }
    } elseif ($exitCode -ne 0) {
        Fail-Manifest -Reason "winget_validate_failed" -Message "winget validate failed with exit code $exitCode"
    }
}

Write-Host "[winget] Generated manifests in $OutputDir (SHA256=$sha256)"
exit 0

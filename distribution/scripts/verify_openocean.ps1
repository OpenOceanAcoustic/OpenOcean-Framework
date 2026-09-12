[CmdletBinding()]
param(
    [string]$ReleaseRoot = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($ReleaseRoot)) {
    $ReleaseRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
}
$ReleaseRoot = [System.IO.Path]::GetFullPath($ReleaseRoot)
$manifestPath = Join-Path $ReleaseRoot 'release-manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
    throw "Release manifest is missing: $manifestPath"
}
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
if ($manifest.format -ne 'openocean.release_manifest' -or
    $manifest.format_version -ne 1) {
    throw 'Unsupported OpenOcean release manifest.'
}

$expectedPaths = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
foreach ($entry in $manifest.files) {
    $relative = [string]$entry.path
    if (-not $expectedPaths.Add($relative)) {
        throw "Duplicate manifest path: $relative"
    }
    $path = Join-Path $ReleaseRoot $relative.Replace('/', '\')
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Manifest file is missing: $relative"
    }
    $file = Get-Item -LiteralPath $path
    if ($file.Length -ne [int64]$entry.bytes) {
        throw "Manifest size mismatch: $relative"
    }
    $actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
    if ($actualHash -ne ([string]$entry.sha256).ToLowerInvariant()) {
        throw "Manifest digest mismatch: $relative"
    }
}

$actualFiles = @(Get-ChildItem -LiteralPath $ReleaseRoot -Recurse -File |
    Where-Object {
        $_.FullName -ne $manifestPath -and
        -not $_.FullName.StartsWith((Join-Path $ReleaseRoot 'workspace') + '\',
            [System.StringComparison]::OrdinalIgnoreCase)
    })
foreach ($file in $actualFiles) {
    $relative = $file.FullName.Substring($ReleaseRoot.Length).TrimStart('\').Replace('\', '/')
    if (-not $expectedPaths.Contains($relative)) {
        throw "Unmanifested immutable release file: $relative"
    }
}

$versionChecks = [ordered]@{
    openocean_cli = [ordered]@{ path = Join-Path $ReleaseRoot 'core\openocean_cli.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_app_host = [ordered]@{ path = Join-Path $ReleaseRoot 'core\openocean_app_host.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_runtime_host = [ordered]@{ path = Join-Path $ReleaseRoot 'runtime\openocean_runtime_host.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_plugin_builder = [ordered]@{ path = Join-Path $ReleaseRoot 'builder\openocean_plugin_builder.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_plugin_installer = [ordered]@{ path = Join-Path $ReleaseRoot 'installer\openocean_plugin_installer.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_apkg_validator = [ordered]@{ path = Join-Path $ReleaseRoot 'builder\openocean_apkg_validator.exe'; version = [string]$manifest.components.framework.component_version }
    openocean_service = [ordered]@{ path = Join-Path $ReleaseRoot 'service\openocean_service\openocean_service.exe'; version = [string]$manifest.components.service.component_version }
}
foreach ($item in $versionChecks.GetEnumerator()) {
    $output = & $item.Value.path --version
    if ($LASTEXITCODE -ne 0 -or
        ($output -join "`n").Trim() -ne "$($item.Key) $($item.Value.version)") {
        throw "Product version probe failed: $($item.Key)"
    }
}

[ordered]@{
    ok = $true
    product_version = [string]$manifest.product_version
    source_commit = [string]$manifest.source_commit
    file_count = $expectedPaths.Count
    release_root = $ReleaseRoot.Replace('\', '/')
} | ConvertTo-Json -Depth 4

[CmdletBinding()]
param(
    [string]$LockPath = '',
    [Parameter(Mandatory = $true)][string]$FrameworkRoot,
    [Parameter(Mandatory = $true)][string]$ServiceRoot,
    [Parameter(Mandatory = $true)][string]$StudioRoot,
    [Parameter(Mandatory = $true)][string]$BellhopPluginRoot
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$distributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ([string]::IsNullOrWhiteSpace($LockPath)) {
    $LockPath = Join-Path $distributionRoot 'openocean-distribution.lock.json'
}
$lock = Get-Content -LiteralPath $LockPath -Raw | ConvertFrom-Json
if ($lock.format -ne 'openocean.distribution.lock.v1') {
    throw "Unsupported distribution lock format: $($lock.format)"
}

$roots = [ordered]@{
    framework = [System.IO.Path]::GetFullPath($FrameworkRoot)
    service = [System.IO.Path]::GetFullPath($ServiceRoot)
    studio = [System.IO.Path]::GetFullPath($StudioRoot)
    bellhop_reference_plugin = [System.IO.Path]::GetFullPath($BellhopPluginRoot)
}
$results = [System.Collections.Generic.List[object]]::new()
foreach ($name in $roots.Keys) {
    $root = $roots[$name]
    if (-not (Test-Path -LiteralPath (Join-Path $root '.git'))) {
        throw "Component is not an independent Git checkout: $name ($root)"
    }
    $expected = $lock.components.$name
    $commit = (& git -C $root rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0 -or $commit -ne [string]$expected.commit) {
        throw "Component commit mismatch for $name`: expected $($expected.commit), got $commit"
    }
    if ($name -ne 'bellhop_reference_plugin') {
        $versionPath = Join-Path $root 'VERSION'
        if (-not (Test-Path -LiteralPath $versionPath -PathType Leaf)) {
            throw "Component VERSION is missing: $name"
        }
        $version = (Get-Content -LiteralPath $versionPath -Raw).Trim()
        if ($version -ne [string]$expected.component_version) {
            throw "Component version mismatch for $name`: expected $($expected.component_version), got $version"
        }
    }

    $archive = [System.IO.Path]::GetTempFileName()
    try {
        & git -C $root archive --format=tar HEAD -o $archive
        if ($LASTEXITCODE -ne 0) {
            throw "Unable to archive locked component: $name"
        }
        $digest = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
    } finally {
        Remove-Item -LiteralPath $archive -Force -ErrorAction SilentlyContinue
    }
    if ($digest -ne [string]$expected.source_archive_sha256) {
        throw "Source artifact digest mismatch for $name"
    }
    $results.Add([ordered]@{
        component = $name
        commit = $commit
        source_archive_sha256 = $digest
    })
}

$openapi = Join-Path $ServiceRoot 'contracts\openapi.json'
$openapiDigest = (Get-FileHash -LiteralPath $openapi -Algorithm SHA256).Hash.ToLowerInvariant()
if ($openapiDigest -ne [string]$lock.components.service.openapi_sha256) {
    throw 'Service OpenAPI digest does not match the distribution lock.'
}

[ordered]@{
    ok = $true
    format = [string]$lock.format
    product_version = [string]$lock.product_version
    component_count = $results.Count
    components = @($results)
} | ConvertTo-Json -Depth 6

[CmdletBinding()]
param(
    [string]$FrameworkRoot = '',
    [string]$CertificationRoot = '',
    [string]$StageRoot = '',
    [string]$Preset = 'gcc-debug'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($FrameworkRoot)) {
    $FrameworkRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}

function Invoke-Native([string]$Program, [string[]]$Arguments, [string]$WorkingDirectory) {
    Push-Location $WorkingDirectory
    try {
        & $Program @Arguments
        if ($LASTEXITCODE -ne 0) {
            throw "$Program failed with exit code $LASTEXITCODE"
        }
    } finally {
        Pop-Location
    }
}

$FrameworkRoot = [System.IO.Path]::GetFullPath($FrameworkRoot)
if ([string]::IsNullOrWhiteSpace($CertificationRoot)) {
    $CertificationRoot = Join-Path $FrameworkRoot 'artifacts\v0.0.1-plugin-certification'
}
if ([string]::IsNullOrWhiteSpace($StageRoot)) {
    $StageRoot = Join-Path $FrameworkRoot 'artifacts\OpenOcean-v0.0.1-rc'
}
$CertificationRoot = [System.IO.Path]::GetFullPath($CertificationRoot)
$StageRoot = [System.IO.Path]::GetFullPath($StageRoot)
if (-not $StageRoot.StartsWith($FrameworkRoot.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "Stage root must stay inside the Framework worktree: $StageRoot"
}

$certificationSummary = Join-Path $CertificationRoot 'certification-summary.json'
if (-not (Test-Path -LiteralPath $certificationSummary -PathType Leaf)) {
    throw "Plugin certification is missing. Run scripts/certify_v0_0_1_plugins.ps1 first."
}

Invoke-Native 'cmake' @('--build', '--preset', $Preset, '-j', '4') $FrameworkRoot
Invoke-Native 'npm' @('--prefix', 'ui', 'run', 'build') $FrameworkRoot

$layout = Join-Path $FrameworkRoot 'cmake\OpenOceanReleaseLayout.cmake'
$sourceBin = Join-Path $FrameworkRoot "bin\$Preset"
$sdkRoot = Join-Path $sourceBin 'sdk'
$uiDist = Join-Path $FrameworkRoot 'ui\dist'
$pyRoot = Join-Path $FrameworkRoot 'py'
$pluginDist = Join-Path $CertificationRoot 'dist'
$startScript = Join-Path $FrameworkRoot 'scripts\start_openocean.ps1'
Invoke-Native 'cmake' @(
    "-DSOURCE_BIN=$($sourceBin.Replace('\','/'))",
    "-DPY_ROOT=$($pyRoot.Replace('\','/'))",
    "-DUI_DIST=$($uiDist.Replace('\','/'))",
    "-DSDK_ROOT=$($sdkRoot.Replace('\','/'))",
    "-DPLUGIN_DIST=$($pluginDist.Replace('\','/'))",
    "-DSTAGE_ROOT=$($StageRoot.Replace('\','/'))",
    "-DSTART_SCRIPT=$($startScript.Replace('\','/'))",
    '-P', $layout
) $FrameworkRoot

$files = Get-ChildItem -LiteralPath $StageRoot -File -Recurse |
    Where-Object { $_.Name -ne 'release-manifest.json' } |
    Sort-Object FullName
$entries = foreach ($file in $files) {
    $relative = $file.FullName.Substring($StageRoot.Length).TrimStart('\').Replace('\','/')
    $hash = Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName
    [ordered]@{
        path = $relative
        bytes = $file.Length
        sha256 = $hash.Hash.ToLowerInvariant()
    }
}
$manifest = [ordered]@{
    format = 'openocean.release_manifest'
    format_version = 1
    product_version = '0.0.1-rc'
    generated_at_utc = [DateTime]::UtcNow.ToString('o')
    plugin_certification = (Get-FileHash -Algorithm SHA256 -LiteralPath $certificationSummary).Hash.ToLowerInvariant()
    files = $entries
}
$manifestJson = $manifest | ConvertTo-Json -Depth 8
[System.IO.File]::WriteAllText(
    (Join-Path $StageRoot 'release-manifest.json'),
    $manifestJson,
    [System.Text.UTF8Encoding]::new($false))

$probeWorkspace = Join-Path $StageRoot 'workspace\layout-probe'
$probeStore = Join-Path $probeWorkspace 'plugin_store'
Invoke-Native (Join-Path $StageRoot 'core\openocean_app_host.exe') @(
    'probe', '--workspace', $probeWorkspace, '--plugin-store', $probeStore
) $StageRoot

[ordered]@{
    ok = $true
    stage_root = $StageRoot.Replace('\','/')
    file_count = $entries.Count
    manifest = (Join-Path $StageRoot 'release-manifest.json').Replace('\','/')
} | ConvertTo-Json -Depth 4

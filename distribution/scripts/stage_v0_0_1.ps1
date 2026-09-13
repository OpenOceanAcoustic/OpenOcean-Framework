[CmdletBinding()]
param(
    [string]$DistributionRoot = '',
    [string]$FrameworkRoot = '',
    [string]$ServiceRoot = '',
    [string]$StudioRoot = '',
    [string]$BellhopPluginRoot = '',
    [string]$CertificationRoot = '',
    [string]$StageRoot = '',
    [string]$ReleaseOutputRoot = '',
    [string]$Preset = 'gcc-release',
    [string]$Python = 'python'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($DistributionRoot)) {
    $DistributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$DistributionRoot = [System.IO.Path]::GetFullPath($DistributionRoot)
$seriesRoot = Split-Path -Parent $DistributionRoot
if ([string]::IsNullOrWhiteSpace($FrameworkRoot)) { $FrameworkRoot = $seriesRoot }
if ([string]::IsNullOrWhiteSpace($ServiceRoot)) { $ServiceRoot = Join-Path $seriesRoot 'service' }
if ([string]::IsNullOrWhiteSpace($StudioRoot)) { $StudioRoot = Join-Path $seriesRoot 'studio' }
if ([string]::IsNullOrWhiteSpace($BellhopPluginRoot)) { $BellhopPluginRoot = Join-Path (Split-Path -Parent $seriesRoot) 'OpenOcean-Framework-Plugin-Bellhop' }
$FrameworkRoot = [System.IO.Path]::GetFullPath($FrameworkRoot)
$ServiceRoot = [System.IO.Path]::GetFullPath($ServiceRoot)
$StudioRoot = [System.IO.Path]::GetFullPath($StudioRoot)
$BellhopPluginRoot = [System.IO.Path]::GetFullPath($BellhopPluginRoot)
foreach ($entry in @(
    @($FrameworkRoot, $seriesRoot),
    @($ServiceRoot, (Join-Path $seriesRoot 'service')),
    @($StudioRoot, (Join-Path $seriesRoot 'studio'))
)) {
    if ([System.IO.Path]::GetFullPath($entry[0]) -ne [System.IO.Path]::GetFullPath($entry[1])) {
        throw 'Release components must come from this monorepo checkout.'
    }
}
if ($Preset -ne 'gcc-release') {
    throw 'Portable alpha staging only accepts the gcc-release preset.'
}
$productVersion = (Get-Content -LiteralPath (Join-Path $DistributionRoot 'VERSION') -Raw).Trim()
$releaseName = "OpenOcean-$productVersion-windows-x86_64"
if ([string]::IsNullOrWhiteSpace($CertificationRoot)) {
    $CertificationRoot = Join-Path $DistributionRoot 'artifacts\v0.0.2-plugin-certification'
}
if ([string]::IsNullOrWhiteSpace($ReleaseOutputRoot)) {
    $ReleaseOutputRoot = Join-Path $DistributionRoot 'artifacts\releases'
}
if ([string]::IsNullOrWhiteSpace($StageRoot)) {
    $StageRoot = Join-Path $ReleaseOutputRoot "stage\$releaseName"
}
$CertificationRoot = [System.IO.Path]::GetFullPath($CertificationRoot)
$ReleaseOutputRoot = [System.IO.Path]::GetFullPath($ReleaseOutputRoot)
$StageRoot = [System.IO.Path]::GetFullPath($StageRoot)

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

foreach ($repo in @($FrameworkRoot, $ServiceRoot, $StudioRoot, $BellhopPluginRoot)) {
    $trackedChanges = @(& git -C $repo status --porcelain=v1 --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $trackedChanges.Count -ne 0) {
        throw "Component worktree must be clean before staging: $repo`n$($trackedChanges -join "`n")"
    }
}
$lockJson = & $Python (Join-Path $FrameworkRoot 'scripts/distribution_lock.py') `
    --plugin-root $BellhopPluginRoot --require-external --resolve
if ($LASTEXITCODE -ne 0) { throw 'Distribution source verification failed.' }
$lock = ($lockJson -join "`n") | ConvertFrom-Json
$sourceCommit = [string]$lock.components.framework.commit

$certificationSummary = Join-Path $CertificationRoot 'certification-summary.json'
if (-not (Test-Path -LiteralPath $certificationSummary -PathType Leaf)) {
    throw 'Plugin certification is missing. Run certify_v0_0_1_plugins.ps1 first.'
}

Invoke-Native 'cmake' @('--preset', $Preset) $FrameworkRoot
Invoke-Native 'cmake' @('--build', '--preset', $Preset, '-j', '4') $FrameworkRoot
Invoke-Native 'npm' @('run', 'check:api') $StudioRoot
Invoke-Native 'npm' @('run', 'build') $StudioRoot
Invoke-Native 'powershell' @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass',
    '-File', (Join-Path $DistributionRoot 'scripts\build_release_service.ps1'),
    '-DistributionRoot', $DistributionRoot,
    '-ServiceRoot', $ServiceRoot,
    '-Python', $Python
) $DistributionRoot

$sourceBin = Join-Path $FrameworkRoot "bin\$Preset"
$sdkRoot = Join-Path $sourceBin 'sdk'
$uiDist = Join-Path $StudioRoot 'dist'
$serviceRoot = Join-Path $DistributionRoot 'artifacts\pyinstaller\dist\openocean_service'
$pluginDist = Join-Path $CertificationRoot 'dist'
$layout = Join-Path $DistributionRoot 'cmake\OpenOceanReleaseLayout.cmake'
Invoke-Native 'cmake' @(
    "-DSOURCE_BIN=$($sourceBin.Replace('\','/'))",
    "-DSERVICE_ROOT=$($serviceRoot.Replace('\','/'))",
    "-DUI_DIST=$($uiDist.Replace('\','/'))",
    "-DSDK_ROOT=$($sdkRoot.Replace('\','/'))",
    "-DPLUGIN_DIST=$($pluginDist.Replace('\','/'))",
    "-DSTAGE_ROOT=$($StageRoot.Replace('\','/'))",
    "-DSTART_SCRIPT=$((Join-Path $DistributionRoot 'scripts\start_openocean.ps1').Replace('\','/'))",
    "-DVERIFY_SCRIPT=$((Join-Path $DistributionRoot 'scripts\verify_openocean.ps1').Replace('\','/'))",
    "-DREADME_FILE=$((Join-Path $DistributionRoot 'release\README.zh-CN.md').Replace('\','/'))",
    "-DNOTICES_FILE=$((Join-Path $DistributionRoot 'release\licenses\THIRD_PARTY_NOTICES.md').Replace('\','/'))",
    "-DEXAMPLE_ROOT=$((Join-Path $DistributionRoot 'release\examples\oob').Replace('\','/'))",
    '-P', $layout
) $DistributionRoot

$studioRuntimeConfig = [ordered]@{
    format = 'openocean.studio.runtime_config.v1'
    api_base = '/api'
    product_version = $productVersion
    framework_version = [string]$lock.components.framework.component_version
    service_version = [string]$lock.components.service.component_version
    studio_version = [string]$lock.components.studio.component_version
}
[System.IO.File]::WriteAllText(
    (Join-Path $StageRoot 'ui\openocean-studio-config.json'),
    ($studioRuntimeConfig | ConvertTo-Json -Depth 4),
    [System.Text.UTF8Encoding]::new($false))

$forbidden = @(Get-ChildItem -LiteralPath $StageRoot -Recurse -Force | Where-Object {
    $relative = $_.FullName.Substring($StageRoot.Length).TrimStart('\').Replace('\', '/')
    $_.Name -eq '__pycache__' -or
    $_.Extension -in @('.py', '.pyc') -or
    $relative -match '^(core/lib|core/plugins|workspace)(/|$)' -or
    ($_.Extension -eq '.a' -and $relative -notmatch '^sdk/lib/') -or
    ($_.Name -eq 'registry.json' -and $relative -notmatch '^examples/')
})
if ($forbidden.Count -ne 0) {
    throw "Forbidden release content: $($forbidden[0].FullName)"
}

$textExtensions = @('.json', '.md', '.ps1', '.html', '.js', '.css', '.cmake', '.txt')
$developmentRoots = @($DistributionRoot, $FrameworkRoot, $ServiceRoot, $StudioRoot, $BellhopPluginRoot)
foreach ($file in Get-ChildItem -LiteralPath $StageRoot -Recurse -File |
    Where-Object { $_.Extension -in $textExtensions }) {
    $text = Get-Content -LiteralPath $file.FullName -Raw -ErrorAction SilentlyContinue
    $leakedRoot = $false
    if ($null -ne $text) {
        foreach ($developmentRoot in $developmentRoots) {
            if ($text.Contains($developmentRoot)) { $leakedRoot = $true; break }
        }
    }
    if ($null -ne $text -and ($leakedRoot -or $text -match 'build/gcc-')) {
        throw "Development path leaked into release text: $($file.FullName)"
    }
}

$peAudit = Join-Path $DistributionRoot 'scripts\Test-OpenOceanPeClosure.ps1'
foreach ($relativeRoot in @(
    'core',
    'runtime',
    'builder',
    'installer',
    'service\openocean_service',
    'sdk\runtime',
    'sdk\tools'
)) {
    Invoke-Native 'powershell' @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $peAudit,
        '-Root', (Join-Path $StageRoot $relativeRoot),
        '-Objdump', 'objdump'
    ) $DistributionRoot
}

$certification = Get-Content -LiteralPath $certificationSummary -Raw | ConvertFrom-Json
$files = @(Get-ChildItem -LiteralPath $StageRoot -File -Recurse | Sort-Object FullName)
$entries = foreach ($file in $files) {
    $relative = $file.FullName.Substring($StageRoot.Length).TrimStart('\').Replace('\', '/')
    $hash = Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName
    [ordered]@{
        path = $relative
        bytes = $file.Length
        sha256 = $hash.Hash.ToLowerInvariant()
    }
}
$compiler = (& 'g++' --version | Select-Object -First 1).Trim()
$manifest = [ordered]@{
    format = 'openocean.release_manifest'
    format_version = 1
    product_version = $productVersion
    source_commit = $sourceCommit
    distribution_lock_format = [string]$lock.format
    components = [ordered]@{
        framework = $lock.components.framework
        service = $lock.components.service
        studio = $lock.components.studio
        bellhop_reference_plugin = $lock.components.bellhop_reference_plugin
    }
    compiler = $compiler
    build_type = 'Release'
    target_arch = 'windows-x86_64'
    generated_at_utc = [DateTime]::UtcNow.ToString('o')
    plugin_certification_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $certificationSummary).Hash.ToLowerInvariant()
    bundled_plugins = @($certification.packages | ForEach-Object {
        [ordered]@{ name = $_.name; bytes = $_.bytes; sha256 = $_.sha256 }
    })
    files = $entries
}
$manifestPath = Join-Path $StageRoot 'release-manifest.json'
[System.IO.File]::WriteAllText(
    $manifestPath,
    ($manifest | ConvertTo-Json -Depth 10),
    [System.Text.UTF8Encoding]::new($false))

$uncompressedBytes = (Get-ChildItem -LiteralPath $StageRoot -Recurse -File |
    Measure-Object -Property Length -Sum).Sum
if ($uncompressedBytes -ge 1GB) {
    throw "Uncompressed release exceeds 1 GiB: $uncompressedBytes bytes"
}
Invoke-Native 'powershell' @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass',
    '-File', (Join-Path $StageRoot 'verify_openocean.ps1'),
    '-ReleaseRoot', $StageRoot
) $StageRoot

New-Item -ItemType Directory -Force -Path $ReleaseOutputRoot | Out-Null
$zipPath = Join-Path $ReleaseOutputRoot "$releaseName.zip"
Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open(
    $zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($file in Get-ChildItem -LiteralPath $StageRoot -Recurse -File | Sort-Object FullName) {
        $relative = $file.FullName.Substring($StageRoot.Length).TrimStart('\').Replace('\', '/')
        $entryName = "$releaseName/$relative"
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $file.FullName, $entryName,
            [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
} finally {
    $archive.Dispose()
}
$zipFile = Get-Item -LiteralPath $zipPath
if ($zipFile.Length -ge 512MB) {
    throw "Release ZIP exceeds 512 MiB: $($zipFile.Length) bytes"
}
$zipHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zipPath).Hash.ToLowerInvariant()
$shaPath = "$zipPath.sha256"
[System.IO.File]::WriteAllText(
    $shaPath, "$zipHash  $($zipFile.Name)`n",
    [System.Text.UTF8Encoding]::new($false))

[ordered]@{
    ok = $true
    product_version = $productVersion
    source_commit = $sourceCommit
    stage_root = $StageRoot.Replace('\', '/')
    zip = $zipPath.Replace('\', '/')
    zip_bytes = $zipFile.Length
    zip_sha256 = $zipHash
    uncompressed_bytes = $uncompressedBytes
    manifest = $manifestPath.Replace('\', '/')
} | ConvertTo-Json -Depth 6

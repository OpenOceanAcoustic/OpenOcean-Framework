[CmdletBinding()]
param(
    [string]$FrameworkRoot = '',
    [string]$CertificationRoot = '',
    [string]$StageRoot = '',
    [string]$ReleaseOutputRoot = '',
    [string]$Preset = 'gcc-release',
    [string]$Python = 'C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($FrameworkRoot)) {
    $FrameworkRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$FrameworkRoot = [System.IO.Path]::GetFullPath($FrameworkRoot)
if ($Preset -ne 'gcc-release') {
    throw 'Portable alpha staging only accepts the gcc-release preset.'
}
$productVersion = (Get-Content -LiteralPath (Join-Path $FrameworkRoot 'VERSION') -Raw).Trim()
$releaseName = "OpenOcean-$productVersion-windows-x86_64"
if ([string]::IsNullOrWhiteSpace($CertificationRoot)) {
    $CertificationRoot = Join-Path $FrameworkRoot 'artifacts\v0.0.1-plugin-certification'
}
if ([string]::IsNullOrWhiteSpace($ReleaseOutputRoot)) {
    $ReleaseOutputRoot = Join-Path $FrameworkRoot 'artifacts\releases'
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

$trackedChanges = @(& git -C $FrameworkRoot status --porcelain=v1 --untracked-files=no)
if ($LASTEXITCODE -ne 0) {
    throw 'Unable to inspect Framework git status.'
}
if ($trackedChanges.Count -ne 0) {
    throw "Tracked worktree changes must be committed before staging:`n$($trackedChanges -join "`n")"
}
$sourceCommit = (& git -C $FrameworkRoot rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($sourceCommit)) {
    throw 'Unable to resolve source commit.'
}

$certificationSummary = Join-Path $CertificationRoot 'certification-summary.json'
if (-not (Test-Path -LiteralPath $certificationSummary -PathType Leaf)) {
    throw 'Plugin certification is missing. Run certify_v0_0_1_plugins.ps1 first.'
}

Invoke-Native 'cmake' @('--build', '--preset', $Preset, '-j', '4') $FrameworkRoot
Invoke-Native 'npm' @('--prefix', 'ui', 'run', 'build') $FrameworkRoot
Invoke-Native 'powershell' @(
    '-NoProfile', '-ExecutionPolicy', 'Bypass',
    '-File', (Join-Path $FrameworkRoot 'scripts\build_release_service.ps1'),
    '-FrameworkRoot', $FrameworkRoot,
    '-Python', $Python
) $FrameworkRoot

$sourceBin = Join-Path $FrameworkRoot "bin\$Preset"
$sdkRoot = Join-Path $sourceBin 'sdk'
$uiDist = Join-Path $FrameworkRoot 'ui\dist'
$serviceRoot = Join-Path $FrameworkRoot 'artifacts\pyinstaller\dist\openocean_service'
$pluginDist = Join-Path $CertificationRoot 'dist'
$layout = Join-Path $FrameworkRoot 'cmake\OpenOceanReleaseLayout.cmake'
Invoke-Native 'cmake' @(
    "-DSOURCE_BIN=$($sourceBin.Replace('\','/'))",
    "-DSERVICE_ROOT=$($serviceRoot.Replace('\','/'))",
    "-DUI_DIST=$($uiDist.Replace('\','/'))",
    "-DSDK_ROOT=$($sdkRoot.Replace('\','/'))",
    "-DPLUGIN_DIST=$($pluginDist.Replace('\','/'))",
    "-DSTAGE_ROOT=$($StageRoot.Replace('\','/'))",
    "-DSTART_SCRIPT=$((Join-Path $FrameworkRoot 'scripts\start_openocean.ps1').Replace('\','/'))",
    "-DVERIFY_SCRIPT=$((Join-Path $FrameworkRoot 'scripts\verify_openocean.ps1').Replace('\','/'))",
    "-DREADME_FILE=$((Join-Path $FrameworkRoot 'release\README.zh-CN.md').Replace('\','/'))",
    "-DNOTICES_FILE=$((Join-Path $FrameworkRoot 'release\licenses\THIRD_PARTY_NOTICES.md').Replace('\','/'))",
    "-DEXAMPLE_ROOT=$((Join-Path $FrameworkRoot 'release\examples\oob').Replace('\','/'))",
    '-P', $layout
) $FrameworkRoot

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
foreach ($file in Get-ChildItem -LiteralPath $StageRoot -Recurse -File |
    Where-Object { $_.Extension -in $textExtensions }) {
    $text = Get-Content -LiteralPath $file.FullName -Raw -ErrorAction SilentlyContinue
    if ($null -ne $text -and
        ($text.Contains('E:\phD_sysu\Framework') -or
         $text.Contains('.codex-worktrees') -or
         $text -match 'build/gcc-')) {
        throw "Development path leaked into release text: $($file.FullName)"
    }
}

$peAudit = Join-Path $FrameworkRoot 'scripts\Test-OpenOceanPeClosure.ps1'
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
        '-Objdump', 'D:\MSYS2\ucrt64\bin\objdump.exe'
    ) $FrameworkRoot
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
$compiler = (& 'D:\MSYS2\ucrt64\bin\g++.exe' --version | Select-Object -First 1).Trim()
$manifest = [ordered]@{
    format = 'openocean.release_manifest'
    format_version = 1
    product_version = $productVersion
    source_commit = $sourceCommit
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

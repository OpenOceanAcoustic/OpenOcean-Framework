[CmdletBinding()]
param(
    [string]$FrameworkRoot = '',
    [string]$DistributionRoot = '',
    [string]$BellhopPluginRoot = '',
    [Parameter(Mandatory = $true)][string]$OobWorker,
    [string]$CertificationRoot = '',
    [string]$Preset = 'gcc-release'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($DistributionRoot)) {
    $DistributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$DistributionRoot = [System.IO.Path]::GetFullPath($DistributionRoot)
$seriesRoot = Split-Path -Parent $DistributionRoot
if ([string]::IsNullOrWhiteSpace($FrameworkRoot)) {
    $FrameworkRoot = Join-Path $seriesRoot 'OpenOcean-Framework-Core'
}
if ([string]::IsNullOrWhiteSpace($BellhopPluginRoot)) {
    $BellhopPluginRoot = Join-Path $seriesRoot 'OpenOcean-Framework-Plugin-Bellhop'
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

function Reset-OwnedDirectory([string]$Path, [string]$OwnerRoot) {
    $full = [System.IO.Path]::GetFullPath($Path)
    $owner = [System.IO.Path]::GetFullPath($OwnerRoot).TrimEnd('\')
    if (-not $full.StartsWith($owner + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to reset directory outside certification owner root: $full"
    }
    if (Test-Path -LiteralPath $full) {
        Remove-Item -LiteralPath $full -Recurse -Force
    }
    [void](New-Item -ItemType Directory -Path $full -Force)
    return $full
}

$FrameworkRoot = [System.IO.Path]::GetFullPath($FrameworkRoot)
$BellhopPluginRoot = [System.IO.Path]::GetFullPath($BellhopPluginRoot)
$OobWorker = [System.IO.Path]::GetFullPath($OobWorker)
if (-not (Test-Path -LiteralPath $OobWorker -PathType Leaf)) {
    throw "OOB process worker is missing: $OobWorker"
}
if ([string]::IsNullOrWhiteSpace($CertificationRoot)) {
    $CertificationRoot = Join-Path $DistributionRoot 'artifacts\v0.0.1-plugin-certification'
}
$CertificationRoot = Reset-OwnedDirectory $CertificationRoot $DistributionRoot

Invoke-Native 'cmake' @('--build', '--preset', $Preset, '--target', 'openocean_sdk_bundle', '-j', '4') $FrameworkRoot

$sdkSource = Join-Path $FrameworkRoot "bin\$Preset\sdk"
$sdkRoot = Join-Path $CertificationRoot 'sdk'
if (-not (Test-Path -LiteralPath $sdkSource -PathType Container)) {
    throw "Generated SDK bundle is missing: $sdkSource"
}
[void](New-Item -ItemType Directory -Path $sdkRoot -Force)
Get-ChildItem -LiteralPath $sdkSource -Force |
    Copy-Item -Destination $sdkRoot -Recurse -Force

$buildRoot = Join-Path $CertificationRoot 'external-oob-build'
$distRoot = Join-Path $CertificationRoot 'dist'
$reportRoot = Join-Path $CertificationRoot 'reports'
[void](New-Item -ItemType Directory -Path $distRoot,$reportRoot -Force)

$configure = @(
    '-S', $BellhopPluginRoot,
    '-B', $buildRoot,
    '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release',
    '-DCMAKE_CXX_COMPILER=D:/MSYS2/ucrt64/bin/g++.exe',
    '-DCMAKE_MAKE_PROGRAM=D:/MSYS2/ucrt64/bin/ninja.exe',
    "-DOPENOCEAN_SDK_ROOT=$($sdkRoot.Replace('\','/'))",
    "-DOPENOCEAN_OOB_WORKER=$($OobWorker.Replace('\','/'))",
    "-DOPENOCEAN_APKG_OUTPUT_DIR=$($distRoot.Replace('\','/'))",
    '-DBUILD_TESTING=ON'
)
Invoke-Native 'cmake' $configure $FrameworkRoot
Invoke-Native 'cmake' @('--build', $buildRoot, '-j', '4') $FrameworkRoot
Invoke-Native 'ctest' @('--test-dir', $buildRoot, '--output-on-failure') $FrameworkRoot

$validator = Join-Path $sdkRoot 'tools\openocean_apkg_validator.exe'
$computePackage = Join-Path $distRoot 'oob_compute.apkg'
$writerPackage = Join-Path $distRoot 'oob_shd_writer.apkg'
foreach ($required in @($validator, $computePackage, $writerPackage)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Certification artifact is missing: $required"
    }
}

Invoke-Native $validator @(
    'validate', $computePackage,
    '--profile', 'full',
    '--isolation-root', (Join-Path $CertificationRoot 'isolation\compute'),
    '--json', (Join-Path $reportRoot 'oob_compute.full.json')
) $FrameworkRoot
Invoke-Native $validator @(
    'validate', $writerPackage,
    '--profile', 'health',
    '--isolation-root', (Join-Path $CertificationRoot 'isolation\writer'),
    '--json', (Join-Path $reportRoot 'oob_shd_writer.health.json')
) $FrameworkRoot

$packages = foreach ($package in @($computePackage, $writerPackage)) {
    $file = Get-Item -LiteralPath $package
    $hash = Get-FileHash -Algorithm SHA256 -LiteralPath $package
    [ordered]@{
        name = $file.Name
        path = $file.FullName.Replace('\','/')
        bytes = $file.Length
        sha256 = $hash.Hash.ToLowerInvariant()
    }
}
$summary = [ordered]@{
    format = 'openocean.v0_0_1.plugin_certification'
    format_version = 1
    generated_at_utc = [DateTime]::UtcNow.ToString('o')
    sdk_root = $sdkRoot.Replace('\','/')
    external_build_root = $buildRoot.Replace('\','/')
    packages = $packages
    gates = [ordered]@{
        oob_compute = 'full'
        oob_shd_writer = 'health'
        writer_smoke = 'covered by Compute -> SHD Writer release E2E'
    }
}
$summaryPath = Join-Path $CertificationRoot 'certification-summary.json'
$summaryJson = $summary | ConvertTo-Json -Depth 8
[System.IO.File]::WriteAllText(
    $summaryPath,
    $summaryJson,
    [System.Text.UTF8Encoding]::new($false))
$summaryJson

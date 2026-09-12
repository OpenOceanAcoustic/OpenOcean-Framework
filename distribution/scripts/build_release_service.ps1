[CmdletBinding()]
param(
    [string]$ServiceRoot = '',
    [string]$DistributionRoot = '',
    [string]$Python = 'python',
    [string]$OutputRoot = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($DistributionRoot)) {
    $DistributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$DistributionRoot = [System.IO.Path]::GetFullPath($DistributionRoot)
if ([string]::IsNullOrWhiteSpace($ServiceRoot)) {
    $ServiceRoot = Join-Path (Split-Path -Parent $DistributionRoot) 'OpenOcean-Framework-Service'
}
$ServiceRoot = [System.IO.Path]::GetFullPath($ServiceRoot)
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $DistributionRoot 'artifacts\pyinstaller'
}
$OutputRoot = [System.IO.Path]::GetFullPath($OutputRoot)
$distRoot = Join-Path $OutputRoot 'dist'
$workRoot = Join-Path $OutputRoot 'work'
$spec = Join-Path $ServiceRoot 'openocean_service.spec'

Remove-Item -LiteralPath $distRoot -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $workRoot -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $distRoot, $workRoot | Out-Null

Push-Location $ServiceRoot
try {
    & $Python -m PyInstaller --noconfirm --clean `
        --distpath $distRoot --workpath $workRoot $spec
    if ($LASTEXITCODE -ne 0) {
        throw "PyInstaller failed with exit code $LASTEXITCODE"
    }
} finally {
    Pop-Location
}

$serviceBundleRoot = Join-Path $distRoot 'openocean_service'
$serviceExe = Join-Path $serviceBundleRoot 'openocean_service.exe'
if (-not (Test-Path -LiteralPath $serviceExe -PathType Leaf)) {
    throw "PyInstaller output is missing: $serviceExe"
}
if (Get-ChildItem -LiteralPath $serviceBundleRoot -Recurse -File |
    Where-Object { $_.Extension -in @('.py', '.pyc') }) {
    throw 'Self-contained service must not expose Python source or cache files.'
}

$version = & $serviceExe --version
if ($LASTEXITCODE -ne 0) {
    throw 'Self-contained service failed its version probe.'
}
$expectedVersion = (Get-Content -LiteralPath (Join-Path $ServiceRoot 'VERSION') -Raw).Trim()
$expectedBanner = "openocean_service $expectedVersion"
if (($version -join "`n").Trim() -ne $expectedBanner) {
    throw "Self-contained service version mismatch: expected '$expectedBanner', got '$version'"
}
[ordered]@{
    ok = $true
    service_root = $serviceBundleRoot.Replace('\', '/')
    service_executable = $serviceExe.Replace('\', '/')
    version = ($version -join "`n").Trim()
} | ConvertTo-Json -Depth 4

[CmdletBinding()]
param(
    [int]$Port = 8765,
    [string]$Workspace = '',
    [string]$ShutdownFile = '',
    [switch]$OpenBrowser,
    [switch]$NoSeedBundledPlugins
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ($Port -lt 1 -or $Port -gt 65535) {
    throw 'Port must be between 1 and 65535.'
}
$root = [System.IO.Path]::GetFullPath((Split-Path -Parent $MyInvocation.MyCommand.Path))
$manifestPath = Join-Path $root 'release-manifest.json'
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
    throw "Release manifest is missing: $manifestPath"
}
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
if ([string]::IsNullOrWhiteSpace($Workspace)) {
    $Workspace = Join-Path $root 'workspace'
}
$Workspace = [System.IO.Path]::GetFullPath($Workspace)
New-Item -ItemType Directory -Force -Path $Workspace | Out-Null

$serviceArguments = @('--port', [string]$Port)
if (-not [string]::IsNullOrWhiteSpace($ShutdownFile)) {
    $ShutdownFile = [System.IO.Path]::GetFullPath($ShutdownFile)
    if (Test-Path -LiteralPath $ShutdownFile) {
        throw "Shutdown marker must not already exist: $ShutdownFile"
    }
    $shutdownParent = Split-Path -Parent $ShutdownFile
    if ([string]::IsNullOrWhiteSpace($shutdownParent)) {
        throw 'Shutdown marker must have a parent directory.'
    }
    New-Item -ItemType Directory -Force -Path $shutdownParent | Out-Null
    $serviceArguments += @('--shutdown-file', $ShutdownFile)
}

$pluginStore = Join-Path $Workspace 'plugin_store'
$installer = Join-Path $root 'installer\openocean_plugin_installer.exe'
if (-not $NoSeedBundledPlugins) {
    New-Item -ItemType Directory -Force -Path $pluginStore | Out-Null
    $bundledPackages = @(Get-ChildItem -LiteralPath (Join-Path $root 'plugins\bundled') `
        -Filter '*.apkg' -File | Sort-Object Name)
    if ($bundledPackages.Count -eq 0) {
        throw 'No bundled plugin packages were found.'
    }
    foreach ($package in $bundledPackages) {
        & $installer ensure $package.FullName --store $pluginStore
        if ($LASTEXITCODE -ne 0) {
            throw "Bundled plugin ensure failed: $($package.Name)"
        }
    }
}

$env:OPENOCEAN_REPO_ROOT = $root
$env:OPENOCEAN_SERVICE_WORKSPACE = $Workspace
$env:OPENOCEAN_PLUGIN_STORE = $pluginStore
$env:OPENOCEAN_APP_HOST = Join-Path $root 'core\openocean_app_host.exe'
$env:OPENOCEAN_PLUGIN_BUILDER = Join-Path $root 'builder\openocean_plugin_builder.exe'
$env:OPENOCEAN_UI_DIST = Join-Path $root 'ui'
$env:OPENOCEAN_PRODUCT_VERSION = [string]$manifest.product_version
$env:OPENOCEAN_SERVICE_VERSION = [string]$manifest.components.service.component_version
$env:OPENOCEAN_STUDIO_VERSION = [string]$manifest.components.studio.component_version
$env:OPENOCEAN_SOURCE_COMMIT = [string]$manifest.components.framework.commit
$env:OPENOCEAN_BUILD_TYPE = [string]$manifest.build_type
$env:OPENOCEAN_TARGET_ARCH = [string]$manifest.target_arch

$listenerProbe = [System.Net.Sockets.TcpListener]::new(
    [System.Net.IPAddress]::Loopback, $Port)
try {
    $listenerProbe.Start()
} catch {
    throw "Port $Port is already in use on 127.0.0.1."
} finally {
    $listenerProbe.Stop()
}

$url = "http://127.0.0.1:$Port/"
Write-Host "OpenOcean Studio: $url"
Write-Host "Workspace: $Workspace"
if ($OpenBrowser) {
    Start-Process $url
}

$service = Join-Path $root 'service\openocean_service\openocean_service.exe'
& $service @serviceArguments
exit $LASTEXITCODE

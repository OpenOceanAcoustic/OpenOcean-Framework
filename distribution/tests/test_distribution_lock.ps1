$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$seriesRoot = Split-Path -Parent $root
$frameworkRoot = if ([string]::IsNullOrWhiteSpace($env:OPENOCEAN_FRAMEWORK_ROOT)) {
    Join-Path $seriesRoot 'OpenOcean-Framework-Core'
} else { $env:OPENOCEAN_FRAMEWORK_ROOT }
$serviceRoot = if ([string]::IsNullOrWhiteSpace($env:OPENOCEAN_SERVICE_ROOT)) {
    Join-Path $seriesRoot 'OpenOcean-Framework-Service'
} else { $env:OPENOCEAN_SERVICE_ROOT }
$studioRoot = if ([string]::IsNullOrWhiteSpace($env:OPENOCEAN_STUDIO_ROOT)) {
    Join-Path $seriesRoot 'OpenOcean-Framework-Studio'
} else { $env:OPENOCEAN_STUDIO_ROOT }
$bellhopPluginRoot = if ([string]::IsNullOrWhiteSpace($env:OPENOCEAN_BELLHOP_PLUGIN_ROOT)) {
    Join-Path $seriesRoot 'OpenOcean-Framework-Plugin-Bellhop'
} else { $env:OPENOCEAN_BELLHOP_PLUGIN_ROOT }
$result = & (Join-Path $root 'scripts\Test-DistributionLock.ps1') `
    -FrameworkRoot $frameworkRoot `
    -ServiceRoot $serviceRoot `
    -StudioRoot $studioRoot `
    -BellhopPluginRoot $bellhopPluginRoot |
    ConvertFrom-Json

if (-not $result.ok -or $result.component_count -ne 4) {
    throw 'Distribution lock gate did not validate all components.'
}

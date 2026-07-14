[CmdletBinding()]
param(
    [string]$Python = 'python',
    [int]$Port = 8765,
    [switch]$OpenBrowser
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Split-Path -Parent $MyInvocation.MyCommand.Path))
$env:OPENOCEAN_REPO_ROOT = $root
$env:OPENOCEAN_SERVICE_WORKSPACE = Join-Path $root 'workspace'
$env:OPENOCEAN_PLUGIN_STORE = Join-Path $env:OPENOCEAN_SERVICE_WORKSPACE 'plugin_store'
$env:OPENOCEAN_APP_HOST = Join-Path $root 'core\openocean_app_host.exe'
$env:OPENOCEAN_PLUGIN_BUILDER = Join-Path $root 'builder\openocean_plugin_builder.exe'
$env:OPENOCEAN_UI_DIST = Join-Path $root 'ui'
[void](New-Item -ItemType Directory -Path $env:OPENOCEAN_SERVICE_WORKSPACE -Force)

$url = "http://127.0.0.1:$Port/"
Write-Host "OpenOcean Studio: $url"
Write-Host "Workspace: $env:OPENOCEAN_SERVICE_WORKSPACE"
if ($OpenBrowser) {
    Start-Process $url
}
& $Python -m uvicorn openocean_service.main:app `
    --app-dir (Join-Path $root 'service') `
    --host 127.0.0.1 `
    --port $Port
exit $LASTEXITCODE


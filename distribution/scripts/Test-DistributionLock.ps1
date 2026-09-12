[CmdletBinding()]
param(
    [string]$LockPath = '',
    [string]$FrameworkRoot = '',
    [string]$ServiceRoot = '',
    [string]$StudioRoot = '',
    [Parameter(Mandatory = $true)][string]$BellhopPluginRoot,
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$distributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$root = Split-Path -Parent $distributionRoot
foreach ($entry in @(
    @($FrameworkRoot, $root),
    @($ServiceRoot, (Join-Path $root 'service')),
    @($StudioRoot, (Join-Path $root 'studio'))
)) {
    if (-not [string]::IsNullOrWhiteSpace($entry[0]) -and
        [System.IO.Path]::GetFullPath($entry[0]) -ne [System.IO.Path]::GetFullPath($entry[1])) {
        throw 'Internal components must come from this monorepo checkout.'
    }
}
$arguments = @((Join-Path $root 'scripts/distribution_lock.py'),
    '--plugin-root', $BellhopPluginRoot, '--require-external', '--resolve')
if (-not [string]::IsNullOrWhiteSpace($LockPath)) { $arguments += @('--lock', $LockPath) }
& $Python @arguments
if ($LASTEXITCODE -ne 0) { throw 'Distribution source verification failed.' }

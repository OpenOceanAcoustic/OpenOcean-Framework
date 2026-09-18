[CmdletBinding()]
param(
    [string]$DistributionRoot = '',
    [string]$ReleaseOutputRoot = '',
    [string]$CertificationRoot = '',
    [string]$NodeCommand = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([string]::IsNullOrWhiteSpace($DistributionRoot)) {
    $DistributionRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$DistributionRoot = [System.IO.Path]::GetFullPath($DistributionRoot)
if ([string]::IsNullOrWhiteSpace($ReleaseOutputRoot)) {
    $ReleaseOutputRoot = Join-Path $DistributionRoot 'artifacts\releases'
}
if ([string]::IsNullOrWhiteSpace($CertificationRoot)) {
    $CertificationRoot = Join-Path $DistributionRoot 'artifacts\portable-certification'
}
$ReleaseOutputRoot = [System.IO.Path]::GetFullPath($ReleaseOutputRoot)
$CertificationRoot = [System.IO.Path]::GetFullPath($CertificationRoot)
$productVersion = (Get-Content -LiteralPath (Join-Path $DistributionRoot 'VERSION') -Raw).Trim()
$releaseName = "OpenOcean-$productVersion-windows-x86_64"
$zipPath = Join-Path $ReleaseOutputRoot "$releaseName.zip"
$zipHashPath = "$zipPath.sha256"
$reportPath = Join-Path $ReleaseOutputRoot "$releaseName-portable-e2e.json"
$powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
if ([string]::IsNullOrWhiteSpace($NodeCommand)) {
    $npx = Get-Command npx.cmd -ErrorAction SilentlyContinue
    if ($null -eq $npx) {
        $npx = Get-Command npx -ErrorAction SilentlyContinue
    }
    if ($null -ne $npx) {
        $NodeCommand = $npx.Path
    }
}

function Assert-UnderRoot([string]$Path, [string]$Root) {
    $fullPath = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    $fullRoot = [System.IO.Path]::GetFullPath($Root).TrimEnd('\')
    if (-not $fullPath.StartsWith("$fullRoot\", [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Unsafe certification path outside root: $fullPath"
    }
}

function Get-FreeTcpPort {
    $listener = [System.Net.Sockets.TcpListener]::new(
        [System.Net.IPAddress]::Loopback, 0)
    try {
        $listener.Start()
        return ([System.Net.IPEndPoint]$listener.LocalEndpoint).Port
    } finally {
        $listener.Stop()
    }
}

function Wait-Http([string]$Url, [int]$TimeoutSeconds = 30) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $lastError = ''
    while ([DateTime]::UtcNow -lt $deadline) {
        try {
            $response = Invoke-WebRequest -UseBasicParsing -Uri $Url -TimeoutSec 3
            if ($response.StatusCode -eq 200) {
                return $response
            }
            $lastError = "HTTP $($response.StatusCode)"
        } catch {
            $lastError = $_.Exception.Message
        }
        Start-Sleep -Milliseconds 200
    }
    throw "HTTP readiness timed out for $Url`: $lastError"
}

function Invoke-Json([string]$Url) {
    return (Wait-Http -Url $Url).Content | ConvertFrom-Json
}

function Start-PortableService(
    [string]$ReleaseRoot,
    [string]$Workspace,
    [int]$Port,
    [string]$ShutdownFile,
    [string]$LogPrefix
) {
    New-Item -ItemType Directory -Force -Path $Workspace | Out-Null
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $LogPrefix) | Out-Null
    Remove-Item -LiteralPath $ShutdownFile -Force -ErrorAction SilentlyContinue
    $stdoutPath = "$LogPrefix.stdout.log"
    $stderrPath = "$LogPrefix.stderr.log"
    Remove-Item -LiteralPath $stdoutPath, $stderrPath -Force -ErrorAction SilentlyContinue

    $environmentNames = @(
        'PYTHONPATH',
        'OPENOCEAN_REPO_ROOT',
        'OPENOCEAN_APP_HOST',
        'OPENOCEAN_PLUGIN_STORE',
        'OPENOCEAN_UI_DIST'
    )
    $savedEnvironment = @{}
    foreach ($name in $environmentNames) {
        $savedEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
        [Environment]::SetEnvironmentVariable($name, $null, 'Process')
    }
    $savedPath = $env:Path
    try {
        $env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
        $startScript = Join-Path $ReleaseRoot 'start_openocean.ps1'
        $arguments = @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', "`"$startScript`"",
            '-Port', [string]$Port,
            '-Workspace', "`"$Workspace`"",
            '-ShutdownFile', "`"$ShutdownFile`""
        )
        $process = Start-Process -FilePath $powershell `
            -ArgumentList $arguments `
            -RedirectStandardOutput $stdoutPath `
            -RedirectStandardError $stderrPath `
            -WindowStyle Hidden `
            -PassThru
        # Materialize the OS handle while the process is alive. Windows
        # PowerShell otherwise loses ExitCode after a short-lived process exits.
        $null = $process.Handle
    } finally {
        $env:Path = $savedPath
        foreach ($name in $environmentNames) {
            [Environment]::SetEnvironmentVariable(
                $name, $savedEnvironment[$name], 'Process')
        }
    }

    try {
        Wait-Http -Url "http://127.0.0.1:$Port/api/contract" -TimeoutSeconds 45 | Out-Null
    } catch {
        if (-not $process.HasExited) {
            & taskkill.exe /PID $process.Id /T /F | Out-Null
        }
        $stdout = if (Test-Path -LiteralPath $stdoutPath) {
            Get-Content -LiteralPath $stdoutPath -Raw
        } else { '' }
        $stderr = if (Test-Path -LiteralPath $stderrPath) {
            Get-Content -LiteralPath $stderrPath -Raw
        } else { '' }
        throw "Portable service failed to start.`nstdout:`n$stdout`nstderr:`n$stderr`n$($_.Exception.Message)"
    }
    return [pscustomobject]@{
        process = $process
        shutdown_file = $ShutdownFile
        stdout = $stdoutPath
        stderr = $stderrPath
        port = $Port
    }
}

function Stop-PortableService($Service, [int]$TimeoutSeconds = 30) {
    [System.IO.File]::WriteAllText(
        $Service.shutdown_file,
        "shutdown`n",
        [System.Text.UTF8Encoding]::new($false))
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $Service.process.Refresh()
        if ($Service.process.HasExited) {
            $Service.process.WaitForExit()
            $exitCode = $Service.process.ExitCode
            if ($null -eq $exitCode) {
                throw 'Portable service exited without an observable exit code.'
            }
            if ([int]$exitCode -ne 0) {
                throw "Portable service exited with code $exitCode."
            }
            return
        }
        Start-Sleep -Milliseconds 200
    }
    & taskkill.exe /PID $Service.process.Id /T /F | Out-Null
    throw 'Portable service did not exit cleanly after the shutdown marker.'
}

function Assert-NoPortableProcesses([string]$Root) {
    Start-Sleep -Milliseconds 500
    $normalizedRoot = [System.IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $remaining = @(Get-CimInstance Win32_Process | Where-Object {
        -not [string]::IsNullOrWhiteSpace($_.ExecutablePath) -and
        ([System.IO.Path]::GetFullPath($_.ExecutablePath)).StartsWith(
            $normalizedRoot, [System.StringComparison]::OrdinalIgnoreCase)
    })
    if ($remaining.Count -ne 0) {
        throw "Portable processes remain after shutdown: $($remaining.Name -join ', ')"
    }
}

function Invoke-ReleaseVerify([string]$ReleaseRoot) {
    & $powershell -NoProfile -ExecutionPolicy Bypass `
        -File (Join-Path $ReleaseRoot 'verify_openocean.ps1') `
        -ReleaseRoot $ReleaseRoot
    if ($LASTEXITCODE -ne 0) {
        throw "Release verification failed at $ReleaseRoot"
    }
}

function Invoke-RealRayModeE2E(
    [string]$BaseUrl,
    [string]$Workspace,
    [string]$BundledPluginRoot
) {
    if (-not (Test-Path -LiteralPath $NodeCommand -PathType Leaf)) {
        throw "Playwright command is unavailable: $NodeCommand"
    }
    $savedBaseUrl = $env:PBE08_E2E_BASE_URL
    $savedWorkspace = $env:PBE08_E2E_WORKSPACE
    $savedPluginDist = $env:OPENOCEAN_RAYMODE_PLUGIN_DIST
    try {
        $env:PBE08_E2E_BASE_URL = $BaseUrl
        $env:PBE08_E2E_WORKSPACE = $Workspace.Replace('\', '/')
        $env:OPENOCEAN_RAYMODE_PLUGIN_DIST = $BundledPluginRoot.Replace('\', '/')
        Push-Location $DistributionRoot
        try {
            & $NodeCommand playwright test e2e/real/raymode-visual-closure.spec.ts `
                --config playwright.real.config.ts
            if ($LASTEXITCODE -ne 0) {
                throw "Portable RayMode browser E2E failed with exit code $LASTEXITCODE"
            }
        } finally {
            Pop-Location
        }
    } finally {
        $env:PBE08_E2E_BASE_URL = $savedBaseUrl
        $env:PBE08_E2E_WORKSPACE = $savedWorkspace
        $env:OPENOCEAN_RAYMODE_PLUGIN_DIST = $savedPluginDist
    }
}

if (-not (Test-Path -LiteralPath $zipPath -PathType Leaf)) {
    throw "Portable release ZIP is missing: $zipPath"
}
if (-not (Test-Path -LiteralPath $zipHashPath -PathType Leaf)) {
    throw "Portable release checksum is missing: $zipHashPath"
}
$expectedZipHash = ((Get-Content -LiteralPath $zipHashPath -Raw).Trim() -split '\s+')[0]
$actualZipHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $zipPath).Hash.ToLowerInvariant()
if ($expectedZipHash -ne $actualZipHash) {
    throw 'Portable release ZIP digest does not match its checksum file.'
}

$artifactsRoot = Join-Path $DistributionRoot 'artifacts'
Assert-UnderRoot -Path $CertificationRoot -Root $artifactsRoot
Remove-Item -LiteralPath $CertificationRoot -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $CertificationRoot | Out-Null
$firstPathName = "$([char]0x4fbf)$([char]0x643a) $([char]0x9a8c)$([char]0x6536) $([char]0x4e00)"
$movedPathName = "$([char]0x79fb)$([char]0x52a8) $([char]0x540e) $([char]0x9a8c)$([char]0x6536) $([char]0x4e8c)"
$firstExtractRoot = Join-Path $CertificationRoot $firstPathName
$movedExtractRoot = Join-Path $CertificationRoot $movedPathName
New-Item -ItemType Directory -Force -Path $firstExtractRoot | Out-Null
Expand-Archive -LiteralPath $zipPath -DestinationPath $firstExtractRoot -Force
$releaseRoot = Join-Path $firstExtractRoot $releaseName
Invoke-ReleaseVerify -ReleaseRoot $releaseRoot

$firstWorkspace = Join-Path $CertificationRoot 'workspace-first'
$firstShutdown = Join-Path $firstWorkspace 'service.stop'
$firstService = $null
try {
    $firstPort = Get-FreeTcpPort
    $firstService = Start-PortableService `
        -ReleaseRoot $releaseRoot `
        -Workspace $firstWorkspace `
        -Port $firstPort `
        -ShutdownFile $firstShutdown `
        -LogPrefix (Join-Path $CertificationRoot 'logs\first')
    $baseUrl = "http://127.0.0.1:$firstPort"
    $contract = Invoke-Json "$baseUrl/api/contract"
    if ($contract.product_version -ne $productVersion) {
        throw "Portable contract version mismatch: $($contract.product_version)"
    }
    if ($contract.build_type -ne 'Release' -or $contract.target_arch -ne 'windows-x86_64') {
        throw 'Portable contract does not report the certified build identity.'
    }
    $rootResponse = Wait-Http -Url "$baseUrl/"
    if ($rootResponse.Content -notmatch '<!doctype html') {
        throw 'Portable Studio root did not return the built UI.'
    }
    $plugins = Invoke-Json "$baseUrl/api/plugins"
    $pluginIds = @($plugins.packages | ForEach-Object { $_.plugin_id })
    foreach ($requiredPlugin in @(
        'openocean.bellhop.compute',
        'openocean.bellhop.shd_writer'
    )) {
        if ($requiredPlugin -notin $pluginIds) {
            throw "Bundled plugin was not registered: $requiredPlugin"
        }
    }

    Invoke-RealRayModeE2E `
        -BaseUrl $baseUrl `
        -Workspace $firstWorkspace `
        -BundledPluginRoot (Join-Path $releaseRoot 'plugins\bundled')
    $resources = Invoke-Json "$baseUrl/api/ops/resources"
    if (-not $resources.quiescent) {
        throw 'Engine resources are not quiescent after the portable OOB run.'
    }
    $runs = Invoke-Json "$baseUrl/api/ops/runs"
    $completedRuns = @($runs.runs | Where-Object { $_.lifecycle -eq 'completed' })
    if ($completedRuns.Count -eq 0) {
        throw 'Portable RayMode run did not produce a completed run record.'
    }
} finally {
    if ($null -ne $firstService -and -not $firstService.process.HasExited) {
        Stop-PortableService -Service $firstService
    }
}
Assert-NoPortableProcesses -Root $CertificationRoot

$shdFiles = @(Get-ChildItem -LiteralPath $firstWorkspace -Recurse -Filter '*.shd' -File)
$snapshotFiles = @(Get-ChildItem -LiteralPath $firstWorkspace -Recurse -Filter 'snapshot.json' -File)
$reportFiles = @(Get-ChildItem -LiteralPath $firstWorkspace -Recurse -Filter 'report.html' -File)
if ($shdFiles.Count -ne 1 -or $snapshotFiles.Count -lt 1 -or $reportFiles.Count -lt 1) {
    throw 'Portable E2E artifacts are incomplete or ambiguous.'
}
$shd = $shdFiles[0]
$shdDigest = (Get-FileHash -Algorithm SHA256 -LiteralPath $shd.FullName).Hash.ToLowerInvariant()

New-Item -ItemType Directory -Force -Path $movedExtractRoot | Out-Null
$movedReleaseRoot = Join-Path $movedExtractRoot $releaseName
Move-Item -LiteralPath $releaseRoot -Destination $movedReleaseRoot
Invoke-ReleaseVerify -ReleaseRoot $movedReleaseRoot

$secondWorkspace = Join-Path $CertificationRoot 'workspace-second'
$secondShutdown = Join-Path $secondWorkspace 'service.stop'
$secondService = $null
try {
    $secondPort = Get-FreeTcpPort
    $secondService = Start-PortableService `
        -ReleaseRoot $movedReleaseRoot `
        -Workspace $secondWorkspace `
        -Port $secondPort `
        -ShutdownFile $secondShutdown `
        -LogPrefix (Join-Path $CertificationRoot 'logs\second')
    $secondBaseUrl = "http://127.0.0.1:$secondPort"
    $movedContract = Invoke-Json "$secondBaseUrl/api/contract"
    if ($movedContract.product_version -ne $productVersion) {
        throw 'Relocated release reported a different product version.'
    }
    $movedPlugins = Invoke-Json "$secondBaseUrl/api/plugins"
    if (@($movedPlugins.packages).Count -lt 2) {
        throw 'Relocated release did not seed both bundled plugins.'
    }
} finally {
    if ($null -ne $secondService -and -not $secondService.process.HasExited) {
        Stop-PortableService -Service $secondService
    }
}
Assert-NoPortableProcesses -Root $CertificationRoot

$report = [ordered]@{
    format = 'openocean.portable_e2e_report'
    format_version = 1
    ok = $true
    product_version = $productVersion
    source_commit = [string]$contract.source_commit
    build_type = [string]$contract.build_type
    target_arch = [string]$contract.target_arch
    zip = $zipPath.Replace('\', '/')
    zip_bytes = (Get-Item -LiteralPath $zipPath).Length
    zip_sha256 = $actualZipHash
    first_release_root = $releaseRoot.Replace('\', '/')
    relocated_release_root = $movedReleaseRoot.Replace('\', '/')
    bundled_plugins = @($plugins.packages | ForEach-Object {
        [ordered]@{
            plugin_id = $_.plugin_id
            plugin_version = $_.plugin_version
            package_digest = $_.package_digest
        }
    })
    shd = [ordered]@{
        path = $shd.FullName.Replace('\', '/')
        bytes = $shd.Length
        sha256 = $shdDigest
    }
    snapshot_count = $snapshotFiles.Count
    report_count = $reportFiles.Count
    resource_quiescent = [bool]$resources.quiescent
    graceful_shutdown = $true
    relocated_start = $true
    generated_at_utc = [DateTime]::UtcNow.ToString('o')
}
[System.IO.File]::WriteAllText(
    $reportPath,
    ($report | ConvertTo-Json -Depth 10),
    [System.Text.UTF8Encoding]::new($false))
$report | ConvertTo-Json -Depth 10

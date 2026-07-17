[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Root,
    [string]$Objdump = 'objdump.exe',
    [string]$JsonOutput = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$Root = [System.IO.Path]::GetFullPath($Root)
if (-not (Test-Path -LiteralPath $Root -PathType Container)) {
    throw "PE closure root does not exist: $Root"
}

$objdumpCommand = Get-Command $Objdump -ErrorAction SilentlyContinue
if ($null -eq $objdumpCommand) {
    throw "objdump is not available: $Objdump"
}

function Test-SystemDll([string]$Name) {
    if ($Name -match '^(api-ms-win-|ext-ms-win-)') {
        return $true
    }
    foreach ($directory in @(
        (Join-Path $env:WINDIR 'System32'),
        (Join-Path $env:WINDIR 'SysWOW64')
    )) {
        if (Test-Path -LiteralPath (Join-Path $directory $Name) -PathType Leaf) {
            return $true
        }
    }
    return $false
}

$peFiles = @(Get-ChildItem -LiteralPath $Root -Recurse -File |
    Where-Object { $_.Extension -in @('.exe', '.dll', '.pyd') } |
    Sort-Object FullName)
$componentFilesByName = @{}
foreach ($componentFile in $peFiles) {
    $key = $componentFile.Name.ToLowerInvariant()
    if (-not $componentFilesByName.ContainsKey($key)) {
        $componentFilesByName[$key] = [System.Collections.Generic.List[string]]::new()
    }
    $componentFilesByName[$key].Add($componentFile.FullName)
}
$missing = [System.Collections.Generic.List[object]]::new()
$checkedImports = 0
foreach ($file in $peFiles) {
    $output = & $objdumpCommand.Source -p $file.FullName 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "objdump failed for $($file.FullName)"
    }
    $imports = @($output | Select-String 'DLL Name:' | ForEach-Object {
        $_.Line.Split(':', 2)[1].Trim()
    } | Sort-Object -Unique)
    foreach ($import in $imports) {
        $checkedImports += 1
        if (Test-SystemDll $import) {
            continue
        }
        $local = Join-Path $file.DirectoryName $import
        if (Test-Path -LiteralPath $local -PathType Leaf) {
            continue
        }
        $key = $import.ToLowerInvariant()
        $componentCandidates = @(if ($componentFilesByName.ContainsKey($key)) {
            $componentFilesByName[$key]
        })
        if ($componentCandidates.Count -eq 1) {
            continue
        }
        $missing.Add([ordered]@{
            binary = $file.FullName.Substring($Root.Length).TrimStart('\').Replace('\', '/')
            dependency = $import
            reason = if ($componentCandidates.Count -eq 0) {
                'not_found_in_component'
            } else {
                'ambiguous_component_dependency'
            }
            candidates = @($componentCandidates | ForEach-Object {
                $_.Substring($Root.Length).TrimStart('\').Replace('\', '/')
            })
        })
    }
}

$report = [ordered]@{
    ok = $missing.Count -eq 0
    root = $Root.Replace('\', '/')
    pe_file_count = $peFiles.Count
    checked_import_count = $checkedImports
    missing = @($missing)
}
$json = $report | ConvertTo-Json -Depth 6
if (-not [string]::IsNullOrWhiteSpace($JsonOutput)) {
    $outputPath = [System.IO.Path]::GetFullPath($JsonOutput)
    $parent = Split-Path -Parent $outputPath
    if (-not [string]::IsNullOrWhiteSpace($parent)) {
        New-Item -ItemType Directory -Force -Path $parent | Out-Null
    }
    [System.IO.File]::WriteAllText($outputPath, $json, [System.Text.UTF8Encoding]::new($false))
}
$json
if ($missing.Count -ne 0) {
    exit 2
}

<#
.SYNOPSIS
    Runs the biorand-re0 generator agent against the BioRand beta server.

.DESCRIPTION
    Reads the server URL and API key from ~/.biorand/re0-beta.json so the key never appears on the
    command line you type or in shell history:

        { "apiUrl": "https://beta-api.biorand.net", "apiKey": "<key>" }

    Builds src/biorand-re0 (Release) unless -NoBuild is given, then runs
    `biorand-re0 agent <apiUrl> -k <key> -i <game dir> --beta` until Ctrl+C.

.PARAMETER GameDir
    The Resident Evil 0 HD install folder. Defaults to $env:RE0_GAME_DIR.

.PARAMETER ConfigPath
    The config file. Defaults to ~/.biorand/re0-beta.json.

.PARAMETER NoBuild
    Skip `dotnet build` and run the existing Release build.

.EXAMPLE
    ./tools/run-beta-agent.ps1 -GameDir 'C:\Games\Resident Evil 0'
#>
[CmdletBinding()]
param(
    [string]$GameDir = $env:RE0_GAME_DIR,
    [string]$ConfigPath = (Join-Path $HOME '.biorand/re0-beta.json'),
    [switch]$NoBuild
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $ConfigPath)) {
    throw "Config not found: $ConfigPath. Create it with { `"apiUrl`": `"https://beta-api.biorand.net`", `"apiKey`": `"<key>`" }."
}
$config = Get-Content -LiteralPath $ConfigPath -Raw | ConvertFrom-Json
if ([string]::IsNullOrWhiteSpace($config.apiUrl)) { throw "apiUrl missing from $ConfigPath" }
if ([string]::IsNullOrWhiteSpace($config.apiKey)) { throw "apiKey missing from $ConfigPath" }
if ([string]::IsNullOrWhiteSpace($GameDir)) { throw 'Game directory not given: pass -GameDir or set $env:RE0_GAME_DIR.' }
if (-not (Test-Path -LiteralPath $GameDir -PathType Container)) { throw "Game directory not found: $GameDir" }

$repoRoot = Split-Path -Parent $PSScriptRoot
$project = Join-Path $repoRoot 'src/biorand-re0'

if (-not $NoBuild) {
    dotnet build $project -c Release --nologo -v quiet
    if ($LASTEXITCODE -ne 0) { throw "dotnet build failed ($LASTEXITCODE)" }
}

$exe = Get-ChildItem -Path (Join-Path $project 'bin/Release') -Recurse -Include 'biorand-re0.exe', 'biorand-re0' -File |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $exe) { throw "biorand-re0 not built; run without -NoBuild." }

Write-Host "Running agent for $($config.apiUrl.TrimEnd('/')) (Ctrl+C to stop)"
& $exe.FullName agent $config.apiUrl.TrimEnd('/') -k $config.apiKey -i $GameDir --beta
exit $LASTEXITCODE

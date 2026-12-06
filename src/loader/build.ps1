<#
.SYNOPSIS
Builds the dinput8.dll loader (Win32 Release) and copies it to src/BioRand.RE0/data/dinput8.dll
so the generator embeds it.

.PARAMETER BuildDir
CMake build folder. Default: <repo>/artifacts/loader.

.PARAMETER Configuration
Release (default) or Debug.
#>
[CmdletBinding()]
param([string]$BuildDir, [string]$Configuration = 'Release')

$ErrorActionPreference = 'Stop'
$repo = Resolve-Path (Join-Path $PSScriptRoot '../..')
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'artifacts/loader' }

$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if ($cmake) { $cmake = $cmake.Source }
else {
    # Fall back to the CMake that ships with Visual Studio.
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'cmake not found. Install CMake or Visual Studio with the C++ tools.' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $cmake = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    if (-not (Test-Path $cmake)) { throw 'cmake not found.' }
}

& $cmake -S $PSScriptRoot -B $BuildDir -A Win32
if ($LASTEXITCODE) { throw 'cmake configure failed' }
& $cmake --build $BuildDir --config $Configuration
if ($LASTEXITCODE) { throw 'cmake build failed' }

$dll = Join-Path $BuildDir "$Configuration/dinput8.dll"
$dest = Join-Path $repo 'src/BioRand.RE0/data/dinput8.dll'
Copy-Item $dll $dest -Force
Write-Host "Built $dll"
Write-Host "Copied to $dest"

<#
.SYNOPSIS
Builds Resident Evil 0: Enhanced, the dinput8.dll mod loader (Win32 Release), and copies it to
-Destination.

.PARAMETER BuildDir
CMake build folder. Default: <repo>/artifacts/loader.

.PARAMETER Configuration
Release (default) or Debug.

.PARAMETER Destination
Where to copy dinput8.dll. Default: <repo>/src/BioRand.RE0/data/dinput8.dll, where the BioRand
generator embeds it to ship with every seed.
#>
[CmdletBinding()]
param([string]$BuildDir, [string]$Configuration = 'Release', [string]$Destination)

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
$dest = if ($Destination) { $Destination } else { Join-Path $repo 'src/BioRand.RE0/data/dinput8.dll' }
Copy-Item $dll $dest -Force
Write-Host "Built $dll"
Write-Host "Copied to $dest"

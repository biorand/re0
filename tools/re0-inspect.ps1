# Runs tools/re0-inspect (an external memory inspector for a running re0hd.exe; see its Program.cs
# header and the wiki page Co-op, "Tools: re0-inspect"). Builds it into artifacts/re0-inspect the first
# time, or again with -Build.
#
#   ./tools/re0-inspect.ps1 -p A players
#   ./tools/re0-inspect.ps1 -p B "phase ; event ; threads"
#   ./tools/re0-inspect.ps1 diff A B flags
#   ./tools/re0-inspect.ps1 -Build
# (No [CmdletBinding]: its common parameters would make the inspector's -p ambiguous.)
param([switch]$Build)
$CommandArgs = $args

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = Join-Path $repo 'artifacts/re0-inspect'
$exe = Join-Path $out 're0-inspect.exe'
if ($Build -or -not (Test-Path $exe)) {
    dotnet build (Join-Path $PSScriptRoot 're0-inspect/Re0Inspect.csproj') -c Release -o $out --nologo -v q | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "re0-inspect: build failed" }
}
if ($CommandArgs) {
    & $exe @CommandArgs
    exit $LASTEXITCODE
}

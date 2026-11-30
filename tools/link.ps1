$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'capacity_diagnostics.ps1')
# powershell.exe -File interprets e.g. -LE:\sdk as a named parameter with
# a colon. Read the original process argv so GCC receives it unchanged.
$argv = [Environment]::GetCommandLineArgs()
$first = [Array]::IndexOf($argv, '-File') + 2
Invoke-CapacityTool $argv[$first] $argv[($first + 1)..($argv.Length - 1)]
exit $LASTEXITCODE

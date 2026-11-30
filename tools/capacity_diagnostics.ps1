# Keep native diagnostics intact; only summarize confirmed capacity failures.
function Invoke-CapacityTool([string]$Program, [string[]]$Arguments) {
    $native = (Get-Command -Name $Program -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
    $ErrorActionPreference = 'Continue' # Windows PowerShell wraps redirected stderr as ErrorRecord.
    $lastDiagnostic = $null
    & $native @Arguments 2>&1 | ForEach-Object {
        if ($_ -is [System.Management.Automation.ErrorRecord] -and $_.FullyQualifiedErrorId -notlike 'NativeCommandError*') { throw $_ }
        $line = $_.ToString()
        if ($_ -is [System.Management.Automation.ErrorRecord]) { [Console]::Error.WriteLine($line) }
        else { Write-Host $line }
        if ($line -match 'region [`'']SRAM[''] overflowed by ([0-9]+) bytes\s*$') {
            $lastDiagnostic = "Sketch does not fit: CI130x SRAM overflow by $($Matches[1]) bytes (code and data share SRAM)."
        } elseif ($line -match '^Error: (non-user-code partitions do not fit in Flash: .+|user-code exceeds the Flash layout limit: .+|user-code exceeds --user-code-capacity: .+)$') {
            $lastDiagnostic = "Sketch does not fit: $($Matches[1])"
        }
    }
    if ($LASTEXITCODE -ne 0 -and $lastDiagnostic) { [Console]::Error.WriteLine($lastDiagnostic) }
}

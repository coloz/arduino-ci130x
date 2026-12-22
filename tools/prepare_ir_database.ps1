[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $true)][string]$PlatformPath,
    [Parameter(Mandatory = $true)][string]$Chip
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$databaseName = '[50000]ir_data_2024_08_16.bin'
$databaseSize = 70716L
$databaseHash = 'F7E3680B45F9ABE56C6D3E16D1BBFFD7336E286D0B0DABED20E1D2B4854B97D0'
$manifestName = '.chipintelli-ir-database.json'
$guidance = 'Declare #define CHIPINTELLI_IR_DATABASE 0 or 1 exactly once, unconditionally at the top level of the main sketch; conditional definitions, aliases and #undef are not supported.'

function Resolve-IRSource {
    param([string]$Path)
    $candidates = @($Path)
    if (-not [IO.Path]::HasExtension($Path)) { $candidates += @(($Path + '.ino'), ($Path + '.cpp')) }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return (Resolve-Path -LiteralPath $candidate).Path }
    }
    throw "Arduino source file not found. Tried: $($candidates -join ', ')"
}

function Get-IRDatabaseSetting {
    param([string]$Path)
    # Keep an omitted declaration distinct from an explicit opt-out.
    $text = [string](Get-Content -LiteralPath $Path -Raw -Encoding UTF8)
    # Translation phase 2 precedes comment handling, including continued //.
    $text = [regex]::Replace($text, '\\\r?\n', '')
    $pattern = '//[^\n]*|/\*[\s\S]*?\*/|R"(?<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)\k<delimiter>"|"(?:\\[\s\S]|[^"\\\r\n])*"|''(?:\\[\s\S]|[^''\\\r\n])*'''
    $text = [regex]::Replace($text, $pattern, [System.Text.RegularExpressions.MatchEvaluator]{
        param($match)
        # `1 "extra"` must not become a supported declaration after masking.
        $marker = if ($match.Value.StartsWith('//') -or $match.Value.StartsWith('/*')) { ' ' } else { '@' }
        return [regex]::Replace($match.Value, '[^\r\n]', $marker)
    })
    $depth = 0
    $value = $null
    foreach ($line in ($text -split '\r?\n')) {
        $directive = [regex]::Match($line, '^\s*#\s*([A-Za-z_][A-Za-z_0-9]*)(.*)$')
        if (-not $directive.Success) { continue }
        $keyword = $directive.Groups[1].Value
        $rest = $directive.Groups[2].Value
        if ($keyword -cin @('if', 'ifdef', 'ifndef')) { $depth++ }
        elseif ($keyword -ceq 'endif') { $depth = [Math]::Max(0, $depth - 1) }
        elseif ($keyword -cin @('define', 'undef') -and
                $rest -cmatch '^\s+CHIPINTELLI_IR_DATABASE\b') {
            $declaration = [regex]::Match($rest, '^\s+CHIPINTELLI_IR_DATABASE\s+([01])\s*$')
            if ($keyword -cne 'define' -or $depth -gt 0 -or $null -ne $value -or -not $declaration.Success) {
                throw $guidance
            }
            $value = $declaration.Groups[1].Value -ceq '1'
        }
    }
    return $value
}

function Test-OfficialIRDatabase {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    # PowerShell treats our dot-prefixed staging files as hidden on Unix.
    $file = Get-Item -LiteralPath $Path -Force
    if ($file.Length -ne $databaseSize) { return $false }
    # Windows PowerShell launched from a PowerShell 7 environment may lack
    # Get-FileHash. Use the same SHA-256 implementation as the overlay merger.
    $sha256 = [Security.Cryptography.SHA256]::Create()
    try {
        $hash = $sha256.ComputeHash([IO.File]::ReadAllBytes($file.FullName))
        return [BitConverter]::ToString($hash).Replace('-', '') -ceq $databaseHash
    }
    finally { $sha256.Dispose() }
}

function Assert-IRPath {
    param([string]$Path, [string]$Root)
    $absolute = [IO.Path]::GetFullPath($Path)
    $boundary = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/')
    if (-not $absolute.StartsWith($boundary + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw "IR resource path escapes its project: $Path"
    }
    $current = $absolute
    while ($current -ne $boundary) {
        if (Test-Path -LiteralPath $current) {
            if ((Get-Item -LiteralPath $current -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "IR resource path must not be a link: $current"
            }
        }
        $current = [IO.Path]::GetDirectoryName($current)
    }
}

function Test-IRManagedManifest {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "IR managed manifest is not a file: $Path" }
    try {
        $metadata = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
        $properties = @($metadata.PSObject.Properties.Name)
        if ($properties.Count -ne 4 -or
            $metadata.schemaVersion -ne 1 -or $metadata.name -cne $databaseName -or
            $metadata.size -ne $databaseSize -or $metadata.sha256 -cne $databaseHash) {
            throw 'Unexpected metadata'
        }
    }
    catch { throw "Invalid IR managed manifest; preserving files: $Path" }
    return $true
}

function Test-LegacyBlocklyCopy {
    param([string]$Project, [string]$Target)
    # Archives can omit the managed receipt. Only exclude a staged copy
    # with an intact counterpart in the original aily blockly project.
    if (-not (Test-Path -LiteralPath $Target -PathType Leaf)) { return $false }
    $package = Join-Path $Project 'package.json'
    $abi = Join-Path $Project 'project.abi'
    $original = Join-Path $Project "src/recursos/user_file_entries/$databaseName"
    foreach ($path in @($package, $abi, $original, $Target)) {
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
        Assert-IRPath -Path $path -Root $Project
    }
    try {
        $json = Get-Content -LiteralPath $package -Raw -Encoding UTF8
        if (-not $json.TrimStart().StartsWith('{')) { return $false }
        $metadata = $json | ConvertFrom-Json
        $fields = $metadata.PSObject.Properties
        if ($metadata.name -isnot [string] -or -not $metadata.name.Trim() -or
            ($fields['type'] -and $metadata.type -ceq 'coder') -or
            ($fields['arduinoSketch'] -and $metadata.arduinoSketch -is [bool] -and
             $metadata.arduinoSketch)) { return $false }
    }
    catch { return $false }
    foreach ($path in @($original, $Target)) {
        $entries = [IO.Path]::GetDirectoryName($path)
        $matches50000 = @(Get-ChildItem -LiteralPath $entries -Force | Where-Object { $_.Name -cmatch '^\[0*50000\]' })
        if ($matches50000.Count -ne 1 -or $matches50000[0].Name -cne $databaseName -or
            $matches50000[0].LinkType -eq 'HardLink' -or
            -not (Test-OfficialIRDatabase -Path $path)) { return $false }
    }
    return $true
}

function Publish-IRDatabase {
    param([string]$Database, [string]$Target, [string]$Manifest)
    $directory = [IO.Path]::GetDirectoryName($Target)
    # Keep both staging names shorter than the database for Windows PowerShell's MAX_PATH limit.
    $temporary = Join-Path $directory ('.ir-' + [IO.Path]::GetRandomFileName() + '.tmp')
    $receipt = Join-Path $directory ('.meta-' + [IO.Path]::GetRandomFileName() + '.tmp')
    try {
        [IO.File]::Copy($Database, $temporary, $false)
        if (-not (Test-OfficialIRDatabase -Path $temporary)) { throw "Official IR database changed while copying: $Database" }
        if (-not (Test-Path -LiteralPath $Manifest)) {
            $metadata = [ordered]@{ schemaVersion = 1; name = $databaseName; size = $databaseSize; sha256 = $databaseHash }
            [IO.File]::WriteAllText($receipt, (($metadata | ConvertTo-Json) + "`n"), [Text.UTF8Encoding]::new($false))
            [IO.File]::Move($receipt, $Manifest)
        }
        # Receipt first: interrupted publication remains managed and repairable.
        # File.Move on the same volume is atomic and refuses existing targets.
        [IO.File]::Move($temporary, $Target)
    }
    finally {
        foreach ($path in @($temporary, $receipt)) {
            if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path -Force }
        }
    }
}

try {
    $sourcePath = Resolve-IRSource -Path $Source
    $sketch = [IO.Path]::GetDirectoryName($sourcePath)
    $temporary = [IO.Path]::GetDirectoryName($sketch)
    $project = $null
    if ([IO.Path]::GetFileName($sketch) -ieq 'sketch' -and [IO.Path]::GetFileName($temporary) -ieq '.temp') {
        # Reject staging junctions pointing back into src, even with a receipt.
        $project = [IO.Path]::GetDirectoryName($temporary)
        Assert-IRPath -Path $sourcePath -Root $project
    }
    $setting = Get-IRDatabaseSetting -Path $sourcePath
    $enabled = $setting -eq $true
    if ($enabled -and $Chip -ieq 'ci1302') {
        throw 'CHIPINTELLI_IR_DATABASE=1 requires CI1303/CI1306 (4 MB); the CI1302 standard resource layout has insufficient capacity. Remove the macro or use 0 for Raw/NEC.'
    }
    $database = Join-Path $PlatformPath "libraries/ChipIntelliIR/examples/AirConditioner/recursos/user_file_entries/$databaseName"
    if ($enabled -and -not (Test-OfficialIRDatabase -Path $database)) {
        throw "Official IR database is missing or fails the 70716-byte/SHA-256 check: $database"
    }
    # The packager consumes sketch-local resources. For aily blockly this is the
    # staged .temp/sketch tree; the original project remains a build input.
    $entries = Join-Path $sketch 'recursos/user_file_entries'
    $target = Join-Path $entries $databaseName
    $manifest = Join-Path $entries $manifestName
    if (-not $enabled -and -not (Test-Path -LiteralPath $manifest)) {
        if ($project -and [IO.Path]::GetFileName($temporary) -ceq '.temp' -and
            [IO.Path]::GetFileName($sketch) -ceq 'sketch' -and
            [IO.Path]::GetFileName($sourcePath) -ceq 'sketch.ino' -and
            (Test-LegacyBlocklyCopy -Project $project -Target $target)) {
            if ($setting -eq $false -or $Chip -ieq 'ci1302') {
                Remove-Item -LiteralPath $target
                Write-Host "CI13XX excluded unmarked IR database from staged sketch only: $target"
            }
            else {
                Write-Warning 'CI13XX keeping unmarked IR database in staged sketch. Define CHIPINTELLI_IR_DATABASE 0 to exclude it or 1 to enable it.'
            }
        }
        return
    }
    foreach ($path in @($entries, $target, $manifest)) { Assert-IRPath -Path $path -Root $sketch }
    if ((Test-Path -LiteralPath $entries) -and -not (Test-Path -LiteralPath $entries -PathType Container)) {
        throw "IR entries path is not a directory: $entries"
    }

    $managed = Test-IRManagedManifest -Path $manifest
    if ($enabled) {
        $matchingFiles = 0
        if (Test-Path -LiteralPath $entries -PathType Container) {
            foreach ($entry in (Get-ChildItem -LiteralPath $entries -Force)) {
                $id = [regex]::Match($entry.Name, '^\[(\d+)\]')
                if ($id.Success -and $id.Groups[1].Value.TrimStart('0') -ceq '50000') {
                    Assert-IRPath -Path $entry.FullName -Root $sketch
                    if ($entry.Extension -ine '.bin' -or -not (Test-OfficialIRDatabase -Path $entry.FullName)) {
                        throw "IR resource ID 50000 conflicts with the official database; preserving user file: $($entry.FullName)"
                    }
                    $matchingFiles++
                }
            }
            if ($matchingFiles -gt 1) { throw "Duplicate IR resource ID 50000 in $entries; keep one official .bin file." }
        }
        if ($matchingFiles -eq 1) {
            Write-Host "CI13XX IR database already present: $entries"
        }
        else {
            [IO.Directory]::CreateDirectory($entries) | Out-Null
            Publish-IRDatabase -Database $database -Target $target -Manifest $manifest
            Write-Host "CI13XX optional IR database prepared: $target"
        }
    }
    elseif ($managed) {
        if (Test-OfficialIRDatabase -Path $target) {
            Remove-Item -LiteralPath $target -Force
            Write-Host "CI13XX disabled managed IR database removed: $target"
        }
        elseif (Test-Path -LiteralPath $target) {
            Write-Host "CI13XX modified IR database preserved as user-owned: $target"
        }
        Remove-Item -LiteralPath $manifest -Force
    }
}
catch {
    Write-Error "CI13XX IR database preparation failed: $($_.Exception.Message)"
    exit 1
}

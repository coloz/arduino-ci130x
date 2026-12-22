[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Elf,

    [Parameter(Mandatory = $true)]
    [string]$Source,

    [Parameter(Mandatory = $true)]
    [string]$Output,

    [Parameter(Mandatory = $true)]
    [string]$FirmwareOutput,

    [Parameter(Mandatory = $true)]
    [string]$Objcopy,

    [Parameter(Mandatory = $true)]
    [string]$PlatformPath,

    [Parameter(Mandatory = $true)]
    [string]$CitoolCli,

    [Parameter(Mandatory = $true)]
    [string]$ServiceUrl,

    [Parameter(Mandatory = $true)]
    [string]$ProjectResources,

    [Parameter(Mandatory = $true)]
    [ValidateSet('ci1302', 'ci1303', 'ci1306')]
    [string]$Chip,

    [Parameter(Mandatory = $true)]
    [ValidateSet('aec', 'null', 'cwsl_aec', 'cwsl')]
    [string]$Algorithm,

    [Parameter(Mandatory = $true)]
    [ValidateRange(1, [long]::MaxValue)]
    [long]$MaxUserCodeSize
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'capacity_diagnostics.ps1')

function Resolve-ArduinoSource {
    param([Parameter(Mandatory = $true)][string]$Path)

    $candidates = [System.Collections.Generic.List[string]]::new()
    $candidates.Add($Path)
    if (-not [System.IO.Path]::HasExtension($Path)) {
        $candidates.Add($Path + '.ino')
    }

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }

    throw "Arduino source file not found. Tried: $($candidates -join ', ')"
}

function Get-ArduinoAssetRoot {
    param([Parameter(Mandatory = $true)][string]$SourcePath)

    $sourceDirectory = Split-Path -Parent $SourcePath
    $temporaryDirectory = Split-Path -Parent $sourceDirectory
    if ((Split-Path -Leaf $sourceDirectory) -ieq 'sketch' -and
        (Split-Path -Leaf $temporaryDirectory) -ieq '.temp') {
        return (Split-Path -Parent $temporaryDirectory)
    }
    return $sourceDirectory
}

function Find-UserFileOverlay {
    param(
        [Parameter(Mandatory = $true)][string]$EntriesDirectory,
        [Parameter(Mandatory = $true)][uint16]$EntryId
    )

    if (-not (Test-Path -LiteralPath $EntriesDirectory -PathType Container)) {
        return $null
    }

    foreach ($file in @(Get-ChildItem -LiteralPath $EntriesDirectory -File)) {
        if ($file.Name -notmatch '^\[(?<id>[0-9]+)\].*\.bin$') {
            continue
        }

        [System.Numerics.BigInteger]$parsedId = 0
        if ([System.Numerics.BigInteger]::TryParse(
                $Matches.id, [ref]$parsedId) -and
            $parsedId -eq $EntryId) {
            return $file
        }
    }
    return $null
}

function Get-UserFileOverlayDirectories {
    param(
        [Parameter(Mandatory = $true)][string]$ResourcesBase,
        [Parameter(Mandatory = $true)][string]$ProfileResources
    )

    $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($root in @($ResourcesBase, $ProfileResources)) {
        $directory = [IO.Path]::GetFullPath((Join-Path $root 'user_file_entries'))
        if (-not $seen.Add($directory)) {
            continue
        }
        if ((Test-Path -LiteralPath $directory) -and
            -not (Test-Path -LiteralPath $directory -PathType Container)) {
            throw "Project user_file_entries path is not a directory: $directory"
        }
        $directory
    }
}

function Test-UserFileContainsEntry {
    param(
        [Parameter(Mandatory = $true)][string]$UserFile,
        [Parameter(Mandatory = $true)][uint16]$EntryId
    )

    $buffer = [IO.File]::ReadAllBytes($UserFile)
    $headerSize = 2
    $entrySize = 10
    if ($buffer.Length -lt $headerSize) {
        return $false
    }

    $count = [BitConverter]::ToUInt16($buffer, 0)
    $tableEnd = [long]$headerSize + ([long]$count * $entrySize)
    if ($tableEnd -gt $buffer.LongLength) {
        return $false
    }

    for ($index = 0; $index -lt $count; $index++) {
        $entryOffset = $headerSize + ($index * $entrySize)
        if ([BitConverter]::ToUInt16($buffer, $entryOffset) -eq $EntryId) {
            return $true
        }
    }
    return $false
}

function Assert-Ci1302IrDatabaseLayout {
    param(
        [Parameter(Mandatory = $true)][string]$SelectedChip,
        [Parameter(Mandatory = $true)][string]$BaseUserFile,
        [Parameter(Mandatory = $true)][string]$EntriesDirectory
    )

    if ($SelectedChip -ne 'ci1302') {
        return
    }

    $irDatabaseId = [uint16]50000
    $overlay = Find-UserFileOverlay `
        -EntriesDirectory $EntriesDirectory `
        -EntryId $irDatabaseId
    if ($null -eq $overlay -and
        -not (Test-UserFileContainsEntry `
            -UserFile $BaseUserFile `
            -EntryId $irDatabaseId)) {
        return
    }

    throw ('CI1302 cannot package the reserved [50000] ChipIntelliIR ' +
        'V2.7.14 air-conditioner database because the standard CI1302 ' +
        'resource layout cannot accommodate it. Use CI1303 or CI1306 ' +
        'for air-conditioner database mode. CI1302 raw/NEC infrared ' +
        'mode remains available when user-file ID 50000 is absent.')
}

function Test-AsrOnlyVoice {
    param(
        [string]$Chip, [string]$Algorithm, [string]$SourceText, [string]$ElfSymbols,
        [string]$GeneratedResources, [string]$Compact, [long]$UserCodeSize, [long]$UserFileSize
    )

    if ($Chip -ne 'ci1302' -or $Algorithm -notin @('aec', 'null')) { return $false }

    # Mirror citool-cli's sequential layout. Size the final merged images,
    # but verify the original service outputs against the receipt below.
    $voice = Join-Path $GeneratedResources 'voice.bin'
    $asrSize = (Get-Item -LiteralPath (Join-Path $GeneratedResources 'asr.bin')).Length
    $dnnSize = (Get-Item -LiteralPath (Join-Path $GeneratedResources 'dnn.bin')).Length
    $available = 2MB - 2 * 0x4000
    foreach ($size in @($UserCodeSize, $UserFileSize, $asrSize, $dnnSize)) {
        if ($size -le 0) { return $false }
        $available -= (($size + 4095) -band ([long]-4096))
    }
    $fullSize = ((Get-Item -LiteralPath $voice).Length + 4095) -band ([long]-4096)
    if ($available -lt 4096 -or $available -ge $fullSize) { return $false }

    # Follow prepare_ir_database's masking rules, keeping the quoted audio header.
    $SourceText = [regex]::Replace($SourceText, '\\\r?\n', '')
    $pattern = '//[^\n]*|/\*[\s\S]*?\*/|R"(?<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)\k<delimiter>"|"(?:\\[\s\S]|[^"\\\r\n])*"|''(?:\\[\s\S]|[^''\\\r\n])*'''
    $SourceText = [regex]::Replace($SourceText, $pattern, [System.Text.RegularExpressions.MatchEvaluator]{
        param($match)
        if ($match.Value -ceq '"ChipIntelliAudio.h"') { return $match.Value }
        $marker = if ($match.Value.StartsWith('//') -or $match.Value.StartsWith('/*')) { ' ' } else { '@' }
        return [regex]::Replace($match.Value, '[^\r\n]', $marker)
    })
    if ($SourceText -cmatch '(?m)^\s*#\s*(?:define\s+(?:VOICE(?:MP3)?[0-9]+|CHIPINTELLI_KEEP_DEFAULT_VOICE)\b|include\s*[<"]ChipIntelliAudio\.h[>"])') {
        return $false
    }
    # The queue sender is linked in pure ASR too. Check direct FreeRTOS
    # playback in the sketch, where the prompt APIs may be bypassed.
    if ($SourceText -cmatch '\b(?:audio_play_queue_send|audio_play_cmd_event_group|AUDIO_PLAY_EVENT_START|AUDIO_PLAY_DATA_TYPE_FLASH|voice_offset)\b') {
        return $false
    }
    # LTO can inline playVoice() in another translation unit. SDK flash lookup
    # is compiled without LTO. Require a known SDK symbol before trusting nm.
    if ($ElfSymbols -cnotmatch '(?m)^[0-9a-fA-F]+ [Tt] ci_flash_data_info_init\r?$') {
        return $false
    }
    $playback = 'ChipIntelliAudio|playLocalizedNumber|get_voice_addr_by_id|prompt_play_by_|' +
        'ci_arduino_prompt_play_voice_sequence|\bplay_prompt\b|pause_audio_play_prompt|' +
        'read_weakup_voice_to_ram|get_partition_table|audio_play_queue_overwrite|' +
        '\baudio_play_event_group_set_bits\b'
    if ($ElfSymbols -cmatch $playback) { return $false }

    # A host launching Windows PowerShell can inherit another PowerShell's
    # module path and lose Get-FileHash. These inputs fit in CI1302 flash.
    function Get-AsrResourceHash([string]$Path) {
        $sha = [System.Security.Cryptography.SHA256]::Create()
        try {
            $digest = $sha.ComputeHash([IO.File]::ReadAllBytes($Path))
            return [BitConverter]::ToString($digest).Replace('-', '')
        }
        finally { $sha.Dispose() }
    }

    # Pre-seeded files and a successful exit alone cannot prove ASR generation.
    # A fresh request and a cache hit both supply this per-build receipt.
    $receipt = Join-Path $GeneratedResources 'citool-service.json'
    try {
        $record = Get-Content -LiteralPath $receipt -Raw -Encoding UTF8 -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop
        $request = $record.asr_request
        $files = $record.files
        if ($record.schema_version -ne 1 -or $request.chip_type -cne 'CI1302' -or
            $request.commands -isnot [array] -or $request.commands.Count -eq 0 -or
            $record.PSObject.Properties['tts_request'] -or $record.PSObject.Properties['tts_task_id'] -or
            @($files.PSObject.Properties).Count -ne 3) { return $false }
        foreach ($name in @('asr.bin', 'dnn.bin', 'user_file.bin')) {
            $path = Join-Path $GeneratedResources $name
            $size = (Get-Item -LiteralPath $path -ErrorAction Stop).Length
            if ($size -eq 0 -or $size -ne $files.$name.size -or
                (Get-AsrResourceHash $path) -ne $files.$name.sha256) {
                return $false
            }
        }
    }
    catch { return $false }

    $defaultHash = 'c1948b068deebb58a455a27ca4b9941d331e613daf2baeb99422587ef9d58318'
    if ((Get-AsrResourceHash $voice) -ne $defaultHash) { return $false }
    $compactHash = '339953cdd715199abd138901b91fbda0ab004fed8b5c7a7931071023db2312c5'
    if ((Get-AsrResourceHash $Compact) -ne $compactHash) {
        throw "Invalid bundled CI1302 ASR-only voice resource: $Compact"
    }
    return $true
}

if ($env:OS -ne 'Windows_NT') {
    throw 'CI13XX post-build packaging is currently supported on Windows only.'
}
if (-not [Environment]::Is64BitOperatingSystem) {
    throw 'CI13XX post-build packaging requires 64-bit Windows because ci-tool-kit.exe is x64.'
}

$elfPath = (Resolve-Path -LiteralPath $Elf).Path
$buildRoot = Split-Path -Parent $elfPath
$algorithmFile = Join-Path $buildRoot 'ci_voice_algorithm'
$learning = $false
if (Test-Path -LiteralPath $algorithmFile) {
    $Algorithm = [IO.File]::ReadAllText($algorithmFile).Trim()
    if ($Algorithm -notin @('aec','null','cwsl','cwsl_aec')) { throw 'Invalid Voice profile' }
    $learning = [IO.File]::ReadAllText((Join-Path $buildRoot 'ci_voice_profile.h')).Contains('CI_VOICE_LEARNING')
    if ($Chip -eq 'ci1302' -and $Algorithm -in @('cwsl','cwsl_aec')) {
        $MaxUserCodeSize = [Math]::Min($MaxUserCodeSize, [long]233472)
    }
}
$sourcePath = Resolve-ArduinoSource -Path $Source
$assetRoot = Get-ArduinoAssetRoot -SourcePath $sourcePath
$objcopyCandidate = $Objcopy
if (-not (Test-Path -LiteralPath $objcopyCandidate -PathType Leaf) -and
    (Test-Path -LiteralPath ($objcopyCandidate + '.exe') -PathType Leaf)) {
    $objcopyCandidate += '.exe'
}
$objcopyPath = (Resolve-Path -LiteralPath $objcopyCandidate).Path
$nmFileName = [System.IO.Path]::GetFileName($objcopyPath) -replace 'objcopy(\.exe)?$', 'nm$1'
$nmCandidate = Join-Path (Split-Path -Parent $objcopyPath) $nmFileName
if (-not (Test-Path -LiteralPath $nmCandidate -PathType Leaf)) {
    throw "CI13XX toolchain nm executable not found next to objcopy: $nmCandidate"
}
$nmPath = (Resolve-Path -LiteralPath $nmCandidate).Path
$citoolCandidate = $CitoolCli
if (-not (Test-Path -LiteralPath $citoolCandidate -PathType Leaf) -and
    (Test-Path -LiteralPath ($citoolCandidate + '.exe') -PathType Leaf)) {
    $citoolCandidate += '.exe'
}
$citoolPath = (Resolve-Path -LiteralPath $citoolCandidate).Path
$platformRoot = (Resolve-Path -LiteralPath $PlatformPath).Path
$toolKit = Join-Path $platformRoot 'tools\sdk\bin\ci-tool-kit.exe'
$secondCore = Join-Path $platformRoot ("tools\sdk\bin\libbnpu_core_alg_pro_{0}.a" -f $Algorithm)
$mergeUserFileEntries = Join-Path $platformRoot 'tools\merge_user_file_entries.ps1'
$projectResourcesBase = (Resolve-Path -LiteralPath $ProjectResources).Path
$projectResourcesRoot = if ($Algorithm -in @('cwsl_aec', 'cwsl')) {
    (Resolve-Path -LiteralPath (Join-Path $projectResourcesBase 'cwsl')).Path
}
else {
    $projectResourcesBase
}

foreach ($required in @($toolKit, $secondCore, $mergeUserFileEntries, $citoolPath)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing post-build packaging asset: $required"
    }
}
$resourceFiles = [ordered]@{
    ASR = Join-Path $projectResourcesRoot 'asr.bin'
    DNN = Join-Path $projectResourcesRoot 'dnn.bin'
    Voice = Join-Path $projectResourcesRoot 'voice.bin'
    UserFile = Join-Path $projectResourcesRoot 'user_file.bin'
}
foreach ($resource in $resourceFiles.GetEnumerator()) {
    if (-not (Test-Path -LiteralPath $resource.Value -PathType Leaf)) {
        throw "Missing project $Algorithm profile $($resource.Key) resource: $($resource.Value)"
    }
}

$userFileEntryDirectories = @(Get-UserFileOverlayDirectories `
    -ResourcesBase $projectResourcesBase `
    -ProfileResources $projectResourcesRoot)
foreach ($entriesDirectory in $userFileEntryDirectories) {
    Assert-Ci1302IrDatabaseLayout `
        -SelectedChip $Chip `
        -BaseUserFile $resourceFiles.UserFile `
        -EntriesDirectory $entriesDirectory
}

$outputFullPath = [System.IO.Path]::GetFullPath($Output)
$firmwareOutputFullPath = [System.IO.Path]::GetFullPath($FirmwareOutput)
if ($outputFullPath -eq $firmwareOutputFullPath) {
    throw 'User-code and complete-firmware output paths must be different.'
}
$outputDirectory = Split-Path -Parent $outputFullPath
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $firmwareOutputFullPath) | Out-Null

$stagingRoot = Join-Path $outputDirectory (([System.IO.Path]::GetFileNameWithoutExtension($outputFullPath)) + '.ci13xx')
if (Test-Path -LiteralPath $stagingRoot) {
    Remove-Item -LiteralPath $stagingRoot -Recurse -Force
}
$staging = Join-Path $stagingRoot 'user_code'
New-Item -ItemType Directory -Path $staging | Out-Null

$hostImage = Join-Path $staging '[0]code.bin'
& $objcopyPath -O binary $elfPath $hostImage
if ($LASTEXITCODE -ne 0) { throw "objcopy failed with exit code $LASTEXITCODE" }
$hostImageSize = (Get-Item -LiteralPath $hostImage).Length
Write-Host "CI13XX host image [0]code.bin: $hostImageSize bytes"
# Two 10-byte records and a count occupy a 32-byte aligned header. Only
# the first payload needs padding; the last image ends at its actual length.
$containerSize = 32 + (($hostImageSize + 15) -band ([long]-16)) + (Get-Item -LiteralPath $secondCore).Length
function Assert-ImageCapacity([long]$Size) {
    if ($Size -gt $MaxUserCodeSize) {
        $message = "Sketch too big: CI130x dual-core user_code.bin needs $Size bytes; limit $MaxUserCodeSize bytes; over by $($Size - $MaxUserCodeSize) bytes."
        [Console]::Error.WriteLine($message)
        exit 1
    }
}
Assert-ImageCapacity $containerSize

$legacy = & $citoolPath voice-legacy --source $sourcePath
if ($LASTEXITCODE -ne 0 -or $legacy -notin @('none', 'legacy', 'asr')) {
    throw 'Cannot inspect legacy speech macros. Install citool-cli 1.2.3 with this SDK.'
}
$hasResourceMacros = $legacy -ne 'none'
$protectCommands = $legacy -eq 'asr'
$elfSymbols = & $nmPath $elfPath 2>&1
if ($LASTEXITCODE -ne 0) {
    throw "nm failed while inspecting audio playback usage (exit code $LASTEXITCODE)"
}
$usesVariableNumberVoices = [bool]($elfSymbols -match 'playLocalizedNumber')
$hasVoiceRecords = [bool]($elfSymbols -match 'CiVoiceMetaE')
if ($hasVoiceRecords -and $hasResourceMacros) {
    throw 'Do not mix Voice declarations and legacy WAKEWORD/COMMAND/VOICE macros in one sketch.'
}
if ($hasVoiceRecords) {
    $metadata = Join-Path $stagingRoot 'speech.dat'
    $plan = Join-Path $stagingRoot 'speech.json'
    # Give objcopy an explicit destination so it never rewrites the ELF.
    $dumpArgs = @('--dump-section', ".ci_voice=$metadata")
    if ($learning) {
        $blank = Join-Path $stagingRoot 'blank.ids'
        $dumpArgs += @('--dump-section', ".ci_voice_ids=$blank")
    }
    & $objcopyPath @dumpArgs -O binary $elfPath $hostImage
    if ($LASTEXITCODE -ne 0) { throw 'Cannot extract Voice metadata.' }
    $prepareArgs = @('prepare', '--metadata', $metadata, '--output', $plan)
    if ($usesVariableNumberVoices) { $prepareArgs += '--numbers' }
    if ($learning) { $prepareArgs += @('--bindings', (Join-Path $assetRoot 'recursos/cwsl/voice-ids.json')) }
    & $citoolPath @prepareArgs
    if ($LASTEXITCODE -ne 0) { throw 'Invalid Voice resource plan.' }
    $speechPlan = Get-Content -LiteralPath $plan -Raw -Encoding UTF8 | ConvertFrom-Json
    $protectCommands = $speechPlan.commands.Count -gt 0
    if ($learning) {
        $ids = Join-Path $stagingRoot 'speech.ids'
        if ((Get-Item -LiteralPath $ids).Length -ne (Get-Item -LiteralPath $blank).Length) {
            throw 'Voice command table size mismatch. Clean the build directory.'
        }
        & $objcopyPath --update-section ".ci_voice_ids=$ids" -O binary $elfPath $hostImage
        if ($LASTEXITCODE -ne 0 -or (Get-Item -LiteralPath $hostImage).Length -ne $hostImageSize) {
            throw 'Cannot install Voice learning IDs in the host image.'
        }
    }
}
$needsGeneratedResources = $hasResourceMacros -or $usesVariableNumberVoices -or $hasVoiceRecords
if ($needsGeneratedResources) {
    if ($protectCommands) {
        foreach ($dir in $userFileEntryDirectories) {
            if (Test-Path -LiteralPath $dir -PathType Container) {
                foreach ($file in Get-ChildItem -LiteralPath $dir -File -Filter '*.bin') {
                    if ($file.Name -match '^\[0*60000\]') {
                        throw "Cannot replace generated ASR command table [60000] with $($file.FullName)"
                    }
                }
            }
        }
    }
    $generatedResources = Join-Path $stagingRoot 'generated_resources'
    New-Item -ItemType Directory -Path $generatedResources | Out-Null
    foreach ($resource in $resourceFiles.GetEnumerator()) {
        Copy-Item -LiteralPath $resource.Value -Destination (Join-Path $generatedResources ([System.IO.Path]::GetFileName($resource.Value)))
    }

    $generationReasons = [System.Collections.Generic.List[string]]::new()
    if ($hasVoiceRecords) { $generationReasons.Add('Voice calls') }
    if ($hasResourceMacros) {
        $generationReasons.Add('source resource macros')
    }
    if ($usesVariableNumberVoices) {
        $generationReasons.Add('variable-number playback')
    }
    Write-Host "CI13XX $($generationReasons -join ' and ') found; preparing speech resources."

    $generateArguments = @(
        'generate',
        '--source', $sourcePath,
        '--asset-root', $assetRoot,
        '--service-url', $ServiceUrl,
        '--chip', $Chip,
        '--output', $generatedResources
    )
    if ($hasVoiceRecords) { $generateArguments += @('--plan', $plan) }
    & $citoolPath @generateArguments
    if ($LASTEXITCODE -ne 0) {
        throw "citool-cli generate failed with exit code $LASTEXITCODE"
    }

    $resourceFiles = [ordered]@{
        ASR = Join-Path $generatedResources 'asr.bin'
        DNN = Join-Path $generatedResources 'dnn.bin'
        Voice = Join-Path $generatedResources 'voice.bin'
        UserFile = Join-Path $generatedResources 'user_file.bin'
    }
    foreach ($resource in $resourceFiles.GetEnumerator()) {
        if (-not (Test-Path -LiteralPath $resource.Value -PathType Leaf)) {
            throw "citool-cli generate did not create the expected $($resource.Key) resource: $($resource.Value)"
        }
    }
    foreach ($entriesDirectory in $userFileEntryDirectories) {
        Assert-Ci1302IrDatabaseLayout `
            -SelectedChip $Chip `
            -BaseUserFile $resourceFiles.UserFile `
            -EntriesDirectory $entriesDirectory
    }
}
else {
    Write-Host 'CI13XX generated resources are not required; using the sketch resource set.'
}

$effectiveUserFile = $resourceFiles.UserFile
$existingEntryDirectories = @($userFileEntryDirectories | Where-Object {
    Test-Path -LiteralPath $_ -PathType Container
})
if ($existingEntryDirectories.Count -gt 0) {
    $effectiveUserFile = Join-Path $stagingRoot 'user_file.bin'
    $mergeArguments = @{
        BaseUserFile = $resourceFiles.UserFile
        ProtectCommands = $protectCommands
        EntriesDirectory = $existingEntryDirectories[0]
        Output = $effectiveUserFile
    }
    if ($existingEntryDirectories.Count -gt 1) {
        $mergeArguments.Add('AdditionalEntriesDirectory', $existingEntryDirectories[1])
    }
    & $mergeUserFileEntries @mergeArguments
}

$algorithmImage = Join-Path $staging '[1]code.bin'

Copy-Item -LiteralPath $secondCore -Destination $algorithmImage -Force

& $toolKit merge user-file -i $staging
if ($LASTEXITCODE -ne 0) {
    throw "ci-tool-kit merge user-file failed with exit code $LASTEXITCODE"
}

$mergedImage = Join-Path $staging 'user_code.bin'
if (-not (Test-Path -LiteralPath $mergedImage -PathType Leaf)) {
    throw "ci-tool-kit did not create the expected image: $mergedImage"
}
$mergedImageSize = (Get-Item -LiteralPath $mergedImage).Length
Assert-ImageCapacity $mergedImageSize

Copy-Item -LiteralPath $mergedImage -Destination $outputFullPath -Force
Write-Host "CI13XX user-code image: $outputFullPath ($mergedImageSize / $MaxUserCodeSize bytes)"

if ($needsGeneratedResources) {
    $compact = Join-Path $platformRoot 'recursos/voice_asr_only.bin'
    if (Test-AsrOnlyVoice -Chip $Chip -Algorithm $Algorithm -Compact $compact `
            -UserCodeSize $mergedImageSize -UserFileSize (Get-Item -LiteralPath $effectiveUserFile).Length `
            -GeneratedResources $generatedResources -ElfSymbols ($elfSymbols -join "`n") `
            -SourceText (Get-Content -LiteralPath $sourcePath -Raw -Encoding UTF8)) {
        $resourceFiles.Voice = $compact
        Write-Host 'CI1302 ASR only: using compact voice.bin (3709 bytes, saves 368 KiB of Flash).'
    }
}

Invoke-CapacityTool $citoolPath @('compose', '--chip', $Chip, '--user-code', $outputFullPath,
    '--user-code-capacity', $MaxUserCodeSize, '--asr', $resourceFiles.ASR, '--dnn', $resourceFiles.DNN,
    '--voice', $resourceFiles.Voice, '--user-file', $effectiveUserFile, '--output', $firmwareOutputFullPath, '--force')
if ($LASTEXITCODE -ne 0) {
    throw "citool-cli compose failed with exit code $LASTEXITCODE"
}

& $citoolPath inspect $firmwareOutputFullPath
if ($LASTEXITCODE -ne 0) {
    throw "citool-cli inspect failed with exit code $LASTEXITCODE"
}
Write-Host "CI13XX complete firmware: $firmwareOutputFullPath"

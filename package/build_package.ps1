[CmdletBinding()]
param(
    [string]$PlatformRoot,
    [string]$ToolchainRoot,
    [string[]]$ToolchainArchives,
    [string]$CitoolCliArchive,
    [string[]]$CitoolCliArchives,
    [string]$CitoolCliVersion = '1.2.3',
    [string]$ToolchainPackageVersion = '9.2.0',
    [string]$BaseUrl = 'http://127.0.0.1:8765',
    [string]$ToolchainBaseUrl,
    [string]$CitoolCliBaseUrl,
    [switch]$FlatAssetUrls,
    [string]$Version = '1.1.0',
    [string]$OutputDirectory,
    [string]$IndexOutputPath,
    [switch]$RequireAllHostTools
)

$ErrorActionPreference = 'Stop'

if (-not $PlatformRoot) {
    $PlatformRoot = Split-Path -Parent $PSScriptRoot
}
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path $PSScriptRoot 'dist'
}
if (-not $IndexOutputPath) {
    $IndexOutputPath = Join-Path $PSScriptRoot 'package_chipintelli_index.json'
}

function Resolve-ToolchainRoot {
    param([string]$RequestedRoot)

    $candidates = @()
    if ($RequestedRoot) {
        $candidates += $RequestedRoot
    }
    $candidates += @(
        (Join-Path $env:TEMP 'riscv-nuclei-elf-gcc-9.2.0\gcc_fix_raissrc'),
        (Join-Path $env:TEMP 'riscv-nuclei-elf-gcc-9.2.0')
    )

    foreach ($candidate in $candidates) {
        if (-not (Test-Path -LiteralPath $candidate -PathType Container)) {
            continue
        }

        $resolved = (Resolve-Path -LiteralPath $candidate).Path
        if ((Split-Path -Leaf $resolved) -ne 'gcc_fix_raissrc') {
            $resolved = Join-Path $resolved 'gcc_fix_raissrc'
        }

        $compiler = Join-Path $resolved 'bin\riscv-nuclei-elf-gcc.exe'
        if (Test-Path -LiteralPath $compiler -PathType Leaf) {
            return $resolved
        }
    }

    throw 'GCC 9.2.0 was not found. Extract the official riscv-nuclei-elf-gcc-9.2.0 archive and pass -ToolchainRoot.'
}

function Assert-CompleteWindowsToolchain {
    param([string]$Root)

    $requiredFiles = @(
        'bin\riscv-nuclei-elf-gcc.exe',
        'bin\riscv-nuclei-elf-g++.exe',
        'riscv-nuclei-elf\include\assert.h',
        'riscv-nuclei-elf\include\stdio.h',
        'riscv-nuclei-elf\include\stdlib.h',
        'riscv-nuclei-elf\include\string.h',
        'riscv-nuclei-elf\include\c++\9.2.0\cassert',
        'riscv-nuclei-elf\include\c++\9.2.0\vector',
        'lib\gcc\riscv-nuclei-elf\9.2.0\rv32imafc\ilp32f\libgcc.a',
        'riscv-nuclei-elf\lib\rv32imafc\ilp32f\libc.a',
        'riscv-nuclei-elf\lib\rv32imafc\ilp32f\libc_nano.a',
        'riscv-nuclei-elf\lib\rv32imafc\ilp32f\libm.a',
        'riscv-nuclei-elf\lib\rv32imafc\ilp32f\libstdc++.a'
    )
    foreach ($relativePath in $requiredFiles) {
        $requiredPath = Join-Path $Root $relativePath
        if (-not (Test-Path -LiteralPath $requiredPath -PathType Leaf)) {
            throw "Incomplete Windows GCC toolchain; missing required file: $requiredPath"
        }
    }

    $files = @(Get-ChildItem -LiteralPath $Root -Recurse -File)
    $totalBytes = ($files | Measure-Object -Property Length -Sum).Sum
    if ($files.Count -lt 2000 -or $totalBytes -lt 500000000) {
        throw "Incomplete Windows GCC toolchain; expected the full vendor distribution (at least 2000 files and 500000000 bytes), found $($files.Count) files and $totalBytes bytes in $Root"
    }

    $compiler = Join-Path $Root 'bin\riscv-nuclei-elf-gcc.exe'
    $cppCompiler = Join-Path $Root 'bin\riscv-nuclei-elf-g++.exe'
    $expectedCompilerHashes = [ordered]@{
        $compiler = '84B0FFB1FB194CC41FCFA96FB01D65B3A6289147041CF8BC76DB60BD05FBCB6D'
        $cppCompiler = 'C2BDAC1D16C47BAB480881C4BB393975AA49728C44D2DFD6043EC9A3A9A0A0C1'
    }
    foreach ($compilerPath in $expectedCompilerHashes.Keys) {
        $compilerHash = (Get-FileHash -LiteralPath $compilerPath -Algorithm SHA256).Hash
        if ($compilerHash -ne $expectedCompilerHashes[$compilerPath]) {
            throw "Unexpected GCC executable SHA-256 for $compilerPath`: $compilerHash"
        }
    }

    $multilibOutput = @(& $compiler -print-multi-lib 2>&1)
    if ($LASTEXITCODE -ne 0 -or -not ($multilibOutput -match 'rv32imafc[/\\]ilp32f')) {
        throw "Windows GCC toolchain does not provide the required rv32imafc/ilp32f multilib: $($multilibOutput -join [Environment]::NewLine)"
    }

    $probeRoot = Join-Path $env:TEMP ("ci13xx-windows-toolchain-probe-{0}-{1}" -f $PID, [guid]::NewGuid().ToString('N'))
    $tempRoot = [System.IO.Path]::GetFullPath($env:TEMP).TrimEnd('\') + '\'
    $fullProbeRoot = [System.IO.Path]::GetFullPath($probeRoot)
    if (-not $fullProbeRoot.StartsWith($tempRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to create a toolchain probe outside TEMP: $fullProbeRoot"
    }

    try {
        New-Item -ItemType Directory -Path $fullProbeRoot -Force | Out-Null
        $cProbe = Join-Path $fullProbeRoot 'standard_headers.c'
        $cppProbe = Join-Path $fullProbeRoot 'standard_headers.cpp'
        $utf8WithoutBom = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText(
            $cProbe,
            "#include <assert.h>`n#include <stdint.h>`n#include <stdlib.h>`nint ci13xx_c_probe(int value) { assert(value > 0); return abs(value); }`n",
            $utf8WithoutBom
        )
        [System.IO.File]::WriteAllText(
            $cppProbe,
            "#include <cassert>`n#include <vector>`nint ci13xx_cpp_probe() { std::vector<int> values{1}; assert(values.size() == 1); return values[0]; }`n",
            $utf8WithoutBom
        )

        $targetFlags = @('-march=rv32imafc', '-mabi=ilp32f', '-mcmodel=medlow', '-Os')
        $cOutput = @(& $compiler @targetFlags -std=gnu11 -c $cProbe -o (Join-Path $fullProbeRoot 'standard_headers.c.o') 2>&1)
        if ($LASTEXITCODE -ne 0) {
            throw "Windows GCC failed the standard C header probe: $($cOutput -join [Environment]::NewLine)"
        }
        $cppOutput = @(& $cppCompiler @targetFlags -std=gnu++17 -fno-exceptions -fno-rtti -c $cppProbe -o (Join-Path $fullProbeRoot 'standard_headers.cpp.o') 2>&1)
        if ($LASTEXITCODE -ne 0) {
            throw "Windows GCC failed the standard C++ header probe: $($cppOutput -join [Environment]::NewLine)"
        }
    }
    finally {
        if (Test-Path -LiteralPath $fullProbeRoot) {
            Remove-Item -LiteralPath $fullProbeRoot -Recurse -Force
        }
    }
}

function Resolve-CitoolCliArchives {
    param(
        [string]$PlatformPath,
        [string]$RequestedArchive,
        [string[]]$RequestedArchives,
        [string]$Version
    )

    if ($RequestedArchive -and $RequestedArchives) {
        throw 'Pass either -CitoolCliArchive or -CitoolCliArchives, not both.'
    }

    $candidates = if ($RequestedArchives) {
        @($RequestedArchives)
    }
    elseif ($RequestedArchive) {
        @($RequestedArchive)
    }
    else {
        $workspacePath = Split-Path -Parent $PlatformPath
        $distPath = Join-Path $workspacePath 'citool-cli\dist'
        @(
            (Join-Path $distPath "citool-cli-$Version-windows-x86_64.zip"),
            (Join-Path $distPath "citool-cli-$Version-macos-universal.tar.gz"),
            (Join-Path $distPath "citool-cli-$Version-linux-x86_64.tar.gz")
        )
    }

    $resolvedArchives = @()
    foreach ($candidate in $candidates) {
        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            throw "Prebuilt citool-cli release archive was not found: $candidate. Download the three release archives, or pass them with -CitoolCliArchives."
        }
        $resolvedArchives += (Resolve-Path -LiteralPath $candidate).Path
    }
    return $resolvedArchives
}

function Resolve-ToolchainArchives {
    param(
        [string]$PlatformPath,
        [string[]]$RequestedArchives
    )

    $candidates = if ($RequestedArchives) {
        @($RequestedArchives)
    }
    else {
        $toolchainDist = Join-Path $PlatformPath 'package\toolchains'
        @(
            (Join-Path $toolchainDist 'riscv-nuclei-elf-gcc-9.2.0-linux-x86_64.tar.gz'),
            (Join-Path $toolchainDist 'riscv-nuclei-elf-gcc-9.2.0-macos-arm64.tar.gz')
        ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf }
    }

    $resolvedArchives = @()
    foreach ($candidate in $candidates) {
        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            throw "Prebuilt Nuclei GCC host archive was not found: $candidate"
        }
        $resolvedArchives += (Resolve-Path -LiteralPath $candidate).Path
    }
    return $resolvedArchives
}

function Copy-PlatformTree {
    param(
        [string]$Source,
        [string]$Destination
    )

    New-Item -ItemType Directory -Path $Destination | Out-Null

    # Boards Manager receives only files needed to build examples and firmware.
    # Repository metadata, release tooling and maintainer-only scripts stay out of
    # the platform archive even when they exist in the source checkout.
    foreach ($name in @(
        'boards.txt',
        'platform.txt',
        'programmers.txt',
        'README.md',
        'GETTING_STARTED.md',
        'cores',
        'examples',
        'libraries',
        'variants'
    )) {
        $item = Join-Path $Source $name
        if (-not (Test-Path -LiteralPath $item)) {
            throw "Required platform release entry is missing: $item"
        }
        Copy-Item -LiteralPath $item -Destination $Destination -Recurse -Force
    }

    $resourcesTarget = Join-Path $Destination 'recursos'
    New-Item -ItemType Directory -Path $resourcesTarget | Out-Null
    $resourceNames = @('manifest.json', 'asr.bin', 'dnn.bin', 'voice.bin', 'user_file.bin')
    foreach ($name in ($resourceNames + 'voice_asr_only.bin')) {
        $item = Join-Path (Join-Path $Source 'recursos') $name
        if (-not (Test-Path -LiteralPath $item -PathType Leaf)) {
            throw "Required Standard release resource is missing: $item"
        }
        Copy-Item -LiteralPath $item -Destination $resourcesTarget -Force
    }

    $cwslTarget = Join-Path $resourcesTarget 'cwsl'
    New-Item -ItemType Directory -Path $cwslTarget | Out-Null
    foreach ($name in $resourceNames) {
        $item = Join-Path (Join-Path (Join-Path $Source 'recursos') 'cwsl') $name
        if (-not (Test-Path -LiteralPath $item -PathType Leaf)) {
            throw "Required CWSL release resource is missing: $item"
        }
        Copy-Item -LiteralPath $item -Destination $cwslTarget -Force
    }

    $toolsTarget = Join-Path $Destination 'tools'
    New-Item -ItemType Directory -Path $toolsTarget | Out-Null
    foreach ($name in @(
        'sdk',
        'capacity_diagnostics.ps1',
        'link.ps1',
        'compile_sdk_sources.py',
        'compile_sdk_sources.ps1',
        'merge_user_file_entries.py',
        'merge_user_file_entries.ps1',
        'postbuild.py',
        'postbuild.ps1',
        'prepare_ir_database.py',
        'prepare_ir_database.ps1',
        'prepare_resources.py',
        'prepare_resources.ps1'
    )) {
        $item = Join-Path (Join-Path $Source 'tools') $name
        if (-not (Test-Path -LiteralPath $item)) {
            throw "Required platform runtime tool is missing: $item"
        }
        Copy-Item -LiteralPath $item -Destination $toolsTarget -Recurse -Force
    }
}

function New-PortableZipArchive {
    param(
        [string]$SourceDirectory,
        [string]$DestinationArchive
    )

    $sourceRoot = [System.IO.Path]::GetFullPath($SourceDirectory).TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar
    $archiveStream = [System.IO.File]::Open(
        $DestinationArchive,
        [System.IO.FileMode]::Create,
        [System.IO.FileAccess]::ReadWrite,
        [System.IO.FileShare]::None
    )
    try {
        $archive = New-Object System.IO.Compression.ZipArchive(
            $archiveStream,
            [System.IO.Compression.ZipArchiveMode]::Create,
            $true
        )
        try {
            $fixedTimestamp = [System.DateTimeOffset]::new(2000, 1, 1, 0, 0, 0, [System.TimeSpan]::Zero)
            $files = Get-ChildItem -LiteralPath $sourceRoot -File -Recurse | Sort-Object FullName
            foreach ($file in $files) {
                $entryName = $file.FullName.Substring($sourceRoot.Length).Replace('\', '/')
                $entry = $archive.CreateEntry(
                    $entryName,
                    [System.IO.Compression.CompressionLevel]::Optimal
                )
                $entry.LastWriteTime = $fixedTimestamp

                $inputStream = $file.OpenRead()
                $outputStream = $entry.Open()
                try {
                    $inputStream.CopyTo($outputStream)
                }
                finally {
                    $outputStream.Dispose()
                    $inputStream.Dispose()
                }
            }
        }
        finally {
            $archive.Dispose()
        }
    }
    finally {
        $archiveStream.Dispose()
    }
}

$PlatformRoot = (Resolve-Path -LiteralPath $PlatformRoot).Path
$ToolchainRoot = Resolve-ToolchainRoot -RequestedRoot $ToolchainRoot
Assert-CompleteWindowsToolchain -Root $ToolchainRoot
if ($ToolchainPackageVersion -ne '9.2.0') {
    throw "ToolchainPackageVersion must match the published GCC version 9.2.0: $ToolchainPackageVersion"
}
$ToolchainArchives = @(
    Resolve-ToolchainArchives `
        -PlatformPath $PlatformRoot `
        -RequestedArchives $ToolchainArchives
)
$CitoolCliArchives = @(
    Resolve-CitoolCliArchives `
        -PlatformPath $PlatformRoot `
        -RequestedArchive $CitoolCliArchive `
        -RequestedArchives $CitoolCliArchives `
        -Version $CitoolCliVersion
)
$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)
$IndexOutputPath = [System.IO.Path]::GetFullPath($IndexOutputPath)
$BaseUrl = $BaseUrl.TrimEnd('/')
$AssetBaseUrl = if ($FlatAssetUrls) { $BaseUrl } else { "$BaseUrl/dist" }
$ToolchainAssetBaseUrl = if ($ToolchainBaseUrl) {
    $ToolchainBaseUrl.TrimEnd('/')
}
else {
    $AssetBaseUrl
}
$CitoolCliAssetBaseUrl = if ($CitoolCliBaseUrl) {
    $CitoolCliBaseUrl.TrimEnd('/')
}
else {
    $AssetBaseUrl
}

$resourceRoot = Join-Path $PlatformRoot 'recursos'
$requiredResources = @('asr.bin', 'dnn.bin', 'voice.bin', 'user_file.bin')
foreach ($profile in @(
        [pscustomobject]@{
            Name = 'Standard'
            ManifestProfile = 'standard'
            Root = $resourceRoot
        },
        [pscustomobject]@{
            Name = 'CWSL'
            ManifestProfile = 'cwsl'
            Root = (Join-Path $resourceRoot 'cwsl')
        }
    )) {
    $manifestPath = Join-Path $profile.Root 'manifest.json'
    if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
        throw "Missing Arduino package $($profile.Name) resource manifest: $manifestPath"
    }
    try {
        $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    }
    catch {
        throw "Invalid Arduino package $($profile.Name) resource manifest '$manifestPath': $($_.Exception.Message)"
    }
    if ($manifest.schemaVersion -ne 1 -or
        $manifest.profile -ne $profile.ManifestProfile -or
        $manifest.mode -ne 'vendor-sample' -or
        $manifest.source -ne 'CI130X_SDK_ALG_V2.7.14/projects/offline_asr_alg_pro_sample/firmware' -or
        $manifest.vendorSpokenControlIdsIncluded -ne $true) {
        throw "Unexpected $($profile.Name) resource manifest metadata: $manifestPath"
    }
    foreach ($resourceName in $requiredResources) {
        $manifestProperty = $manifest.resources.PSObject.Properties[$resourceName]
        if ($null -eq $manifestProperty -or
            $manifestProperty.Value.sha256 -notmatch '^[0-9a-fA-F]{64}$') {
            throw "$($profile.Name) resource manifest is missing valid metadata for $resourceName`: $manifestPath"
        }
        $resourcePath = Join-Path $profile.Root $resourceName
        if (-not (Test-Path -LiteralPath $resourcePath -PathType Leaf)) {
            throw "Missing Arduino package $($profile.Name) firmware resource: $resourcePath"
        }
        $resourceFile = Get-Item -LiteralPath $resourcePath
        if ($resourceFile.Length -ne [long]$manifestProperty.Value.size) {
            throw "$($profile.Name) resource size does not match manifest: $resourcePath"
        }
        $resourceHash = (Get-FileHash -LiteralPath $resourcePath -Algorithm SHA256).Hash
        if ($resourceHash -ne $manifestProperty.Value.sha256) {
            throw "$($profile.Name) resource SHA-256 does not match manifest: $resourcePath"
        }
    }
}

# This optional compose input is not part of either four-file sketch profile.
$compactVoice = Join-Path $resourceRoot 'voice_asr_only.bin'
if (-not (Test-Path -LiteralPath $compactVoice -PathType Leaf) -or
    (Get-Item -LiteralPath $compactVoice).Length -ne 3709 -or
    (Get-FileHash -LiteralPath $compactVoice -Algorithm SHA256).Hash -ne '339953cdd715199abd138901b91fbda0ab004fed8b5c7a7931071023db2312c5') {
    throw "Invalid bundled CI1302 ASR-only voice resource: $compactVoice"
}

$irDatabasePath = Join-Path $PlatformRoot 'libraries/ChipIntelliIR/examples/AirConditioner/recursos/user_file_entries/[50000]ir_data_2024_08_16.bin'
if (-not (Test-Path -LiteralPath $irDatabasePath -PathType Leaf)) {
    throw "Missing bundled ChipIntelliIR database: $irDatabasePath"
}
if ((Get-Item -LiteralPath $irDatabasePath).Length -ne 70716 -or
    (Get-FileHash -LiteralPath $irDatabasePath -Algorithm SHA256).Hash -ne 'F7E3680B45F9ABE56C6D3E16D1BBFFD7336E286D0B0DABED20E1D2B4854B97D0') {
    throw "Bundled ChipIntelliIR database does not match the V2.7.14 SDK size/SHA-256: $irDatabasePath"
}

$platformVersion = (Select-String -LiteralPath (Join-Path $PlatformRoot 'platform.txt') -Pattern '^version=(.+)$').Matches.Groups[1].Value
if ($platformVersion -ne $Version) {
    throw "platform.txt version '$platformVersion' does not match package version '$Version'."
}

$crossHostLibraryRoot = Join-Path $PlatformRoot 'tools\sdk\lib-cross-host'
$crossHostManifestPath = Join-Path $crossHostLibraryRoot 'BUILD-MANIFEST.txt'
if (-not (Test-Path -LiteralPath $crossHostManifestPath -PathType Leaf)) {
    throw "Missing cross-host vendor-library manifest: $crossHostManifestPath"
}
$crossHostManifest = @(Get-Content -LiteralPath $crossHostManifestPath)
if ($crossHostManifest -notcontains 'format=ci13xx-cross-host-native-archives-v2' -or
    -not ($crossHostManifest -match 'materialization\.flags=.*-ffunction-sections.*-fdata-sections')) {
    throw "Cross-host vendor-library manifest does not preserve function/data sections: $crossHostManifestPath"
}
$crossHostArchiveLines = @($crossHostManifest | Where-Object { $_ -like 'archive=*' })
if ($crossHostArchiveLines.Count -eq 0) {
    throw "Cross-host vendor-library manifest has no archive records: $crossHostManifestPath"
}
foreach ($line in $crossHostArchiveLines) {
    if ($line -notmatch '^archive=(?<archive>\S+) members=(?<members>[0-9]+) materialized=(?<materialized>[0-9]+) passthrough=(?<passthrough>[0-9]+) source\.sha256=(?<source>[0-9a-f]{64}) output\.sha256=(?<output>[0-9a-f]{64})$') {
        throw "Invalid cross-host vendor-library manifest entry: $line"
    }
    if ([int]$Matches.materialized + [int]$Matches.passthrough -ne [int]$Matches.members) {
        throw "Cross-host vendor-library member counts do not add up: $line"
    }
    $relativeArchive = $Matches.archive.Replace('/', '\')
    $sourceArchive = Join-Path (Join-Path $PlatformRoot 'tools\sdk\lib') $relativeArchive
    $outputArchive = Join-Path $crossHostLibraryRoot $relativeArchive
    foreach ($archivePath in @($sourceArchive, $outputArchive)) {
        if (-not (Test-Path -LiteralPath $archivePath -PathType Leaf)) {
            throw "Cross-host vendor-library manifest references a missing archive: $archivePath"
        }
    }
    $sourceHash = (Get-FileHash -LiteralPath $sourceArchive -Algorithm SHA256).Hash.ToLowerInvariant()
    $outputHash = (Get-FileHash -LiteralPath $outputArchive -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($sourceHash -ne $Matches.source -or $outputHash -ne $Matches.output) {
        throw "Cross-host vendor-library manifest hash mismatch: $relativeArchive"
    }
}

$citoolVersion = $CitoolCliVersion
$citoolReleaseTargets = @(
    [pscustomobject]@{
        ArchiveName = "citool-cli-$citoolVersion-windows-x86_64.zip"
        Executable = 'citool-cli/citool-cli.exe'
        Hosts = @('x86_64-mingw32')
    },
    [pscustomobject]@{
        ArchiveName = "citool-cli-$citoolVersion-macos-universal.tar.gz"
        Executable = 'citool-cli/citool-cli'
        Hosts = @('x86_64-apple-darwin', 'arm64-apple-darwin')
    },
    [pscustomobject]@{
        ArchiveName = "citool-cli-$citoolVersion-linux-x86_64.tar.gz"
        Executable = 'citool-cli/citool-cli'
        Hosts = @('x86_64-pc-linux-gnu')
    }
)

$compilerVersion = '9.2.0'
$toolchainVersion = $ToolchainPackageVersion
$windowsToolchainArchiveName = "riscv-nuclei-elf-gcc-$toolchainVersion-windows.zip"
$toolchainReleaseTargets = @(
    [pscustomobject]@{
        ArchiveName = $windowsToolchainArchiveName
        Executable = 'gcc_fix_raissrc/bin/riscv-nuclei-elf-gcc.exe'
        Hosts = @('x86_64-mingw32')
        Source = 'generated'
    },
    [pscustomobject]@{
        ArchiveName = "riscv-nuclei-elf-gcc-$compilerVersion-linux-x86_64.tar.gz"
        Executable = 'riscv-gcc/bin/riscv-nuclei-elf-gcc'
        Hosts = @('x86_64-pc-linux-gnu')
        Source = 'external'
    },
    [pscustomobject]@{
        ArchiveName = "riscv-nuclei-elf-gcc-$compilerVersion-macos-arm64.tar.gz"
        Executable = 'riscv-gcc/bin/riscv-nuclei-elf-gcc'
        Hosts = @('arm64-apple-darwin')
        Source = 'external'
    }
)

$toolchainArchiveByName = @{}
foreach ($archivePath in $ToolchainArchives) {
    $archiveName = Split-Path -Leaf $archivePath
    if ($toolchainArchiveByName.ContainsKey($archiveName)) {
        throw "Duplicate Nuclei GCC host archive: $archiveName"
    }
    $toolchainArchiveByName[$archiveName] = $archivePath
}
foreach ($target in @($toolchainReleaseTargets | Where-Object Source -eq 'external')) {
    if (-not $toolchainArchiveByName.ContainsKey($target.ArchiveName)) {
        if ($RequireAllHostTools) {
            throw "Missing Nuclei GCC host archive '$($target.ArchiveName)'."
        }
        continue
    }
    $archivePath = $toolchainArchiveByName[$target.ArchiveName]
    $entries = @(& tar -tzf $archivePath)
    if ($LASTEXITCODE -ne 0) {
        throw "Unable to inspect Nuclei GCC host archive: $archivePath"
    }
    $entries = @($entries | ForEach-Object { $_.Replace('\', '/').TrimStart([char[]]'./') })
    $requiredEntries = @(
        $target.Executable,
        'riscv-gcc/bin/riscv-nuclei-elf-g++',
        'riscv-gcc/riscv-nuclei-elf/include/assert.h',
        'riscv-gcc/lib/gcc/riscv-nuclei-elf/9.2.0/rv32imafc/ilp32f/libgcc.a',
        'riscv-gcc/riscv-nuclei-elf/lib/rv32imafc/ilp32f/libc_nano.a',
        'riscv-gcc/riscv-nuclei-elf/lib/rv32imafc/ilp32f/libstdc++.a'
    )
    foreach ($requiredEntry in $requiredEntries) {
        if ($entries -notcontains $requiredEntry) {
            throw "Incomplete Nuclei GCC host archive; missing $requiredEntry`: $archivePath"
        }
    }
    if ($entries.Count -lt 2000) {
        throw "Incomplete Nuclei GCC host archive; expected at least 2000 entries, found $($entries.Count): $archivePath"
    }
    if ($entries -match '(^|/)\._|(^|/)\.DS_Store$') {
        throw "Nuclei GCC host archive contains macOS metadata entries: $archivePath"
    }
}
$expectedExternalToolchainHashes = @{
    "riscv-nuclei-elf-gcc-$compilerVersion-linux-x86_64.tar.gz" = '2E24642906CD0C11FF1CC85EBD1B058D18EA75893F9C62F7077C7A65374CA268'
    "riscv-nuclei-elf-gcc-$compilerVersion-macos-arm64.tar.gz" = '29B22C8DB6A555E86E64D79D61C4275B0451F97CCB652EDA55FEE86A6A694221'
}
foreach ($archiveName in $expectedExternalToolchainHashes.Keys) {
    if ($toolchainArchiveByName.ContainsKey($archiveName)) {
        $archiveHash = (Get-FileHash -LiteralPath $toolchainArchiveByName[$archiveName] -Algorithm SHA256).Hash
        if ($archiveHash -ne $expectedExternalToolchainHashes[$archiveName]) {
            throw "Unexpected Nuclei GCC archive SHA-256 for $archiveName`: $archiveHash"
        }
    }
}

$citoolArchiveByName = @{}
foreach ($archivePath in $CitoolCliArchives) {
    $archiveName = Split-Path -Leaf $archivePath
    if ($citoolArchiveByName.ContainsKey($archiveName)) {
        throw "Duplicate citool-cli archive: $archiveName"
    }
    $citoolArchiveByName[$archiveName] = $archivePath
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($target in $citoolReleaseTargets) {
    if (-not $citoolArchiveByName.ContainsKey($target.ArchiveName)) {
        throw "Missing citool-cli release archive '$($target.ArchiveName)'."
    }

    $archivePath = $citoolArchiveByName[$target.ArchiveName]
    if ($target.ArchiveName.EndsWith('.zip')) {
        $zip = [System.IO.Compression.ZipFile]::OpenRead($archivePath)
        try {
            $entries = @($zip.Entries | ForEach-Object { $_.FullName.Replace('\', '/').TrimStart([char[]]'./') })
        }
        finally {
            $zip.Dispose()
        }
    }
    else {
        $entries = @(& tar -tzf $archivePath)
        if ($LASTEXITCODE -ne 0) {
            throw "Unable to inspect citool-cli archive: $archivePath"
        }
        $entries = @($entries | ForEach-Object { $_.Replace('\', '/').TrimStart([char[]]'./') })
    }

    if ($entries -notcontains $target.Executable) {
        throw "citool-cli archive must contain $($target.Executable): $archivePath"
    }
}

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$stageRoot = Join-Path $env:TEMP ("chipintelli-arduino-package-{0}-{1}" -f $PID, [guid]::NewGuid().ToString('N'))
$tempRoot = [System.IO.Path]::GetFullPath($env:TEMP).TrimEnd('\') + '\'
$fullStageRoot = [System.IO.Path]::GetFullPath($stageRoot)
if (-not $fullStageRoot.StartsWith($tempRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to use a staging directory outside TEMP: $fullStageRoot"
}

try {
    $platformStageParent = Join-Path $stageRoot 'platform'
    $platformTopDirectory = Join-Path $platformStageParent "arduino-ci130x-$Version"
    New-Item -ItemType Directory -Path $platformStageParent -Force | Out-Null
    Copy-PlatformTree -Source $PlatformRoot -Destination $platformTopDirectory

    $toolStageParent = Join-Path $stageRoot 'toolchain'
    New-Item -ItemType Directory -Path $toolStageParent -Force | Out-Null
    Copy-Item -LiteralPath $ToolchainRoot -Destination $toolStageParent -Recurse -Force

    $platformArchiveName = "arduino-ci130x-$Version.zip"
    $platformArchive = Join-Path $OutputDirectory $platformArchiveName
    $windowsToolchainArchive = Join-Path $OutputDirectory $windowsToolchainArchiveName
    $toolchainPackageFiles = @()
    $citoolPackageFiles = @()

    foreach ($archive in @($platformArchive, $windowsToolchainArchive)) {
        if (Test-Path -LiteralPath $archive) {
            Remove-Item -LiteralPath $archive -Force
        }
    }
    foreach ($target in $citoolReleaseTargets) {
        $sourceArchive = $citoolArchiveByName[$target.ArchiveName]
        $destinationArchive = Join-Path $OutputDirectory $target.ArchiveName
        if ([System.IO.Path]::GetFullPath($sourceArchive) -ne [System.IO.Path]::GetFullPath($destinationArchive)) {
            Copy-Item -LiteralPath $sourceArchive -Destination $destinationArchive -Force
        }
        $archiveFile = Get-Item -LiteralPath $destinationArchive
        $citoolPackageFiles += [pscustomobject]@{
            Target = $target
            File = $archiveFile
            Sha256 = (Get-FileHash -LiteralPath $destinationArchive -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }

    New-PortableZipArchive -SourceDirectory $platformStageParent -DestinationArchive $platformArchive
    New-PortableZipArchive -SourceDirectory $toolStageParent -DestinationArchive $windowsToolchainArchive
    $platformFile = Get-Item -LiteralPath $platformArchive
    $platformHash = (Get-FileHash -LiteralPath $platformArchive -Algorithm SHA256).Hash.ToLowerInvariant()

    $windowsToolchainTarget = $toolchainReleaseTargets | Where-Object ArchiveName -eq $windowsToolchainArchiveName
    $windowsToolchainFile = Get-Item -LiteralPath $windowsToolchainArchive
    $toolchainPackageFiles += [pscustomobject]@{
        Target = $windowsToolchainTarget
        File = $windowsToolchainFile
        Sha256 = (Get-FileHash -LiteralPath $windowsToolchainArchive -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    foreach ($target in @($toolchainReleaseTargets | Where-Object Source -eq 'external')) {
        if (-not $toolchainArchiveByName.ContainsKey($target.ArchiveName)) {
            continue
        }
        $sourceArchive = $toolchainArchiveByName[$target.ArchiveName]
        $destinationArchive = Join-Path $OutputDirectory $target.ArchiveName
        if ([IO.Path]::GetFullPath($sourceArchive) -ne [IO.Path]::GetFullPath($destinationArchive)) {
            Copy-Item -LiteralPath $sourceArchive -Destination $destinationArchive -Force
        }
        $archiveFile = Get-Item -LiteralPath $destinationArchive
        $toolchainPackageFiles += [pscustomobject]@{
            Target = $target
            File = $archiveFile
            Sha256 = (Get-FileHash -LiteralPath $destinationArchive -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }

    $toolchainSystems = @()
    foreach ($packageFile in $toolchainPackageFiles) {
        foreach ($hostName in $packageFile.Target.Hosts) {
            $toolchainSystems += [ordered]@{
                host = $hostName
                url = "$ToolchainAssetBaseUrl/$($packageFile.File.Name)"
                archiveFileName = $packageFile.File.Name
                checksum = "SHA-256:$($packageFile.Sha256)"
                size = $packageFile.File.Length.ToString()
            }
        }
    }
    $citoolSystems = @()
    foreach ($packageFile in $citoolPackageFiles) {
        foreach ($hostName in $packageFile.Target.Hosts) {
            $citoolSystems += [ordered]@{
                host = $hostName
                url = "$CitoolCliAssetBaseUrl/$($packageFile.File.Name)"
                archiveFileName = $packageFile.File.Name
                checksum = "SHA-256:$($packageFile.Sha256)"
                size = $packageFile.File.Length.ToString()
            }
        }
    }

    $index = [ordered]@{
        packages = @(
            [ordered]@{
                name = 'chipintelli'
                maintainer = 'ChipIntelli'
                websiteURL = 'https://www.chipintelli.com/zh-cn/'
                email = 'support@chipintelli.com'
                help = [ordered]@{
                    online = 'https://document.chipintelli.com/'
                }
                platforms = @(
                    [ordered]@{
                        name = 'ChipIntelli CI130X Arduino'
                        architecture = 'ci13xx'
                        version = $Version
                        category = 'Contributed'
                        help = [ordered]@{
                            online = 'https://document.chipintelli.com/'
                        }
                        url = "$AssetBaseUrl/$platformArchiveName"
                        archiveFileName = $platformArchiveName
                        checksum = "SHA-256:$platformHash"
                        size = $platformFile.Length.ToString()
                        boards = @(
                            [ordered]@{
                                name = 'ChipIntelli CI1302 (SSOP24, 2 MB)'
                            }
                            [ordered]@{
                                name = 'ChipIntelli CI1303 (SSOP24, 4 MB)'
                            }
                            [ordered]@{
                                name = 'ChipIntelli CI1306 (QFN40, 4 MB)'
                            }
                            [ordered]@{
                                name = 'ChipIntelli CI-D06GT01D Dev Board (CI1306, 4 MB)'
                            }
                            [ordered]@{
                                name = 'easyVoice 1306 dev (CI1306, 4 MB)'
                            }
                        )
                        toolsDependencies = @(
                            [ordered]@{
                                packager = 'chipintelli'
                                name = 'riscv-gcc'
                                version = $toolchainVersion
                            },
                            [ordered]@{
                                packager = 'chipintelli'
                                name = 'citool-cli'
                                version = $citoolVersion
                            }
                        )
                    }
                )
                tools = @(
                    [ordered]@{
                        name = 'riscv-gcc'
                        version = $toolchainVersion
                        systems = $toolchainSystems
                    },
                    [ordered]@{
                        name = 'citool-cli'
                        version = $citoolVersion
                        systems = $citoolSystems
                    }
                )
            }
        )
    }

    $indexJson = $index | ConvertTo-Json -Depth 12
    $utf8WithoutBom = New-Object System.Text.UTF8Encoding($false)
    $indexParent = Split-Path -Parent $IndexOutputPath
    New-Item -ItemType Directory -Path $indexParent -Force | Out-Null
    [System.IO.File]::WriteAllText($IndexOutputPath, $indexJson + [Environment]::NewLine, $utf8WithoutBom)

    [pscustomobject]@{
        Index = $IndexOutputPath
        PlatformArchive = $platformArchive
        PlatformSize = $platformFile.Length
        PlatformSha256 = $platformHash
        ToolchainArchives = @($toolchainPackageFiles | ForEach-Object { $_.File.FullName })
        CitoolCliArchives = @($citoolPackageFiles | ForEach-Object { $_.File.FullName })
    } | Format-List
}
finally {
    if (Test-Path -LiteralPath $stageRoot) {
        $verifiedStageRoot = [System.IO.Path]::GetFullPath($stageRoot)
        if ($verifiedStageRoot.StartsWith($tempRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $verifiedStageRoot -Recurse -Force
        }
    }
}

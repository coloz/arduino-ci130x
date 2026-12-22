# Boards Manager package

## Published Arduino IDE installation

Add the following stable index URL to **Arduino IDE > File > Preferences >
Additional boards manager URLs**, then install **ChipIntelli CI130X Arduino**
from Boards Manager:

```text
https://raw.githubusercontent.com/coloz/arduino-ci130x/main/package/package_chipintelli_index.json
```

The version-pinned `v1.1.0` index is also published as a GitHub Release asset:

```text
https://github.com/coloz/arduino-ci130x/releases/download/v1.1.0/package_chipintelli_index.json
```

The package index uses the public `citool-cli@1.2.3` assets mirrored in this
repository's `citool-cli-v1.2.3` release for Windows x64, macOS Universal (Intel
and Apple Silicon), and Linux x86_64. The GCC tool dependency remains
`riscv-gcc@9.2.0` on all hosts. There is currently no matching Intel macOS
compiler archive.

The public `v1.0.10` index references the repaired Windows, Linux and macOS GCC
archives hosted by the same release. The historical
`nuclei-gcc-v9.2.0-host1` Windows archive is incomplete and must not be reused.
The repaired archives retain the Arduino tool identity `riscv-gcc@9.2.0` and
were rebuilt and cross-host tested before publication.

Build and test locally, then publish the [GitHub Release manually](#manual-github-release).
Pushing a tag does not package the SDK or update the Boards Manager index.
Platform 1.1.0 requires citool-cli 1.2.3 for the GCC wrapper
and linked speech plans. Keep the published index unchanged until all hosts
have matching tool packages. The Windows and Linux compiler archives are
validated locally. The macOS compiler is built on a physical Apple Silicon Mac with
`package/build_macos_toolchain.sh` from the official Nuclei
`nuclei_9.2_fixjalr_forhw` source. The script pins the top-level and submodule
commits, then verifies the target,
version, required `rv32imafc/ilp32f` multilib and a linked ELF before the
immutable `nuclei-gcc-v9.2.0-host1` release was published. The repaired tool archives published with
`v1.0.10` supersede those historical compiler assets.

The compiler/linker side is packaged for all three desktop OS families.
Windows uses the SDK PowerShell hooks and proprietary `ci-tool-kit.exe`;
Linux/macOS use equivalent Python hooks and a byte-compatible implementation
of the vendor dual-core container. The complete compile, compose, CH343 upload
and three-prompt runtime path is validated on macOS Apple Silicon. Linux has
compile, link, dual-core merge, compose and image-inspection coverage; Linux
hardware upload and runtime regression are still outstanding.

## Local Arduino IDE installation

The generated package is a self-contained local Boards Manager repository.
Build or download the three `citool-cli` archives and use the repaired
Linux/macOS GCC archives from `package/dist-toolchain-fix/`, then build it on
Windows with the validated complete Windows toolchain root:

```powershell
..\citool-cli\package\build_release.ps1

.\package\build_package.ps1 `
  -ToolchainRoot C:\path\to\riscv-nuclei-elf-gcc-9.2.0 `
  -ToolchainArchives @(
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-linux-x86_64.tar.gz',
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-macos-arm64.tar.gz'
  ) `
  -RequireAllHostTools
```

The script validates the official GCC 9.2.0 executable against the SDK build
manifest. It also rejects incomplete Windows extractions by checking the
standard C/C++ headers, the `rv32imafc/ilp32f` libraries, the full-distribution
file/byte floor and real C/C++ compile probes. Repacked tools retain the
published Arduino package version `9.2.0`. Since Boards Manager identifies
tools by package name and version, validation and upgrades must use a fresh
Arduino data directory or remove the previously installed
`chipintelli:riscv-gcc@9.2.0` directory before installation. The script
also checks the Linux/macOS archive layouts, standard headers, target
libraries, entry counts, metadata cleanliness and pinned repack hashes. It
consumes these prebuilt sibling artifacts:

```text
..\citool-cli\dist\citool-cli-1.2.3-windows-x86_64.zip
..\citool-cli\dist\citool-cli-1.2.3-macos-universal.tar.gz
..\citool-cli\dist\citool-cli-1.2.3-linux-x86_64.tar.gz
C:\downloads\riscv-nuclei-elf-gcc-9.2.0-linux-x86_64.tar.gz
C:\downloads\riscv-nuclei-elf-gcc-9.2.0-macos-arm64.tar.gz
```

It creates the platform, toolchain and uploader archives under `package/dist/`, and writes
`package/package_chipintelli_index.json` with their exact sizes and SHA-256
checksums. Pass all three paths with `-CitoolCliArchives` to consume release
artifacts from another location. `-CitoolCliArchive` remains accepted as a
single-path compatibility parameter, but a publishable package requires all
three host archives. Pass the Linux and macOS GCC paths with
`-ToolchainArchives`; `-RequireAllHostTools` rejects a publishable build when
either one is missing. The Arduino source tree never compiles `citool-cli`
source.

Start the local repository:

```powershell
.\package\serve_package.ps1
```

Add this URL to **Arduino IDE > File > Preferences > Additional boards manager
URLs**, then install **ChipIntelli CI130X Arduino** from Boards Manager:

```text
http://127.0.0.1:8765/package_chipintelli_index.json
```

The server must remain running during installation. The installed core and
compiler continue to work after the server is stopped.

## HTTPS publishing

For a custom HTTPS host, generate the index using the public base URL.
Upload the ZIP and tool archives under `dist/` and the index at the base URL.

```powershell
.\package\build_package.ps1 `
  -ToolchainRoot C:\path\to\riscv-nuclei-elf-gcc-9.2.0 `
  -ToolchainArchives @(
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-linux-x86_64.tar.gz',
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-macos-arm64.tar.gz'
  ) `
  -RequireAllHostTools `
  -IndexOutputPath .\package\dist\package_chipintelli_index.json `
  -BaseUrl https://downloads.example.com/chipintelli-arduino
```

## Manual GitHub Release

Run the relevant regressions in `tools/tests/` and `tools/test_voice.py`
locally. Use a clean checkout of the commit you intend to tag. Match the tag
to `version` in `platform.txt` and use `-FlatAssetUrls` for GitHub assets.
Use the compiler and CLI archives described under [local installation](#local-arduino-ide-installation).
Stage the index under `package/dist/` so the stable index is unchanged while
you check the release. Without `-IndexOutputPath`, the script overwrites
`package/package_chipintelli_index.json`, even for local test builds.

```powershell
.\package\build_package.ps1 `
  -ToolchainRoot C:\path\to\riscv-nuclei-elf-gcc-9.2.0 `
  -ToolchainArchives @(
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-linux-x86_64.tar.gz',
    '.\package\dist-toolchain-fix\riscv-nuclei-elf-gcc-9.2.0-macos-arm64.tar.gz'
  ) `
  -RequireAllHostTools `
  -Version 1.1.0 `
  -CitoolCliVersion 1.2.3 `
  -IndexOutputPath .\package\dist\package_chipintelli_index.json `
  -BaseUrl https://github.com/coloz/arduino-ci130x/releases/download/v1.1.0 `
  -ToolchainBaseUrl https://github.com/coloz/arduino-ci130x/releases/download/v1.0.10 `
  -CitoolCliBaseUrl https://github.com/coloz/arduino-ci130x/releases/download/citool-cli-v1.2.3 `
  -FlatAssetUrls
```

1. Check the tool URLs, sizes and SHA-256 values against the hosted archives.
   The example reuses GCC 9.2.0 from `v1.0.10` and requires all three
   `citool-cli@1.2.3` archives at `-CitoolCliBaseUrl`. The local packager rebuilds
   the Windows GCC ZIP, so verify its hash against the published ZIP.
2. Create the GitHub Release for the tagged commit. Upload the exact platform
   ZIP and `package_chipintelli_index.json` from `package/dist/`, then publish.
3. Test installation using the released index. Once verified, copy that same
   JSON to `package/package_chipintelli_index.json`, commit it and push to
   `main` to update the stable Boards Manager URL.

The official compiler source is documented at
<https://document.chipintelli.com/en/%E8%BD%AF%E4%BB%B6%E5%BC%80%E5%8F%91/SDK/CI130X%E8%8A%AF%E7%89%87SDK/CI-SDK-Offline/CI130X_SDK_ASR_Offline_V2.2.0/%E8%B5%84%E6%BA%90/gcc/>.
Confirm redistribution permission for the SDK, vendor libraries, tools and
compiler before public hosting.

## Publishing template

`package_chipintelli_index.template.json` is a reference for hand-written
indexes. The local packaging script generates the complete index directly.

The platform archive must have exactly one top-level directory, for example
`arduino-ci130x-1.1.0/`. Put the contents of `arduino-ci130x`
directly inside that directory (including `boards.txt`, `platform.txt`,
`cores/` and the tracked `tools/sdk/`). Do not add another architecture
directory. Arduino's package manager ignores files placed directly at the ZIP
root and does not extract RAR archives.

`build_package.ps1` uses a runtime allowlist. It excludes repository-only
entries such as `.agent`, `.agents`, `.git`, `.github`, `.gitignore`, `package/`
and maintainer scripts for resource generation, SDK rebuilding and release
assembly. The ZIP retains only the board metadata, core, variants, libraries,
examples, verified resource payloads and scripts/SDK files invoked by
`platform.txt`.

Use a clean checkout for local release builds. The local packaging script
copies the selected directories from disk, including any ignored files in
them. When adding an example with
custom `asr.bin`, `dnn.bin`, `voice.bin` or `user_file.bin`, add a path-specific
exception in `.gitignore` and check that all required files are tracked.

Version 1.1.0 includes both `prepare_ir_database.py` and
`prepare_ir_database.ps1` runtime hooks. An explicit
`#define CHIPINTELLI_IR_DATABASE 1` in the main sketch opts into the official
70,716-byte air-conditioner database; the package builder verifies its SDK
SHA-256 before archiving. The database remains inside the bundled
`ChipIntelliIR/examples/AirConditioner/recursos/user_file_entries/` directory
and is copied into the project only when enabled. Standard and CWSL profiles
share the common user-file overlay, and CWSL-specific entries remain supported.

Each `citool-cli` archive must contain one top-level `citool-cli/` directory.
The Windows ZIP contains `citool-cli.exe`; the macOS/Linux tar.gz archives
contain executable `citool-cli`. The macOS archive is universal and is mapped
to both `x86_64-apple-darwin` and `arm64-apple-darwin`; Linux maps to
`x86_64-pc-linux-gnu`. Version 1.1.0 declares `citool-cli@1.2.3`
as a tool dependency. When source resource macros are present, post-build first
generates or reuses ASR/TTS resources through ci-service. Each build then composes
the generated `user_code.bin` and effective four resource partitions into a
complete firmware image; normal Arduino upload uses `citool-cli flash` to write
that verified image from Flash address 0.

After permission has been obtained, the Windows ZIP must be named
`riscv-nuclei-elf-gcc-9.2.0-windows.zip` and contain the single
top-level directory `gcc_fix_raissrc/`, with the compiler at
`gcc_fix_raissrc/bin/riscv-nuclei-elf-gcc.exe`. The Linux and macOS tarballs
contain `riscv-gcc/bin/riscv-nuclei-elf-gcc`. The repaired archive SHA-256
values are `f5e11a1fb9fe806ed68cf0c5e3db9356d61314137f1ef3bc430a447fc832ba4b`
for Windows, `2e24642906cd0c11ff1cc85ebd1b058d18ea75893f9c62f7077c7a65374ca268`
for Linux x86_64, and
`29b22c8db6a555e86e64d79d61c4275b0451f97ccb652eda55fee86a6a694221`
for macOS arm64. macOS arm64 is built on a physical Apple Silicon Mac from the
official Nuclei `nuclei_9.2_fixjalr_forhw` source because neither ChipIntelli
nor Nuclei publishes a matching macOS binary. Run
`package/build_macos_toolchain.sh` on that Mac; the packaged compiler currently
targets macOS 15 or later.

The binary-only SDK archives contain pure GCC LTO generated by a 32-bit Windows
host compiler. GCC 9.2.0 Linux/macOS processes cannot deserialize that stream,
even when the target and multilib match. `tools/sdk/lib-cross-host` therefore
contains the same archive members materialized as ordinary RISC-V ELF objects.
Materialization preserves function/data sections so final links can garbage-
collect disabled CWSL, TTS, BLE and other optional code. The generator rejects
LTO remnants and code-bearing members that lose their function sections.
`platform.txt` selects those archives only on Linux/macOS; Windows retains the
original LTO libraries. Regenerate and hash-check them on Windows with:

```powershell
.\tools\materialize_vendor_libraries.ps1 `
  -ToolchainRoot C:\path\to\riscv-nuclei-elf-gcc-9.2.0 `
  -Force
```

Materialization preserves archive-member selection and link compatibility, but
removes cross-module optimization inside the vendor binaries. In the CI1306
link probe, loadable `.text` increased from 56,186 to 62,744 bytes; release
validation must continue checking each board's Flash/SRAM limits.

On hosts where `ci-tool-kit.exe` cannot run, `postbuild.py` writes the vendor
user-code format directly: a 16-bit file count, packed file-ID/offset/size
records, 16-byte `0xff` alignment, and the Host/BNPU payloads. It verifies the
finished file byte for byte against that construction before composition so a
raw or headerless main-core image cannot pass the Arduino post-build step.

Before publishing:

1. obtain permission to redistribute the SDK binaries and vendor tools;
2. keep the checked-in `tools/sdk` for a normal release. It contains the 138
   SDK translation units, Arduino patches, linker scripts and vendor archives.
   For an upstream SDK update, run `tools/rebuild_sdk.ps1` in a separate
   checkout and review the diff. The script replaces the SDK tree. Check the
   Voice linker sections, ASR template checks and playback hooks before
   accepting regenerated files.
3. verify the `tools/sdk/lib-cross-host` manifest and regenerate those archives
   if their vendor inputs changed or the SDK tree was rebuilt.
4. run `package/build_macos_toolchain.sh` on the physical Apple Silicon Mac and
   retain its build metadata, SHA-256 and smoke-link result;
5. compile and package the included Arduino examples;
6. publish the independently tested three-platform `citool-cli` release and provide its archives to the package build;
7. host immutable HTTPS release artifacts;
8. use the generated `package_chipintelli_index.json` and
   validate host selection with Arduino CLI on Windows x64, Linux x86_64, and
   macOS Apple Silicon.

The uploader embeds the validated CI130X FW_V2 Bootloader; the platform archive
contains independently generated Standard and CWSL copies of the official
V2.7.14 `offline_asr_alg_pro_sample` resources under `recursos/` and
`recursos/cwsl/`. Arduino
retains the vendor-confirmed 448 KiB (`0x70000`) SRAM upper limit for the final
`user_code.bin`. CI1302 with the official CWSL resource set has a tighter
2 MB Flash-layout limit of `0x39000` (233,472 bytes), while CI1303 and CI1306
CWSL retain `0x70000`. Board-menu properties pass the applicable limit to
post-build processing, which rejects a larger container before composition.
Within that limit, `citool-cli compose` lays out User, ASR, DNN, Voice and UserFile from
their final bin sizes, rounding each up to 4 KiB, and rejects any layout that
would cross the NV/Flash boundary. It generates the V2 metadata and partition
table for the selected 2 MB or 4 MB Flash and uploads the resulting complete
image. Before release, validate
this exact Bootloader/resource set and full-flash flow on CI1302, CI1303 and
CI1306 hardware. Redistribution permission is still required for every vendor
binary included in the platform archive.

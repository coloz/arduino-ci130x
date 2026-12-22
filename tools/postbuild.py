#!/usr/bin/env python3
"""
Post-build processing for CI13XX.
Port of postbuild.ps1
"""

import argparse
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import shutil
import tempfile
from pathlib import Path

IR_DATABASE_USER_FILE_ID = 50000
USER_FILE_HEADER_SIZE = 2
USER_FILE_ENTRY_SIZE = 10
DEFAULT_VOICE_SHA256 = 'c1948b068deebb58a455a27ca4b9941d331e613daf2baeb99422587ef9d58318'
ASR_ONLY_VOICE_SHA256 = '339953cdd715199abd138901b91fbda0ab004fed8b5c7a7931071023db2312c5'


def run_with_capacity_diagnostics(argv):
    diagnostic = None
    with subprocess.Popen(argv, stderr=subprocess.PIPE) as process:
        for raw in process.stderr:
            sys.stderr.buffer.write(raw)
            sys.stderr.buffer.flush()
            line = raw.decode('utf-8', errors='replace').rstrip()
            region = re.search(r"region [`']SRAM' overflowed by (\d+) bytes$", line)
            if region:
                diagnostic = f'CI130x SRAM overflow by {region[1]} bytes (code and data share SRAM).'
            elif line.startswith(('Error: non-user-code partitions do not fit in Flash:',
                                  'Error: user-code exceeds the Flash layout limit:',
                                  'Error: user-code exceeds --user-code-capacity:')):
                diagnostic = line[len('Error: '):]
        status = process.wait()
    if status and diagnostic:
        print(f'Sketch does not fit: {diagnostic}', file=sys.stderr)
    return status


def run_command(args, description="Command"):
    """Run a command and check for errors."""
    print(f"Running: {' '.join(args)}", flush=True)
    # Inherit the post-build streams so long-running tools (notably
    # citool-cli generate) can report progress to Aily Builder in real time.
    result = subprocess.run(args)
    if result.returncode != 0:
        raise RuntimeError(f"{description} failed with exit code {result.returncode}")
    return result


def align_up(value, alignment):
    """Round value up to the next alignment boundary."""
    return (value + alignment - 1) // alignment * alignment


def resolve_arduino_source(value):
    """Resolve Arduino's primary source with or without the .ino suffix."""
    source = Path(value)
    candidates = [source]
    if not source.suffix:
        candidates.append(source.with_suffix('.ino'))
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    tried = ', '.join(str(candidate) for candidate in candidates)
    raise ValueError(f"Arduino source file not found. Tried: {tried}")


def arduino_asset_root(source_path):
    """Return the Aily project root or the regular Arduino sketch directory."""
    source_directory = source_path.parent
    temporary_directory = source_directory.parent
    if (source_directory.name.lower() == 'sketch'
            and temporary_directory.name.lower() == '.temp'):
        return temporary_directory.parent
    return source_directory


def find_user_file_overlay(entries_directory, entry_id):
    """Return an overlay whose bracketed decimal ID equals entry_id."""
    if not entries_directory.is_dir():
        return None
    entry_pattern = re.compile(
        r'^\[(?P<id>[0-9]+)\].*\.bin$',
        re.IGNORECASE,
    )
    for path in entries_directory.iterdir():
        if not path.is_file():
            continue
        match = entry_pattern.match(path.name)
        if match and int(match.group('id'), 10) == entry_id:
            return path
    return None


def user_file_overlay_directories(resources_base, profile_resources):
    """Collect public and legacy profile overlays without visiting a path twice."""
    directories = []
    for root in (resources_base, profile_resources):
        directory = (root / 'user_file_entries').resolve()
        if directory in directories:
            continue
        if directory.exists() and not directory.is_dir():
            raise ValueError(f"Project user_file_entries path is not a directory: {directory}")
        directories.append(directory)
    return directories


def user_file_contains_entry(user_file_path, entry_id):
    """Inspect a valid-looking CI13XX user-file table for a numeric ID."""
    buffer = user_file_path.read_bytes()
    if len(buffer) < USER_FILE_HEADER_SIZE:
        return False

    count = struct.unpack_from('<H', buffer, 0)[0]
    table_end = USER_FILE_HEADER_SIZE + count * USER_FILE_ENTRY_SIZE
    if table_end > len(buffer):
        return False

    for index in range(count):
        entry_offset = USER_FILE_HEADER_SIZE + index * USER_FILE_ENTRY_SIZE
        current_id = struct.unpack_from('<H', buffer, entry_offset)[0]
        if current_id == entry_id:
            return True
    return False


def reject_ci1302_ir_database(chip, base_user_file, entries_directory):
    """Reject the vendor IR database before CI1302 firmware composition."""
    if chip != 'ci1302':
        return

    overlay = find_user_file_overlay(
        entries_directory,
        IR_DATABASE_USER_FILE_ID,
    )
    if (overlay is None
            and not user_file_contains_entry(
                base_user_file,
                IR_DATABASE_USER_FILE_ID,
            )):
        return

    raise ValueError(
        "CI1302 cannot package the reserved [50000] ChipIntelliIR "
        "V2.7.14 air-conditioner database because the standard CI1302 "
        "resource layout cannot accommodate it. Use CI1303 or CI1306 "
        "for air-conditioner database mode. CI1302 raw/NEC infrared "
        "mode remains available when user-file ID 50000 is absent."
    )


def read_elf_symbols(elf_path, objcopy_path):
    """Inspect the final linked program, including code outside the main sketch."""
    nm_name = re.sub(
        r'objcopy(?P<suffix>\.exe)?$',
        r'nm\g<suffix>',
        objcopy_path.name,
        flags=re.IGNORECASE,
    )
    if nm_name == objcopy_path.name:
        raise ValueError(f"Cannot derive nm path from objcopy path: {objcopy_path}")
    nm_path = objcopy_path.with_name(nm_name)
    if not nm_path.is_file():
        raise ValueError(f"CI13XX toolchain nm executable not found next to objcopy: {nm_path}")

    result = subprocess.run(
        [str(nm_path), str(elf_path)],
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        detail = result.stderr.strip()
        if detail:
            detail = f": {detail}"
        raise RuntimeError(
            "nm failed while inspecting audio playback usage "
            f"(exit code {result.returncode}){detail}"
        )
    return result.stdout


def should_use_asr_only_voice(chip, algorithm, source_text, elf_symbols, generated_resources,
                              compact, user_code_size, user_file_size):
    """Use the compact sample only if it rescues an otherwise oversized CI1302 image."""
    if chip != 'ci1302' or algorithm not in ('aec', 'null'):
        return False

    # Mirror citool-cli's sequential layout. Use the merged images for space,
    # but the unmodified service outputs for provenance checks below.
    voice = generated_resources / 'voice.bin'
    sizes = (user_code_size, user_file_size, (generated_resources / 'asr.bin').stat().st_size,
             (generated_resources / 'dnn.bin').stat().st_size)
    if min(sizes) <= 0:
        return False
    available = 2 * 1024 * 1024 - 2 * 0x4000 - sum(align_up(n, 4096) for n in sizes)
    if not 4096 <= available < align_up(voice.stat().st_size, 4096):
        return False

    # Splice continued lines before removing comments. Mask literals as in
    # prepare_ir_database, except for a quoted include of the audio header.
    source_text = re.sub(r'\\\r?\n', '', source_text)
    tokens = re.compile(
        r'//[^\n]*|/\*[\s\S]*?\*/|'
        r'R"(?P<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)(?P=delimiter)"|'
        r'"(?:\\[\s\S]|[^"\\\r\n])*"|\'(?:\\[\s\S]|[^\'\\\r\n])*\'')

    def mask(match):
        token = match.group()
        if token == '"ChipIntelliAudio.h"':
            return token
        marker = ' ' if token.startswith(('//', '/*')) else '@'
        return re.sub(r'[^\r\n]', marker, token)

    source_text = tokens.sub(mask, source_text)
    if re.search(r'^\s*#\s*(?:define\s+(?:VOICE(?:MP3)?[0-9]+|CHIPINTELLI_KEEP_DEFAULT_VOICE)\b'
                 r'|include\s*[<"]ChipIntelliAudio\.h[>"])', source_text, re.MULTILINE):
        return False
    # Pure ASR also links the queue sender. A direct call from the sketch
    # can use FreeRTOS to start playback without linking any prompt API.
    if re.search(r'\b(?:audio_play_queue_send|audio_play_cmd_event_group|AUDIO_PLAY_EVENT_START|'
                 r'AUDIO_PLAY_DATA_TYPE_FLASH|voice_offset)\b', source_text):
        return False

    # LTO can inline playVoice() in another translation unit. SDK flash lookup
    # is compiled without LTO. Require a known SDK symbol before trusting nm.
    if not re.search(r'^[0-9a-fA-F]+ [Tt] ci_flash_data_info_init\r?$', elf_symbols, re.MULTILINE):
        return False
    if re.search(r'ChipIntelliAudio|playLocalizedNumber|get_voice_addr_by_id|prompt_play_by_|'
                 r'ci_arduino_prompt_play_voice_sequence|\bplay_prompt\b|pause_audio_play_prompt|'
                 r'read_weakup_voice_to_ram|get_partition_table|audio_play_queue_overwrite|'
                 r'\baudio_play_event_group_set_bits\b', elf_symbols):
        return False

    # The four files were pre-seeded. Even a skipped generate can exit 0.
    # Both cache hits and fresh requests write this per-build receipt.
    try:
        record = json.loads((generated_resources / 'citool-service.json').read_text(encoding='utf-8-sig'))
        request = record['asr_request']
        files = record['files']
        if (record['schema_version'] != 1 or request['chip_type'] != 'CI1302'
                or not isinstance(request['commands'], list) or not request['commands']
                or 'tts_request' in record or 'tts_task_id' in record
                or not isinstance(files, dict) or set(files) != {'asr.bin', 'dnn.bin', 'user_file.bin'}):
            return False
        for name, metadata in files.items():
            data = (generated_resources / name).read_bytes()
            if (not data or len(data) != metadata['size']
                    or hashlib.sha256(data).hexdigest() != metadata['sha256']):
                return False
    except (OSError, ValueError, KeyError, TypeError):
        return False

    if hashlib.sha256(voice.read_bytes()).hexdigest() != DEFAULT_VOICE_SHA256:
        return False
    if hashlib.sha256(compact.read_bytes()).hexdigest() != ASR_ONLY_VOICE_SHA256:
        raise ValueError(f'Invalid bundled CI1302 ASR-only voice resource: {compact}')
    return True


def build_user_code_container(host_code, algorithm_code):
    """Build the two-image container emitted by ci-tool-kit merge user-file.

    The vendor format begins with a 16-bit little-endian image count followed
    by one packed 10-byte record per image: 16-bit file ID, payload offset and
    unpadded payload size.  The record table and payload gaps are padded with
    0xff to 16 bytes.  CI13XX uses file IDs 0 and 1 for the host and algorithm
    images respectively.
    """
    alignment = 16
    record_format = '<HII'
    images = (host_code, algorithm_code)
    header_size = align_up(
        struct.calcsize('<H') + len(images) * struct.calcsize(record_format),
        alignment,
    )

    records = []
    next_offset = header_size
    for file_id, image in enumerate(images):
        if len(image) > 0xffffffff:
            raise ValueError('CI13XX user-code image exceeds the container format limit.')
        records.append((file_id, next_offset, len(image)))
        next_offset = align_up(next_offset + len(image), alignment)

    header = bytearray(struct.pack('<H', len(images)))
    for record in records:
        header.extend(struct.pack(record_format, *record))
    header.extend(b'\xff' * (header_size - len(header)))

    container = header
    for image, (_, offset, _) in zip(images, records):
        container.extend(b'\xff' * (offset - len(container)))
        container.extend(image)
    return bytes(container)


def main():
    parser = argparse.ArgumentParser(description='CI13XX post-build packaging')
    parser.add_argument('--elf', required=True, help='ELF file path')
    parser.add_argument('--source', required=True, help='Primary Arduino source file path')
    parser.add_argument('--output', required=True, help='User code output path')
    parser.add_argument('--firmware-output', required=True, help='Complete firmware output path')
    parser.add_argument('--objcopy', required=True, help='objcopy path')
    parser.add_argument('--platform-path', required=True, help='Platform path')
    parser.add_argument('--citool-cli', required=True, help='citool-cli path')
    parser.add_argument('--service-url', required=True, help='ci-service base URL')
    parser.add_argument('--project-resources', required=True, help='Project resources path')
    parser.add_argument('--chip', choices=['ci1302', 'ci1303', 'ci1306'], required=True, help='Chip model')
    parser.add_argument(
        '--algorithm',
        choices=['aec', 'null', 'cwsl_aec', 'cwsl'],
        required=True,
        help='Algorithm profile',
    )
    parser.add_argument('--max-user-code-size', type=int, required=True, help='Maximum user code size')
    args = parser.parse_args()

    elf_path = Path(args.elf).resolve()
    algorithm_file = elf_path.parent / 'ci_voice_algorithm'
    learning = False
    if algorithm_file.is_file():
        args.algorithm = algorithm_file.read_text().strip()
        if args.algorithm not in ('aec', 'null', 'cwsl_aec', 'cwsl'):
            raise ValueError('Invalid Voice profile')
        learning = 'CI_VOICE_LEARNING' in (elf_path.parent / 'ci_voice_profile.h').read_text()
        if args.chip == 'ci1302' and args.algorithm in ('cwsl_aec', 'cwsl'):
            args.max_user_code_size = min(args.max_user_code_size, 233472)
    source_path = resolve_arduino_source(args.source)
    asset_root = arduino_asset_root(source_path)
    firmware_output_path = Path(args.firmware_output).resolve()

    # Find objcopy
    objcopy_path = Path(args.objcopy)
    if not objcopy_path.is_file() and sys.platform == 'win32':
        exe_path = Path(args.objcopy + '.exe')
        if exe_path.is_file():
            objcopy_path = exe_path

    # Find citool-cli
    citool_path = Path(args.citool_cli)
    if not citool_path.is_file() and sys.platform == 'win32':
        exe_path = Path(args.citool_cli + '.exe')
        if exe_path.is_file():
            citool_path = exe_path

    if not citool_path.is_file():
        raise ValueError(f"citool-cli not found: {citool_path}")
    if not objcopy_path.is_file():
        raise ValueError(f"objcopy not found: {objcopy_path}")

    platform_root = Path(args.platform_path).resolve()
    tool_kit = platform_root / 'tools' / 'sdk' / 'bin' / 'ci-tool-kit.exe'
    second_core = platform_root / 'tools' / 'sdk' / 'bin' / f'libbnpu_core_alg_pro_{args.algorithm}.a'
    merge_user_file_entries = platform_root / 'tools' / 'merge_user_file_entries.py'
    project_resources_base = Path(args.project_resources).resolve()

    if args.algorithm in ('cwsl_aec', 'cwsl'):
        project_resources_root = project_resources_base / 'cwsl'
    else:
        project_resources_root = project_resources_base

    # Check required files
    for required in [second_core, merge_user_file_entries]:
        if not required.is_file():
            raise ValueError(f"Missing post-build packaging asset: {required}")

    # Check resource files
    resource_files = {
        'ASR': project_resources_root / 'asr.bin',
        'DNN': project_resources_root / 'dnn.bin',
        'Voice': project_resources_root / 'voice.bin',
        'UserFile': project_resources_root / 'user_file.bin',
    }

    for name, path in resource_files.items():
        if not path.is_file():
            raise ValueError(f"Missing project {args.algorithm} profile {name} resource: {path}")

    user_file_entry_directories = user_file_overlay_directories(
        project_resources_base,
        project_resources_root,
    )
    for entries_directory in user_file_entry_directories:
        reject_ci1302_ir_database(
            args.chip,
            resource_files['UserFile'],
            entries_directory,
        )

    output_full_path = Path(args.output).resolve()

    if str(output_full_path).lower() == str(firmware_output_path).lower():
        raise ValueError('User-code and complete-firmware output paths must be different.')

    # Create output directories
    output_full_path.parent.mkdir(parents=True, exist_ok=True)
    firmware_output_path.parent.mkdir(parents=True, exist_ok=True)

    # Create staging directory
    staging_root = output_full_path.parent / (output_full_path.stem + '.ci13xx')
    if staging_root.exists():
        shutil.rmtree(staging_root)
    staging = staging_root / 'user_code'
    staging.mkdir(parents=True)

    host_image = staging / '[0]code.bin'
    run_command([str(objcopy_path), '-O', 'binary', str(elf_path), str(host_image)],
                'objcopy ELF to binary')
    host_image_size = host_image.stat().st_size
    print(f"CI13XX host image [0]code.bin: {host_image_size} bytes")

    def check_image_capacity(size):
        if size > args.max_user_code_size:
            raise SystemExit(f'Sketch too big: CI130x dual-core user_code.bin needs {size} bytes; '
                             f'limit {args.max_user_code_size} bytes; over by {size - args.max_user_code_size} bytes.')

    # See build_user_code_container: the final payload has no trailing padding.
    check_image_capacity(align_up(USER_FILE_HEADER_SIZE + 2 * USER_FILE_ENTRY_SIZE, 16)
                         + align_up(host_image_size, 16) + second_core.stat().st_size)

    source_text = source_path.read_text(encoding='utf-8-sig')
    legacy = subprocess.check_output([str(citool_path), 'voice-legacy', '--source',
                                      str(source_path)], text=True).strip()
    if legacy not in ('none', 'legacy', 'asr'):
        raise ValueError('Cannot inspect legacy speech macros. Install citool-cli 1.2.3 with this SDK.')
    has_resource_macros = legacy != 'none'
    protect_commands = legacy == 'asr'
    elf_symbols = read_elf_symbols(elf_path, objcopy_path)
    uses_variable_number_voices = 'playLocalizedNumber' in elf_symbols
    has_voice_records = 'CiVoiceMetaE' in elf_symbols
    if has_voice_records and has_resource_macros:
        raise ValueError('Do not mix Voice declarations and legacy WAKEWORD/COMMAND/VOICE macros in one sketch.')
    if has_voice_records:
        metadata = staging_root / 'speech.dat'
        plan = staging_root / 'speech.json'
        dump = ['--dump-section', f'.ci_voice={metadata}']
        if learning:
            blank = staging_root / 'blank.ids'
            dump += ['--dump-section', f'.ci_voice_ids={blank}']
        run_command([str(objcopy_path), *dump,
                     '-O', 'binary', str(elf_path), str(host_image)], 'Extract Voice metadata')
        prepare = [str(citool_path), 'prepare', '--metadata', str(metadata), '--output', str(plan)]
        if uses_variable_number_voices:
            prepare.append('--numbers')
        if learning:
            prepare.extend(['--bindings', str(asset_root / 'recursos' / 'cwsl' / 'voice-ids.json')])
        run_command(prepare, 'Prepare Voice resources')
        protect_commands = bool(json.loads(plan.read_text(encoding='utf-8'))['commands'])
        if learning:
            ids = staging_root / 'speech.ids'
            if ids.stat().st_size != blank.stat().st_size:
                raise ValueError('Voice command table size mismatch. Clean the build directory.')
            run_command([str(objcopy_path), '--update-section', f'.ci_voice_ids={ids}',
                         '-O', 'binary', str(elf_path), str(host_image)], 'Install Voice learning IDs')
            if host_image.stat().st_size != host_image_size:
                raise ValueError('Unexpected size after installing Voice learning IDs')
    needs_generated_resources = has_resource_macros or uses_variable_number_voices or has_voice_records
    if needs_generated_resources:
        if protect_commands:
            for directory in user_file_entry_directories:
                if directory.is_dir():
                    for file in directory.iterdir():
                        if (file.is_file() and file.suffix.lower() == '.bin'
                                and re.match(r'^\[0*60000\]', file.name)):
                            raise ValueError(f'Cannot replace generated ASR command table [60000] with {file}')
        generated_resources = staging_root / 'generated_resources'
        generated_resources.mkdir()
        for resource_path in resource_files.values():
            # The CLI may overwrite these copies. Do not inherit read-only permissions.
            shutil.copyfile(resource_path, generated_resources / resource_path.name)

        generation_reasons = []
        if has_voice_records:
            generation_reasons.append('Voice calls')
        if has_resource_macros:
            generation_reasons.append('source resource macros')
        if uses_variable_number_voices:
            generation_reasons.append('variable-number playback')
        print(
            f"CI13XX {' and '.join(generation_reasons)} found; "
            "preparing speech resources."
        )
        generate_command = [
            str(citool_path), 'generate',
            '--source', str(source_path),
            '--asset-root', str(asset_root),
            '--service-url', args.service_url,
            '--chip', args.chip,
            '--output', str(generated_resources),
        ]
        if has_voice_records:
            generate_command.extend(['--plan', str(plan)])
        run_command(generate_command, "citool-cli generate")

        resource_files = {
            'ASR': generated_resources / 'asr.bin',
            'DNN': generated_resources / 'dnn.bin',
            'Voice': generated_resources / 'voice.bin',
            'UserFile': generated_resources / 'user_file.bin',
        }
        for name, resource_path in resource_files.items():
            if not resource_path.is_file():
                raise ValueError(
                    f"citool-cli generate did not create the expected {name} "
                    f"resource: {resource_path}"
                )
        for entries_directory in user_file_entry_directories:
            reject_ci1302_ir_database(
                args.chip,
                resource_files['UserFile'],
                entries_directory,
            )
    else:
        print('CI13XX generated resources are not required; using the sketch resource set.')

    # Handle user_file_entries
    effective_user_file = resource_files['UserFile']

    existing_entry_directories = [directory for directory in user_file_entry_directories
                                  if directory.is_dir()]
    if existing_entry_directories:
        effective_user_file = staging_root / 'user_file.bin'
        merge_arguments = [
            sys.executable, str(merge_user_file_entries),
            '--base-user-file', str(resource_files['UserFile']),
            '--entries-directory', str(existing_entry_directories[0]),
            '--output', str(effective_user_file)
        ]
        if protect_commands:
            merge_arguments.append('--protect-commands')
        if len(existing_entry_directories) > 1:
            merge_arguments.extend([
                '--additional-entries-directory', str(existing_entry_directories[1]),
            ])
        run_command(merge_arguments, "merge_user_file_entries")

    # Algorithm image - copy the archive
    algorithm_image = staging / '[1]code.bin'
    shutil.copy2(second_core, algorithm_image)

    # Check if ci-tool-kit.exe is available (Windows only)
    if not tool_kit.is_file():
        raise ValueError(f"ci-tool-kit.exe not found: {tool_kit}")

    # Try to run ci-tool-kit - it's a Windows exe, so this may fail on non-Windows
    # We've already extracted libbnpu_core_alg_pro as a pre-merged archive
    # So we need to create the user_code.bin format

    # Try to run using wine if available and not on Windows
    merge_cmd = None
    if sys.platform == 'win32':
        merge_cmd = [str(tool_kit), 'merge', 'user-file', '-i', str(staging)]
    else:
        # Check for wine
        wine_path = shutil.which('wine')
        if wine_path:
            merge_cmd = [wine_path, str(tool_kit), 'merge', 'user-file', '-i', str(staging)]
        else:
            # Check for wine64
            wine64_path = shutil.which('wine64')
            if wine64_path:
                merge_cmd = [wine64_path, str(tool_kit), 'merge', 'user-file', '-i', str(staging)]

    if merge_cmd:
        try:
            run_command(merge_cmd, "ci-tool-kit merge user-file")
        except Exception as e:
            print(f"ci-tool-kit merge failed: {e}", file=sys.stderr)
            print("Attempting to use simplified merging...", file=sys.stderr)
            merge_cmd = None

    # If ci-tool-kit is not available (or failed), we need to manually create user_code.bin
    if not merge_cmd:
        print("Using manual user_code.bin construction")
        merged_image = staging / 'user_code.bin'
        code0 = host_image.read_bytes()
        code1 = algorithm_image.read_bytes()
        merged_image.write_bytes(build_user_code_container(code0, code1))
    else:
        # ci-tool-kit ran, check for output
        merged_image = staging / 'user_code.bin'

    if not merged_image.is_file():
        raise ValueError(f"Merge did not create the expected image: {merged_image}")

    expected_container = build_user_code_container(
        host_image.read_bytes(),
        algorithm_image.read_bytes(),
    )
    if merged_image.read_bytes() != expected_container:
        raise ValueError(
            'Merged user_code.bin does not match the CI13XX dual-core '
            'container format.'
        )

    merged_image_size = merged_image.stat().st_size
    check_image_capacity(merged_image_size)

    # Copy to final output
    shutil.copy2(merged_image, output_full_path)
    print(f"CI13XX user-code image: {output_full_path} ({merged_image_size} / {args.max_user_code_size} bytes)")

    compact = platform_root / 'recursos' / 'voice_asr_only.bin'
    if needs_generated_resources and should_use_asr_only_voice(
            args.chip, args.algorithm, source_text, elf_symbols, generated_resources,
            compact, merged_image_size, effective_user_file.stat().st_size):
        resource_files['Voice'] = compact
        print('CI1302 ASR only: using compact voice.bin (3709 bytes, saves 368 KiB of Flash).')

    # Use citool-cli to compose the complete firmware
    status = run_with_capacity_diagnostics([
        str(citool_path), 'compose',
        '--chip', args.chip,
        '--user-code', str(output_full_path),
        '--user-code-capacity', str(args.max_user_code_size),
        '--asr', str(resource_files['ASR']),
        '--dnn', str(resource_files['DNN']),
        '--voice', str(resource_files['Voice']),
        '--user-file', str(effective_user_file),
        '--output', str(firmware_output_path),
        '--force'
    ])
    if status:
        raise SystemExit(status)

    # Inspect the firmware
    run_command([
        str(citool_path), 'inspect', str(firmware_output_path)
    ], "citool-cli inspect")

    print(f"CI13XX complete firmware: {firmware_output_path}")


if __name__ == '__main__':
    if sys.argv[1:2] == ['link']:
        sys.exit(run_with_capacity_diagnostics(sys.argv[2:]))
    main()

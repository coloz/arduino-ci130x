#!/usr/bin/env python3
"""
Merge user_file entries.
Port of merge_user_file_entries.ps1
"""

import argparse
import hashlib
import os
import re
import struct
import shutil
from pathlib import Path

HEADER_SIZE = 2
ENTRY_SIZE = 10
ALIGNMENT = 16
ARDUINO_IR_DATABASE_ID = 50000
ARDUINO_IR_DATABASE_SIZE = 70716
ARDUINO_IR_DATABASE_SHA256 = (
    'f7e3680b45f9abe56c6d3e16d1bbffd7336e286d0b0dabed20e1d2b4854b97d0'
)


def get_aligned_offset(value: int) -> int:
    return ((value + ALIGNMENT - 1) // ALIGNMENT) * ALIGNMENT


def validate_reserved_entry(entry_id: int, data: bytes, source: str) -> None:
    """Reject corrupt/incompatible payloads for Arduino-reserved file IDs."""
    if entry_id != ARDUINO_IR_DATABASE_ID:
        return

    digest = hashlib.sha256(data).hexdigest()
    if (len(data) != ARDUINO_IR_DATABASE_SIZE
            or digest != ARDUINO_IR_DATABASE_SHA256):
        raise ValueError(
            f"User-file ID {ARDUINO_IR_DATABASE_ID} is reserved for the "
            "ChipIntelliIR V2.7.14 air-conditioner database; "
            f"'{source}' has size {len(data)} and SHA-256 {digest}, expected "
            f"size {ARDUINO_IR_DATABASE_SIZE} and SHA-256 "
            f"{ARDUINO_IR_DATABASE_SHA256}."
        )


def get_user_file_entries(buffer: bytes) -> list:
    if len(buffer) < HEADER_SIZE:
        raise ValueError('Base user_file.bin is too small.')

    count = struct.unpack_from('<H', buffer, 0)[0]
    table_end = HEADER_SIZE + count * ENTRY_SIZE

    if table_end > len(buffer):
        raise ValueError('Base user_file.bin has a truncated entry table.')

    entries = []
    seen_ids = set()

    for index in range(count):
        entry_offset = HEADER_SIZE + index * ENTRY_SIZE
        entry_id, data_offset, data_size = struct.unpack_from('<HII', buffer, entry_offset)

        id_key = str(entry_id)
        if id_key in seen_ids:
            raise ValueError(f"Base user_file.bin contains duplicate ID {entry_id}.")
        seen_ids.add(id_key)

        data_end = data_offset + data_size
        if data_offset < table_end or data_end > len(buffer):
            raise ValueError(f"Base user_file.bin entry {entry_id} points outside the container.")

        data = buffer[data_offset:data_offset + data_size] if data_size > 0 else b''
        validate_reserved_entry(entry_id, data, 'base user_file.bin')
        entries.append({
            'id': entry_id,
            'data': data,
            'source': 'base user_file.bin'
        })

    return entries


def main():
    parser = argparse.ArgumentParser(description='Merge CI13XX user_file entries')
    parser.add_argument('--base-user-file', required=True, help='Base user_file.bin path')
    parser.add_argument('--entries-directory', required=True, help='Entries directory')
    parser.add_argument('--additional-entries-directory', help='Additional entries directory')
    parser.add_argument('--protect-commands', action='store_true', help='Keep generated ASR command table')
    parser.add_argument('--output', required=True, help='Output file path')
    args = parser.parse_args()

    base_path = Path(args.base_user_file).resolve()
    entries_path = Path(args.entries_directory).resolve()
    entries_paths = [entries_path]
    if args.additional_entries_directory:
        additional_path = Path(args.additional_entries_directory).resolve()
        if additional_path not in entries_paths:
            entries_paths.append(additional_path)
    output_path = Path(args.output).resolve()

    if not base_path.is_file():
        raise ValueError(f"Base user-file path is not a file: {base_path}")
    for directory in entries_paths:
        if not directory.is_dir():
            raise ValueError(f"User-file entries path is not a directory: {directory}")

    if str(base_path).lower() == str(output_path).lower():
        raise ValueError('Output must not overwrite the base user_file.bin.')

    # Read base file and parse entries
    base_bytes = base_path.read_bytes()
    entries = get_user_file_entries(base_bytes)

    # Create index by ID
    base_index_by_id = {str(e['id']): i for i, e in enumerate(entries)}

    # Read overlay entries
    overlay_ids = {}
    overlays = []

    for directory in entries_paths:
        directory_ids = {}
        entry_files = sorted(path for path in directory.iterdir()
                             if path.is_file() and path.suffix.lower() == '.bin')
        for file in entry_files:
            match = re.match(r'^\[(?P<id>[0-9]+)\].*\.bin$', file.name, re.IGNORECASE)
            if not match:
                raise ValueError(f"User-file entry name must start with a numeric [id]: {file.name}")

            parsed_id = int(match.group('id'))
            if args.protect_commands and parsed_id == 60000:
                raise ValueError(f'Cannot replace generated ASR command table [60000] with {file}')
            if parsed_id > 65535:
                raise ValueError(f"User-file entry ID must be between 0 and 65535: {file.name}")

            id_key = str(parsed_id)
            if id_key in directory_ids:
                raise ValueError(f"Duplicate user-file overlay ID {parsed_id} in '{directory_ids[id_key]}' and '{file.name}'.")
            directory_ids[id_key] = file.name

            data = file.read_bytes()
            if len(data) == 0:
                raise ValueError(f"User-file overlay entry is empty: {file.name}")
            validate_reserved_entry(parsed_id, data, str(file))
            digest = hashlib.sha256(data).digest()
            if id_key in overlay_ids:
                previous = overlay_ids[id_key]
                if previous['sha256'] != digest:
                    raise ValueError(f"Conflicting user-file overlay ID {parsed_id} in '{previous['source']}' and '{file}'.")
                continue

            overlay = {
                'id': parsed_id,
                'data': data,
                'source': str(file),
                'sha256': digest,
            }
            overlays.append(overlay)
            overlay_ids[id_key] = overlay

    # Apply overlays
    replaced = 0
    added = 0

    for overlay in sorted(overlays, key=lambda x: (x['id'], x['source'])):
        id_key = str(overlay['id'])
        if id_key in base_index_by_id:
            entries[base_index_by_id[id_key]] = overlay
            replaced += 1
        else:
            if len(entries) >= 65535:
                raise ValueError('The merged user-file entry count exceeds 65535.')
            base_index_by_id[id_key] = len(entries)
            entries.append(overlay)
            added += 1

    # Sort by ID (canonical layout)
    entries = sorted(entries, key=lambda x: x['id'])

    # Compute layout
    table_end = HEADER_SIZE + len(entries) * ENTRY_SIZE
    next_data_offset = get_aligned_offset(table_end)
    layout = []

    for entry in entries:
        data_end = next_data_offset + len(entry['data'])
        if next_data_offset > 0xFFFFFFFF or data_end > 0xFFFFFFFF:
            raise ValueError(f"Merged user-file entry {entry['id']} exceeds the 32-bit container format.")

        layout.append({
            'id': entry['id'],
            'data': entry['data'],
            'offset': next_data_offset
        })
        next_data_offset = get_aligned_offset(data_end)

    # Compute output size
    if not layout:
        output_size = next_data_offset
    else:
        last_entry = layout[-1]
        output_size = last_entry['offset'] + len(last_entry['data'])

    if output_size > 0x7FFFFFFF:
        raise ValueError('Merged user_file.bin is too large to materialize.')

    # Build output bytes
    output_bytes = bytearray([0xFF] * output_size)

    # Write header
    struct.pack_into('<H', output_bytes, 0, len(layout))

    # Write entries
    for index, entry in enumerate(layout):
        entry_offset = HEADER_SIZE + index * ENTRY_SIZE
        struct.pack_into('<HII', output_bytes, entry_offset,
                         entry['id'], entry['offset'], len(entry['data']))
        if entry['data']:
            output_bytes[entry['offset']:entry['offset'] + len(entry['data'])] = entry['data']

    # Write output
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(output_bytes)

    print(f"CI13XX user-file entries: base={len(entries) - added}, replaced={replaced}, added={added}, output={output_path}")


if __name__ == '__main__':
    main()

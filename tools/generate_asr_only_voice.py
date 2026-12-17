#!/usr/bin/env python3
"""Rebuild the CI1302 ASR-only voice partition from the standard SDK sample."""

import hashlib
import struct
from pathlib import Path

SOURCE_SHA256 = 'c1948b068deebb58a455a27ca4b9941d331e613daf2baeb99422587ef9d58318'
ENTRY = struct.Struct('<HII')
# Keep two intact MP3s and the vendor TTS metadata within one 4 KiB sector.
KEEP_IDS = (0, 1, 65535)


def build_asr_only_voice(full: bytes) -> bytes:
    if hashlib.sha256(full).hexdigest() != SOURCE_SHA256:
        raise ValueError('Expected the standard CI130X SDK V2.7.14 voice.bin')

    count, = struct.unpack_from('<H', full)
    table = full[2:2 + count * ENTRY.size]
    files = {file_id: (offset, size) for file_id, offset, size in ENTRY.iter_unpack(table)}

    result = bytearray(2 + len(KEEP_IDS) * ENTRY.size)
    struct.pack_into('<H', result, 0, len(KEEP_IDS))
    for index, file_id in enumerate(KEEP_IDS):
        offset, size = files[file_id]
        # The vendor aligns each payload to 16 bytes and leaves the last unpadded.
        result.extend(b'\xff' * (-len(result) % 16))
        ENTRY.pack_into(result, 2 + index * ENTRY.size, file_id, len(result), size)
        result.extend(full[offset:offset + size])
    return bytes(result)


if __name__ == '__main__':
    resources = Path(__file__).resolve().parents[1] / 'recursos'
    voice = build_asr_only_voice((resources / 'voice.bin').read_bytes())
    (resources / 'voice_asr_only.bin').write_bytes(voice)
    print(f'voice_asr_only.bin: {len(voice)} bytes, SHA-256 {hashlib.sha256(voice).hexdigest()}')

#!/usr/bin/env python3
"""Check CI1302 ASR-only voice packaging without a service or device."""

import hashlib
import json
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest


TOOLS = Path(__file__).resolve().parents[1]
RESOURCES = TOOLS.parent / 'recursos'
POWERSHELL = shutil.which('powershell') or shutil.which('pwsh')
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOOLS))
from generate_asr_only_voice import build_asr_only_voice
from postbuild import should_use_asr_only_voice
sys.path.pop(0)


FULL = (RESOURCES / 'voice.bin').read_bytes()
COMPACT = (RESOURCES / 'voice_asr_only.bin').read_bytes()
SOURCE = '#define WAKEWORD1 1 //智能管家\n#include <ChipIntelliASR.h>\n'
# Pure recognition already links the queue sender and the ISR variant.
SYMBOLS = ('1ff535ae T ci_flash_data_info_init\r\n1ff54532 T audio_play_init\r\n'
           '1ff54600 T audio_play_queue_send\r\n1ff54612 T audio_play_event_group_set_bits_isr\r\n'
           '1ff566aa T prompt_player_enable\r\n')
# Opaque fixtures with the partition lengths from issue 9.
ASR = {'asr.bin': bytes(7761), 'dnn.bin': bytes(1099831), 'user_file.bin': bytes(550985)}


def metadata(data):
    return {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def scenarios():
    files = {name: metadata(data) for name, data in ASR.items()}
    request = {'chip_type': 'CI1302', 'commands': [{'id': 1, 'text': '智能管家', 'type': '唤醒词'}]}
    record = dict(schema_version=1, cache_key='a' * 64, cache_hit=False, service_url='https://example.test',
                  source='sketch.ino', completed_at_unix=1797513508, asr_task_id='asr-1',
                  asr_request=request, files=files)

    def case(name, expected=False, chip='ci1302', algorithm='aec', source=SOURCE,
             symbols=SYMBOLS, voice=FULL, receipt=record, code=210808, merged=len(ASR['user_file.bin'])):
        args = dict(chip=chip, algorithm=algorithm, source_text=source, elf_symbols=symbols,
                    user_code_size=code, user_file_size=merged)
        inputs = {**ASR, 'voice.bin': voice}
        if receipt is not None:
            inputs['citool-service.json'] = (receipt if isinstance(receipt, bytes)
                                             else json.dumps(receipt, ensure_ascii=False).encode())
        return name, expected, args, inputs

    yield case('generated', True)
    yield case('read-only voice', True)
    # Vary the actual final images without changing the three signed-off inputs.
    yield case('full fits exactly', code=20 * 1024)
    yield case('full short one byte', True, code=20 * 1024 + 1)
    yield case('compact fits exactly', True, code=388 * 1024)
    yield case('neither fits', code=388 * 1024 + 1)
    yield case('empty code', code=0)
    yield case('empty user file', merged=0)
    yield case('overlay leaves full room', merged=360448)
    yield case('overlay forces compact', True, merged=360449)
    yield case('overlay leaves one sector', True, merged=737280)
    yield case('overlay fills last sector', merged=737281)
    cached = dict(record, cache_hit=True)
    del cached['asr_task_id']  # Optional in the CLI output.
    yield case('cached', True, algorithm='null', receipt=cached)
    for chip in ('ci1303', 'ci1306'):
        yield case(chip, chip=chip)
    for algorithm in ('cwsl', 'cwsl_aec'):
        yield case(algorithm, algorithm=algorithm)
    for line in ('#include <ChipIntelliAudio.h>', '# include "ChipIntelliAudio.h"',
                 '#include /* comment */ "ChipIntelliAudio.h"', '#define CHIPINTELLI_KEEP_DEFAULT_VOICE 1',
                 'audio_play_queue_send(audio_play_queue, &request, 0);', 'auto addr = table.voice_offset;',
                 'xEventGroupSetBits(audio_play_cmd_event_group, AUDIO_PLAY_EVENT_START);',
                 'request.play_data_type = AUDIO_PLAY_DATA_TYPE_FLASH;',
                 '#define VOI\\\nCE1 1', '#define/**/VOICE2 2',
                 '#define VOICE1 1 //你好', '#define VOICEMP31 1 //hello.mp3'):
        yield case(line, source=SOURCE + line + '\n')
    for line in ('/*\n#include <ChipIntelliAudio.h>\n*/', '/*\n#define VOICE1 1\n*/',
                 '// continued \\\r\n#include "ChipIntelliAudio.h"', '#define VOICE1_ENABLED 0',
                 '#define VOICEMP31Path 1', 'const char *s = R"x(\n#define VOICE1 1\n)x";',
                 '/* table.voice_offset */ const char *s = "audio_play_queue_send";',
                 'int my_voice_offset = 1; // AUDIO_PLAY_DATA_TYPE_FLASH'):
        yield case(line, True, source=SOURCE + line + '\n')
    yield case('stripped ELF', symbols='')
    yield case('missing SDK anchor', symbols='1ff51280 T main\n1ff535ae T ci_flash_data_info_init_flag\n')
    for symbol in ('_ZN21ChipIntelliAudioClass17playbackTaskEntryEPv', 'playLocalizedNumber',
                   'get_voice_addr_by_id', 'prompt_play_by_cmd_id', 'ci_arduino_prompt_play_voice_sequence',
                   'play_prompt', 'pause_audio_play_prompt', 'read_weakup_voice_to_ram', 'get_partition_table',
                   'audio_play_queue_overwrite', 'audio_play_event_group_set_bits'):
        yield case(symbol, symbols=SYMBOLS + '1ff5373e T ' + symbol + '\n')
    yield case('custom voice of same length', voice=FULL[:-1] + bytes([FULL[-1] ^ 1]))
    yield case('missing receipt', receipt=None)
    yield case('truncated JSON', receipt=b'{')
    yield case('missing request', receipt={'schema_version': 1, 'files': files})
    for name, change in (
            ('unknown schema', dict(schema_version=2)),
            ('wrong request chip', dict(asr_request=dict(request, chip_type='CI1306'))),
            ('empty commands', dict(asr_request=dict(request, commands=[]))),
            ('TTS', dict(tts_request={'voice': [{'id': 1, 'text': '你好'}]})),
            ('TTS task', dict(tts_task_id='tts-1')),
            ('generated voice', dict(files={**files, 'voice.bin': metadata(FULL)})),
            ('incomplete files', dict(files={'asr.bin': files['asr.bin']})),
            ('invalid files type', dict(files=list(files)))):
        yield case(name, receipt=dict(record, **change))
    for name, invalid in (('missing digest', {'size': len(ASR['dnn.bin'])}),
                          ('wrong digest', dict(files['dnn.bin'], sha256='0' * 64)),
                          ('wrong size', dict(files['dnn.bin'], size=1))):
        yield case(name, receipt=dict(record, files={**files, 'dnn.bin': invalid}))


def run_powershell(work, calls):
    """Exercise just the packaging function in one process, including Windows PowerShell 5.1."""
    driver = work / 'run.ps1'
    driver.write_text(r'''
param([string]$Postbuild, [string]$Cases, [string]$Results)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$tokens = $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($Postbuild, [ref]$tokens, [ref]$errors)
if ($errors) { throw $errors[0] }
$definition = $ast.Find({param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Test-AsrOnlyVoice'
}, $false)
$stage = $definition.Body.GetScriptBlock()
$data = Get-Content -LiteralPath $Cases -Raw -Encoding UTF8 | ConvertFrom-Json
$responses = foreach ($item in $data) {
    $selected = & $stage -Chip $item.chip -Algorithm $item.algorithm -SourceText $item.source_text `
        -ElfSymbols $item.elf_symbols -GeneratedResources $item.generated_resources -Compact $item.compact `
        -UserCodeSize $item.user_code_size -UserFileSize $item.user_file_size
    if ($selected -isnot [bool]) { throw "Expected boolean for $($item.generated_resources)" }
    $selected
}
[IO.File]::WriteAllText($Results, (ConvertTo-Json -InputObject $responses -Compress))
''', encoding='utf-8')
    inputs, output = work / 'calls.json', work / 'results.json'
    inputs.write_text(json.dumps(calls, default=str), encoding='utf-8')
    result = subprocess.run([POWERSHELL, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                             str(driver), str(TOOLS / 'postbuild.ps1'), str(inputs), str(output)],
                            capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=60)
    if result.returncode:
        raise AssertionError(result.stdout + result.stderr)
    return json.loads(output.read_text(encoding='utf-8-sig'))


class AsrOnlyVoiceTests(unittest.TestCase):
    def test_reproducible_voice_table(self):
        self.assertEqual(build_asr_only_voice(FULL), COMPACT)
        with self.assertRaises(ValueError):
            build_asr_only_voice(FULL[:-1])
        self.assertEqual(struct.unpack_from('<H', COMPACT)[0], 3)
        end = 32
        for index, original in enumerate((0, 1, 129)):
            voice_id, offset, size = struct.unpack_from('<HII', COMPACT, 2 + index * 10)
            old_id, start, length = struct.unpack_from('<HII', FULL, 2 + original * 10)
            self.assertEqual(voice_id, (0, 1, 65535)[index])
            self.assertEqual((voice_id, size), (old_id, length))
            self.assertEqual(offset, (end + 15) & ~15)
            self.assertEqual(COMPACT[end:offset], b'\xff' * (offset - end))
            end = offset + size
            self.assertEqual(COMPACT[offset:end], FULL[start:start + length])
        self.assertEqual(len(COMPACT), end)

    def test_ci1302_issue_9_capacity(self):
        def aligned(size):
            return (size + 4095) & ~4095

        # System and NV data each reserve 16 KiB. Each resource has its own sector padding.
        available = 2 * 1024 * 1024 - 2 * 0x4000 - sum(aligned(len(data)) for data in ASR.values())
        self.assertEqual(available - aligned(len(FULL)), 20 * 1024)
        self.assertEqual(available - aligned(len(COMPACT)), 388 * 1024)
        self.assertLess(available - aligned(len(FULL)), aligned(210808))
        self.assertGreaterEqual(available - aligned(len(COMPACT)), aligned(210808))

    def check_staging(self, powershell):
        with tempfile.TemporaryDirectory(prefix='ci1302 asr [test] ') as temp:
            work = Path(temp)
            package = work / 'recursos'
            package.mkdir()
            for name in ('voice.bin', 'voice_asr_only.bin', 'manifest.json'):
                shutil.copy2(RESOURCES / name, package / name)
            cases = list(scenarios())
            calls = []
            for index, (label, _, args, inputs) in enumerate(cases):
                target = work / str(index) / 'generated_resources'
                target.mkdir(parents=True)
                for name, data in inputs.items():
                    (target / name).write_bytes(data)
                if label == 'read-only voice':
                    readonly = target / 'voice.bin'
                    readonly.chmod(stat.S_IREAD)
                compact = package / ('absent.bin' if label == 'full fits exactly' else 'voice_asr_only.bin')
                calls.append(dict(args, generated_resources=target, compact=compact))
            try:
                results = (run_powershell(work, calls) if powershell
                           else [should_use_asr_only_voice(**call) for call in calls])
            finally:
                readonly.chmod(stat.S_IREAD | stat.S_IWRITE)
            self.assertEqual(len(results), len(cases))
            for (name, expected, _, inputs), call, result in zip(cases, calls, results):
                with self.subTest(case=name):
                    self.assertIs(result, expected)
                    target = call['generated_resources']
                    self.assertEqual({p.name: metadata(p.read_bytes()) for p in target.iterdir()},
                                     {key: metadata(data) for key, data in inputs.items()})
            self.assertEqual((package / 'voice.bin').read_bytes(), FULL)
            self.assertEqual((package / 'voice_asr_only.bin').read_bytes(), COMPACT)
            corrupt = COMPACT[:-1] + bytes([COMPACT[-1] ^ 1])
            (package / 'voice_asr_only.bin').write_bytes(corrupt)
            with self.assertRaisesRegex(AssertionError if powershell else ValueError, 'Invalid bundled'):
                if powershell:
                    run_powershell(work, calls[:1])
                else:
                    should_use_asr_only_voice(**calls[0])

    def test_python(self):
        self.check_staging(False)

    @unittest.skipUnless(POWERSHELL, 'PowerShell unavailable')
    def test_powershell(self):
        self.check_staging(True)


if __name__ == '__main__':
    unittest.main()

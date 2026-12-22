"""Offline CI13XX Voice integration checks. Requires Nuclei GCC and citool-cli."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def run(*args, fails=False):
    p = subprocess.run(list(map(str, args)), cwd=ROOT, capture_output=True,
                       text=True, encoding='utf-8', errors='replace')
    if (p.returncode == 0) == fails:
        raise AssertionError(f'{args[0]} returned {p.returncode}\n{p.stdout}\n{p.stderr}')
    return p.stdout + p.stderr


def prop(file, key):
    prefix = key + '='
    for line in (ROOT / file).read_text(encoding='utf-8-sig').splitlines():
        if line.startswith(prefix):
            return line[len(prefix):].split()
    raise KeyError(key)


def check_scan(folder, cli, gcc, objcopy, flags, wrapper):
    # Isolate the numeric call so sayf() cannot supply a missing number marker.
    src = folder / 'main.cpp'
    disabled = """#if 0
#error This board isn't supported
#define VOICE1 1 // ignored
#define COMMAND1 1 // ignored
void unused() { Voice.learnWakeWord(); }
#endif
/*
#define WAKEWORD1 1 // ignored
*/
"""
    src.write_text(disabled + '''#include <ChipIntelliVoice.h>
void speak() { ::Voice.sayNumber(-10); }
extern "C" void _start() {}
''', encoding='utf-8')
    legacy = [cli, 'voice-legacy', '--source', src]
    assert run(*legacy).strip() == 'none'
    assert run(cli, 'voice-profile', '--project', folder, '--build', folder,
               '--algorithm', 'aec').strip() == 'aec'
    obj, elf = folder / 'number.o', folder / 'number.elf'
    meta, plan = folder / 'number.dat', folder / 'number.json'
    run(gcc, *flags, *wrapper, '-include', folder / 'ci_voice_profile.h', '-c', src, '-o', obj)
    run(gcc, *flags, '-nostdlib', '-Ltools/sdk/ld', '-Wl,--gc-sections',
        '-T' + str(folder / 'ci_voice_link.lds'), obj, '-lgcc', '-o', elf)
    run(objcopy, '--dump-section', f'.ci_voice={meta}', '-O', 'binary', elf, folder / 'number.bin')
    run(cli, 'prepare', '--metadata', meta, '--output', plan)
    data = json.loads(plan.read_text(encoding='utf-8'))
    assert data['numbers'] and not data['commands'] and not data['prompts']
    for name, expected in [('VOICE', 'legacy'), ('VOICEMP3', 'legacy'),
                           ('WAKEWORD', 'asr'), ('COMMAND', 'asr')]:
        src.write_text(disabled + f'#define {name}2 2 // active\n', encoding='utf-8')
        assert run(*legacy).strip() == expected, name
    print('Global Voice number call and inactive legacy macro detection OK')


def check(folder, tools, cli):
    gcc = tools / 'bin/riscv-nuclei-elf-g++'
    objcopy = tools / 'bin/riscv-nuclei-elf-objcopy'
    flags = prop('platform.txt', 'compiler.common.flags') + [
        '-std=gnu++17', '-fno-exceptions', '-fno-rtti', '-DARDUINO=10819',
        '-DF_CPU=246000000L', '-DARDUINO_ARCH_CI13XX', '-DCORE_ID=0', '-DASR_CODE_VERSION=2',
        '-Icores/chipintelli', '-Ivariants/ci1306', '-Itools/sdk/include', '-Itools/sdk/include/sdk',
        '-Ilibraries/ChipIntelliVoice/src', '-Ilibraries/ChipIntelliASR/src',
        '-Ilibraries/ChipIntelliAudio/src', '-Ilibraries/ChipIntelliCWSL/src', '-isystem',
        tools / 'riscv-nuclei-elf/include/c++/9.2.0/riscv-nuclei-elf/rv32imafc/ilp32f']
    for key in ('extra_flags', 'mic_flags', 'clock_flags'):
        flags += prop('boards.txt', 'ci1306.build.' + key)
    wrapper = ['-no-integrated-cpp', '-wrapper', f'{cli},voice-gcc']
    check_scan(folder, cli, gcc, objcopy, flags, wrapper)
    first, second = folder / 'main.cpp', folder / 'other.cpp'
    first.write_text('''#include <ChipIntelliVoice.h>
void bind() {
  Voice.setSpeaker("思思-知性女声");
  Voice.setSpeed(8);
  Voice.setVolume(12);
  Voice.setWakeWord("小智小智");
  Voice.onCommand({"开灯", "打开灯"}, [] { Voice.say("已打开"); });
  // Voice.say("ignored");
#if 0
  Voice.say("inactive");
#endif
}
extern "C" void _start() {}
''', encoding='utf-8')
    second.write_text('''#include <ChipIntelliVoice.h>
void speak(double t) {
  Voice.say(R"(已打开)");
  Voice.sayf("温度%.1f度", t);
  Voice.sayNumber(-10);
  Voice.playMP3("ding.mp3");
}
''', encoding='utf-8')
    baseline = None
    elf, meta, plan = folder / 'test.elf', folder / 'speech.dat', folder / 'speech.json'
    for lto in ('-flto', '-fno-lto'):
        objects = []
        for src in (first, second):
            before = src.read_bytes()
            obj = src.with_suffix('.o')
            run(gcc, *flags, lto, *wrapper, '-c', src, '-o', obj)
            assert before == src.read_bytes()
            objects.append(obj)
        for algo in ('aec', 'null', 'cwsl', 'cwsl_aec'):
            objects.reverse()
            run(gcc, *flags, lto, '-nostdlib', '-Ltools/sdk/ld', '-Wl,--gc-sections',
                f'-Ttools/sdk/ld/ci130x_alg_pro_{algo}.lds', *objects, '-lgcc', '-o', elf)
            run(objcopy, '--dump-section', f'.ci_voice={meta}', '-O', 'binary', elf, folder / 'test.bin')
            run(cli, 'prepare', '--metadata', meta, '--output', plan)
            data = json.loads(plan.read_text(encoding='utf-8'))
            assert data['numbers'] and data['language'] == 0
            assert data['commands'][0] == {'id': 1, 'type': '唤醒词', 'text': '小智小智'}
            assert {c['text'] for c in data['commands'][1:]} == {'开灯', '打开灯'}
            assert sorted(t['text'] for t in data['prompts']) == sorted(['已打开', '温度', '度'])
            assert data['mp3'] == [{'id': 4, 'path': 'ding.mp3'}]
            assert (data['role'], data['speed'], data['volume']) == ('思思-知性女声', 8, 12)
            assert '已打开'.encode() not in (folder / 'test.bin').read_bytes()
            if baseline is None:
                baseline = data
            assert data == baseline, (lto, algo, data)
            print(algo, lto, 'OK')
    for invalid, error in [('Voice.say(text)', 'literal'),
                           ('Voice.sayf("%s", text)', 'formats'),
                           ('Voice.sayf("%d %d", 1)', 'placeholder count')]:
        bad = '#include <ChipIntelliVoice.h>\nvoid bad(const char* text) { ' + invalid + '; }\n'
        first.write_text(bad, encoding='utf-8')
        result = run(gcc, *flags, *wrapper, '-c', first, '-o', folder / 'bad.o', fails=True)
        assert error in result, result
    print('Invalid input diagnostics OK')
    # Exercise profile discovery and persistent command bindings independently
    # of the online generator. Production supplies the anchor in cwsl_app_handle.c.
    first.write_text('''#include <ChipIntelliVoice.h>
extern "C" void _start() {}
__attribute__((used,section(".ci_voice_anchor"))) const uint16_t anchor=0;
void setup() {
  Voice.setWakeWord("小智小智");
  Voice.onCommand("打开灯", []{});
}
''', encoding='utf-8')
    second.write_text('// Voice.learnCommand("不应启用");\n', encoding='utf-8')
    profile = [cli, 'voice-profile', '--project', folder, '--build', folder, '--algorithm']
    assert run(*profile, 'aec').strip() == 'aec'
    other = '#include <ChipIntelliVoice.h>\nvoid edit(){ Voice.relearnWakeWord(); Voice.learnCommand("打开灯"); }'
    second.write_text(other, encoding='utf-8')
    assert run(*profile, 'aec').strip() == 'cwsl_aec'
    assert run(*profile, 'null').strip() == 'cwsl'
    registry = folder / 'voice-ids.json'
    before = None
    for lto in ('-flto', '-fno-lto'):
        for src in (first, second):
            run(gcc, *flags, lto, *wrapper, '-include', folder / 'ci_voice_profile.h',
                '-c', src, '-o', src.with_suffix('.o'))
        run(gcc, *flags, lto, '-nostdlib', '-Ltools/sdk/ld', '-Wl,--gc-sections',
            '-T' + str(folder / 'ci_voice_link.lds'), *objects, '-lgcc', '-o', elf)
        blank = folder / 'blank.ids'
        run(objcopy, '--dump-section', f'.ci_voice={meta}', '--dump-section',
            f'.ci_voice_ids={blank}', '-O', 'binary', elf, folder / 'before.bin')
        run(cli, 'prepare', '--metadata', meta, '--output', plan, '--bindings', registry)
        table = plan.with_suffix('.ids')
        entries = json.loads(plan.read_text(encoding='utf-8'))
        assert len(entries['prompts']) >= 6 and len(entries['commands']) == 2
        assert len(table.read_bytes()) == len(blank.read_bytes()) == 10
        assert int.from_bytes(table.read_bytes()[:2], 'little') == 2
        run(objcopy, '--update-section', f'.ci_voice_ids={table}', '-O', 'binary', elf, folder / 'after.bin')
        assert table.read_bytes() in (folder / 'after.bin').read_bytes()
        if before is not None:
            assert table.read_bytes() == before
        before = table.read_bytes()
    print('Voice learning profile, bindings and cue generation OK')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--toolchain', type=Path, required=True, help='GCC root containing bin/')
    parser.add_argument('--citool', type=Path, required=True, help='Path to citool-cli executable')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='ci voice ') as temp:
        check(Path(temp), args.toolchain.resolve(), args.citool.resolve())

"""Run the production ASR decoder and Voice template gate with a fake index.

The vendor decoder, model switching, flash and microphone need a board test.
An optional Nuclei toolchain verifies the legacy linker policy independently.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SDK = ROOT / 'tools/sdk'
CWSL = SDK / 'src/projects/offline_asr_alg_pro_sample/app/app_cwsl/cwsl_app_handle.c'

FAKES = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include "chipintelli_cwsl_bridge.h"
#include "cwsl_template_manager.h"

#define USE_CWSL 1
#define MULT_INTENT 1
#define SYS_STATE_UNWAKEUP 0
#define SYS_MSG_TYPE_ASR 1
#define MSG_ASR_STATUS_GOOD_RESULT 2
#define NLP_CMD_CNT_DEFAULT 0
#define NLP_CMD_CNT_END 0
#define NLP_STL_LEN 0
#define NLP_NODES_CFD_TIMES 0
#define NLP_POWER_ON_WAIT_TIMES 0
#define NLP_POWER_OFF_WAIT_TIMES 0
#define INVALID_HANDLE ((void *)(uintptr_t)-1)
#define mprintf(...) ((void)0)

typedef void *cmd_handle_t;
typedef struct {
    unsigned msg_type;
    struct {
        struct {
            unsigned asr_status, asr_pcm_base_addr, asr_frames;
            short asr_score;
            cmd_handle_t asr_cmd_handle;
        } asr_data;
    } msg_data;
} sys_msg_t;
static int get_wakeup_state(void) { return 1; }
static int sent, notified, critical, busy, wake, flag, stop;
static cmd_handle_t resolved;
static int cwsl_arduino_idle_locked(void) { assert(critical); return !busy; }
#define taskENTER_CRITICAL() do { assert(!critical); critical = 1; } while (0)
#define taskEXIT_CRITICAL() do { assert(critical); critical = 0; } while (0)
static int deal_cwsl_cmd(char *text, cmd_handle_t *handle, short *score, int asleep, int *learned) {
    *handle = resolved;
    if (flag != -1) *learned = flag;
    return stop;
}
static uint16_t cmd_info_get_command_id(cmd_handle_t handle) {
    assert(!critical && handle && handle != INVALID_HANDLE);
    return (uint16_t)(uintptr_t)handle;
}
static int cmd_info_is_wakeup_word(cmd_handle_t handle) { return wake; }
static int cwsl_arduino_command_matches_type(uint32_t id, cwsl_word_type_t type) {
    return type == (wake ? WAKEUP_WORD : CMD_WORD);
}

static tpl_info_t templates[3];
static int count, error;
int cwsl_tm_get_words_index(uint8_t *indices, int capacity, uint16_t group, cwsl_word_type_t type) {
    if (error) return error;
    int n = 0;
    for (int i = 0; i < count; ++i) {
        if (group != UINT16_MAX && group != templates[i].group_id) continue;
        if (type != ALL_WORD && type != templates[i].word_type) continue;
        assert(n < capacity);
        indices[n++] = i;
    }
    return n;
}
uint32_t cwsl_tm_get_tpl_cmd_id_by_index(int i) {
    assert(i >= 0 && i < count);
    return templates[i].cmd_id;
}
void chipintelli_cwsl_notify_event(uint8_t event, uint32_t id, uint16_t group,
                                  uint8_t type, uint8_t attempt, uint8_t result,
                                  uint32_t distance) {
    assert(!critical && event == CI_ARDUINO_CWSL_EVENT_RECOGNIZED);
    assert(id == (uintptr_t)resolved && type == (wake ? WAKEUP_WORD : CMD_WORD));
    assert(group == UINT16_MAX && !distance && !attempt && !result);
    ++notified;
}
static void send_msg_to_sys_task(sys_msg_t *msg, void *context) {
    assert(!critical && msg->msg_type == SYS_MSG_TYPE_ASR);
    assert(msg->msg_data.asr_data.asr_status == MSG_ASR_STATUS_GOOD_RESULT);
    assert(msg->msg_data.asr_data.asr_cmd_handle == resolved);
    ++sent;
}
#ifdef CI_VOICE_LEARNING
const volatile uint16_t __ci_voice_bindings[] = {3, 1024, 256+7, 2048, 9, 3000, 0};
#endif
#include "asr_process_callback_decoder.c"
'''

CHECKS = r'''
#ifdef LEGACY
const uint8_t __ci_allow_legacy_cwsl[] = {1};
#endif
static void check(uintptr_t id, int learned, int expected) {
    callback_asr_result_type_t asr = {0};
    asr.cmd_handle = (void *)(uintptr_t)999;
    flag = learned;
    resolved = (void *)id;
    sent = notified = 0;
    assert(asr_result_callback(&asr) == 1);
    assert(sent == expected && notified == (expected && learned));
    assert(!critical);
}
int main(void) {
    check(3000, 0, 1);  /* fixed-only ID */
    check(2048, 0, 1);  /* same ID as an optional template */
    check(2048, -1, 0); /* vendor failed to identify the source */
    check(2048, 2, 0);
    check(0, 1, 0);
    check((uintptr_t)INVALID_HANDLE, 1, 0);
    stop = 1; check(2048, 1, 0); stop = 0;

    templates[0] = (tpl_info_t){CMD_WORD, 9, 1, 2048};
    count = 1;
#ifdef CI_VOICE_LEARNING
    check(2048, 1, 1);
    check(3000, 1, 0);
    check(5555, 1, 0);
    templates[0].cmd_id = 3000;
    check(3000, 1, 0); /* previous firmware allowed this ID */
    templates[0].cmd_id = 2048;
    templates[0].group_id = 0;
    check(2048, 1, 0);
    templates[0].group_id = 9;
    busy = 1; check(2048, 1, 0); busy = 0;
    error = -1; check(2048, 1, 0);
    error = CWSL_MAX_TPL_NUM + 1; check(2048, 1, 0); error = 0;
    count = 0; check(2048, 1, 0);
    count = 2;
    templates[1] = (tpl_info_t){WAKEUP_WORD, 7, 1, 1024};
    check(2048, 1, 1);
    check(1024, 1, 0); /* wrong type in cmd_info */
    wake = 1;
    check(1024, 0, 1);
    check(1024, 1, 1);
    check(2048, 1, 0);
    templates[1].word_type = CMD_WORD;
    check(1024, 1, 0);
    templates[1].word_type = WAKEUP_WORD;
    templates[0].cmd_id = 1024; /* same ID, different group and type */
    check(1024, 1, 0);
    assert(ci_arduino_cwsl_has_template(1024, 7, WAKEUP_WORD) < 0);
    templates[0].word_type = WAKEUP_WORD;
    check(1024, 1, 0); /* same ID and type, different group */
    check(1024, 0, 1);
#elif defined(LEGACY)
    check(2048, 1, 1); /* CWSL API or old macros */
#else
    check(2048, 1, 0); /* fixed Voice sketch, manual CWSL selection */
#endif
}
'''


def check_decoder(tmp, compiler):
    # Compile the actual gate with the real decoder translation unit. Isolate
    # the gate from the rest of the SDK's RTOS-only recording state machine.
    src = CWSL.read_text(encoding='utf-8')
    gate = src[src.index('static int cwsl_arduino_template_count('):
               src.index('static int cwsl_arduino_delete_target_valid(')]
    for h in ('ci130x_system', 'sdk_default_config', 'platform_config', 'ci_log_config',
              'system_msg_deal', 'status_share', 'ci_nlp', 'ci_log', 'command_info'):
        (tmp / (h + '.h')).touch()
    unit = tmp / 'decode.c'
    unit.write_text(FAKES + gate + CHECKS, encoding='utf-8')
    headers = SDK / 'include/sdk'
    for name, flags in [('learning', ['-DCI_VOICE_LEARNING']),
                        ('standard', ['-DCI_VOICE_STANDARD']),
                        ('legacy', ['-DCI_VOICE_STANDARD', '-DLEGACY'])]:
        binary = tmp / (name + '.exe')
        subprocess.run([*compiler, '-std=c11', '-Os', *flags, '-I', tmp, '-I', headers,
                        '-I', headers / 'components/asr', '-I', headers / 'components/ci_cwsl_v2',
                        '-I', SDK / 'src/components/asr', unit, '-o', binary], check=True)
        subprocess.run([binary], check=True)
        print('ASR decoder', name, 'OK')


def check_linker(tmp, toolchain):
    prefix = str(toolchain / 'bin/riscv-nuclei-elf-')
    ld = SDK / 'ld'
    for voice in (False, True):
        unit, elf = tmp / 'marker.c', tmp / 'marker.elf'
        slot = '__attribute__((used, section(".CiVCmdSlotE"))) const char cmd=1;'
        unit.write_text('void _start(void) {}\n' + (slot if voice else ''), encoding='utf-8')
        subprocess.run([prefix + 'gcc', '-march=rv32imafc', '-mabi=ilp32f', '-nostdlib',
                        '-Wl,--gc-sections', '-L', ld, '-T', ld / 'ci130x_alg_pro_cwsl.lds',
                        unit, '-o', elf], check=True)
        symbols = subprocess.check_output([prefix + 'nm', elf], text=True)
        marker = next(s.split()[0] for s in symbols.splitlines() if s.endswith(' __ci_allow_legacy_cwsl'))
        assert int(marker, 16) == int(not voice)
    print('ASR linker policy OK')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', nargs='+', default=['gcc'])
    parser.add_argument('--toolchain', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        check_decoder(tmp, args.compiler)
        if args.toolchain:
            check_linker(tmp, args.toolchain)

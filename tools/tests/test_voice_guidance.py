"""Run the actual playback task and SDK gain setter against a fake decoder."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TEST = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <string.h>

struct String {
  const char *c_str() const { return ""; }
  size_t length() const { return 0; }
};
using UBaseType_t = unsigned;
using TaskHandle_t = void *;
struct Queue { bool ready; size_t size; unsigned char bytes[256]; };
using QueueHandle_t = Queue *;
static Queue queues[2];
static int nextQueue;
static uint32_t now;
static void (*taskEntry)(void *);
static void *taskContext;
static jmp_buf scheduler;
constexpr int pdTRUE=1, pdPASS=1, portMAX_DELAY=0;
void taskENTER_CRITICAL() {}
void taskEXIT_CRITICAL() {}
void xTaskNotifyGive(TaskHandle_t) {}
void ulTaskNotifyTake(int, int) { longjmp(scheduler, 1); }
void pump() { if (!setjmp(scheduler)) taskEntry(taskContext); }
int xTaskCreate(void (*entry)(void *), const char *, int, void *ctx, int, TaskHandle_t *task) {
  taskEntry=entry; *task=taskContext=ctx; return pdPASS;
}
Queue *xQueueCreate(int, size_t size) {
  assert(nextQueue<2 && size<=sizeof(queues[0].bytes));
  Queue *q=&queues[nextQueue++]; q->size=size; return q;
}
int xQueueSend(Queue *q, const void *data, int) {
  if (q->ready) return 0;
  memcpy(q->bytes,data,q->size); q->ready=true; return pdPASS;
}
int xQueueReceive(Queue *q, void *data, int) {
  if (!q->ready) return 0;
  memcpy(data,q->bytes,q->size); q->ready=false; return pdPASS;
}
void xQueueReset(Queue *q) { q->ready=false; }
int uxQueueMessagesWaiting(Queue *q) { return q->ready; }
uint32_t millis() { return now; }
void delay(uint32_t ms) { now+=ms; }
bool chipintelli_sdk_begin() { return true; }
bool chipintelli_arduino_post_event(...) { assert(false); return false; }
constexpr int VOLUME_MIN=1, VOLUME_DEFAULT=4, VOLUME_MAX=10, ENABLE=1;
static void *audio_play_task_handle=&now;
void is_ci_flash_data_info_inited(bool *ready) { *ready=true; }
int vol_get() { return 4; }
int vol_set(int gain) { return gain; }
extern "C" uint32_t ci_arduino_audio_started_message_count() { return 1; }
using cmd_handle_t = void *;
using play_done_callback_t = void (*)(void *);
struct prompt_play_info_t { uint16_t cmd_id; int select_index; };
constexpr int MAX_COMBINATION_COUNT=16, INVALID_SHORT_ID=65535;
void prompt_player_enable(int) {}
int prompt_is_playing() { return 0; }
void prompt_stop_play() {}
cmd_handle_t cmd_info_find_command_by_string(const char *) { return nullptr; }
int cmd_info_get_command_id(cmd_handle_t) { return 1; }
int prompt_play_by_multi_cmd_id(...) { return 1; }
int prompt_play_by_cmd_id(...) { return 1; }
int prompt_play_by_semantic_id(...) { return 1; }
int prompt_play_by_cmd_string(...) { return 1; }
static play_done_callback_t finishDecoder;
extern "C" uint32_t ci_arduino_prompt_play_tracked_sequence(
    const uint16_t *, uint8_t, play_done_callback_t done, bool, uint32_t) {
  finishDecoder=done; return 0;
}
#define CI_ARDUINO_CORE 1
extern "C" {
static int32_t g_audio_play_gain=70;
static int sg_play_device_index=0;
void cm_set_codec_dac_gain(int, int, int) {}
void chipintelli_audio_gain_zero();
int chipintelli_audio_mute_requested();
@GAIN_API@
}
#include "ChipIntelliAudio.cpp"

int main() {
  auto &audio=ChipIntelliAudio;
  using Status=ChipIntelliAudioClass::CueStatus;
  audio.setVolume(0);
  assert(g_audio_play_gain==70);
  assert(audio.begin() && audio.volume()==0 && !audio.playGuidance(1));
  audio.setVolume(80);
  for (int mode=0; mode<4; ++mode) {
    uint32_t id=audio.playGuidance(1);
    assert(id && audio.guidanceStatus(id)==Status::Pending);
    pump();
    assert(audio.isPlaying());
    if (mode==0) { audio.mute(); audio.unmute(); }
    if (mode==1) { audio.setVolume(0); audio.setVolume(80); }
    if (mode==2) { audio_play_set_vol_gain(0); audio_play_set_vol_gain(80); }
    assert(audio.volume()==80 && !audio.isMuted());
    finishDecoder(reinterpret_cast<void *>(static_cast<uintptr_t>(id)));
    pump();
    assert(!audio.isPlaying());
    assert(audio.guidanceStatus(id)==(mode==3 ? Status::Played : Status::Failed));
    if (mode==3) {
      audio.mute(); audio.unmute();
      assert(audio.guidanceStatus(id)==Status::Failed);
    }
  }
  audio.end(); pump();
  audio.setVolume(55); audio.mute();
  assert(audio.begin() && audio.isMuted() && !audio.playGuidance(1));
  audio.unmute();
  assert(audio.volume()==55);
}
'''

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', nargs='+', default=['g++'])
    args = parser.parse_args()
    # Exercise the same weak-hook path used by volume changes inside the SDK.
    device = (ROOT / 'tools/sdk/src/components/player/audio_play/audio_play_device.c').read_text(
        encoding='utf-8')
    gain_api = device[device.index('void audio_play_set_vol_gain('):
                      device.index('void audio_play_set_mute(')]
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for header in ('Arduino', 'ArduinoEvent', 'FreeRTOS', 'audio_play_api',
                       'ci_flash_data_info', 'prompt_player', 'queue', 'system_msg_deal', 'task'):
            (folder / (header + '.h')).touch()
        src = folder / 'audio.cpp'
        src.write_text(TEST.replace('@GAIN_API@', gain_api), encoding='utf-8')
        exe = folder / 'audio.exe'
        subprocess.run([*args.compiler, '-std=c++17', '-fno-exceptions', '-fno-rtti',
                        '-fno-threadsafe-statics', '-I', folder,
                        '-I', ROOT / 'libraries/ChipIntelliAudio/src',
                        src, '-o', exe], check=True)
        subprocess.run([exe], check=True, timeout=10)
    print('Voice guidance gain tests passed')

# ChipIntelliCWSL

`ChipIntelliCWSL` exposes the CI130X command-word self-learning engine to an
Arduino sketch. This release pairs CI13XX platform 1.1.0 with citool-cli 1.2.3.
For the low-level API, select a **Tools > Algorithm Profile > CWSL Command-Word Learning**
profile before compiling. [ChipIntelliVoice](../ChipIntelliVoice/README.md) can
select a learning profile automatically when it detects a learning operation.
`begin()` returns `false` under the standard offline-ASR profile. Use
`errorString()` to distinguish profile and SDK startup failures from runtime
request rejection.

Learning is asynchronous. A successful `learnCommand()` or `learnWakeWord()`
queues a request. Poll events with `read()` or install an
`onEvent()` callback. The two delivery paths are independent, so applications
normally choose one. Vendor SDK tasks only copy events into fixed, zero-wait
queues; callbacks execute later in the Arduino event dispatcher and therefore
do not block the capture/recognition task. Keep callbacks bounded because they
share the dispatcher.

Each queue holds 15 complete events. When full, a terminal learning or deletion
event evicts the oldest event. Other new events are discarded. Drain the
polling queue in every `loop()` to keep terminal events visible.
`droppedReadEvents()` and `droppedCallbackEvents()` diagnose each path;
`droppedEvents()` is their combined compatibility counter. A callback-only
application may let the unused read queue fill, so it should inspect
`droppedCallbackEvents()` rather than the combined count.
Control calls made synchronously from `onEvent()` can return `false` while the
current event owns the operation transition. Queue those requests and execute
them from `loop()` instead.
`CWSLRecordingStarted` means that the bridge successfully queued the vendor
record-start request; this vendor binary does not expose a physical-capture
start callback.
All CWSL APIs use task-only SDK services. Call them from `setup()`, `loop()`
or another RTOS task. Never call them from an ISR. The Arduino dispatcher
runs `ChipIntelliTimer` user callbacks in task context.

[`BasicLearning`](examples/BasicLearning/README.md) is a complete interactive
example for CI1303 and CI1306: Chinese voice controls and prompts for one custom
command and one custom wake word, replacement/deletion, and recognition testing.
No buttons or serial terminal are needed. It waits for prompts before recording
and never learns or deletes at startup. It is no longer the size-constrained CI1302 example.
`SerialLearning` demonstrates the shorter prompt/callback flow. Both examples
include `ChipIntelliAudio`; use a minimal CWSL-only sketch on CI1302 because of
its merged user-code/SRAM limit.

```cpp
#include <ChipIntelliCWSL.h>

void setup() {
  if (!ChipIntelliCWSL.begin()) {
    // Serial.println(ChipIntelliCWSL.errorString());
    return;
  }
  if (!ChipIntelliCWSL.learnCommand(2)) {
    // The command may be missing, have the wrong type, already be learned,
    // or the engine may be busy. errorString() gives the actionable category.
  }
}

void loop() {
  ChipIntelliCWSLEvent event;
  while (ChipIntelliCWSL.read(event)) {
    // Handle learning, deletion, and learned-word recognition events.
  }
}
```

`ChipIntelliCWSL` is the only supported instance because the chip contains one
CWSL engine and the Arduino Core exposes one callback slot. The class is
intentionally non-copyable; use the global object or
`ChipIntelliCWSLClass::instance()`.

Useful diagnostics and convenience helpers:

```cpp
Serial.println(ChipIntelliCWSL.errorString());
Serial.println(ChipIntelliCWSL.stateName(ChipIntelliCWSL.state()));
Serial.println(ChipIntelliCWSL.eventName(event.type));
Serial.println(ChipIntelliCWSL.resultName(event.result));
Serial.println(ChipIntelliCWSL.pendingEvents());
```

`state()` returns `CWSLUnavailable` and template count methods return `-1`
until this library instance has completed `begin()`. `clearEvents()` discards
only the polling backlog; it does not cancel learning, deletion, or callbacks.

`attempt` and `result` describe learning attempts and terminal learning
events. For a `CWSLRecognized` event, use `commandId` and `wordType`. The V2
decoder does not identify the matched template's group or expose a matching
distance. The bridge reports `groupId == UINT16_MAX` and `distance == 0`.
Both values mean unavailable. Do not interpret zero as an exact match or use
these fields to select an action or assess recognition quality.

The command ID passed to a learning call must already exist in the active
`cmd_info` resource. `learnWakeWord()` accepts only a command marked as a wake
word, and `learnCommand()` accepts only a non-wake command. CWSL learns a new
spoken phrase that maps to that command; it does not create new command
metadata or text. Command IDs must be no greater than 65535 because the vendor
recognition callback reports a 16-bit command ID; group IDs must be no greater
than 255 because the persisted template stores an 8-bit group. Missing IDs,
type mismatches, values outside these ranges, and the packaged voice-control
IDs 199 through 208 return `false`. The vendor ABI exposes one success/failure
result rather than a detailed rejection code, so runtime failures use
`Error::RequestRejected`; its `errorString()` lists the relevant checks.

The vendor NVDATA manager retains templates across normal resets. The packaged
profile permits **16 templates in total, including at most two wake templates**
across all sketches. A new wake template needs both a free slot and a free
wake slot. Check `remainingTemplates()` and `wakeWordCount()`. The low-level
vendor flow permits two wake templates for the same wake-command/group pair.
A normal command/group pair remains unique and must be erased before learning
it again. `eraseAll()` clears templates from every sketch without confirmation.
CWSL is incompatible with `MULT_INTENT > 1` in this SDK.

### Recognition in Voice projects

The decoder checks learned results before posting them to ASR. In Voice
learning projects the current firmware must explicitly allow learning for the
command ID and its word type and group must match a single stored template.
Two templates with the same ID make the source ambiguous, so Voice ignores the
learned result. Removing all learning, replacement and single-template erase
calls for a phrase revokes that binding. The fixed phrase remains available.
A Voice project with only fixed recognition entries ignores stored templates
even when the board menu explicitly selects CWSL. Low-level sketches without
Voice recognition entries keep the vendor's group behavior.

An accepted learned result is also available through the normal ASR path.
Use one dispatch path for each action to avoid duplicate execution.
`Voice.tick()` manages the CWSL polling queue, so avoid reading that queue
directly when using Voice. For a spoken erase confirmation, use
`Voice.requestEraseAll()` and `Voice.confirmEraseAll()` in a Voice project.

The vendor interface has no stop acknowledgement or session ID on record-end
callbacks. `cancelLearning()` is therefore accepted only before
`CWSLLearningStarted`; after learning starts it returns `false` and the current
attempt continues. If system sleep or reset forcibly interrupts an already
queued recording, recognition and deletion remain available, but further
learning calls fail closed until the MCU is restarted. This prevents an old
record-end callback from being applied to a newer learning request.
The same quarantine is applied when the official ASR path detects a default
command during recording and has to generate an early record-end message: the
vendor NN producer may still generate a second, untagged end. The current
learning session is terminated, and learning remains disabled until restart.
For the same reason, an official voice-guided flow that exits or resets while
its record-end callback is still unwinding also latches this quarantine. This
is intentionally conservative; the vendor ABI provides no final drain
acknowledgement with which to re-enable learning safely.

Once an erase call returns `true`, its vendor request is committed. A concurrent
sleep or reset waits for that request to complete, and
`CWSLDeleteSucceeded` is emitted only after the vendor completion callback.
`CWSLDeleteFailed` is reserved for a committed delete that cannot complete;
requests rejected before submission return `false` without an event.

The programmatic API does not require the official voice-guided learning
prompts. Sketches can provide feedback through Serial, LEDs, displays, or the
`ChipIntelliAudio` library in response to CWSL events. The
[easyVoice 1306 dev tests](../../README.md#验证状态) covered recognition,
reset persistence and changes to learning permissions across firmware builds
using Voice. Verify template migration and retention for your board and
production firmware before deployment.

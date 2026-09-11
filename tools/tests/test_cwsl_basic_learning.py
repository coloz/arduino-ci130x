#!/usr/bin/env python3
"""Run the actual BasicLearning sketch against deterministic asynchronous fakes.

Requires Python 3 and host g++. This tests the sketch's ordering and rejection
handling, not microphone capture, flash persistence, or the vendor algorithm.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
sketch = root / "libraries/ChipIntelliCWSL/examples/BasicLearning/BasicLearning.ino"
fake = r'''
#pragma once
#include <cstdint>
#include <deque>
#include <sstream>
#include <string>
static uint32_t nowMs;
static unsigned resets;
extern "C" void core_system_reset() { ++resets; }
uint32_t millis() { return nowMs; }
void delay(uint32_t ms) { nowMs += ms; }
struct SerialFake {
  std::ostringstream output;
  void begin(unsigned) {}
  template<class T> void print(T v) { output << v; }
  template<class T> void println(T v) { print(v); println(); }
  void println() { output << '\n'; }
  int available() { return 0; }
  int read() { return -1; }
} Serial;
enum ChipIntelliCWSLWordType : uint8_t { CWSLCommandWord, CWSLWakeWord, CWSLAllWords };
enum ChipIntelliCWSLState : uint8_t { CWSLIdle, CWSLRecognizing, CWSLLearning, CWSLDeleting, CWSLUnavailable = 255 };
enum ChipIntelliCWSLEventType : uint8_t {
  CWSLLearningStarted = 1, CWSLRecordingStarted, CWSLAttemptResult,
  CWSLLearningSucceeded, CWSLLearningFailed, CWSLLearningCancelled,
  CWSLDeleteSucceeded, CWSLRecognized, CWSLDeleteFailed
};
enum ChipIntelliCWSLLearnResult : uint8_t {
  CWSLRecordSucceeded, CWSLRecordFailed, CWSLRegistrationFinished,
  CWSLRegistrationAborted, CWSLNotEnoughFrames, CWSLInvalidData, CWSLDefaultCommandConflict
};
struct ChipIntelliCWSLEvent {
  ChipIntelliCWSLEventType type;
  ChipIntelliCWSLWordType wordType;
  uint8_t attempt;
  ChipIntelliCWSLLearnResult result;
  uint32_t commandId;
  uint16_t groupId;
  uint32_t distance;
};
struct CwslFake {
  bool beginOK = true, learnOK = true, deleteOK = true, cancelOK = false;
  unsigned learns = 0, erases = 0, cancels = 0;
  int commands = 0, wakes = 0;
  uint32_t lastId = 0;
  ChipIntelliCWSLWordType lastType = CWSLCommandWord;
  ChipIntelliCWSLState engine = CWSLRecognizing;
  std::deque<ChipIntelliCWSLEvent> events;
  bool begin() { return beginOK; }
  bool learn(uint32_t id, ChipIntelliCWSLWordType type) {
    ++learns; lastId = id; lastType = type;
    if (learnOK) engine = CWSLLearning;
    return learnOK;
  }
  bool learnCommand(uint32_t id, uint16_t) { return learn(id, CWSLCommandWord); }
  bool learnWakeWord(uint32_t id, uint16_t) { return learn(id, CWSLWakeWord); }
  bool erase(uint32_t id, ChipIntelliCWSLWordType type) {
    ++erases; lastId = id; lastType = type;
    if (deleteOK) engine = CWSLDeleting;
    return deleteOK;
  }
  bool eraseCommand(uint32_t id, uint16_t) { return erase(id, CWSLCommandWord); }
  bool eraseWakeWord(uint32_t id, uint16_t) { return erase(id, CWSLWakeWord); }
  bool eraseAll() { return erase(UINT32_MAX, CWSLAllWords); }
  bool cancelLearning() { ++cancels; return cancelOK; }
  ChipIntelliCWSLState state() { return engine; }
  int commandCount() { return commands; }
  int wakeWordCount() { return wakes; }
  int templateCount() { return commands + wakes; }
  bool eraseCommands() { return erase(UINT32_MAX, CWSLCommandWord); }
  bool eraseWakeWords() { return erase(UINT32_MAX, CWSLWakeWord); }
  int remainingTemplates() { return 12; }
  int maxTemplates() { return 16; }
  uint32_t droppedReadEvents() { return 0; }
  const char *errorString() { return "request rejected"; }
  const char *stateName(ChipIntelliCWSLState) { return "fake-state"; }
  const char *wordTypeName(ChipIntelliCWSLWordType) { return "fake-word"; }
  const char *eventName(ChipIntelliCWSLEventType) { return "fake-event"; }
  const char *resultName(ChipIntelliCWSLLearnResult) { return "fake-result"; }
  bool read(ChipIntelliCWSLEvent &event) {
    if (events.empty()) return false;
    event = events.front(); events.pop_front(); return true;
  }
} ChipIntelliCWSL;
struct AudioFake {
  bool beginOK = true, playOK = true, playing = false;
  unsigned plays = 0, stops = 0;
  uint16_t lastCommand = 0;
  void (*callback)(void *) = nullptr;
  bool begin() { return beginOK; }
  void setVolume(uint8_t) {}
  void onFinished(void (*cb)(void *)) { callback = cb; }
  bool playVoice(uint16_t command, bool interrupt) {
    if (interrupt) throw "unexpected interrupt";
    ++plays; lastCommand = command; playing = playOK; return playOK;
  }
  bool isPlaying() { return playing; }
  bool stop() { ++stops; playing = false; return true; }
  void complete() { playing = false; if (callback) callback(nullptr); }
} ChipIntelliAudio;
struct ChipIntelliASRResult { uint16_t commandId; bool isWakeWord; const char *text; };
struct AsrFake {
  bool gate = false;
  uint32_t awakeMs = 0;
  bool keepAwakeFor(uint32_t ms) { awakeMs = ms; return true; }
  bool begin() { return true; }
  bool isAwake() { return !gate; }
  bool setWakeWordEnabled(bool enabled) { gate = enabled; return true; }
  int lastError() { return 0; }
  const char *errorString(int) { return "asr-error"; }
  void onResult(void (*)(const ChipIntelliASRResult &)) {}
  void attachWakeup(void (*)()) {}
  void attachTimeout(void (*)()) {}
  void tick() {}
} ChipIntelliASR;
'''

tests = r'''

#include <cassert>
#include <iostream>
#include "@SKETCH@"
static void finishAudio() {
  assert(phase == Phase::Audio);
  ChipIntelliAudio.complete(); loop();
  assert(phase == Phase::Quiet);
  nowMs += kQuietMs; loop();
}
static void reset() {
  ChipIntelliCWSL = CwslFake{}; ChipIntelliAudio = AudioFake{}; ChipIntelliASR = AsrFake{};
  nowMs = 0; resets = 0; ready = audioReady = false; replaceAfterDelete = false;
  phase = Phase::Idle; pendingAction = Action::None; pendingWake = false;
  setup(); loop();
  assert(ready && ChipIntelliASR.gate);
  assert(ChipIntelliCWSL.learns == 0 && ChipIntelliCWSL.erases == 0);
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::Startup));
  finishAudio(); assert(phase == Phase::Idle);
}
static void speak(Action action) {
  onASRResult({static_cast<uint16_t>(action), false, "recognized phrase"});
  loop();
}
static void event(ChipIntelliCWSLEventType type, uint32_t id = kLearnedCommandId,
                  ChipIntelliCWSLWordType word = CWSLCommandWord,
                  uint16_t group = 0,
                  ChipIntelliCWSLLearnResult result = CWSLRecordSucceeded) {
  ChipIntelliCWSL.events.push_back({type, word, 1, result, id, group, 42});
  loop();
}
int main() {
  // A voice command on a fresh board must record only after its prompt finishes.
  reset(); speak(Action::LearnCommand);
  assert(ChipIntelliCWSL.erases == 0 && ChipIntelliCWSL.learns == 0);
  ChipIntelliAudio.callback(nullptr); loop(); // early completion while still playing
  assert(phase == Phase::Audio && ChipIntelliCWSL.learns == 0);
  finishAudio();
  assert(ChipIntelliCWSL.learns == 1 && phase == Phase::Learning);
  assert(ChipIntelliCWSL.lastId == kLearnedCommandId);
  auto plays = ChipIntelliAudio.plays;
  event(CWSLRecordingStarted); event(CWSLAttemptResult);
  event(CWSLRecognized, kLearnedCommandId, CWSLCommandWord, UINT16_MAX);
  speak(Action::Execute); speak(Action::ReplaceCommand); speak(Action::DeleteAll);
  speak(Action::Restart);
  assert(ChipIntelliAudio.plays == plays && ChipIntelliCWSL.erases == 0 && resets == 0);
  // Terminal event may precede the SDK's state transition: feedback must wait.
  event(CWSLLearningSucceeded);
  assert(phase == Phase::AudioPending && ChipIntelliAudio.plays == plays);
  ChipIntelliCWSL.engine = CWSLRecognizing; loop();
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::CommandSaved));
  finishAudio();
  // CWSL + ASR duplicate delivery produces one response, never another learning request.
  event(CWSLRecognized, kLearnedCommandId, CWSLCommandWord, UINT16_MAX);
  speak(Action::Execute);
  assert(ChipIntelliAudio.plays == plays + 2 && ChipIntelliCWSL.learns == 1);
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::Executed));
  finishAudio();

  reset(); ChipIntelliCWSL.commands = 1; speak(Action::LearnCommand);
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::AlreadyLearned));
  assert(ChipIntelliCWSL.erases == 0 && ChipIntelliCWSL.learns == 0);
  finishAudio();
  ChipIntelliCWSL.deleteOK = false; speak(Action::ReplaceCommand);
  assert(phase == Phase::Audio && ChipIntelliCWSL.learns == 0);
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::OperationFailed));
  finishAudio(); assert(phase == Phase::Idle);

  // Replacement waits for the selected category's matching successful deletion.
  reset(); ChipIntelliCWSL.commands = 1; speak(Action::ReplaceCommand);
  plays = ChipIntelliAudio.plays;
  event(CWSLDeleteSucceeded, 2);
  event(CWSLDeleteSucceeded, UINT32_MAX, CWSLWakeWord, UINT16_MAX);
  event(CWSLDeleteSucceeded, UINT32_MAX, CWSLCommandWord, 0);
  assert(phase == Phase::Deleting && ChipIntelliAudio.plays == plays);
  ChipIntelliCWSL.engine = CWSLRecognizing;
  event(CWSLDeleteSucceeded, UINT32_MAX, CWSLCommandWord, UINT16_MAX);
  assert(ChipIntelliCWSL.learns == 0); finishAudio();
  assert(phase == Phase::Learning && ChipIntelliCWSL.lastId == kLearnedCommandId);

  reset(); ChipIntelliCWSL.commands = 1; speak(Action::ReplaceCommand);
  ChipIntelliCWSL.engine = CWSLRecognizing;
  event(CWSLDeleteFailed, UINT32_MAX, CWSLCommandWord, UINT16_MAX);
  finishAudio(); assert(phase == Phase::Idle && ChipIntelliCWSL.learns == 0);

  // No old template: replacement becomes first learning without deletion.
  reset(); speak(Action::ReplaceWake); finishAudio();
  assert(ChipIntelliCWSL.erases == 0 && ChipIntelliCWSL.lastType == CWSLWakeWord);
  assert(ChipIntelliCWSL.lastId == kWakeId);
  ChipIntelliCWSL.engine = CWSLRecognizing;
  event(CWSLLearningSucceeded, kWakeId, CWSLWakeWord);
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::WakeSaved));
  finishAudio(); assert(ChipIntelliASR.awakeMs == 3000);
  onWakeup(); loop();
  assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::Awake));
  finishAudio();

  reset(); ChipIntelliCWSL.wakes = 2; speak(Action::ReplaceWake);
  assert(ChipIntelliCWSL.lastType == CWSLWakeWord && phase == Phase::Deleting);
  ChipIntelliCWSL.engine = CWSLRecognizing;
  event(CWSLDeleteSucceeded, UINT32_MAX, CWSLWakeWord, UINT16_MAX);
  finishAudio(); assert(ChipIntelliCWSL.lastId == kWakeId);

  reset(); ChipIntelliCWSL.learnOK = false; speak(Action::LearnCommand); finishAudio();
  loop(); assert(ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::OperationFailed));
  finishAudio(); assert(phase == Phase::Idle);

  // Audio failure must never silently drop into microphone capture.
  reset(); speak(Action::LearnCommand); nowMs += kAudioTimeoutMs; loop();
  nowMs += kQuietMs; loop();
  assert(phase == Phase::Idle && ChipIntelliCWSL.learns == 0 && ChipIntelliAudio.stops == 1);
  reset(); ChipIntelliAudio.playOK = false; speak(Action::LearnCommand);
  assert(phase == Phase::Idle && ChipIntelliCWSL.learns == 0);

  reset(); speak(Action::Help); speak(Action::LearnWake); finishAudio();
  assert(phase == Phase::Idle && ChipIntelliCWSL.learns == 0);
  speak(Action::Restart); assert(resets == 0); finishAudio(); assert(resets == 1);

  reset(); speak(Action::LearnCommand); finishAudio();
  ChipIntelliCWSL.engine = CWSLRecognizing;
  event(CWSLLearningFailed, kLearnedCommandId, CWSLCommandWord, 0, CWSLDefaultCommandConflict);
  assert(resets == 0 && ChipIntelliAudio.lastCommand == static_cast<uint16_t>(Voice::Conflict));
  finishAudio(); assert(resets == 1);

  for (auto action : {Action::DeleteCommand, Action::DeleteWake, Action::DeleteAll}) {
    reset(); speak(action); finishAudio();
    assert(ChipIntelliCWSL.erases == 0); // empty is already the requested state
    reset(); ChipIntelliCWSL.commands = ChipIntelliCWSL.wakes = 1;
    speak(action); assert(phase == Phase::Deleting);
    auto type = action == Action::DeleteCommand ? CWSLCommandWord
              : action == Action::DeleteWake ? CWSLWakeWord : CWSLAllWords;
    ChipIntelliCWSL.engine = CWSLRecognizing;
    event(CWSLDeleteSucceeded, UINT32_MAX, type, UINT16_MAX);
    finishAudio(); assert(phase == Phase::Idle && ChipIntelliCWSL.learns == 0);
  }

  reset(); ChipIntelliCWSL.beginOK = false; setup(); loop(); finishAudio();
  speak(Action::LearnCommand); speak(Action::DeleteAll);
  assert(!ready && ChipIntelliCWSL.learns == 0 && ChipIntelliCWSL.erases == 0);
  std::cout << "BasicLearning voice-only asynchronous workflow checks passed\n";
}
'''

with tempfile.TemporaryDirectory(prefix="cwsl-basic-test-") as directory:
    work = Path(directory)
    (work / "FakeArduino.h").write_text(fake, encoding="utf-8")
    for name in ("Arduino.h", "ChipIntelliASR.h", "ChipIntelliAudio.h", "ChipIntelliCWSL.h"):
        (work / name).write_text('#include "FakeArduino.h"\n', encoding="utf-8")
    (work / "ci130x_core_timer.h").write_text("void core_system_reset();\n", encoding="utf-8")
    source = work / "test.cpp"
    source.write_text(tests.replace("@SKETCH@", sketch.as_posix()), encoding="utf-8")
    binary = work / "test"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(work),
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

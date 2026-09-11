#include <Arduino.h>
#define CHIPINTELLI_LANGUAGE CHIPINTELLI_LANGUAGE_ZH

#define WAKEWORD1 1 //你好小智
#define COMMAND10 10 //学习命令词
#define COMMAND11 11 //学习唤醒词
#define COMMAND12 12 //重新学习命令词
#define COMMAND13 13 //重新学习唤醒词
#define COMMAND14 14 //删除命令词
#define COMMAND15 15 //删除唤醒词
#define COMMAND16 16 //删除学习内容
#define COMMAND17 17 //使用说明
#define COMMAND18 18 //重新启动
#define COMMAND100 100 //执行操作

//VOICE_ROLE:"思思-知性女声";VOICE_VOLUME:10;VOICE_SPEED:10;
#define VOICE1 1 //语音学习助手已启动。请说你好小智唤醒我，再说学习命令词，或学习唤醒词。需要帮助请说使用说明。
#define VOICE2 2 //我在，请说。
#define VOICE3 3 //准备学习命令词。请在提示结束后，说一个新的短语。没有听到结果时，请间隔两秒重复。现在开始。
#define VOICE4 4 //准备学习唤醒词。请在提示结束后，说一个新的唤醒短语。没有听到结果时，请间隔两秒重复。现在开始。
#define VOICE5 5 //命令词学习成功，已经保存。请再说一遍新命令测试。
#define VOICE6 6 //唤醒词学习成功，已经保存。稍后进入休眠，再说新唤醒词测试。你好小智仍然可以唤醒。
#define VOICE7 7 //学习失败。请在安静环境下，换一个没有用过的短语。可以说重新启动后再试。
#define VOICE8 8 //收到命令，操作已执行。
#define VOICE9 9 //已删除学习的命令词。
#define VOICE10 10 //已删除学习的唤醒词。请用你好小智唤醒。
#define VOICE11 11 //所有学习内容已删除。请用你好小智唤醒。
#define VOICE12 12 //操作失败。没有学习过时，请说学习命令词，或学习唤醒词。仍然失败，可以说重新启动后再试。
#define VOICE13 13 //已有学习内容。修改命令请说重新学习命令词。修改唤醒词请说重新学习唤醒词。
#define VOICE14 14 //请先说你好小智。说学习命令词或学习唤醒词，按提示录入新短语。修改时，说重新学习命令词或重新学习唤醒词。删除时，说删除命令词、删除唤醒词，或删除学习内容。请等我说完再讲话，学习时不要重复这些管理指令。
#define VOICE15 15 //正在重新启动，已保存的学习内容会保留。
#define VOICE16 16 //语音学习初始化失败。请检查是否烧录了正确的学习固件。
#define VOICE17 17 //这句话是内置指令，不能作为新的学习短语。正在重新启动，请换一个短语再试。

#include <ChipIntelliASR.h>
#include <ChipIntelliAudio.h>
#include <ChipIntelliCWSL.h>
extern "C" {
#include "ci130x_core_timer.h"
}

// CI1303/CI1306, CWSL profile, microphone + speaker. No buttons or Serial input.
// citool-cli generates matching ASR/TTS resources from the macros above.
// Change the comments to customize the built-in vocabulary and spoken prompts.
static constexpr uint32_t kWakeId = WAKEWORD1;
static constexpr uint32_t kLearnedCommandId = COMMAND100;
static constexpr uint16_t kGroup = 0;
static constexpr uint32_t kQuietMs = 250;
static constexpr uint32_t kAudioTimeoutMs = 60000;
static constexpr uint32_t kCommandWindowMs = 20000;

enum class Action : uint16_t {
  None = 0, LearnCommand = COMMAND10, LearnWake = COMMAND11, ReplaceCommand = COMMAND12,
  ReplaceWake = COMMAND13, DeleteCommand = COMMAND14, DeleteWake = COMMAND15, DeleteAll = COMMAND16,
  Help = COMMAND17, Restart = COMMAND18, Execute = COMMAND100
};
enum class Voice : uint16_t {
  Startup = VOICE1, Awake = VOICE2, LearnCommand = VOICE3, LearnWake = VOICE4,
  CommandSaved = VOICE5, WakeSaved = VOICE6, LearnFailed = VOICE7, Executed = VOICE8,
  CommandDeleted = VOICE9, WakeDeleted = VOICE10, AllDeleted = VOICE11,
  OperationFailed = VOICE12, AlreadyLearned = VOICE13, Help = VOICE14,
  Restart = VOICE15, InitFailed = VOICE16, Conflict = VOICE17
};
enum class Phase : uint8_t { Idle, AudioPending, Audio, Quiet, Learning, Deleting };
enum class AfterAudio : uint8_t { Idle, Record, WakeTest, Restart };

static Phase phase = Phase::Idle;
static AfterAudio afterAudio = AfterAudio::Idle;
static Action pendingAction = Action::None;
static Voice pendingVoice = Voice::Startup;
static bool ready = false;
static bool audioReady = false;
static bool replaceAfterDelete = false;
static bool pendingWake = false;
static volatile bool audioFinished = false;
static uint32_t phaseStartedAt = 0;
static uint32_t activeId = kLearnedCommandId;
static uint16_t activeGroup = kGroup;
static ChipIntelliCWSLWordType activeType = CWSLCommandWord;

static void setPhase(Phase next) {
  phase = next;
  phaseStartedAt = millis();
}

static bool engineAvailable() {
  const auto state = ChipIntelliCWSL.state();
  return state == CWSLIdle || state == CWSLRecognizing;
}

static void logError(const char *operation) {
  Serial.print("[ERROR] "); Serial.print(operation);
  Serial.print(": "); Serial.println(ChipIntelliCWSL.errorString());
}

static void onAudioFinished(void *) { audioFinished = true; }

// Terminal events can arrive before the SDK finishes resetting its state.
// Wait for engineAvailable() before playing their feedback.
static void say(Voice voice, AfterAudio next = AfterAudio::Idle) {
  pendingVoice = voice;
  afterAudio = next;
  pendingAction = Action::None;
  pendingWake = false;
  audioFinished = false;
  setPhase(Phase::AudioPending);
}

static void prepareLearning(ChipIntelliCWSLWordType type) {
  activeType = type;
  activeId = type == CWSLWakeWord ? kWakeId : kLearnedCommandId;
  activeGroup = kGroup;
  say(type == CWSLWakeWord ? Voice::LearnWake : Voice::LearnCommand, AfterAudio::Record);
}

static int countFor(ChipIntelliCWSLWordType type) {
  return type == CWSLWakeWord ? ChipIntelliCWSL.wakeWordCount()
       : type == CWSLCommandWord ? ChipIntelliCWSL.commandCount()
                                : ChipIntelliCWSL.templateCount();
}

static void requestLearning(ChipIntelliCWSLWordType type) {
  const int count = countFor(type);
  if (count < 0) say(Voice::OperationFailed);
  else if (count > 0) say(Voice::AlreadyLearned);
  else prepareLearning(type); // First learning must not wait for deletion.
}

static void requestDelete(ChipIntelliCWSLWordType type, bool replace) {
  const int count = countFor(type);
  if (count < 0) { say(Voice::OperationFailed); return; }
  // Replacement also works on a fresh board: no nonexistent delete event to await.
  if (count == 0) {
    if (replace) prepareLearning(type);
    else say(type == CWSLAllWords ? Voice::AllDeleted
           : type == CWSLWakeWord ? Voice::WakeDeleted : Voice::CommandDeleted);
    return;
  }
  activeType = type;
  activeId = UINT32_MAX;
  activeGroup = UINT16_MAX;
  // This project owns one command and one wake template. Clear the selected
  // category, including extra templates left by an earlier learning example.
  const bool accepted = type == CWSLAllWords ? ChipIntelliCWSL.eraseAll()
      : type == CWSLWakeWord ? ChipIntelliCWSL.eraseWakeWords()
                            : ChipIntelliCWSL.eraseCommands();
  if (!accepted) {
    logError("delete rejected; no event will follow");
    say(Voice::OperationFailed);
    return;
  }
  replaceAfterDelete = replace;
  setPhase(Phase::Deleting);
}

static void serviceAction() {
  const Action action = pendingAction;
  const bool wake = pendingWake;
  pendingAction = Action::None;
  pendingWake = false;
  if (!ready || phase != Phase::Idle || !engineAvailable() || ChipIntelliAudio.isPlaying()) return;
  if (action != Action::None || wake) ChipIntelliASR.keepAwakeFor(kCommandWindowMs);
  switch (action) {
    case Action::LearnCommand: requestLearning(CWSLCommandWord); break;
    case Action::LearnWake: requestLearning(CWSLWakeWord); break;
    case Action::ReplaceCommand: requestDelete(CWSLCommandWord, true); break;
    case Action::ReplaceWake: requestDelete(CWSLWakeWord, true); break;
    case Action::DeleteCommand: requestDelete(CWSLCommandWord, false); break;
    case Action::DeleteWake: requestDelete(CWSLWakeWord, false); break;
    case Action::DeleteAll: requestDelete(CWSLAllWords, false); break;
    case Action::Help: say(Voice::Help); break;
    case Action::Restart: say(Voice::Restart, AfterAudio::Restart); break;
    case Action::Execute:
      // Put your application's actual action here (GPIO, motor, etc.).
      Serial.println("[EXECUTE] Learned command or built-in execution command.");
      say(Voice::Executed);
      break;
    case Action::None: if (wake) say(Voice::Awake); break;
  }
}

static void handleEvent(const ChipIntelliCWSLEvent &event) {
  Serial.print("[CWSL] "); Serial.print(ChipIntelliCWSL.eventName(event.type));
  Serial.print(" id="); Serial.print(event.commandId);
  Serial.print(" type="); Serial.print(ChipIntelliCWSL.wordTypeName(event.wordType));
  Serial.print(" result="); Serial.println(ChipIntelliCWSL.resultName(event.result));
  // ASR.onResult() also receives learned recognitions. Act only there to avoid
  // duplicate responses; a learned phrase must never trigger a learning control.
  if (event.type == CWSLRecognized) return;
  if (event.commandId != activeId || event.groupId != activeGroup || event.wordType != activeType) return;
  if (phase == Phase::Learning) {
    if (event.type == CWSLLearningSucceeded) {
      Serial.println("[SAVED] Template stored by SDK; retained across restart.");
      say(activeType == CWSLWakeWord ? Voice::WakeSaved : Voice::CommandSaved,
          activeType == CWSLWakeWord ? AfterAudio::WakeTest : AfterAudio::Idle);
    } else if (event.type == CWSLLearningFailed || event.type == CWSLLearningCancelled) {
      if (event.result == CWSLDefaultCommandConflict) {
        // SDK quarantines late callbacks after conflict. Restart only after the
        // terminal event and feedback, never during an active recording.
        say(Voice::Conflict, AfterAudio::Restart);
      } else say(Voice::LearnFailed);
    }
    // RecordingStarted and AttemptResult may immediately start/restart capture.
    // Never speak over capture; the initial prompt explains possible retries.
  } else if (phase == Phase::Deleting &&
             (event.type == CWSLDeleteSucceeded || event.type == CWSLDeleteFailed)) {
    const bool replace = replaceAfterDelete;
    replaceAfterDelete = false;
    if (event.type == CWSLDeleteFailed) say(Voice::OperationFailed);
    else if (replace) prepareLearning(activeType);
    else say(activeType == CWSLAllWords ? Voice::AllDeleted
           : activeType == CWSLWakeWord ? Voice::WakeDeleted : Voice::CommandDeleted);
  }
}

static void serviceOperation() {
  const uint32_t elapsed = millis() - phaseStartedAt;
  if (phase == Phase::AudioPending) {
    if (!audioReady || ChipIntelliAudio.isPlaying() || (ready && !engineAvailable())) return;
    ChipIntelliASR.keepAwakeFor(kAudioTimeoutMs);
    audioFinished = false;
    ChipIntelliAudio.onFinished(onAudioFinished);
    if (ChipIntelliAudio.playVoice(static_cast<uint16_t>(pendingVoice), false)) {
      setPhase(Phase::Audio);
    } else {
      ChipIntelliAudio.onFinished(nullptr);
      Serial.println("[ERROR] Voice rejected; recording was not started.");
      afterAudio = AfterAudio::Idle;
      setPhase(Phase::Idle);
    }
  } else if (phase == Phase::Audio) {
    if (audioFinished && !ChipIntelliAudio.isPlaying()) {
      ChipIntelliAudio.onFinished(nullptr);
      setPhase(Phase::Quiet);
    } else if (elapsed >= kAudioTimeoutMs) {
      ChipIntelliAudio.onFinished(nullptr);
      ChipIntelliAudio.stop();
      // Missing completion is not permission to record. Another spoken request
      // is allowed after the stop request and a quiet interval.
      Serial.println("[ERROR] Voice completion timeout; recording was not started.");
      afterAudio = AfterAudio::Idle;
      setPhase(Phase::Quiet);
    }
  } else if (phase == Phase::Quiet && elapsed >= kQuietMs) {
    if (ChipIntelliAudio.isPlaying() || (ready && !engineAvailable())) return;
    const AfterAudio next = afterAudio;
    afterAudio = AfterAudio::Idle;
    if (next == AfterAudio::Restart) { core_system_reset(); return; }
    if (next == AfterAudio::Record) {
      const bool accepted = activeType == CWSLWakeWord
          ? ChipIntelliCWSL.learnWakeWord(activeId, activeGroup)
          : ChipIntelliCWSL.learnCommand(activeId, activeGroup);
      if (accepted) {
        setPhase(Phase::Learning);
        Serial.println("[RECORD] Say the new phrase now.");
      } else { logError("learn rejected"); say(Voice::OperationFailed); }
    } else {
      ChipIntelliASR.keepAwakeFor(next == AfterAudio::WakeTest ? 3000 : kCommandWindowMs);
      setPhase(Phase::Idle);
    }
  }
}

// Callbacks enqueue one action. Discard speech received during playback or an
// operation, rather than unexpectedly executing it after the operation finishes.
static void onASRResult(const ChipIntelliASRResult &result) {
  Serial.print("[ASR] id="); Serial.print(result.commandId);
  Serial.print(" text="); Serial.println(result.text);
  if (result.isWakeWord || phase != Phase::Idle || ChipIntelliAudio.isPlaying()) return;
  const uint16_t id = result.commandId;
  if (pendingAction == Action::None && ((id >= COMMAND10 && id <= COMMAND18) || id == kLearnedCommandId)) {
    pendingAction = static_cast<Action>(id);
  }
}

static void onWakeup() {
  Serial.println("[WAKEUP]");
  if (phase == Phase::Idle && !ChipIntelliAudio.isPlaying()) pendingWake = true;
}
static void onWakeTimeout() { Serial.println("[SLEEP] Say a wake word."); }

void setup() {
  Serial.begin(115200); // Optional diagnostics; no serial tool is needed.
  audioReady = ChipIntelliAudio.begin();
  if (audioReady) ChipIntelliAudio.setVolume(80);
  const bool cwslReady = ChipIntelliCWSL.begin();
  const bool asrReady = ChipIntelliASR.begin();
  if (asrReady) {
    ChipIntelliASR.onResult(onASRResult);
    ChipIntelliASR.attachWakeup(onWakeup);
    ChipIntelliASR.attachTimeout(onWakeTimeout);
  }
  ready = audioReady && cwslReady && asrReady && ChipIntelliASR.setWakeWordEnabled(true);
  if (!ready) logError("initialization");
  Serial.print("[BOOT] voice-only ready="); Serial.print(ready);
  Serial.print(" commands="); Serial.print(ChipIntelliCWSL.commandCount());
  Serial.print(" wake-templates="); Serial.println(ChipIntelliCWSL.wakeWordCount());
  say(ready ? Voice::Startup : Voice::InitFailed);
}

void loop() {
  ChipIntelliCWSLEvent event;
  while (ChipIntelliCWSL.read(event)) handleEvent(event);
  ChipIntelliASR.tick();
  serviceAction();
  serviceOperation();
  delay(1);
}

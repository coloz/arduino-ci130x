#pragma once

#include <ChipIntelliASR.h>
#include <ChipIntelliAudio.h>
#ifndef CI_VOICE_STANDARD
#include <ChipIntelliCWSL.h>
#endif
#include <initializer_list>
#include <type_traits>
#include "VoiceResources.h"
#ifdef CI_VOICE_LEARNING
#if CI_VOICE_BINDINGS_VERSION != 2
#error "Voice learning needs citool-cli 1.4.2 or a compatible version. Upgrade the SDK and CLI together."
#endif
#include "VoiceLearning.h"
#endif

class ChipIntelliVoiceClass
#ifdef CI_VOICE_LEARNING
  : public ci_voice::Learning
#endif
{
public:
  using Callback = ChipIntelliASRClass::CommandCallback;
  using LearningResult = ci_voice::LearningResult;

  bool begin() {
    // Register ASR lifecycle callbacks before either library starts the SDK.
    if (!ChipIntelliASR.begin() || !ChipIntelliAudio.begin()) return false;
    if (_wakeId && !ChipIntelliASR.setWakeWordEnabled(true)) return false;
#ifdef CI_VOICE_LEARNING
    return beginLearning(_wakeId);
#else
    return true;
#endif
  }
  bool tick() {
#ifdef CI_VOICE_LEARNING
    if (ownsDialog()) return serviceLearning();
    drainRecognitions();
#endif
    return ChipIntelliASR.tick();
  }
  bool onWakeup(Callback fn) { return ChipIntelliASR.attachWakeup(fn); }
  bool onTimeout(Callback fn) { return ChipIntelliASR.attachTimeout(fn); }
  bool onStartup(Callback fn) { return ChipIntelliASR.attachStartup(fn); }
  bool stop() { return canPlay() && ChipIntelliAudio.stop(); }
  bool isPlaying() const { return ChipIntelliAudio.isPlaying(); }
  void setPlaybackVolume(uint8_t percent) { ChipIntelliAudio.setVolume(percent); }

  // Public signatures for code completion. Only the compiled overloads below
  // have definitions. An unprocessed source can never play arbitrary text.
  bool setWakeWord(const char *text);
  bool onCommand(const char *text, Callback fn);
  bool onCommand(std::initializer_list<const char *> words, Callback fn);
  bool say(const char *text, bool interrupt = false);
  bool playMP3(const char *path, bool interrupt = false);
  template<typename... Args> bool sayf(const char *format, Args... args);
  void setSpeaker(const char *role);
  void setSpeed(int speed);
  void setVolume(int volume);
  bool learnCommand(const char *text);
  bool relearnCommand(const char *text);
  bool eraseCommand(const char *text);
#ifdef CI_VOICE_LEARNING
  using ci_voice::Learning::learnCommand;
  using ci_voice::Learning::relearnCommand;
  using ci_voice::Learning::eraseCommand;
#else
  // Editors do not run the prebuild hook that selects the learning profile.
  bool learnWakeWord();
  bool relearnWakeWord();
  bool eraseWakeWord();
  bool eraseAll();
  bool requestEraseAll();
  bool confirmEraseAll();
  bool cancelEraseConfirmation();
  bool isLearning() const { return false; }
  LearningResult learningResult() const { return LearningResult::Idle; }
  bool onLearnSuccess(Callback fn);
  bool onLearnFailed(Callback fn);
#endif

  bool setWakeWord(ci_voice::CommandId id) { _wakeId = id.value; return _wakeId != 0; }
  bool onCommand(ci_voice::CommandId id, Callback fn) {
    return id.value && ChipIntelliASR.attachCommand(id.value, fn);
  }
  bool onCommand(std::initializer_list<ci_voice::CommandId> words, Callback fn) {
    for (const auto word : words) if (!onCommand(word, fn)) return false;
    return words.size() != 0;
  }
  bool say(ci_voice::PromptId id, bool interrupt = false) {
#ifdef CI_VOICE_LEARNING
    if (playingCue_) return startCue(id.value);
#endif
    return canPlay() && ChipIntelliAudio.playVoice(id.value, interrupt);
  }
  bool playMP3(ci_voice::PromptId id, bool interrupt = false) { return say(id, interrupt); }
  void setSpeaker(ci_voice::Config) {}
  void setSpeed(ci_voice::Config) {}
  void setVolume(ci_voice::Config) {}

  bool sayNumber(const String &value) {
    return canPlay() && ChipIntelliAudio.playVoice(value, false);
  }
  template<typename T, typename = std::enable_if_t<std::is_integral_v<T>>>
  bool sayNumber(T value) {
    return sayNumber(String(+value));
  }
  bool sayNumber(double value, unsigned int decimals) {
    return decimals <= 9 && sayNumber(String(value, decimals));
  }
  bool sayNumber(double value) {
    String text(value, 2);
    while (text.endsWith("0")) text.remove(text.length() - 1);
    if (text.endsWith(".")) text.remove(text.length() - 1);
    return sayNumber(text);
  }

  // Build one request so a full queue or an invalid value cannot produce a
  // half-spoken sentence. Each input expression is evaluated once.
  template<size_t N, typename... Args>
  bool sayf(const ci_voice::Format<N> &fmt, Args... args) {
    static_assert(N == sizeof...(Args), "Voice.sayf placeholder count mismatch");
    static_assert((std::is_arithmetic_v<Args> && ...), "Voice.sayf needs numeric values");
    constexpr size_t capacity = ChipIntelliAudioClass::kMaxVoiceSequenceLength;
    uint16_t sequence[capacity];
    size_t count = 0, pos = 0;
    auto clip = [&]() {
      const uint16_t id = fmt.parts[pos++];
      if (id == 0) return true;
      if (count == capacity) return false;
      sequence[count++] = id;
      return true;
    };
    auto number = [&](auto value) {
      if (!clip()) return false;
      const uint16_t code = fmt.parts[pos++];
      if (code >= 10) {
        // Reject mismatched and out-of-range arguments before narrowing.
        // In particular %u on a negative sensor reading must not wrap.
        if constexpr (!std::is_integral_v<decltype(value)>) {
          return false;
        } else if constexpr (std::is_signed_v<decltype(value)>) {
          const int64_t v = static_cast<int64_t>(value);
          if (code == 10 ? (v < INT32_MIN || v > INT32_MAX) : (v < 0 || v > UINT32_MAX))
            return false;
        } else if (static_cast<uint64_t>(value) > (code == 10 ? INT32_MAX : UINT32_MAX)) {
          return false;
        }
      }
      const String text = code == 10 ? String(static_cast<long>(value))
                          : code == 11 ? String(static_cast<unsigned long>(value))
                                       : String(static_cast<double>(value), code);
      const size_t n = ChipIntelliAudio.buildLocalizedNumberSequence(
          text, static_cast<ChipIntelliAudioClass::NumberLanguage>(CHIPINTELLI_LANGUAGE),
          sequence + count, capacity - count);
      count += n;
      return n != 0;
    };
    return canPlay() && (number(args) && ...) && clip() &&
           ChipIntelliAudio.playVoiceSequence(sequence, count, false);
  }

private:
  uint16_t _wakeId = 0;
#ifndef CI_VOICE_LEARNING
  bool canPlay() const { return true; }
#endif
};

inline ChipIntelliVoiceClass Voice;

#ifdef CI_VOICE_LEARNING
// Ordinary Voice calls let the scanner deduplicate prompts and use the same
// TTS settings as the sketch. Never play retries during vendor-owned recording.
inline bool ci_voice::Learning::playCue(Cue cue) {
  switch (cue) {
    case Cue::Wake: return Voice.say("请说出新的唤醒词，听到成功提示前，请间隔两秒重复。现在开始。");
    case Cue::Command: return Voice.say("请说出新的命令词，听到成功提示前，请间隔两秒重复。现在开始。");
    case Cue::Saved: return Voice.say("学习成功，已经保存。");
    case Cue::Failed: return Voice.say("操作失败，请换一个短语重试。");
    case Cue::Restart: return Voice.say("请重启设备后，换一个短语再试。");
    case Cue::Full: return Voice.say("学习空间已满，请先删除不用的口令。");
    case Cue::WakeFull: return Voice.say("唤醒词名额已满，请先删除不用的自定义唤醒词。");
    case Cue::ConfirmErase: return Voice.say("将清空全部自学习口令，请在十秒内说出确认口令。");
    case Cue::Exists: return Voice.say("已经学过这条口令，请使用重新学习。");
    case Cue::Deleted: return Voice.say("已恢复默认口令。");
  }
  return false;
}
#endif

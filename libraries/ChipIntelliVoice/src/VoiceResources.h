#pragma once

#include <stdint.h>

// The citool-cli GCC wrapper substitutes these expressions only in temporary
// preprocessed C++. Identical specializations share one slot across TUs.
// The slot address is an index in an INFO section. It is never dereferenced.
namespace ci_voice {
enum class LearningResult : uint8_t {
  Idle, Busy, Saved, Erased, AlreadyLearned, Full, PromptFailed, Failed, Timeout, RestartRequired,
  WakeFull, AwaitingConfirmation
};
#ifdef CI_VOICE_LEARNING
extern "C" const volatile uint16_t __ci_voice_bindings[];
inline uint16_t boundId(uint16_t slot) {
  return slot && slot <= __ci_voice_bindings[0] ? __ci_voice_bindings[2 * slot - 1] : 0;
}
inline uint16_t groupFor(uint16_t id, bool wake) {
  for (unsigned slot = 1; slot <= __ci_voice_bindings[0]; ++slot) {
    if (boundId(slot) != id) continue;
    const uint16_t tag = __ci_voice_bindings[2 * slot];
    return (tag >> 8) == wake ? (tag & 255) : 0;
  }
  return 0;
}
#endif
template<unsigned char... S> struct Wake { inline static const char CiVWakeSlot = 'W'; };
template<unsigned char... S> struct Command { inline static const char CiVCmdSlot = 'C'; };
template<unsigned char... S> struct Prompt { inline static const char CiVTtsSlot = 'T'; };
template<unsigned char... S> struct Music { inline static const char CiVMp3Slot = 'M'; };

template<char Kind, const char *Slot, int Language, unsigned char... S>
struct Record {
  struct __attribute__((packed)) Entry {
    const char *slot;
    uint8_t version, kind, language;
    unsigned char value[sizeof...(S) + 1];
  };
  inline static const Entry CiVoiceMeta __attribute__((used, aligned(1))) =
      {Slot, 1, Kind, Language, {S..., 0}};
  // Keep these ranges in sync with speech.rs. ASR and audio are independent.
  static uint16_t id() {
    const uint16_t index = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(Slot));
    if constexpr (Kind == 'W' || Kind == 'C') {
#ifdef CI_VOICE_LEARNING
      return boundId(index);
#else
      return index < 199 ? index : index + 10;
#endif
    }
    return index < 300 ? index : index + 200;
  }
};

template<unsigned char... S> using WakeId = Record<'W', &Wake<S...>::CiVWakeSlot, CHIPINTELLI_LANGUAGE, S...>;
template<unsigned char... S> using CmdId = Record<'C', &Command<S...>::CiVCmdSlot, CHIPINTELLI_LANGUAGE, S...>;
template<unsigned char... S> using TtsId = Record<'T', &Prompt<S...>::CiVTtsSlot, CHIPINTELLI_LANGUAGE, S...>;
template<unsigned char... S> using Mp3Id = Record<'M', &Music<S...>::CiVMp3Slot, CHIPINTELLI_LANGUAGE, S...>;
template<char Kind, unsigned char... S> using Setting = Record<Kind, nullptr, CHIPINTELLI_LANGUAGE, S...>;

struct CommandId { uint16_t value; };
#ifdef CI_VOICE_LEARNING
// Refer to the slot without emitting an ASR declaration. The planner checks
// that a matching onCommand() exists, including across translation units.
template<unsigned char... S> inline uint16_t target() {
  return boundId(static_cast<uint16_t>(reinterpret_cast<uintptr_t>(&Command<S...>::CiVCmdSlot)));
}
#endif
struct PromptId { uint16_t value; };
struct Config {};
template<size_t N> struct Format {
  // Alternating clip IDs (zero = empty) and numeric format codes.
  uint16_t parts[N * 2 + 1];
};
}  // namespace ci_voice

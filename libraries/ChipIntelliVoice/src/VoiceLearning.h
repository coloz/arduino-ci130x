#pragma once

#include <ChipIntelliCWSL.h>
#include <chipintelli_cwsl_bridge.h>

namespace ci_voice {

// All transitions run on the sketch task. Audio status is polled by ticket.
// A terminal event may precede release of the vendor engine. Submit no new
// operation from a vendor callback or in the same tick as a terminal event.
class Learning {
 public:
  using Callback = void (*)();
  bool onLearnSuccess(Callback fn) { success_ = fn; return fn != nullptr; }
  bool onLearnFailed(Callback fn) { failure_ = fn; return fn != nullptr; }
  bool isLearning() const { return phase_ != Phase::Idle; }
  bool learnWakeWord() { return request(Op::Learn, CWSLWakeWord, wake_); }
  bool relearnWakeWord() { return request(Op::Replace, CWSLWakeWord, wake_); }
  bool eraseWakeWord() { return request(Op::Erase, CWSLWakeWord, wake_); }
  // Low-level eraseAll stays immediate. The two-step API requires a verified
  // warning followed by a fresh confirmation within the next ten seconds.
  bool eraseAll() { return request(Op::Erase, CWSLAllWords, UINT32_MAX); }
  bool requestEraseAll() { return request(Op::WarnErase, CWSLAllWords, UINT32_MAX); }
  bool confirmEraseAll() {
    if (isLearning() || result_ != LearningResult::AwaitingConfirmation) return false;
    result_ = confirmationState();
    if (result_ != LearningResult::AwaitingConfirmation) return false;
    result_ = LearningResult::Failed;  // Consume this confirmation even if rejected.
    return !ChipIntelliAudio.isPlaying() && available() && eraseAll();
  }
  bool cancelEraseConfirmation() {
    if (isLearning()) {
      if (op_ != Op::WarnErase) return false;
      if (phase_ == Phase::Audio &&
          ChipIntelliAudio.guidanceStatus(ticket_) == ChipIntelliAudioClass::CueStatus::Pending)
        ChipIntelliAudio.stop();
      result_ = LearningResult::Idle;
      finish();
      return true;
    }
    if (result_ != LearningResult::AwaitingConfirmation) return false;
    result_ = LearningResult::Idle;
    return true;
  }
  bool learnCommand(CommandId id) { return request(Op::Learn, CWSLCommandWord, id.value); }
  bool relearnCommand(CommandId id) { return request(Op::Replace, CWSLCommandWord, id.value); }
  bool eraseCommand(CommandId id) { return request(Op::Erase, CWSLCommandWord, id.value); }

  LearningResult learningResult() const {
    if (isLearning()) return LearningResult::Busy;
    return result_ == LearningResult::AwaitingConfirmation ? confirmationState() : result_;
  }

 protected:
  bool beginLearning(uint16_t wake) {
    wake_ = wake;
    ready_ = ChipIntelliCWSL.begin();
    return ready_;
  }
  bool ownsDialog() const { return isLearning() || inService_ || waitingForIdle_; }
  bool canPlay() const { return !isLearning() && !waitingForIdle_; }
  bool startCue(uint16_t id) {
    ticket_ = ChipIntelliAudio.playGuidance(id);
    return ticket_ != 0;
  }
  void drainRecognitions() {
    if (result_ == LearningResult::AwaitingConfirmation) result_ = confirmationState();
    // CWSL recognitions also arrive on ASR. Dispatch those exactly once.
    if (ready_ && ChipIntelliCWSL.available()) ChipIntelliCWSL.clearEvents();
  }
  bool serviceLearning() {
    if (inService_) return false;
    inService_ = true;
    const Phase previous = phase_;
    ChipIntelliASR.discardPending();
    if (waitingForIdle_) {
      drainRecognitions();
      if (available()) waitingForIdle_ = false;
    } else {
      advance();
    }
    inService_ = false;
    // Do not spin in sketches using while (Voice.tick()) to drain events.
    return phase_ != previous;
  }

 private:
  enum class Op : uint8_t { Learn, Replace, Erase, WarnErase };
  enum class Phase : uint8_t { Idle, Start, Prompt, Audio, Quiet, Deleting, Ready, Recording };
  enum class Cue : uint8_t {
    Wake, Command, Saved, Failed, Restart, Full, WakeFull, Exists, Deleted, ConfirmErase
  };
  static constexpr uint32_t kTimeout = 60000;
  static constexpr uint32_t kConfirmTimeout = 10000;
  bool playCue(Cue cue);
  static bool available() {
    const auto state = ChipIntelliCWSL.state();
    return (state == CWSLIdle || state == CWSLRecognizing) && ci_arduino_cwsl_admission(0) == 1;
  }
  void enter(Phase phase) { phase_ = phase; started_ = millis(); }
  bool intro() const {
    return cue_ == Cue::Wake || cue_ == Cue::Command || cue_ == Cue::ConfirmErase;
  }
  bool guidanceVerified() const {
    return ChipIntelliAudio.guidanceStatus(ticket_) == ChipIntelliAudioClass::CueStatus::Played &&
           !ChipIntelliAudio.isMuted() && ChipIntelliAudio.volume() > 0;
  }
  LearningResult confirmationState() const {
    // finish() starts this window only after the warning and quiet interval.
    if (millis() - started_ >= kConfirmTimeout) return LearningResult::Timeout;
    return guidanceVerified() ? LearningResult::AwaitingConfirmation : LearningResult::PromptFailed;
  }
  void feedback(Cue cue, LearningResult result) {
    cue_ = cue;
    result_ = result;
    enter(Phase::Prompt);
  }
  void failure() { feedback(Cue::Failed, LearningResult::Failed); }
  void restart() {
    blocked_ = true;
    feedback(Cue::Restart, LearningResult::RestartRequired);
  }

  bool request(Op op, ChipIntelliCWSLWordType type, uint32_t id) {
    if (!ready_ || isLearning() || waitingForIdle_ || !id) return false;
    if (result_ == LearningResult::AwaitingConfirmation) result_ = LearningResult::Idle;
    if ((op == Op::Learn || op == Op::Replace) && (blocked_ || ci_arduino_cwsl_admission(1) < 0)) {
      result_ = LearningResult::RestartRequired;
      return false;
    }
    // The wake-only model cannot start a recording. A delayed button or
    // serial request must not start the dialog after the session expires.
    if (wake_ && (op == Op::Learn || op == Op::Replace) && !ChipIntelliASR.isAwake())
      return false;
    const uint16_t group = type == CWSLAllWords ? UINT16_MAX : groupFor(id, type == CWSLWakeWord);
    if (!group) return false;
    id_ = id;
    group_ = group;
    type_ = type;
    op_ = op;
    replacing_ = false;
    enter(Phase::Start);
    return true;
  }

  int existing() const {
    return type_ == CWSLAllWords ? ChipIntelliCWSL.templateCount() :
        ci_arduino_cwsl_has_template(id_, group_, type_);
  }
  void start() {
    const int count = existing();
    if (count < 0) { failure(); return; }
    if (op_ == Op::Erase || op_ == Op::WarnErase) {
      if (count == 0) feedback(Cue::Deleted, LearningResult::Erased);
      else if (op_ == Op::WarnErase) feedback(Cue::ConfirmErase, LearningResult::Busy);
      else erase();
      return;
    }
    if (count && op_ == Op::Learn) {
      feedback(Cue::Exists, LearningResult::AlreadyLearned);
      return;
    }
    // Replacing this exact template frees its slot before recording.
    if (type_ == CWSLWakeWord) {
      const int used = ChipIntelliCWSL.wakeWordCount();
      const int limit = ci_arduino_cwsl_get_max_wake_words();
      if (used < 0 || limit <= 0) { failure(); return; }
      if (used > limit || (!count && used == limit)) {
        feedback(Cue::WakeFull, LearningResult::WakeFull);
        return;
      }
    }
    if (!count) {
      const int remaining = ChipIntelliCWSL.remainingTemplates();
      if (remaining < 0) { failure(); return; }
      if (remaining == 0) {
        feedback(Cue::Full, LearningResult::Full);
        return;
      }
    }
    replacing_ = count != 0;
    feedback(type_ == CWSLWakeWord ? Cue::Wake : Cue::Command, LearningResult::Busy);
  }
  void erase() {
    const bool ok = type_ == CWSLAllWords ? ChipIntelliCWSL.eraseAll() :
        type_ == CWSLWakeWord ? ChipIntelliCWSL.eraseWakeWord(id_, group_) :
                                 ChipIntelliCWSL.eraseCommand(id_, group_);
    if (ok) enter(Phase::Deleting);
    else failure();
  }
  void record() {
    // Check again after the guide, before committing a replacement.
    if (wake_ && !ChipIntelliASR.isAwake()) { failure(); return; }
    const int status = ci_arduino_cwsl_admission(1);
    if (status < 0) { restart(); return; }
    if (status == 0) return;
    if (replacing_) {
      // Only commit a replacement after confirmed guide playback and quiet.
      // Recheck that the same target exists just before single-template erase.
      if (existing() != 1) { failure(); return; }
      erase();
      return;
    }
    const bool ok = type_ == CWSLWakeWord ?
        ChipIntelliCWSL.learnWakeWord(id_, group_) : ChipIntelliCWSL.learnCommand(id_, group_);
    if (ok) enter(Phase::Recording);
    else failure();
  }

  bool terminalEvent() {
    ChipIntelliCWSLEvent e;
    while (ChipIntelliCWSL.read(e)) {
      if (e.commandId != id_ || e.groupId != group_ || e.wordType != type_) continue;
      if (phase_ == Phase::Deleting) {
        if (e.type == CWSLDeleteFailed) failure();
        else if (e.type == CWSLDeleteSucceeded) {
          if (op_ == Op::Replace) { replacing_ = false; enter(Phase::Ready); }
          else feedback(Cue::Deleted, LearningResult::Erased);
        } else continue;
        return true;
      }
      if (phase_ == Phase::Recording) {
        if (e.type == CWSLLearningSucceeded) feedback(Cue::Saved, LearningResult::Saved);
        else if (e.type == CWSLLearningFailed || e.type == CWSLLearningCancelled) {
          if (e.result == CWSLDefaultCommandConflict || ci_arduino_cwsl_admission(1) < 0) restart();
          else failure();
        } else continue;
        return true;
      }
    }
    return false;
  }
  void advance() {
    if (terminalEvent()) return;
    const uint32_t elapsed = millis() - started_;
    if (elapsed >= kTimeout) {
      if (phase_ == Phase::Audio) ChipIntelliAudio.stop();
      // A missing terminal event is not permission to record or delete again.
      if (phase_ == Phase::Recording || phase_ == Phase::Deleting) {
        waitingForIdle_ = !available();
        blocked_ = waitingForIdle_ || ci_arduino_cwsl_admission(1) < 0;
        result_ = blocked_ ? LearningResult::RestartRequired : LearningResult::Timeout;
      } else if (phase_ == Phase::Start || phase_ == Phase::Ready || intro()) {
        result_ = LearningResult::Timeout;
      }
      finish();
      return;
    }
    switch (phase_) {
      case Phase::Start:
        if (available() && !ChipIntelliAudio.isPlaying()) start();
        break;
      case Phase::Prompt:
        if (available() && !ChipIntelliAudio.isPlaying()) {
          const bool extended = ChipIntelliASR.keepAwakeFor(kTimeout);
          if (wake_ && !extended && (cue_ == Cue::Wake || cue_ == Cue::Command)) {
            result_ = LearningResult::Failed;
            finish();
            break;
          }
          playingCue_ = true;
          const bool accepted = playCue(cue_);
          playingCue_ = false;
          if (accepted) enter(Phase::Audio);
          else audioError();
        }
        break;
      case Phase::Audio: {
        const auto status = ChipIntelliAudio.guidanceStatus(ticket_);
        if (status == ChipIntelliAudioClass::CueStatus::Failed) audioError();
        else if (status == ChipIntelliAudioClass::CueStatus::Played && !ChipIntelliAudio.isPlaying())
          enter(Phase::Quiet);
        break;
      }
      case Phase::Quiet:
        if (elapsed < 250 || ChipIntelliAudio.isPlaying() || !available()) break;
        if (!intro()) finish();
        else if (!guidanceVerified()) audioError();
        else if (cue_ == Cue::ConfirmErase) {
          result_ = LearningResult::AwaitingConfirmation;
          finish();
        } else record();
        break;
      case Phase::Ready:
        if (available() && !ChipIntelliAudio.isPlaying()) record();
        break;
      default: break;
    }
  }
  void audioError() {
    // A failed confirmation prompt cannot undo a completed save or erase.
    if (intro()) result_ = LearningResult::PromptFailed;
    finish();
  }
  void finish() {
    if (!waitingForIdle_)
      ChipIntelliASR.keepAwakeFor(type_ == CWSLWakeWord && result_ == LearningResult::Saved ? 3000 : 20000);
    const auto fn = result_ == LearningResult::Saved ? success_ : failure_;
    enter(Phase::Idle);
    if ((op_ == Op::Learn || op_ == Op::Replace) && fn) fn();
  }

  Callback success_ = nullptr, failure_ = nullptr;
  Phase phase_ = Phase::Idle;
  Op op_ = Op::Learn;
  Cue cue_ = Cue::Failed;
  LearningResult result_ = LearningResult::Idle;
  ChipIntelliCWSLWordType type_ = CWSLCommandWord;
  uint32_t started_ = 0, id_ = 0, ticket_ = 0;
  uint16_t wake_ = 0, group_ = 0;
  bool ready_ = false, inService_ = false, replacing_ = false;
  bool blocked_ = false, waitingForIdle_ = false;

 protected:
  bool playingCue_ = false;
};
}  // namespace ci_voice

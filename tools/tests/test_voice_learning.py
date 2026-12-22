"""Exercise the actual Voice learning dialog with a deterministic fake engine."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TEST = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#define CI_VOICE_LEARNING 1
#define CHIPINTELLI_LANGUAGE 0
#include "VoiceResources.h"
namespace ci_voice {
extern "C" const volatile uint16_t __ci_voice_bindings[] = {3, 1024, 256+7, 2048, 9, 3000, 12};
}
static uint32_t now;
uint32_t millis() { return now; }
enum ChipIntelliCWSLWordType : uint8_t { CWSLCommandWord, CWSLWakeWord, CWSLAllWords };
enum State { CWSLIdle, CWSLRecognizing, CWSLLearning, CWSLDeleting };
enum Event { CWSLDeleteSucceeded, CWSLDeleteFailed, CWSLLearningSucceeded,
             CWSLLearningFailed, CWSLLearningCancelled, CWSLAttemptResult };
enum Result { OK, CWSLDefaultCommandConflict };
struct ChipIntelliCWSLEvent {
  uint32_t commandId; uint16_t groupId; ChipIntelliCWSLWordType wordType;
  Event type; Result result;
};
struct {
  State status = CWSLRecognizing;
  bool pending = false;
  ChipIntelliCWSLEvent event = {};
  int records = 0, erases = 0, wakes = 1, remaining = 14;
  bool begin() {return true;}
  bool available() {return pending;}
  void clearEvents() { pending = false; }
  State state() {return status;}
  int remainingTemplates() {return remaining;}
  int wakeWordCount() {return wakes;}
  int templateCount() {return 2;}
  bool read(ChipIntelliCWSLEvent &out) {
    if (!pending) return false;
    out = event; pending = false; return true;
  }
  bool submit(uint32_t id, uint16_t group, ChipIntelliCWSLWordType type, State st) {
    assert(status == CWSLRecognizing);
    if (st == CWSLLearning) ++records; else ++erases;
    status = st; event = {id,group,type,CWSLAttemptResult,OK}; return true;
  }
  bool learnCommand(uint32_t id,uint16_t g){return submit(id,g,CWSLCommandWord,CWSLLearning);}
  bool learnWakeWord(uint32_t id,uint16_t g){return submit(id,g,CWSLWakeWord,CWSLLearning);}
  bool eraseCommand(uint32_t id,uint16_t g){return submit(id,g,CWSLCommandWord,CWSLDeleting);}
  bool eraseWakeWord(uint32_t id,uint16_t g){return submit(id,g,CWSLWakeWord,CWSLDeleting);}
  bool eraseAll(){return submit(UINT32_MAX,UINT16_MAX,CWSLAllWords,CWSLDeleting);}
  void send(Event e) {
    event.type = e; pending = true;
    if (e != CWSLAttemptResult) status = CWSLRecognizing;
  }
} ChipIntelliCWSL;
static int existing;
static bool blocked;
int ci_arduino_cwsl_admission(int learn) {
  return blocked && learn ? -1 : ChipIntelliCWSL.state() == CWSLRecognizing;
}
int ci_arduino_cwsl_has_template(uint32_t, uint16_t, uint8_t) {return existing;}
int ci_arduino_cwsl_get_max_wake_words() {return 2;}
struct ChipIntelliAudioClass {
  enum class CueStatus { Pending, Played, Failed };
  CueStatus status = CueStatus::Failed;
  bool playing = false, reject = false, muted = false;
  int plays = 0;
  uint32_t playGuidance(uint16_t) {
    ++plays;
    if (reject || muted) return 0;
    playing=true; status=CueStatus::Pending; return plays;
  }
  CueStatus guidanceStatus(uint32_t token) {assert(token==plays);return status;}
  bool isMuted() {return muted;}
  unsigned volume() {return muted ? 0 : 80;}
  bool isPlaying(){return playing;}
  void stop(){playing=false;status=CueStatus::Failed;}
  void complete(bool ok=true){assert(playing);playing=false;status=ok?CueStatus::Played:CueStatus::Failed;}
} ChipIntelliAudio;
struct {
  bool awake=true;
  void discardPending(){}
  bool isAwake(){return awake;}
  bool keepAwakeFor(uint32_t){return awake;}
} ChipIntelliASR;
#include "VoiceLearning.h"
bool ci_voice::Learning::playCue(Cue) {
  assert(ChipIntelliCWSL.state()==CWSLRecognizing);
  return startCue(1);
}
struct Dialog : ci_voice::Learning {
  using Learning::beginLearning;
  using Learning::serviceLearning;
} v;
static int good, bad;
void tick() {if (v.isLearning()) v.serviceLearning();}
void prompt() {
  tick();
  ChipIntelliAudio.complete(); tick();
  now+=249; tick(); assert(ChipIntelliCWSL.state()==CWSLRecognizing);
  ++now; tick();
}
int main() {
  auto &c = ChipIntelliCWSL;
  assert(!v.learnWakeWord());
  assert(v.beginLearning(1024));
  ChipIntelliASR.awake=false;
  assert(!v.relearnCommand({2048}) && !v.learnWakeWord() && !v.isLearning());
  assert(!ChipIntelliAudio.plays && !c.erases);
  ChipIntelliASR.awake=true;
  v.onLearnSuccess([]{++good;}); v.onLearnFailed([]{++bad;});
  tick(); assert(!v.isLearning() && !c.records && !c.erases);
  assert(!v.learnCommand({1024}) && !v.learnCommand({3333}));
  assert(v.relearnCommand({2048}) && !v.eraseAll());
  tick(); prompt(); assert(c.records==1 && c.event.groupId==9 && !c.erases);
  c.send(CWSLAttemptResult); tick(); assert(ChipIntelliAudio.plays==1);
  c.send(CWSLLearningSucceeded); ++c.event.groupId; tick();
  assert(v.isLearning() && !good); --c.event.groupId;
  c.send(CWSLLearningSucceeded); tick(); prompt();
  assert(!v.isLearning() && good==1 && !bad);
  existing=1;
  assert(v.relearnCommand({3000})); tick();
  assert(c.erases==0);
  prompt();
  assert(c.erases==1 && c.event.commandId==3000 && c.event.groupId==12);
  c.send(CWSLDeleteFailed); tick(); prompt();
  assert(c.records==1 && bad==1);
  c.wakes=2; c.remaining=0;  // At capacity we may still replace the same target.
  assert(v.relearnWakeWord()); tick(); prompt();
  assert(c.event.commandId==1024 && c.event.groupId==7 && c.event.wordType==CWSLWakeWord);
  c.send(CWSLDeleteSucceeded); tick(); tick(); assert(c.records==2);
  c.send(CWSLLearningFailed); tick(); prompt();
  assert(bad==2 && !v.isLearning());
  c.wakes=1; c.remaining=14;
  assert(v.eraseAll()); tick();
  assert(c.event.commandId==UINT32_MAX && c.event.groupId==UINT16_MAX);
  c.send(CWSLDeleteSucceeded); tick(); prompt(); assert(!v.isLearning());
  assert(v.eraseCommand({2048})); tick();
  assert(c.event.commandId==2048 && c.event.groupId==9);
  c.send(CWSLDeleteSucceeded); tick(); prompt();
  existing=0;
  assert(v.learnCommand({2048})); tick(); tick();
  now+=60001; tick(); assert(c.records==2 && !v.isLearning() && bad==3);
  ChipIntelliAudio.reject=true;
  assert(v.learnWakeWord()); tick(); tick();
  assert(c.records==2 && !v.isLearning() && bad==4);
  using R=ci_voice::LearningResult;
  auto &audio=ChipIntelliAudio;
  existing=1;
  const auto erased=c.erases;
  audio.reject=false;
  assert(v.relearnCommand({2048})); tick(); tick();
  ChipIntelliASR.awake=false;
  audio.complete(); tick(); now+=250; tick(); prompt();
  assert(v.learningResult()==R::Failed && c.erases==erased);
  ChipIntelliASR.awake=true;
  audio.reject=true;
  assert(v.relearnCommand({2048})); tick(); tick();
  assert(v.learningResult()==R::PromptFailed && c.erases==erased);
  audio.reject=false;
  assert(v.relearnCommand({2048})); tick(); tick();
  audio.complete(false); tick(); assert(v.learningResult()==R::PromptFailed && c.erases==erased);
  assert(v.relearnCommand({2048})); tick(); tick();
  audio.muted=true; audio.complete(); tick(); now+=250; tick(); audio.muted=false;
  assert(v.learningResult()==R::PromptFailed && c.erases==erased);
  assert(v.relearnWakeWord()); tick(); tick(); now+=60001; tick();
  assert(v.learningResult()==R::Timeout && c.erases==erased);
  existing=0;
  c.wakes=2;
  assert(v.learnWakeWord()); tick(); prompt();
  assert(v.learningResult()==R::WakeFull && c.records==2 && c.erases==erased);
  c.wakes=1; c.remaining=0;
  assert(v.learnCommand({2048})); tick(); prompt();
  assert(v.learningResult()==R::Full && c.records==2 && c.erases==erased);
  c.remaining=14; existing=1;
  blocked=true;
  assert(!v.relearnWakeWord() && v.learningResult()==R::RestartRequired && c.erases==erased);
  blocked=false;
  // A failed warning must never arm full deletion or invoke learn callbacks.
  const int badBefore=bad;
  assert(!v.confirmEraseAll());
  audio.muted=true;
  assert(v.requestEraseAll()); tick(); tick();
  assert(v.learningResult()==R::PromptFailed && !v.confirmEraseAll());
  audio.muted=false;
  assert(v.requestEraseAll()); tick(); tick(); audio.complete(false); tick();
  assert(v.learningResult()==R::PromptFailed && !v.confirmEraseAll());
  assert(v.requestEraseAll()); tick(); tick();
  assert(v.cancelEraseConfirmation() && !v.confirmEraseAll());
  assert(!v.isLearning() && !audio.playing);
  assert(v.requestEraseAll()); tick(); tick();
  now+=11000; // Decoding time is excluded from the confirmation window.
  assert(!v.confirmEraseAll());
  audio.complete(); tick(); now+=249; tick(); assert(!v.confirmEraseAll());
  ++now; tick(); assert(!v.isLearning() && v.learningResult()==R::AwaitingConfirmation);
  now+=10000; assert(v.learningResult()==R::Timeout && !v.confirmEraseAll());
  assert(v.requestEraseAll()); tick(); prompt();
  assert(v.cancelEraseConfirmation() && !v.confirmEraseAll());
  assert(v.requestEraseAll()); tick(); prompt();
  audio.status=ChipIntelliAudioClass::CueStatus::Failed;
  assert(!v.confirmEraseAll() && v.learningResult()==R::PromptFailed);
  assert(c.erases==erased && bad==badBefore);
  now=UINT32_MAX-1000;
  assert(v.requestEraseAll()); tick(); prompt(); now+=9999;
  assert(v.confirmEraseAll() && !v.confirmEraseAll()); tick();
  assert(c.erases==erased+1 && c.event.wordType==CWSLAllWords);
  assert(!v.cancelEraseConfirmation()); // A submitted deletion cannot be cancelled.
  c.send(CWSLDeleteSucceeded); tick(); prompt();
  assert(v.learningResult()==R::Erased && !v.confirmEraseAll() && bad==badBefore);
  assert(v.requestEraseAll()); tick(); prompt();
  assert(v.eraseCommand({2048})); tick();
  assert(!v.confirmEraseAll());
  now+=60001; c.status=CWSLRecognizing; tick();
  assert(v.learningResult()==R::Timeout && c.records==2);
  existing=0;
  assert(v.learnCommand({2048})); tick(); prompt();
  assert(c.records==3 && !v.serviceLearning());
  const int failures=bad;
  now+=60001; tick();
  assert(!v.isLearning() && bad==failures+1 && v.learningResult()==R::RestartRequired);
  assert(!v.learnWakeWord() && !v.eraseAll());
  c.send(CWSLLearningSucceeded); v.serviceLearning();
  assert(bad==failures+1 && good==1 && !v.learnWakeWord());
}
'''

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', nargs='+', default=['g++'])
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for name in ('ChipIntelliCWSL.h', 'chipintelli_cwsl_bridge.h'):
            (folder / name).touch()
        src = folder / 'dialog.cpp'
        src.write_text(TEST, encoding='utf-8')
        exe = folder / 'dialog.exe'
        subprocess.run([*args.compiler, '-std=c++17', '-fno-exceptions', '-fno-rtti',
                        '-I', folder, '-I', ROOT / 'libraries/ChipIntelliVoice/src',
                        src, '-o', exe], check=True)
        subprocess.run([exe], check=True)
    print('Voice learning dialog tests passed')

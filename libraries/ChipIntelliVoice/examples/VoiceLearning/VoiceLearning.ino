#include <ChipIntelliVoice.h>

static void checkRequest(bool accepted) {
  if (!accepted) Serial.println("Voice request rejected");
}

void setup() {
  Serial.begin(115200);
#if defined(ARDUINO_EASYVOICE_1306_DEV)
  Voice.setPlaybackVolume(100);
#endif
  Voice.setWakeWord("你好艾利");
  Voice.onWakeup([] {
    Serial.println("WAKE");
    Voice.cancelEraseConfirmation();
    Voice.say("我在，请说。");
  });
  Voice.onTimeout([] { Voice.cancelEraseConfirmation(); });

  // Keep the built-in wake word and management commands available for recovery.
  Voice.onCommand({"打开灯", "开灯"}, [] {
    Voice.cancelEraseConfirmation();
    Serial.println("ON");  // Add your light output here.
    Voice.say("已打开。");
  });
  Voice.onCommand("关闭灯", [] {
    Voice.cancelEraseConfirmation();
    Serial.println("OFF");
    Voice.say("已关闭。");
  });
  Voice.onCommand("修改开灯口令", [] { checkRequest(Voice.relearnCommand("打开灯")); });
  Voice.onCommand("修改关灯口令", [] { checkRequest(Voice.relearnCommand("关闭灯")); });
  Voice.onCommand("修改唤醒词", [] { checkRequest(Voice.relearnWakeWord()); });
  Voice.onCommand("恢复开灯口令", [] { checkRequest(Voice.eraseCommand("打开灯")); });
  Voice.onCommand("恢复关灯口令", [] { checkRequest(Voice.eraseCommand("关闭灯")); });
  Voice.onCommand("恢复唤醒词", [] { checkRequest(Voice.eraseWakeWord()); });
  // Includes templates from other sketches. The ten-second window starts
  // only after the warning finishes. Use a physical lock for shared devices.
  Voice.onCommand("恢复全部口令", [] { checkRequest(Voice.requestEraseAll()); });
  Voice.onCommand("确认全部删除", [] { checkRequest(Voice.confirmEraseAll()); });

  Voice.onLearnSuccess([] { Serial.println("Saved"); });
  Voice.onLearnFailed([] {
    Serial.println(Voice.learningResult() == ChipIntelliVoiceClass::LearningResult::RestartRequired
        ? "Restart before learning again" : "Learning failed");
  });
  if (!Voice.begin()) Serial.println("Voice initialization failed");
}

void loop() {
  Voice.tick();
}

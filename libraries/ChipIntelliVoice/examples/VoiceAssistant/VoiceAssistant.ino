#include <ChipIntelliVoice.h>

void setup() {
  Serial.begin(115200);
#if defined(ARDUINO_EASYVOICE_1306_DEV)
  Voice.setPlaybackVolume(100);
#endif
  Voice.setWakeWord("你好艾利");
  Voice.onWakeup([] { Voice.say("我在"); });
  Voice.onCommand({"当前温度", "现在多少度"}, [] {
    const float temperature = 25.6f; // Replace with a sensor reading.
    Voice.sayf("当前温度为%.1f摄氏度", temperature);
  });
  Voice.onCommand("开始计数", [] {
    Voice.say("现在开始");
    Voice.sayNumber(123);
  });
  Voice.onTimeout([] { Voice.say("再见"); });
  if (!Voice.begin()) Serial.println("Voice initialization failed");
}

void loop() {
  Voice.tick();
}

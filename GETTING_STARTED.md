# 让 easyVoice 1306 听懂你的话

对着麦克风说“你好艾利”，等它回答“我在”，再问“现在多少度”。先让这段对话跑起来，只用板上的麦克风和喇叭就够了。

## 先听它回答

1. 用 USB 数据线接好开发板。在 Arduino IDE 里按[安装说明](README.md#开发板管理器安装)装好 **ChipIntelli CI130X Arduino**，里面就有 `ChipIntelliVoice`。
2. 选择 **easyVoice 1306 dev (CI1306, 4 MB)** 和对应的串口，麦克风、算法和时钟都用默认值。
3. 打开 **文件 → 示例 → ChipIntelliVoice → VoiceAssistant**，另存到自己的项目目录。也可以直接复制下面的完整代码。
4. 在电脑上登录 aily，联网编译并上传。第一次编译要生成识别模型和语音，稍等一会儿。上传完成后，开发板离线就能用。

用 aily coder 的话，选好同一块板，把下面的代码放进主程序，选择本地编译并上传。

```cpp
#include <ChipIntelliVoice.h>

void setup() {
  Serial.begin(115200);
  Voice.setPlaybackVolume(100);
  Voice.setWakeWord("你好艾利");
  Voice.onWakeup([] { Voice.say("我在"); });

  Voice.onCommand({"当前温度", "现在多少度"}, [] {
    const float temperature = 25.6f;  // 先用一个固定值试试
    Voice.sayf("当前温度为%.1f摄氏度", temperature);
  });

  Voice.onCommand("开始计数", [] {
    Voice.say("现在开始");
    Voice.sayNumber(123);
  });

  Voice.onTimeout([] { Voice.say("再见"); });
  if (!Voice.begin()) Serial.println("语音初始化失败");
}

void loop() {
  Voice.tick();
}
```

说“你好艾利”，等它回答“我在”。接着说“当前温度”或“现在多少度”，两种说法都会听到“当前温度为二十五点六摄氏度”。**25.6 是演示值**，接上温度传感器后，把它换成实际读数就行。

再说“开始计数”，它会先说“现在开始”，再读出 123。听到“再见”就说明这轮对话结束了，再叫一声“你好艾利”就能继续。

如果一直没听到回应，打开串口监视器，把波特率设为 `115200`，重启开发板，看看有没有初始化失败的提示。

## 加一句“开灯”

把下面这段放进刚才的 `setup()`，放在 **`Voice.begin()` 之前**。重新上传，唤醒后说“开灯”或“打开灯”，看看板载 LED 的变化。

```cpp
pinMode(LED_BUILTIN, OUTPUT);
digitalWrite(LED_BUILTIN, LOW);

Voice.onCommand({"打开灯", "开灯"}, [] {
  digitalWrite(LED_BUILTIN, HIGH);
  Voice.say("已打开。");
});

Voice.onCommand("关闭灯", [] {
  digitalWrite(LED_BUILTIN, LOW);
  Voice.say("已关闭。");
});
```

想让它听懂“关灯”，把 `"关闭灯"` 换成 `{"关闭灯", "关灯"}`。如果灯的亮灭和语音相反，把这段里的 `HIGH` 和 `LOW` 对调。

下面几个小改动也可以单独试，每次改完代码都要重新上传。

- 想换个名字，改 `Voice.setWakeWord("你好艾利")` 里的文字。想直接说“开灯”，就删掉这一行。
- 想一开机就听到问候，在 `Voice.begin()` 前加上 `Voice.onStartup([] { Voice.say("准备好了"); });`。
- 让 `loop()` 里的 `Voice.tick()` 一直跑。长时间的 `delay()` 会让它来不及回应。

## 让它报出变化的数字

试试把原来“开始计数”的整段换成下面这段。每说一次“记一次”，数字就加一，重启后从头开始。

```cpp
Voice.onCommand("记一次", [] {
  static int count = 0;
  ++count;
  Voice.sayf("已经记录%d次", count);
});
```

| 想听到的内容 | 写法 |
| --- | --- |
| 一句固定的话 | `Voice.say("水开了");` |
| 只读数字 | `Voice.sayNumber(123);` |
| 读到小数点后一位 | `Voice.sayNumber(25.6, 1);` |
| 把数字放进一句话里 | `Voice.sayf("现在是%d点%d分", 8, 30);` |
| 播报电压，保留两位小数 | `Voice.sayf("电压为%.2f伏", 3.28);` |

文字在编译时就做好了，数字可以在运行时变化。所以把固定的句子直接写在双引号里，变化的值交给 `sayNumber()` 或 `sayf()`。别把文字和数字拼成一个 `String` 再传给 `say()`。

## 播放自己的声音

在 `.ino` 文件旁边建一个 `audio` 文件夹，放入 `bell.mp3`。然后在 `Voice.begin()` 前加上这几行。

```cpp
Voice.onCommand("播放铃声", [] {
  Voice.playMP3("audio/bell.mp3");
});
```

上传后，唤醒它，再说“播放铃声”。MP3 会从电脑直接打包进固件，不用上传到语音服务。

默认会按顺序播放。想马上插播一句，用 `Voice.say("请注意", true)`，播放 MP3 时也能加 `true`。`Voice.isPlaying()` 可以查是否正在播，`Voice.stop()` 可以停下来。

## 调音量，换个声音

调喇叭音量用 `Voice.setPlaybackVolume()`，范围是 0～100。开头的程序用了最大音量，觉得太响就改成 `Voice.setPlaybackVolume(60)`。这也会调低 MP3 的音量。

要换合成语音的声音或语速，可以把下面三行放在 `setup()` 开头。它们对整个项目的合成语音生效，语速和合成音量都填 0～20 的整数。

```cpp
Voice.setSpeaker("思思-知性女声");
Voice.setSpeed(10);
Voice.setVolume(10);  // 只调合成语音的音量
```

## 教它用“天亮啦”开灯

这次打开 **文件 → 示例 → ChipIntelliVoice → [VoiceLearning](libraries/ChipIntelliVoice/examples/VoiceLearning/VoiceLearning.ino)**，另存后上传。编译时会自动开启自学习。这个示例用语音和串口演示开关灯。想让 LED 也跟着亮，就把前面的引脚设置和 `digitalWrite()` 加到对应位置。

1. 说“你好艾利”，听到回应后说“修改开灯口令”。
2. 等引导音说完，再说“天亮啦”。每隔两秒左右重复一次，直到听到“学习成功，已经保存”。
3. 唤醒后说“天亮啦”，它会回答“已打开”。原来的“打开灯”也照常能用。
4. 想撤销这次学习，说“恢复开灯口令”。其他口令会保留。

换唤醒词也一样。说“修改唤醒词”，跟着提示录入新名字。成功后安静等三秒，再用新名字叫它。忘了新名字也没关系，还可以用“你好艾利”唤醒，再说“恢复唤醒词”。

想给自己的程序加上这个功能？保留前面注册的“打开灯”和一个默认唤醒词，在 `Voice.begin()` 前加上下面几行。

```cpp
Voice.onCommand("修改开灯口令", [] { Voice.relearnCommand("打开灯"); });
Voice.onCommand("恢复开灯口令", [] { Voice.eraseCommand("打开灯"); });
Voice.onCommand("修改唤醒词", [] { Voice.relearnWakeWord(); });
Voice.onCommand("恢复唤醒词", [] { Voice.eraseWakeWord(); });
```

`relearnCommand("打开灯")` 里填的是已经注册的原命令。“天亮啦”由你对着麦克风说，不用写进程序，断电后它也记得。

想保留学过的说法，可以用 `Voice.learnCommand("打开灯")`。它只在这条命令还没学过时录入。`relearnCommand()` 会先删掉上次学的说法，万一没录好，还能用“打开灯”，也可以再说“修改开灯口令”重试。

**请把 `recursos/cwsl/voice-ids.json` 和项目一起保存**，以后更新程序时还要靠它对应口令。只改一条口令时用上面的单条恢复就够了。示例里的“恢复全部口令”经确认后会清空整块板上的自学习记录，包括其他项目留下的口令。

更多用法见 [ChipIntelliVoice 使用说明](libraries/ChipIntelliVoice/README.md)和[语音助手完整示例](libraries/ChipIntelliVoice/examples/VoiceAssistant/VoiceAssistant.ino)。

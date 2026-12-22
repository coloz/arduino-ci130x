# ChipIntelliAudio

`ChipIntelliAudio` 将 CI130X 官方 SDK 的提示音播放器封装成 Arduino API，
用于播放随固件烧录到 `voice.bin` 分区中的音频。

请直接使用全局对象 `ChipIntelliAudio`。SDK 播放器、完成回调钩子和静音钩子都是
芯片级单例，因此本类禁止再构造或复制第二个播放器实例。

本版配套 CI13XX 平台 1.2.2 和 citool-cli 1.4.2。`playCommand(const char *)` 只查找
资源包中已有的命令词。变量数字接口拼接 `voice.bin` 中预先生成的短音频。
如需在编译时合成语音或添加本地 MP3，请使用 [ChipIntelliVoice](../ChipIntelliVoice/README.md)。
当前不支持直接播放 SD 卡中的 WAV 或 MP3 文件。

## 快速开始

```cpp
#include <ChipIntelliAudio.h>

void setup() {
  Serial.begin(115200);

  if (!ChipIntelliAudio.begin()) {
    Serial.println("Audio initialization failed");
    return;
  }

  ChipIntelliAudio.setVolume(70);
  if (!ChipIntelliAudio.playVoice(1)) {
    Serial.println("Playback request failed");
  }
}

void loop() {}
```

`begin()` 会按需启动与 `ChipIntelliASR` 等库共用的 SDK，并等待 Flash 资源、
音频任务、Codec 和功放就绪，最长等待 10 秒。成功初始化后再次调用会直接返回
`true`。`end()` 会清除完成回调、异步提交停止请求并恢复静音前的音量，但不会关闭共享
SDK。

## 播放接口

| API | 作用 |
| --- | --- |
| `playVoice(voiceId, interruptCurrent)` | 数字参数：播放 `voice.bin` 中的 16 位语音 ID |
| `playVoice(numberText, interruptCurrent)` | 字符串参数：解析并播报十进制数字 |
| `playVoiceSequence(voiceIds, count, interruptCurrent)` | 连续播放 1～24 个语音 ID；整组只回调一次 |
| `playNumber(value, voiceIds)` | 拼接并播放 32 位有符号中文整数 |
| `playFixedPoint(value, fractionalDigits, voiceIds)` | 按定点数方式拼接并播放小数 |
| `buildNumberVoiceSequence(...)` | 生成整数语音 ID 序列，便于检查或调整结果 |
| `buildFixedPointVoiceSequence(...)` | 生成定点小数语音 ID 序列，便于检查或调整结果 |
| `playBeep(count)` | 连续播放 1～16 声内置“滴”提示音 |
| `playCommand(commandId, optionIndex, interruptCurrent)` | 播放命令 ID 对应的提示音 |
| `playCommand(commandText, optionIndex, interruptCurrent)` | 按已配置的命令文本查找提示音 |
| `playSemantic(semanticId, optionIndex, interruptCurrent)` | 播放 32 位语义 ID 对应的提示音 |
| `stop()` | 异步提交停止请求；未初始化时视为已停止 |
| `isPlaying()` | 查询当前是否正在播放或仍有排队请求 |
| `isReady()` | 查询 `begin()` 是否已成功完成 |

播放函数返回 `true` 只表示库的 FreeRTOS 播放队列已经复制请求，不代表随后在播放
任务中执行的资源查找和播放一定成功。参数无效、尚未初始化或队列已满时返回 `false`。
所有播放函数和 `stop()` 都不会等待底层播放器，因而不会阻塞 sketch 主程序。

`interruptCurrent` 默认为 `true`，请求会进入高优先级抢占队列；传入 `false` 会将
请求加入有序播放队列。专用任务会等待当前完整请求结束后，才取出下一条有序请求。
有序队列可等待 8 条请求，抢占队列可等待 4 条；相应队列已满时入队返回 `false`。
`optionIndex` 默认为 `-1`，表示使用资源包配置的默认选项。

`playBeep()` 默认播放 1 声，传入 `1`～`16` 可设置连续播放次数，例如
`ChipIntelliAudio.playBeep(3)`。它使用资源包的特殊命令 `<beep>`，会中断当前提示音，
并在整组“滴”声结束后触发一次完成回调。`count` 为 `0` 或大于 `16` 时返回 `false`。
自定义资源包若缺少 `<beep>`，即使入队成功，播放任务也无法播放该提示音。

语音、命令和语义 ID 必须与当前工程 `recursos/voice.bin` 及命令资源匹配；示例中的
ID `1` 不保证存在于自定义资源包中。

## 变量数字播报

可以直接用 [ChipIntelliVoice](../ChipIntelliVoice/README.md)
的 `Voice.sayNumber(value)` 或 `Voice.sayf("温度%.1f度", value)`。底层接口
`buildLocalizedNumberSequence(text, language, ids, capacity)`，返回写入的词元数，
数值无效或输出空间不足时返回 0。该函数只生成 ID 序列，不启动播放。

变量数字播报支持中文、英语、日语、韩语、俄语、西班牙语、泰语、德语、
印度尼西亚语、越南语、法语、葡萄牙语、波斯语、土耳其语和阿拉伯语。每种语言使用
一套独立资源，但都从 ID 300 开始，一个固件只占用所选语言的编号。语言宏必须位于
库头文件之前；未声明时默认中文：

```cpp
#define CHIPINTELLI_LANGUAGE CHIPINTELLI_LANGUAGE_ZH
#include <ChipIntelliAudio.h>

ChipIntelliAudio.playVoice("300");   // 三百
ChipIntelliAudio.playVoice("-1.5");  // 负一点五
ChipIntelliAudio.playVoice("0.02");  // 零点零二
ChipIntelliAudio.playVoice("0.02", false);  // 将整组数字加入播放队列
```

宏值可选择带完整前缀的 `_ZH`、`_EN`、`_JA`、`_KO`、`_RU`、`_ES`、`_TH`、
`_DE`、`_ID`、`_VI`、`_FR`、`_PT`、`_FA`、`_TR`、`_AR`。最终程序使用字符串版
`playVoice()` 时，Arduino 构建后处理会让 `citool-cli generate` 根据这个宏自动加入
对应语言的完整数字词表，程序中不需要声明 `VOICE300` 等资源宏。

`interruptCurrent` 默认为 `true`；传入 `false` 时，整组数字会排在当前提示音之后。
播放任务会把一个数值的全部词元作为一个逻辑组合交给 SDK，并且整组数字完成后才取出
下一个数值；每组数值只回调一次。
整数参数仍保持原有含义：`playVoice(300)` 是直接播放语音 ID 300，
而 `playVoice("300")` 才是播报数值“三百”。

字符串允许首尾 ASCII 空白、可选的 `+`/`-` 符号和一个小数点，不接受科学计数法。
小数部分逐位播报并保留零；非法字符串、整数部分超过 `uint32_t` 或最终超过 24 个词元时
返回 `false`。字符串 `-0` 和 `-0.00` 按数值零播报，不读负号。

底层 `NumberVoiceIds` 接口继续使用中文数字拆分规则。需要自定义中文语音 ID 时，
可以填入对应 ID 后调用：

```cpp
const ChipIntelliAudioClass::NumberVoiceIds numberVoices = {
    {300, 301, 302, 303, 304, 305, 306, 307, 308, 309},
    310,  // 十
    311,  // 百
    312,  // 千
    313,  // 万
    314,  // 亿
    315,  // 负
    316,  // 点
};

ChipIntelliAudio.playNumber(-10010, numberVoices);       // 负一万零一十
ChipIntelliAudio.playFixedPoint(235, 1, numberVoices);   // 二十三点五
```

`playFixedPoint()` 使用整数表示定点值，不使用浮点运算。例如 `(235, 1)` 表示 `23.5`，
`(2300, 2)` 表示 `23.00`，小数末尾的零会保留；小数位数范围为 `0`～`9`。

如需先检查或调整拆分结果，可用 `buildNumberVoiceSequence()` 或
`buildFixedPointVoiceSequence()` 取得语音 ID 数组，再调用 `playVoiceSequence()`。

每组最多包含 24 段音频；可选的 `interruptCurrent` 参数只影响整组如何开始，SDK 将它
作为一个逻辑播放请求处理，整组完成后只触发一次完成回调。详细的必选、按需词表及录音建议见
[`VARIABLE_VOICE_TEXTS.md`](VARIABLE_VOICE_TEXTS.md)。中文词元的补充制作建议见
[`VARIABLE_VOICE_TEXTS_ZH.md`](VARIABLE_VOICE_TEXTS_ZH.md)。

## 音量和静音

```cpp
ChipIntelliAudio.setVolume(70);  // 0～100
ChipIntelliAudio.mute();
ChipIntelliAudio.unmute();       // 恢复到 70
```

`setVolume()` 接受 `0`～`100`，更大的 `uint8_t` 值会限制为 `100`。在 `begin()`
之前调用会保存请求，音频初始化成功后生效。`volume()` 在初始化前返回 0，静音期间
返回解除静音后将恢复的设置。查询当前静音状态请使用 `isMuted()`。Codec 会把非零值
量化为有限的 DAC 增益档位，声学响度与设置值之间是非线性关系。

`mute()` 会保存当前请求的音量并将输出增益设为零；静音期间调用 `setVolume()` 只
更新之后要恢复的音量。Arduino SDK 钩子还会把 SDK 内部发起的音量变化强制保持为
零，语音或串口音量命令不会意外解除静音。SDK V2.7.14 中
`audio_play_set_mute()` 没有实际控制 Codec，所以本库使用输出增益实现可靠静音。

SDK 虽然声明了暂停、继续和变速接口，但默认提示音播放器不能可靠地恢复播放，
标准 ASR 配置也没有编译变速模块，因此本库不暴露这些会产生虚假成功状态的 API。

## 播放完成回调

```cpp
volatile bool playbackFinished = false;

void onPlaybackFinished(void *) {
  playbackFinished = true;
}

void setup() {
  Serial.begin(115200);
  if (!ChipIntelliAudio.begin()) {
    return;
  }
  ChipIntelliAudio.onFinished(onPlaybackFinished);
  ChipIntelliAudio.playVoice(1);
}

void loop() {
  if (playbackFinished) {
    playbackFinished = false;
    // 在这里执行打印、通信等耗时工作。
  }
}
```

SDK 释放提示音互斥锁后唤醒播放任务，播放任务再把完成事件投递到 Arduino 事件队列。
用户的 `onFinished` 回调由运行 `loop()` 的 Arduino 任务在派发事件时执行。长时间阻塞
`loop()` 会推迟回调。每个普通逻辑请求最多通知一次，一组数字只产生一次通知。
请让回调保持简短，耗时工作可在后续 `loop()` 中分批处理。用
`droppedFinishedCallbacks()` 查询事件投递失败的次数，调用 `onFinished(nullptr)` 清除回调。

普通完成通知只代表请求处理结束。中断或资源查找失败也可能产生通知，不能据此判断
提示音是否播完。需要依赖警告音播放成功才能继续的操作，请使用带状态的引导音。

## 引导音播放状态

`playGuidance(voiceId)` 仅在播放器已就绪、空闲、音量非零且未静音时接受单条引导音。
返回 0 表示请求被拒绝，非零值可传给 `guidanceStatus(ticket)` 查询。

| `ChipIntelliAudioClass::CueStatus` | 含义 |
| --- | --- |
| `Pending` | 仍在等待播放结束 |
| `Played` | 解码器已确认本次播放完整结束，且未检测到静音 |
| `Failed` | 请求失败、播放被中断、音量曾归零、静音或查询的凭据已失效 |

引导音使用独立状态，不触发普通 `onFinished` 回调。只保留最近一次引导的凭据。
音量归零或静音会使这份凭据失效，恢复音量也不能重新启用它。若解码尚未结束，
状态会保持 `Pending`，结束后才报告 `Failed`。即使状态为 `Played`，软件仍无法检测
扬声器断线或实际听感。使用 Voice 自学习和清空确认时，引导音由 Voice 管理，
请勿另行调用此接口或抢占播放。

## 示例

- `PlayVoiceId`：初始化播放器，按语音 ID 播放并安全处理完成事件；
- `VariableNumber`：主程序继续运行时异步排队播放一个整数和两个小数；
- `PromptControl`：通过 115200 波特率串口演示提示音、“滴”声、停止、状态、音量和静音控制。

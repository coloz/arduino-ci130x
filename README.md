# Arduino core for ChipIntelli CI130X

面向启英泰伦 CI13XX 系列语音芯片的 Arduino Core，当前基于
`CI130X_SDK_ALG_V2.7.14`。项目沿用 Arduino 平台熟悉的目录、API 和示例组织方式，
同时保留原厂 SDK 已验证的启动流程、FreeRTOS、双核通信与离线语音任务。
Arduino 的 `setup()` 和 `loop()` 作为低优先级 FreeRTOS 任务接入原 SDK 调度器。

> [!IMPORTANT]
> **1.1.0** 配套 **citool-cli 1.2.3**。通过[开发板管理器](#开发板管理器安装)安装即可使用 `ChipIntelliVoice`。首次生成识别模型或合成语音前，请在本机登录 aily 并联网。
>
> easyVoice 1306 dev 已完成真实语音服务、受控说词、自学习和裸板外设[实测](#验证状态)。
> AEC 播报中打断仍需带参考回采的硬件验证。当前版本不建议直接用于量产。

## 目录

- [开发状态](#开发状态)
- [文档](#文档)
- [安装](#安装)
- [快速开始](#快速开始)
- [支持的芯片与开发板](#支持的芯片与开发板)
- [Arduino API 与库](#arduino-api-与库)
- [示例](#示例)
- [外接 ESP32-C3 WiFi 与 BLE](#外接-esp32-c3-wifi-与-ble)
- [重要限制](#重要限制)
- [验证状态](#验证状态)
- [问题反馈](#问题反馈)
- [参与贡献](#参与贡献)
- [许可证](#许可证)

## 开发状态

| 项目 | 状态 |
| --- | --- |
| 当前版本 | 平台 `1.1.0`，`citool-cli 1.2.3` |
| 开发环境 | Arduino IDE 2.x 或 Arduino CLI。已用 Arduino CLI 1.5.1 在 Windows 上本地编译 `VoiceLearning` |
| 主机系统 | 本版 easyVoice 实测使用 Windows x64。此前 macOS 15+ Apple Silicon 已通过 CI1303 烧录和提示音测试，Linux x86_64 已通过编译和链接 |
| 编译器 | Nuclei RISC-V GCC 9.2.0（`rv32imafc / ilp32f`），macOS 由官方 `nuclei_9.2_fixjalr_forhw` 源码构建 |
| 算法与麦克风 | 五种板型均有标准 ASR、CWSL 及各自的 AEC 选项。三个 CI1306 板型提供模拟和 PDM 单麦、双麦选择 |
| 实板验证 | easyVoice 1306 dev 已验证语音与裸板外设。CI1303 已验证启动、音频及核心外设，CI1303 和 CI1306 均有 SSD1306 实测。CI1302 仍待实板验证 |

### 语音开发

在 aily coder 或 Arduino 草图中使用 [ChipIntelliVoice](libraries/ChipIntelliVoice/README.md)，编译时会根据 `Voice` 调用生成模型和音频。首次生成识别模型或合成语音需要登录 aily 并联网。后续编译可离线复用已校验的缓存，烧录后设备离线运行。

- 从 [VoiceAssistant](libraries/ChipIntelliVoice/examples/VoiceAssistant/VoiceAssistant.ino) 开始。用 `Voice.setWakeWord()` 和 `Voice.onCommand()` 注册唤醒词和命令，在 `setup()` 中检查 `Voice.begin()` 的返回值，在 `loop()` 中持续调用 `Voice.tick()`。
- 固定提示用 `Voice.say("好的")`，运行时数值用 `Voice.sayNumber(123)` 或 `Voice.sayf("温度%.1f摄氏度", temperature)`。使用 `Voice.playMP3("audio/bell.mp3")` 时，编译工具会从入口文件所在目录查找该文件并打包进固件。
- 直接写 `Voice.方法(...)`。命令、提示音、格式串和路径使用 UTF-8 字符串字面量。运行时可传数值，不能临时拼接待合成的文本。
- 需要用户修改口令时使用 [VoiceLearning](libraries/ChipIntelliVoice/examples/VoiceLearning/VoiceLearning.ino)。编译工具检测到学习操作后会自动选择 CWSL 并保留原来的 AEC 选项。请将 **`recursos/cwsl/voice-ids.json` 随工程保存**，以便固件升级后沿用命令编号。

### 资源与固件构建

当前版本在编译前检查 sketch 根目录的 profile 资源；标准 ASR/AEC 使用
`recursos/*.bin`，CWSL/CWSL+AEC 使用 `recursos/cwsl/*.bin`。缺少分区时从
Arduino package 的对应 profile 补齐。
精确匹配 1.0.3 及更早版本已知不兼容 Standard 四文件哈希的完整集合会安全升级；
任何自定义、修改过或混合的资源集都不会被覆盖，并会给出兼容性警告。

空调红外工程可在主草图顶层声明 `#define CHIPINTELLI_IR_DATABASE 1`，编译前自动准备
官方数据库。aily blockly 工程在当前临时草图的 `recursos/user_file_entries/` 中准备数据库。
公共条目适用于四种算法配置，CWSL/CWSL+AEC 还会叠加 `recursos/cwsl/user_file_entries/`
中的专用条目；同 ID 内容不同则停止构建。设为 `0` 或删除宏会清理工具创建且未修改的数据库，
保留用户资源。Raw/NEC 无需启用；空调数据库要求 CI1303/CI1306。

原厂示例中可获得源码的 138 个编译单元随平台发布，并在 Arduino 首次构建时并行
编译为非 LTO `.o` 后直接链接；同一构建目录后续编译会复用缓存，不再使用
`libci13xx_sdk.a`。原厂 SDK 未提供源码的 ASR、TTS、BLE、FreeRTOS port、DSU 等
组件仍保留为二进制 `.a`。
链接完成后先生成双核 `user_code.bin`，再由 `citool-cli compose` 合成完整固件并执行
`inspect`；Arduino 上传阶段使用 `citool-cli flash` 从 Flash 地址 0 烧录该完整固件。
`citool-cli` 内置 CI130X FW_V2 Bootloader，合成时不再依赖完整固件模板。
使用 `Voice` 时，后处理从链接结果生成 `*.user_code.ci13xx/speech.json`，分别校验和复用 ASR、TTS 缓存。纯 MP3 工程可本地打包。需要联网生成新资源而登录无效时，构建会停止。
自动生成 ASR 时，`user_file.bin` 的 `60000` 号条目由命令表占用。请勿用自定义条目覆盖该编号，也不要在同一工程中混用 `Voice` 资源声明与下列旧宏。

旧版 aily blockly 和宏工程继续使用原入口。如果主 `.ino` 文件中存在 `WAKEWORD<n>`、`COMMAND<n>`、`VOICE<n>` 或 `VOICEMP3<n>` 宏，post-build
会先自动运行 `citool-cli generate`，通过默认的 `https://gen.yiyu.pro/ci` 按需生成或复用
资源：引入 `ChipIntelliASR.h` 后才处理 `WAKEWORD<n>`、`COMMAND<n>` 并请求 ASR；引入
`ChipIntelliAudio.h` 后才处理 `VOICE<n>`、`VOICEMP3<n>` 并按需请求 TTS，两类宏互不依赖；
`WAKEWORD<n>` 可显式定义多个唤醒词。没有 `WAKEWORD<n>` 的旧项目仍把第一条
`COMMAND<n>` 作为唤醒词。生成文件只写入构建暂存目录，不覆盖 sketch 中的
`recursos/`。如果最终 ELF 使用了 `ChipIntelliAudio.playVoice(String)`，即使源码中没有资源宏，
后处理会自动加入从 ID 300 开始的数字词表，默认中文使用 ID 300～316。其他语言按[数值播报说明](libraries/ChipIntelliAudio/README_ZH.md)在包含头文件前统一定义 `CHIPINTELLI_LANGUAGE`。
旧宏流程请求 ASR 或 TTS 时会在查缓存前检查登录。没有资源宏且未使用字符串数字播报时，沿用草图中的资源。

CI1302 使用标准离线识别（含 AEC）时，如果只需要自定义唤醒词或命令词，无需额外初始化播放器。
打包脚本在合并双核程序和用户资源后按 4 KiB 对齐计算容量。完整提示音包能装下时保持原样。
只有完整包超限、精简包能装下，并且本次生成或缓存恢复的识别资源、原厂提示音哈希、草图和
链接符号都通过检查，才会在合成固件时选用 3,709 字节的精简包，节省 368 KiB Flash。
工程和暂存目录的提示音文件均不改写。日志出现 `CI1302 ASR only` 表示已选用精简包。

自定义提示音、常规按 ID 播放、数字播报、TTS、MP3 和 CWSL 保留原有打包流程。
若通过自定义底层接口直接访问原厂提示音分区，请在主草图顶层添加
`#define CHIPINTELLI_KEEP_DEFAULT_VOICE 1` 禁止精简。脚本按宏是否存在判断，移除定义可恢复自动选择。

Arduino CLI 可用 `--build-property build.ci_service_url=https://...` 覆盖服务地址。

## 文档

- [从第一句“你好艾利”开始，用 easyVoice 1306 做语音助手](GETTING_STARTED.md)
- [启英泰伦官方文档](https://document.chipintelli.com/)
- [CI13XX SDK UART 外设 API](https://document.chipintelli.com/软件开发/SDK/CI13XX芯片SDK/CI-SDK-ALG/CI13XX_SDK_ASR_ALG_V2.6.3/API参考/外设API/uart/)
- [CI13XX SDK IIC 外设 API](https://document.chipintelli.com/软件开发/SDK/CI13XX芯片SDK/CI-SDK-ALG/CI13XX_SDK_ASR_ALG_V2.6.3/API参考/外设API/iic/)
- [ArduinoCore-API](https://github.com/arduino/ArduinoCore-API)
- [Boards Manager 打包与发布说明](package/README.md)
- [Boards Manager 验证记录](package/VALIDATION.md)
- [Wire / I2C 说明](libraries/Wire/README.md)
- [SPI 说明](libraries/SPI/README.md)
- [Servo 说明](libraries/Servo/README.md)
- [EEPROM 说明](libraries/EEPROM/README.md)
- [Preferences 说明](libraries/Preferences/README.md)
- [硬件 Timer / Ticker 说明](libraries/ChipIntelliTimer/README.md)
- [Watchdog 说明](libraries/ChipIntelliWatchdog/README.md)
- [Voice 命令、提示音与数值播报](libraries/ChipIntelliVoice/README.md)
- [离线语音识别结果接口](libraries/ChipIntelliASR/README.md)
- [命令词自学习接口](libraries/ChipIntelliCWSL/README.md)
- [提示音播放接口](libraries/ChipIntelliAudio/README.md)
- [红外收发与空调码库](libraries/ChipIntelliIR/README.md)

## 安装

### 开发板管理器安装

在 **Arduino IDE > 文件 > 首选项 > 其他开发板管理器地址** 中添加以下地址。

```text
https://raw.githubusercontent.com/coloz/arduino-ci130x/main/package/package_chipintelli_index.json
```

随后打开开发板管理器，搜索并安装 **ChipIntelli CI130X Arduino 1.1.0**。开发板索引会引用
公共 `citool-cli-v1.2.3` Release 中镜像的 `citool-cli 1.2.3` Windows x64、macOS
Universal 和 Linux x86_64 归档，以及专用工具链 Release 中的 Windows x64、Linux
x86_64、macOS 15+ Apple Silicon Nuclei GCC 9.2.0 归档；新 Arduino Release 不重复
附带这些工具。macOS 编译器在实体
Apple Silicon Mac 上由 Nuclei 官方 `nuclei_9.2_fixjalr_forhw` 固定提交源码构建，
并验证版本、目标、20 组 multilib 以及 C/C++ 链接；目前不提供 Intel Mac 编译器。
Windows 使用 PowerShell 和厂家 `ci-tool-kit.exe`，Linux/macOS 使用等价的 Python
构建钩子以及逐字节兼容的双核容器生成器。macOS Apple Silicon 已完成 CI1303
内部晶振配置的编译、CH343 串口烧录和三段提示音实机验证；Linux GCC 已通过真实
CI1306 编译和链接，完整后处理与实体板回归仍待补充。

需要锁定 `1.1.0` 时，可改用该版本的固定索引。

```text
https://github.com/coloz/arduino-ci130x/releases/download/v1.1.0/package_chipintelli_index.json
```

### 手动安装

如需从源码构建，请准备本仓库的 `1.1.0` 平台源码或平台包、`citool-cli 1.2.3` 和 Nuclei RISC-V GCC `9.2.0`。工具归档和目录结构见[打包说明](package/README.md)。

以下是 Windows 下 Arduino CLI 的本地用法。将平台放在 Arduino 草图簿的 `hardware\chipintelli\ci13xx\` 下，确保该目录直接包含 `platform.txt` 和 `boards.txt`。建议使用独立草图簿，避免与同名的已安装平台混用。

在平台根目录打开 PowerShell，将前两行改成实际工具目录。`arduino-cli core list` 应列出 `chipintelli:ci13xx` 版本 `1.1.0`。首次生成模型或提示音前，请在本机登录 aily。

```powershell
$citoolDir = 'C:\tools\citool-cli'      # 包含 citool-cli.exe
$gccDir = 'C:\tools\riscv-gcc'          # 包含 bin\riscv-nuclei-elf-gcc.exe
arduino-cli core list
arduino-cli compile --fqbn chipintelli:ci13xx:easyvoice_1306_dev `
  --build-property "runtime.tools.citool-cli.path=$citoolDir" `
  --build-property "runtime.tools.riscv-gcc.path=$gccDir" `
  libraries\ChipIntelliVoice\examples\VoiceLearning
```

这两个工具路径仅对本次编译生效。在 aily coder 或 Arduino IDE 中也需确认本地构建实际使用同一套平台和工具。云编译需桌面端和构建节点都支持新版语音清单。

## 快速开始

1. 在 Arduino IDE 中选择对应开发板：
   **ChipIntelli CI1302**、**ChipIntelli CI1303**、**ChipIntelli CI1306**，
   或文档所述套件对应的 **ChipIntelli CI-D06GT01D Dev Board**、
   **easyVoice 1306 dev**。
2. 在 **Tools > Algorithm Profile** 中选择标准 ASR 或 CWSL。CI-D06GT01D 默认模拟双麦、标准 ASR 无 AEC，其他板型默认模拟单麦、标准 ASR + AEC。
   仅三个 CI1306 板型提供 **Tools > Microphone Input**。模拟双麦和 PDM 单麦、双麦都需要选择无 AEC 的算法。AEC 仅支持模拟单麦及一路播放参考。
3. 所有板型均可在 **Tools > Clock Source** 切换时钟源。CI1302/CI1303 默认选择
   **Internal RC (no crystal)**；CI1306、CI-D06GT01D 和 easyVoice 1306 dev 默认选择
   **External 12.288 MHz crystal**。内部 RC 的主频配置为 200 MHz，外部晶振为
   246 MHz；只有板上确实安装 12.288 MHz 晶振时才选择外部时钟。修改后需重新编译、烧录。
4. 打开 **文件 > 示例 > ChipIntelliVoice > VoiceAssistant** 或 **VoiceLearning**。编译并上传完整固件，打开串口监视器，将波特率设为 115200。
5. 如要先测 LED，请按原理图检查引脚、极性与限流电阻。easyVoice 1306 dev 上请把 `Blink` 的 `kLedPin` 改为 `LED_BUILTIN`（PD4）。原示例使用 PB3，与该板 I²C 的 SDA 共用，`PA4BlinkSerial` 用的 PA4 未引到排针。

### 试用语音示例

先说“你好艾利”唤醒设备，等回应结束后再说下表中的命令。两个示例在 easyVoice 1306 dev 上都把设备播放音量设为 100。可在 `Voice.begin()` 前用 `Voice.setPlaybackVolume(80)` 调整，范围 0～100。`Voice.setVolume()` 设置的是生成语音时的合成音量，范围 0～20。

| 示例 | 唤醒后说什么 | 预期结果 |
| --- | --- | --- |
| `VoiceAssistant` | “当前温度”或“现在多少度” | 播报示例值 25.6 摄氏度 |
| `VoiceAssistant` | “开始计数” | 先播报“现在开始”，再播报 123 |
| `VoiceLearning` | “打开灯”或“开灯”，再说“关闭灯” | 播放回应，串口依次输出 `ON`、`OFF`。示例未驱动实际灯具 |
| `VoiceLearning` | “修改开灯口令”、“修改关灯口令”或“修改唤醒词” | 等引导音结束后按提示录入，保存后复述验证。原有固定词仍可使用 |
| `VoiceLearning` | “恢复开灯口令”、“恢复关灯口令”或“恢复唤醒词” | 只删除对应的自定义模板 |

修改或删除模板前，先阅读[自学习限制](#自学习口令与模板)。

### 其他板型的编译示例

以下命令在平台根目录执行，假定已配置配套工具路径。从源码安装时，请为每条命令加上[手动安装](#手动安装)中的两个 `--build-property` 参数。

```powershell
arduino-cli compile --fqbn chipintelli:ci13xx:ci_d06gt01d `
  examples\CI13XXSmoke

arduino-cli compile --fqbn chipintelli:ci13xx:ci1306 `
  examples\CI13XXSmoke

# 通用 CI1306：切换为内部 RC（200 MHz）
arduino-cli compile --fqbn chipintelli:ci13xx:ci1306:Clock=internal `
  examples\CI13XXSmoke

# CI-D06GT01D：切换为单麦 + AEC
arduino-cli compile `
  --fqbn chipintelli:ci13xx:ci_d06gt01d:Microphone=single,Algorithm=aec `
  examples\CI13XXSmoke

# 通用 CI1306：切换为双麦 + 无 AEC
arduino-cli compile `
  --fqbn chipintelli:ci13xx:ci1306:Microphone=dual,Algorithm=null `
  examples\CI13XXSmoke

# CI-D06GT01D：切换为板载 PDM 数字双麦 + 无 AEC
arduino-cli compile `
  --fqbn chipintelli:ci13xx:ci_d06gt01d:Microphone=pdm_dual,Algorithm=null `
  examples\CI13XXSmoke

# 通用 CI1306：切换为 PDM 数字单麦 + 无 AEC
arduino-cli compile `
  --fqbn chipintelli:ci13xx:ci1306:Microphone=pdm_single,Algorithm=null `
  examples\CI13XXSmoke

arduino-cli compile --fqbn chipintelli:ci13xx:ci1302 `
  examples\CI13XXSmoke

arduino-cli compile --fqbn chipintelli:ci13xx:ci1303 `
  examples\CI13XXSmoke
```

第一次编译会在草图根目录准备所选配置的四个分区文件和清单。标准 ASR 使用 `recursos/`，CWSL 使用 `recursos/cwsl/`，是否启用 AEC 不改变目录。
使用手动资源时可替换对应文件，后续编译会保留修改。使用自动生成时，生成的分区在构建目录中用于合成固件。

构建目录中的 `<sketch>.user_code.bin` 仅包含双核程序。请烧录最终的 `<sketch>.bin` 或 Arduino IDE 导出的 `.firmware.bin`。

## 支持的芯片与开发板

| 芯片 | 参考板卡 / 模组 | 封装与 Flash | FQBN | 当前验证 |
| --- | --- | --- | --- | --- |
| CI1302 | CI-D02GS02S | SSOP24 / 2 MB | `chipintelli:ci13xx:ci1302` | 编译、链接、后处理通过 |
| CI1303 | CI-D03GS02S | SSOP24 / 4 MB | `chipintelli:ci13xx:ci1303` | 编译、烧录、UART0 与 I2C/SSD1306 运行通过 |
| CI1306 | QFN40 兼容配置 | QFN40 / 4 MB | `chipintelli:ci13xx:ci1306` | 编译、链接、后处理通过 |
| CI1306 | CI-D06GT01D 开发板 | QFN40 / 4 MB | `chipintelli:ci13xx:ci_d06gt01d` | 板级引脚映射与编译通过 |
| CI1306 | easyVoice 1306 dev | QFN40 / 4 MB | `chipintelli:ci13xx:easyvoice_1306_dev` | 完整固件烧录与 CRC、语音识别、自学习、播报和[裸板回归](#验证状态)通过 |

开发板或模组是否实际引出某个 PAD，应以对应硬件原理图为准。
CI-D06GT01D 板载两路差分模拟麦克风和两个 PDM 麦克风。选择 PDM 数字双麦时，两路分别作为左右通道输入。通用 CI1306 和 CI-D06GT01D 的 PDM DATA/CLK 为 PB7/PC0，easyVoice 1306 dev 使用 PC3/PC2。

### CI-D06GT01D 板载资源别名

专用开发板变体依据[官方开发板套件说明](https://document.chipintelli.com/%E7%A1%AC%E4%BB%B6%E5%BC%80%E5%8F%91/%E5%BC%80%E5%8F%91%E6%9D%BF%E5%A5%97%E4%BB%B6%E8%AF%B4%E6%98%8E/CI1306%E5%BC%80%E5%8F%91%E6%9D%BF%E5%A5%97%E4%BB%B6%E8%AF%B4%E6%98%8E/)
及 V1.0 原理图公开以下常量：

| 资源 | Arduino 常量 | 芯片管脚 |
| --- | --- | --- |
| 普通绿色 LED（高电平点亮） | `LED_BUILTIN`、`PIN_LED_BUILTIN` | PD1 |
| RGB LED | `PIN_RGB_LED_RED`、`PIN_RGB_LED_GREEN`、`PIN_RGB_LED_BLUE` | PB0 / PB1 / PA7 |
| 五键 ADC 电阻网络 | `PIN_KEY_ADC` | PC4 / AIN2 / `A0` |
| 蜂鸣器 | `PIN_BUZZER` | PB4 / PWM5 |
| 红外收发 | `PIN_IR_TX`、`PIN_IR_RX` | PA2 / PA4 |
| 功放使能 | `PIN_POWER_AMPLIFIER_ENABLE` | PD0 |
| OLED 控制 | `PIN_OLED_RESET`、`PIN_OLED_DC` | PD3 / PD4 |
| PDM 数字麦克风 | `PIN_PDM_CLK`、`PIN_PDM_DATA` | PC0 / PB7 |
| IIS 排针 | `PIN_I2S_MCLK`、`PIN_I2S_SCLK`、`PIN_I2S_SDOUT`、`PIN_I2S_LRCK`、`PIN_I2S_SDIN` | PA6 / PA5 / PA4 / PA3 / PA2 |

OLED 接口的 `CS` 在原理图中未连接，`PIN_OLED_CS` 因而定义为 `255`。`Wire`、
`Serial1` 和 PDM 麦克风共用 PB7/PC0；RGB、蜂鸣器、红外、IIS 与 software SPI
也会复用 PWM 或 PAD，使用前应留意资源管理器报告的冲突。

### easyVoice 1306 dev 板载资源与默认总线

该变体按开发板 PinMap 定义以下默认路由：

| 资源 | Arduino 常量 | 芯片管脚 |
| --- | --- | --- |
| 板载 LED | `LED_BUILTIN`、`PIN_LED_BUILTIN` | PD4 |
| USB 串口 | `Serial`、`PIN_USB_UART_TX`、`PIN_USB_UART_RX` | PB5 / PB6 |
| UART1 / UART2（TX、RX） | `Serial1`、`Serial2` | PB7 / PC0、PB1 / PB2 |
| I2C0（板载 4.7 kΩ 上拉） | `SDA`、`SCL` | PB3 / PB4 |
| software SPI | `SCK`、`MISO`、`MOSI`、`SS` | PD0 / PA7 / PD1 / PB0 |
| 第二片选 | `SS1`、`PIN_SPI_CS1` | PA2 |
| PDM 数据与时钟 | `PIN_PDM_DATA`、`PIN_PDM_CLK` | PC3 / PC2，PC1 仅为 `PIN_PDM_DATA_ALT` 别名 |
| 红外发射与接收 | `PIN_IR_TX`、`PIN_IR_RX` | PA2 / PA3 |
| IIS 排针 | `PIN_I2S_MCLK`、`PIN_I2S_SCLK`、`PIN_I2S_LRCK`、`PIN_I2S_SDIN` | PA6 / PA5 / PA3 / PA2 |
| 功放 MUTE 共用点 | `PIN_POWER_AMPLIFIER_MUTE`、`A0` | PC4 / AIN2 |

`PC4` 与功放 MUTE 共用，且图示 R11 为 0 Ω 接地；未修改硬件前不要把它作为
输出驱动，ADC 读数也会受该电路影响。PB5/PB6 与板载 USB-UART 共用，PD4 与
板载 LED 共用。PA4、PC5 未引到 2×13 排针，`PIN_I2S_SDOUT` 因此定义为 `255`。
easyVoice 的 `Wire` 使用 PB3/PB4，不与 `Serial1` 的 PB7/PC0 共用。

## Arduino API 与库

| 类别 | API / 库 | 当前范围 |
| --- | --- | --- |
| Arduino 基础 | `setup()`、`loop()`、`String`、`Print`、`Stream`、`IPAddress` | C++17，无异常和 RTTI |
| 时间 | `millis()`、`micros()`、`delay()`、`delayMicroseconds()`、`yield()` | `micros()` 读取 64 位 mtime |
| 定时任务 | [`ChipIntelliTimer`](libraries/ChipIntelliTimer/README.md)、`Ticker` | TIMER0–3 微秒级中断，启用 BLE 时保留 TIMER3，软件定时器为 2 ms 分辨率 |
| 看门狗 | [`ChipIntelliWatchdog`](libraries/ChipIntelliWatchdog/README.md) | 官方 IWDG、普通喂狗、多任务心跳监督和全系统复位 |
| GPIO | `pinMode()`、`digitalRead()`、`digitalWrite()`、`digitalToggle()` | 使用外部晶振时 PA0/PA1 不可用 |
| 中断 | `attachInterrupt()`、`attachInterruptEvent()`、`gpioInterruptStats()` | PA/PB/PC 支持；延迟事件可携带 pin/边沿/时间戳；PD 不支持 GPIO IRQ |
| ADC | `analogRead()`、`analogReadAsync()`、`analogReadContinuous()` | 12 位、通知等待、转换超时和空闲掉电；CI1302/1303 为 AIN2，CI1306 为 AIN2–AIN5 |
| PWM / Tone | `analogWrite()`、写分辨率/频率、`tone()`、`noTone()` | 6 个硬件通道 |
| 舵机 | [`Servo`](libraries/Servo/README.md) | 50 Hz 硬件 PWM、角度/微秒接口。最多 6 路，CI1302/CI1303 使用外部晶振时最多 5 路 |
| 串口 | `Serial`、`Serial1`、`Serial2` | 中断收发、每端口可配置缓冲、可选 GDMA1 TX、5–8 数据位、奇偶校验和 1/1.5/2 停止位 |
| I2C | [`Wire`](libraries/Wire/README.md) | IIC0 中断状态机、同步通知/异步 API、64 B、10–400 kHz、repeated start、9 脉冲恢复 |
| SPI | [`SPI`](libraries/SPI/README.md)、`SPISettings` | GPIO 寄存器热路径、模式 0–3、MSB/LSB，请求时钟最高 4 MHz |
| SD 卡 | [`SD`](libraries/SD/README.md)、`File` | software SPI、SD/SDHC、FAT16/FAT32、8.3 短文件名 |
| 持久化 | [`EEPROM`](libraries/EEPROM/README.md)、[`Preferences`](libraries/Preferences/README.md) | 基于 NVDM；EEPROM 缓冲提交，Preferences 提供 namespace/typed key-value |
| 语音助手 | [`ChipIntelliVoice`](libraries/ChipIntelliVoice/README.md) | 编译时生成模型和音频，运行时处理识别回调、自学习、数值播报和已打包的 MP3 |
| 语音识别 | [`ChipIntelliASR`](libraries/ChipIntelliASR/README.md) | 启动、唤醒、超时、命令和语义事件，512 项处理表与 `tick()` 派发 |
| 命令词自学习 | [`ChipIntelliCWSL`](libraries/ChipIntelliCWSL/README.md) | 命令词/唤醒词学习、模板删除与计数、异步状态和识别事件 |
| 提示音 | [`ChipIntelliAudio`](libraries/ChipIntelliAudio/README.md) | 播放 `voice.bin` 中已有的提示音，支持队列、停止、音量、静音和完成回调 |
| 红外 | [`ChipIntelliIR`](libraries/ChipIntelliIR/README.md) | 38 kHz raw 收发、NEC、学习回放，以及官方 36 品牌空调码库和码组搜索 |
| 资源管理 | `PeripheralManager` | 原子申请引脚与 UART/IIC/SPI/PWM/Timer 资源，冲突查询和安全释放 |
| 兼容接口 | `pulseIn()`、`shiftIn()`、`shiftOut()`、`random()`、`map()`、`PROGMEM` | 软件实现或统一地址空间兼容 |

`Wire.begin()` 和 `SPI.begin()` 返回 `bool`。`Servo.attach()` 返回舵机对象索引，**0 也是成功值**，失败时返回 `INVALID_SERVO`。`HardwareSerial::begin()` 返回 `void`，请检查串口对象的布尔值和 `lastError()`。

以下函数可在 `Serial` 初始化后打印最近一次资源冲突的占用者。

```cpp
#include <Arduino.h>
#include <PeripheralManager.h>

void printConflict() {
  const PeripheralConflict conflict = PeripheralManager.lastConflict();
  Serial.println(PeripheralManager.ownerName(conflict.currentOwner));
}
```

公共 `pinMode()` 对正在由外设占用的管脚不会改写复用寄存器。应先调用对应的
`end()`、`detach()` 或 `noTone()`；普通 GPIO 所有权可以被外设 `begin()` 安全接管。

### 调度、等待与回调上下文

Arduino task 默认优先级为 2，低于原厂 ASR/音频实时任务的优先级 4；需要降低
交互延迟时可调用 `chipintelli_arduino_set_interactive(true)` 临时切换为优先级 3。
默认 `CHIPINTELLI_LOOP_EVENT_DRIVEN` 模式按 2 ms 执行预算批量运行事件和
`loop()`，GPIO、UART、ASR、CWSL 与 Timer 到达时会通过 task notification 立即
唤醒，同时每 8 个窗口强制让出一个 tick 给 idle housekeeping。也可通过
`chipintelli_arduino_set_loop_mode()` 选择每轮延迟一个 tick 的 `COMPATIBLE`，或
最长等待 20 ms 通知的 `LOW_POWER`。这些默认值可用 `ARDUINO_TASK_PRIORITY`、
`ARDUINO_INTERACTIVE_TASK_PRIORITY`、`ARDUINO_LOOP_EXECUTION_BUDGET_US`、
`ARDUINO_LOOP_MAX_ITERATIONS`、`ARDUINO_FORCED_IDLE_WINDOWS` 和
`ARDUINO_LOW_POWER_POLL_MS` 构建宏调整。

调度器启动后，`delay(ms > 0)` 会向上取整为 FreeRTOS tick 并阻塞当前 task；
`yield()` 只请求一次调度，不再固定等待 2 ms。`delayMicroseconds()` 仍是主动
忙等，适合必要的短脉冲，长时间调用会占用 CPU。`Stream` 的等待钩子允许串口
解析函数睡眠；`HardwareSerial` 的 RX/TX ISR 会通知等待 task，并提供
`tryWrite()`、`write(..., timeoutMs)` 和 `flush(timeoutMs)`。默认 `write()` 最长
等待 1000 ms，超时可通过 `lastError()` 查询。大块发送可显式调用
`Serial.enableTxDMA(true, threshold)` 占用 GDMA1；默认仍使用 IRQ ring buffer。

普通 `attachInterrupt()`/`attachInterruptArg()`、硬件 Timer、`Ticker`、音频完成、
CWSL 以及 Wire 接收回调统一在 Arduino event dispatcher 中执行，可以安全使用
普通 task API。只有明确命名的 `attachInterruptISR()`、`attachInterruptArgISR()`、
`Wire.onReceiveISR()` 和 `Wire.onRequestISR()` 在中断中执行；Wire 请求回调必须在
首字节发送前即时生成响应，因此兼容入口 `onRequest()` 也保留 ISR 语义。事件投递
均为零等待，`chipintelli_arduino_event_dropped()`、
`chipintelli_arduino_event_pending()` 和
`chipintelli_arduino_event_high_water_mark()` 可用于诊断队列压力。

Arduino Release profile 在 SDK 初始化完成后删除 init task；周期 task/heap 监控只在
`CI_ARDUINO_DIAGNOSTICS` 中保留。`chipintelli_arduino_fault()`、各驱动
`lastError()` 和 `analogReadLastError()` 用于区分内存不足、忙、超时、硬件故障及
事件队列满等失败。ADC 异步回调同样由 Arduino dispatcher 执行；连续采样用
`analogReadContinuousStop()` 停止，`analogReadDropped()` 可查询丢失结果。

## 示例

Arduino IDE 的 **文件 > 示例** 菜单中包含：

| 菜单 | 示例 | 用途 |
| --- | --- | --- |
| `ChipIntelliVoice` | `VoiceAssistant`、`VoiceLearning` | 注册命令和唤醒词、播报数值、修改及恢复口令 |
| `CI13XX > GPIO` | `Blink`、`PA4BlinkSerial`、`DigitalInputPullup`、`GPIOInterrupt` | GPIO 输出、串口观察、上拉输入和外部中断 |
| `CI13XX > FreeRTOS` | `BasicMultiTasking`、`Mutex`、`Queue`、`Semaphore` | 多任务、互斥锁、队列和信号量 |
| `CI13XX > Analog` | `AnalogReadSerial`、`PWMFade` | 12 位 ADC 和硬件 PWM |
| `CI13XX > Serial` | `SerialEcho`、`Serial1Bridge`、`BufferedSerial` | UART 回显、桥接、帧格式和错误计数 |
| `CI13XX > Peripherals` | `ResourceOwnership` | 检查 Wire 与 Serial1 是否共用引脚，演示释放和重新申请 |
| `SPI` | `SoftwareSPILoopback` | GPIO software SPI 回环 |
| `SD` | `CardInfo`、`ReadWrite`、`CI1306CustomPinsReadWrite`、`Datalogger`、`DumpFile`、`Files`、`listfiles`、`NonBlockingWrite` | SD 卡诊断、自定义引脚、FAT 文件与目录读写 |
| `Servo` | `Sweep` | 硬件 PWM 舵机角度扫描 |
| `Wire` | `MasterWrite`、`RegisterRead`、`Scanner`、`AsyncTransfer`、`PeripheralCallbacks` | IIC0 主机传输、地址扫描、异步传输和从机回调 |
| `EEPROM` | `PersistentCounter` | NVDM 持久化计数器 |
| `Preferences` | `StartCounter` | namespace、typed key-value 与立即持久化 |
| `ChipIntelliTimer` | `HardwareTimer`、`Ticker` | 硬件中断定时和 FreeRTOS 软件定时任务 |
| `ChipIntelliWatchdog` | `BasicWatchdog` | 配置、喂养并测试芯片级 IWDG |
| `ChipIntelliASR` | `SimpleCommandPlayback`、`ASRResults`、`WakeCommandWindow`、`BargeIn` | 用生命周期/命令/语义回调和 `tick()` 处理事件，由 sketch 异步播放提示音，实现连续命令窗口，并测试播报中语音打断 |
| `ChipIntelliCWSL` | `BasicLearning`、`SerialLearning` | BasicLearning 通过语音完成命令词和唤醒词学习、替换、删除与识别；SerialLearning 提供串口示例 |
| `ChipIntelliAudio` | `PlayVoiceId`、`PromptControl`、`VariableNumber` | 按 ID 播放、控制提示音、播报变量数值 |
| `ChipIntelliIR` | `RawSendReceive`、`AirConditioner`、`MideaVoiceAirConditioner` | 原始波形与 NEC 收发、空调码库匹配和语音控制 |

[CI13XXSmoke](examples/CI13XXSmoke/CI13XXSmoke.ino) 用于综合编译回归。在 easyVoice 上运行前，请将 `kLedPin` 从 PB3 改为 `LED_BUILTIN`，避免占用 SDA。通用 CI1306 和 CI-D06GT01D 选择 PDM 时，示例中的 `Wire.begin()` 会因引脚冲突失败。

## 外接 ESP32-C3 WiFi 与 BLE

当前平台发布包不包含 WiFi、BLE 和 ESPLink 外接模块库。使用外接 ESP32-C3 时，需要另外提供配套主控库和模块固件，并按其文档配置串口及波特率。

## 重要限制

### 算法 Profile、AEC 与 CWSL

- 通用 CI1306 和 easyVoice 1306 dev 默认 **模拟单麦 + 标准离线 ASR + AEC/语音打断**。
  CI-D06GT01D 开发板默认 **模拟双麦 + 标准离线 ASR（无 AEC）**。AEC profile 使用
  `USE_AEC_MODULE=1`、`AEC_INTERRUPT_TYPE=2`、AEC 专用链接脚本和第二核镜像；
  播报时保留麦克风输入和 ASR 任务，配置为允许唤醒词和普通命令词打断。实际效果取决于参考回采。**CWSL+AEC**
  在此基础上增加 `USE_CWSL=1`。两个名称中标有“无 AEC”的 profile 分别使用
  NULL/CWSL 镜像，播报时会静音录音并暂停 ASR，因而不支持语音打断。
- AEC 是单麦 + 一路参考信号算法：内部 Codec 左通道接麦克风，右通道必须接功放前
  的线电平播放参考。不能把功放或扬声器输出直接送入 Codec。参考通道未连接、削顶、
  极性/增益或延时不合适时，固件虽然显示 AEC 已启用，实际回声消除和打断可靠性仍会
  很差；具体接线和衰减应以模块原理图及硬件设计为准。选择模拟双麦时，内部 Codec
  左右通道都用于麦克风，不能再提供 AEC 参考；PDM 输入同样没有播放参考通道。因此
  模拟双麦和 PDM 单/双麦只能搭配 Standard/CWSL 的无 AEC profile；无效组合会触发
  编译错误。
- 标准 ASR 的两个配置共用 Standard 资源，CWSL 的两个配置共用 CWSL 资源。算法在构建时确定，运行时不能切换。标准 ASR 下 `ChipIntelliCWSL.begin()` 返回 `false`。

### 自学习口令与模板

- **`Voice` 工程**只接受当前固件允许学习且编号、类型、分组相符的模板。移除一个词的学习、重学和单条删除入口后，旧模板不会再触发该词。若同一编号对应多个模板，解码器无法区分来源，`Voice` 会忽略这次自学习识别。固定词仍然有效。
- 全设备共享 16 个模板名额，其中自定义唤醒模板最多 2 个。模板保存在 NVDATA，复位后保留。移除代码不会释放名额。`Voice` 学习唤醒词时必须恰好声明一个固定唤醒词。
- 引导音结束后，库会等待至少 250 毫秒再开始录音。引导期间把设备静音或将音量调为零会使引导失效。重学会先删除旧模板，录入失败无法自动回滚，可通过固定词再次学习。
- `VoiceLearning` 用 `Voice.requestEraseAll()` 和 `Voice.confirmEraseAll()` 两步清空。警告音正常结束至少 250 毫秒后，用户有 10 秒确认。**直接调用 `Voice.eraseAll()` 会跳过确认，清空范围包括其他项目留下的模板。** 详见[学习与恢复示例](libraries/ChipIntelliVoice/README.md#在设备上学习口令)。
- **底层 `ChipIntelliCWSL` 接口**需手动选择 CWSL 或 CWSL + AEC。原厂默认 CWSL 资源保留 ID 199～208 的语音控制流程，程序学习接口拒绝将这些 ID 作为目标。
- `ChipIntelliCWSL.learnCommand()` 和 `learnWakeWord()` 接收的 command ID 必须已存在于当前
  `cmd_info` 资源中，并分别匹配普通命令/唤醒词属性，且不得超过 65535；group ID
  不得超过 255。自学习只建立新语音模板到已有命令的映射，不会创建命令元数据或
  显示文本；ID 不存在、类型不匹配或越界时均返回 `false`。
- 底层接口对同一普通命令和分组只允许一个模板，允许两个唤醒模板指向同一唤醒词和分组。当前 CWSL 不支持 `MULT_INTENT > 1`。`CWSLRecognized` 事件的 `groupId == UINT16_MAX` 和 `distance == 0` 都表示该信息不可用。
- CWSL 操作是异步的，须从任务上下文调用，不能从 ISR 调用。事件回调由 Arduino event dispatcher 派发，建议在 `loop()` 中发起后续请求。
- 原厂 record-end 回调没有会话 ID 或最终排空确认，因此 `cancelLearning()` 只在
  `CWSLLearningStarted` 前受理。录音请求入队后的强制休眠/复位、官方语音流程在
  record-end 回调内退出，或默认命令冲突触发原厂双 end 路径时，本次开机会保守地
  禁止后续学习；识别和删除仍可用，重启 MCU 后恢复学习。该隔离避免旧 type6
  回调落入新的学习任务。

### 外设与资源冲突

- 所有板型支持内部 RC（主频配置 200 MHz）和外部 12.288 MHz 晶振（主频配置
  246 MHz）。CI1302/CI1303 默认使用内部 RC，三个 CI1306 板型默认使用外部晶振。
  CI1302/CI1303 选择外部晶振后 PA0/PA1 被占用。无晶振硬件若误选外部时钟，
  SDK 会在进入 Arduino `setup()` 前失去有效时钟，GPIO 和 UART 都不会运行。
  使用内部 RC 时，CI1302、CI1303 和通用 CI1306 开放 PA0/PA1。CI-D06GT01D 和 easyVoice 1306 dev 仍保留这两个晶振引脚。
- CI1302、CI1303、CI1306 均没有可供 Arduino 用户复用的通用硬件 SPI；片内
  `QSPI0` 用于启动、模型和用户 Flash，因此 `SPI` 是 GPIO software SPI，
  不支持 DMA、硬件片选或从机模式。
- `Servo`、`analogWrite()` 和 `tone()` 共用 PWM0–PWM5。资源管理器会拒绝同一
  通道或管脚的并发占用；释放原功能后才能切换。Servo 只能连接具有 PWM
  能力的引脚。
- CI-D02GS02S（CI1302）与 CI-D03GS02S（CI1303）的原厂初始化用 PC4（pin 20、`A0`、PWM0）控制功放。使用该音频电路时请避开 PC4，运行 `Blink` 或 `Sweep` 前先改用其他可用引脚。只有硬件未连接该控制电路、固件也已释放 PC4 时才能复用。
- `Wire` 使用唯一的 IIC0，可选择 controller/master 或 peripheral/slave 模式。
  `Wire.probe()` 及空数据的 `endTransmission()` 使用
  专用地址探测事务：只发送 START 和地址、读取 ACK/NACK，并在 START 后的所有
  完成及错误路径发送 STOP；不会用可能改写未知设备寄存器的虚拟数据字节。
- `Serial` 使用 SDK 日志口 UART0（PB5/PB6），默认日志波特率为 921600；
  `Serial.begin()` 会重新初始化该端口。
- `HardwareSerial` 使用 128 B 可配置 RX/TX 环形缓冲和 UART 中断。帧格式支持
  5–8 数据位、无/奇/偶校验及 1/1.5/2 停止位；CI130X 不支持 mark/space
  校验。波特率必须是原厂驱动列出的固定值；不支持的参数会保留原端口状态并
  通过 `lastError()` 报错，不再静默回退。
  `SERIAL0_RX_BUFFER_SIZE`/`SERIAL0_TX_BUFFER_SIZE`、`SERIAL1_*` 和 `SERIAL2_*`
  可分别覆盖各端口大小（必须为 2 的幂）。可选 TX DMA 只申请 GDMA1；GDMA0
  始终为 Flash 系统保留，启用原厂 UART 音频输出时 GDMA1 也标记为系统占用，
  `enableTxDMA()` 会以 `ResourceBusy` 拒绝冲突。
- CI1302/CI1303 上 `Wire` 和 `Serial1` 共用 PA2/PA3。通用 CI1306 和 CI-D06GT01D 上两者共用 PB7/PC0，启用 PDM 后这两个引脚由音频输入独占。
  easyVoice 1306 dev 的 `Wire` 使用 PB3/PB4，`Serial1` 使用 PB7/PC0，PDM 使用 PC3/PC2，三者的默认引脚互不冲突。
- PDM 引脚在运行时不能释放。其他外设冲突可用 `PeripheralManager.lastConflict()` 查询，先调用原外设的 `end()` 再切换。UART1 TX 为开漏输出，使用 `Serial1` 时需外接与目标电平匹配的上拉电阻。
- `Serial2` 不会在 SDK 启动阶段自动占用 PAD。调用 `Serial2.begin()` 后才启用
  UART2 并切换复用功能；调用 `Serial2.end()` 后关闭 UART2，并将 TX/RX 释放为
  GPIO 输入。CI1302/CI1303 为 PA5/PA6，CI1306 为 PB1/PB2。
- software SPI 默认使用 `SCK=PA5`、`MISO=PA2`、`MOSI=PA4`、`SS=PA3`，
  `SPI.begin()` 会原子申请四个引脚和 software-SPI 资源；冲突时返回 `false`。
  easyVoice 1306 dev 按板上丝印改用 `PD0/PA7/PD1/PB0`，并以 PA2 作为第二片选别名。
  PA4 同时是复位阶段的 `PG_EN` 检测脚，外设在复位期间不得主动驱动它。
  软件 SPI 在 transaction 开始时缓存寄存器，使用核心 timer 控制亚微秒边沿；
  缓冲区/SD 块传输每 64 字节协作式让出。没有验证到安全的通用硬件 SPI 路由，
  因此 QSPI0 仍只服务片内 Flash，不提供硬件 SPI 后端。
- `SD` 使用软件 SPI，仅支持 FAT16/FAT32 和 8.3 短文件名。CI1302/CI1303 上默认 SPI 的 PA2/PA3 与 `Wire`、`Serial1` 冲突，PA5 与 `Serial2` 冲突。
  `SD` 和 `File` 操作有文件系统互斥锁，SPI 事务另有总线锁。应用仍需协调同一 `File` 对象的访问、复合操作和换卡。`SD.begin()` 失败后可在下次初始化前读取 `cardErrorCode()` 和 `cardErrorData()` 排查原因。
- 通用 CI1306 和 CI-D06GT01D 的 SDK 初始化使用 PD0 控制功放。easyVoice 1306 dev 使用 PD0 作为软件 SPI 时钟，功放 MUTE 与 PC4 共用。
- `ChipIntelliIR` 默认使用 PA2/PWM0 发射，定时器为 TIMER2，载波为 38 kHz。easyVoice 1306 dev 默认用 PA3 接收，其他板型用 PA4。
  原厂驱动和空调任务没有完整反初始化接口，因此成功启动后会持有这些资源直到
  复位；raw 模式与空调码库模式不能在同一次启动中切换。
- 官方数据库只覆盖空调。电视、风扇、灯具等设备通过 raw 学习/保存/回放或 NEC
  控制；空调数据库以 sketch-local user-file ID `50000` 叠加，不占用 TTS 的 ID `0`。
- `ChipIntelliTimer` 会通过资源管理器申请 TIMER0–3。启用 `USE_BLE` 时，BLE 射频驱动
  占用 TIMER3，资源管理器将其标记为系统保留，Timer 和 IR 都不能覆盖。硬件 ISR
  与 `Ticker` 的 timer-service 回调只投递零等待事件，用户回调统一在 Arduino task
  中执行；硬件 Timer 由 `lastError()` 报告投递失败，`Ticker` 可查询全局 event
  drop count。
- `ChipIntelliWatchdog` 和原厂音频任务共用唯一 IWDG。普通 `begin()` 模式下，音频任务仍可喂狗。若需检测应用卡死，使用 `beginSupervised()`，默认同时检查 Arduino loop 和 SDK 音频心跳，也可指定包含应用心跳的掩码。
- `Preferences` 每个 namespace 最多 16 项且整个记录最多 240 B；它保留 NVDM
  ID `0xE0000000`–`0xEFFFFFFF`，与 IR 等 user-file 资源 ID 属于不同地址空间。
- `ChipIntelliAudio` 只能播放完整固件 `voice.bin` 中已经配置的提示音，不能读取
  任意 WAV/MP3 文件，也不会把文本实时转换为语音。
- 当前基线不提供 Wi-Fi；除 `SD` 库的 FAT16/FAT32 外，不提供通用文件系统。

### 内存报告

代码、只读数据、读写数据、BSS、栈和运行时 heap 共用一段 `0x82000`
（532480 B）host SRAM，代码在启动时从 Flash 加载到 SRAM。根据芯片厂家的确认，
链接失败时，`Sketch does not fit: CI130x SRAM overflow` 表示代码和数据放不进共享的运行 SRAM，不代表物理 Flash 写满。链接成功后，SDK 按实际 host 镜像、16 字节对齐和所选算法镜像计算双核容器大小；若超过当前配置的上限，输出 `Sketch too big` 和超出字节数，在语音资源生成之前终止。Flash 分区容量则以 `citool-cli compose` 的 4 KiB 对齐布局为准，不用 ELF 大小猜测；分区失败时保留原始错误并输出 `Sketch does not fit`。这些检查不需要连接开发板。

Arduino 保留原厂 SDK 的最终 `user_code.bin <= 0x70000`（448 KiB）硬限制；超过时
后处理立即报错，不会生成或烧录完整固件。AEC/CWSL+AEC 第二核镜像分别为
76,584/76,648 B，菜单相应收紧 host program 上限。CI1302 选择官方 CWSL 四件套时还受
2 MB Flash 排布限制，双核 `user_code.bin` 上限为 `0x39000`（233472 B）。CI1302 的 host program 上限在 CWSL 无 AEC 时为 157233 B，在 CWSL + AEC 时为 156777 B。`Voice` 自动切换学习算法时同样检查双核上限。CI1303/CI1306 的 CWSL 仍使用 `0x70000` 上限。

`citool-cli compose` 仍按 User、ASR、DNN、Voice、UserFile 五个最终 bin 的实际大小
进行 4 KiB 对齐并顺序计算 Flash 地址，但这只优化 Flash 排布，不会放宽 User 的
SRAM/加载限制以及 CI1302 CWSL 的 Flash 排布限制。Arduino CLI 报告的 program 与
dynamic memory 包含重叠的
`.data`，不能当作两块可分别用满的内存；最终以链接器和 `user_code.bin` 后处理检查
为准。

## 验证状态

easyVoice 1306 dev 的[裸板回归草图和历史实测记录](tools/tests/easyvoice_1306_dev/README.md)可用于复测。

### 其他板型与历史回归

- 原厂 SDK 示例的 138 个源文件使用 GCC 9.2.0 完整构建通过，并已验证 Arduino
  源码预构建、缓存和直接对象链接；三个变体的链接映射均不再引用
  `libci13xx_sdk.a`；
- CI1306 的 GPIO、中断、ADC、PWM、Serial、software SPI、Wire、EEPROM、ASR、
  提示音和综合冒烟等 16 个 sketch 已完成编译、链接与双镜像后处理；
- CI1302 与 CI1303 各完成 `CI13XXSmoke`、`PWMFade`、`Blink`、
  `DigitalInputPullup`、`GPIOInterrupt` 的编译、链接与后处理；
- `SD` 的 7 个示例已分配到 CI1302、CI1303、CI1306 完成编译、链接和完整固件
  后处理；实体 SD 卡的初始化、FAT16/FAT32 读写和吞吐量仍待硬件验证；
- `ChipIntelliWatchdog`、`ChipIntelliTimer`/`Ticker`、`Preferences` 与
  `ChipIntelliAudio` 已在 CI1302、CI1303、CI1306 完成单库及合并编译、链接和完整
  固件后处理；CI1303 已通过 Timer/Ticker、Watchdog 控制、EEPROM/Preferences 跨复位
  保持、音频初始化和提示音完成回调。CI1306 已验证多任务看门狗超时复位；
- `ChipIntelliCWSL/BasicLearning` 现为面向 CI1303/CI1306 的完整交互项目，
  通过中文语音完成学习、替换、删除和唤醒测试，不需要串口工具；`SerialLearning` 展示较短的提示音流程。
  旧版极简 `BasicLearning` 曾通过 CI1302 CWSL/CWSL+AEC 构建；当前完整示例
  不再适用于 CI1302 的合并 user-code/SRAM 限制。
  CI1303 CWSL 已完成实体启动和模板容量查询，自学习录音、模板持久化和识别仍待
  受控说词验证；
- `v1.0.0` Boards Manager 发布包已在隔离 Arduino CLI 环境完成安装；CI1306 的
  16 个安装后示例以及 CI1302/CI1303 的综合冒烟示例均编译通过，共 18/18；
- CI1302、CI1303 与 CI1306 已在隔离 Arduino CLI 环境验证资源准备、完整编译、
  `compose` 和 `inspect`；CI1303 已使用 `citool-cli` 完成实体板上传、固件 CRC、
  Standard/CWSL SDK 启动、UART0、音频提示回调和 I2C/SSD1306 运行验证；CI1306
  已完成 Windows 下 Wire/I2C 与 U8g2/SSD1306 回归及 easyVoice 1306 Dev 受控说词识别。
  CI1302 的受控说词识别仍待验证。macOS Apple Silicon 的内部晶振 Standard 构建
  还通过了 CH343 上传、双核启动以及 voice ID 1/2/3 顺序播放。

详细环境、步骤与已知工具链问题见 [package/VALIDATION.md](package/VALIDATION.md)。

## 问题反馈

提交问题前请先搜索已有 [Issues](https://github.com/coloz/arduino-ci130x/issues)。
新问题请至少包含：

- 平台版本和 Arduino IDE / CLI 版本；
- 芯片、开发板和完整 FQBN；
- 使用的 SDK 与算法 profile；
- 可复现的最小 sketch；
- 完整编译、后处理或上传日志；
- 如涉及上传，开发板当前完整固件和 User 分区布局。

## 参与贡献

欢迎提交 Issue 和 Pull Request。涉及 API、variant、库或构建流程的修改应：

1. 保持原厂 SDK 启动、双核和语音任务边界；
2. 为受影响的芯片 profile 提供最小示例或回归 sketch；
3. 完成编译、链接和 `user_code.bin` 后处理验证；
4. 同步更新 README、库说明和 Boards Manager 元数据；
5. 明确区分编译验证、实体板验证和量产验证。

## 许可证

Arduino 兼容 core 中继承的代码按 LGPL-2.1 或更高版本提供。
启英泰伦 SDK、算法库、第二核镜像、编译器和 Windows 工具仍受各自许可与再分发条款约束。

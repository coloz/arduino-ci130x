# SD for CI13XX

本库为 CI1302、CI1303 和 CI1306 提供 Arduino 标准 `SD`/`File` API，支持
SD、SDHC 卡上的 FAT16/FAT32 文件系统。文件系统和上层 API 基于 Arduino 官方
[SD 1.3.0](https://github.com/arduino-libraries/SD/tree/32f14bd592b4af168a5bf165cccdf63b13031d96)，
底层通过本平台的 GPIO software SPI 访问存储卡。

CI130X SDK ALG V2.7.14 的播放器代码预留了 `AUDIO_PLAY_USE_SD_CARD`、`ff.h`
和 `f_open()` 等调用点，但公开 SDK 包没有附带 FatFs、磁盘 I/O 层或可供用户
复用的 SDIO 控制器。本库因此不启用该不完整路径，也不复用承载启动、模型和
用户数据的片内 `QSPI0`。

## 接线

默认接线由所选板卡决定。easyVoice 1306 dev 使用板上标注的 SPI 引脚。

| SD 模块 | Arduino 引脚 | easyVoice 1306 dev | 其他 CI13XX 板卡 |
| --- | --- | --- | --- |
| CLK / SCK | `SCK` | PD0 | PA5 |
| DO / MISO | `MISO` | PA7 | PA2 |
| DI / MOSI | `MOSI` | PD1 | PA4 |
| CS | `SS` | PB0 | PA3 |
| VCC | 3.3 V | 3.3 V | 3.3 V |
| GND | GND | GND | GND |

只可使用 3.3 V 信号。没有电平转换的 5 V SD 模块可能损坏芯片。PA4 也是复位
阶段的 `PG_EN` 检测脚，外设在 CI13XX 复位时不得主动驱动该引脚。

## 用法

```cpp
#include <SD.h>

void setup() {
  Serial.begin(115200);
  if (!SD.begin(SS)) {
    Serial.println("SD init failed");
    return;
  }

  File file = SD.open("hello.txt", FILE_WRITE);
  if (file) {
    file.println("hello CI130X");
    file.close();
    if (file.getWriteError()) Serial.println("SD write failed");
  }

  // Close the volume and release the software-SPI resource and all SD pins.
  SD.end();
}

void loop() {}
```

自定义 GPIO software SPI 接线可直接传入四个引脚，参数顺序为
`SCK, MISO, MOSI, CS`：

```cpp
if (!SD.begin(PA5, PA2, PA3, PA6)) {
  Serial.print("SD init failed, code=");
  Serial.print(SD.cardErrorCode(), HEX);
  Serial.print(", data=");
  Serial.println(SD.cardErrorData(), HEX);
}
```

`SD.begin()` 失败后可立即读取 `SD.cardErrorCode()` 和 `SD.cardErrorData()`。
释放引脚和总线会保留卡层诊断，下一次卡初始化会重置它们。

- `0x01` 表示 CMD0 超时，常见于无卡、接线错误或供电异常。MISO 上拉时无卡通常读到
  `0xFF`，悬空时读数不固定，不能只凭该字节判断是否插卡。
- `0x17` 表示 SPI 初始化失败，应检查引脚和总线占用。此时数据为 `0`。
- 错误码为 `0` 时，卡层没有报告错误。若挂载失败，请检查 FAT 分区和根目录。

支持 `SD.begin()`、`open()`、`exists()`、`mkdir()`、`remove()`、`rmdir()`，以及
`File` 的读写、定位、目录遍历和 `Print` API。`SD.begin(clock, cs)` 可请求运行
时钟，但 CI13XX software SPI 会把高于 4 MHz 的值限制为 4 MHz。块数据使用
SPI 整缓冲区热路径，并默认每 64 字节协作式让出一次 CPU，使 ASR/音频任务可在
长块读写期间继续调度。

## 限制

- 仅支持 FAT16/FAT32 和 8.3 短文件名。每级名称最多 8 字符，可选扩展名为
  1 到 3 字符。空路径、末尾裸点、冒号、非法字符和超长名称会使整个操作失败。
  路径末尾的 `/` 表示目录，`remove("file.txt/")` 不会删除普通文件。
- GPIO software SPI 无 DMA，吞吐量显著低于硬件 SPI/SDIO。
- 默认 PA2/PA3 在 CI1302/CI1303 上也用于 `Wire`/`Serial1`，不能同时使用。
- 除 easyVoice 1306 dev 外，默认四根 SPI 信号位于 IIS 引脚组。若更改原厂 SDK profile 启用相应 IIS
  输入/输出，需要先解决引脚冲突。
- `SD`/`File` 操作使用文件系统互斥锁串行化，SPI transaction 使用独立的总线
  互斥锁；多个 FreeRTOS task 可以安全调用这些 API，但同一个 `File` 对象仍不应
  在一个 task 关闭的同时被另一个 task 使用。
- 换卡前先对每个文件调用 `close()` 并检查 `getWriteError()`。若要在写失败后
  保留重试机会，可先调用 `flush()` 并检查错误。`SD.end()` 和再次 `SD.begin()`
  都会使旧文件句柄失效并丢弃未同步的缓存，避免将旧数据写入新卡。旧句柄仍需
  调用 `close()` 释放内存。`SD.end()` 会释放 software SPI 和 SD 引脚。
- 底层只有一份扇区缓存，同一时间只支持一个挂载卷。使用独立的 `SdVolume`
  前请先调用 `SD.end()`，避免在 `SD` 使用期间重新初始化底层卷。

`CardInfo` 示例可用于区分接线、卡初始化和 FAT 分区问题，其余示例展示常用的
文件与目录操作。

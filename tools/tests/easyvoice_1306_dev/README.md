# easyVoice 1306 Dev 裸板回归

仅适用于 `chipintelli:ci13xx:easyvoice_1306_dev` 的默认单模拟麦克风、未启用 BLE 的配置。断开排针上的全部器件、负载和跳线，保留 USB、板载麦克风及扬声器。草图会驱动多个输出引脚，请勿在接有外设的板上运行。测试不使用 PC4/A0，不触碰晶振或 USB 串口引脚的复用配置。

分别打开每个目录中同名的 `.ino`，编译并烧录完整固件。打开 115200 8N1 串口监视器，复位后观察。重复验证请再次复位，日志重播不算新的一轮。

| 草图 | 预期 | 覆盖范围 |
| --- | --- | --- |
| [BoardIO](BoardIO/BoardIO.ino) | `EVPER END pass=30 fail=0` | 时钟、延时、PD4、16 个 GPIO、6 路 PWM、浮空 ADC、UART 内环、空 I²C、软件 SPI、资源冲突、3 路硬件定时器和 3 组 GPIO 中断。每 6 秒重播 |
| [ParallelTimers](ParallelTimers/ParallelTimers.ino) | `TIMER PASS` | 4 路硬件计数和 1 路 Ticker。每行依次列出 TIMER0～3 和 Ticker 的实测次数与期望次数。正反序、改周期、停止和释放、重启、单次触发 |
| [PeripheralChecks](PeripheralChecks/PeripheralChecks.ino) | `EVADD END pass=17 fail=0` | Servo、tone、脉宽、移位、SD 无卡、NEC 与红外引脚内部激励。SD 两次超时需约 4 秒。每 8 秒或收到 `?` 时重播 |

裸板回读不能验证 LED 可见亮度、舵机动作、红外光路、外部总线传输、SD 文件读写及电气精度。测试结束后请烧回实际应用。实测结果和语音相关验证见[历史实测报告（测试时的开发版编号为 1.2.2）](https://github.com/coloz/arduino-ci130x/blob/32ae742aac905039dca1f7477822338da381d76d/docs/easyvoice-1306-1.2.2-validation.md)。

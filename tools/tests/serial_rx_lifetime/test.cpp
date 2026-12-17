#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define SERIAL0_RX_BUFFER_SIZE 8
#define SERIAL1_RX_BUFFER_SIZE 16
#define SERIAL2_RX_BUFFER_SIZE 32
class Print {
public:
    virtual size_t write(uint8_t) = 0;
    virtual size_t write(const uint8_t *, size_t) = 0;
};
class Stream : public Print {
public:
    virtual int available() = 0;
    virtual int read() = 0;
    virtual int peek() = 0;
    virtual void flush() = 0;
    virtual bool waitForData(unsigned long) = 0;
};
#include "Arduino.h"
#include "HardwareSerial.h"

enum class PeripheralOwner { Serial0, Serial1, Serial2 };
enum class PeripheralResource { Uart0, Uart1, Uart2, Dma1 };
struct {
    bool busy = false;
    bool claim(...) { return !busy; }
    bool claimResource(...) { return true; }
    void release(...) {}
    void releaseResource(...) {}
} PeripheralManager;
enum { TX, RX, TX1, RX1, TX2, RX2, INPUT, DMA_IRQn, HAL_GDMA_BASE };
using TaskHandle_t = void*;
using TickType_t = uint32_t;
using BaseType_t = int;
enum { pdFALSE, pdTRUE, taskSCHEDULER_RUNNING };
constexpr unsigned portTICK_PERIOD_MS = 1;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;
TaskHandle_t xTaskGetCurrentTaskHandle() { return nullptr; }
int xTaskGetSchedulerState() { return 0; }
uint32_t millis() { static uint32_t now; return now++; }

// Dispatch a competing task only at a critical-section boundary.
using Hook = void (*)();
Hook beforeEnter, afterExit, afterIrqDisable;
bool inCritical;
void runOnce(Hook &hook) {
    Hook callback = hook;
    hook = nullptr;
    if (callback) callback();
}
void taskENTER_CRITICAL() {
    CHECK(!inCritical);
    runOnce(beforeEnter);
    inCritical = true;
}
void taskEXIT_CRITICAL() {
    CHECK(inCritical);
    inCritical = false;
    runOnce(afterExit);
}

using UART_BaudRate = unsigned long;
using UART_WordLength = int;
using UART_Parity = int;
using UART_StopBits = int;
enum { UART0_IRQn, UART1_IRQn, UART2_IRQn, UART_Byte, UART_AllInt,
       UART_RXInt, UART_RXTimeoutInt, UART_FramingErrorInt, UART_ParityErrorInt,
       UART_BreakErrorInt, UART_OverrunErrorInt, UART_TXInt, UART_TXFE,
       UART_RXFE, UART_TXFF, UART_FIFOLevel1, UART_FIFOLevel1_8, UART_RXE,
       UART_TXE, UART_NCED, UART_WordLength_5b, UART_WordLength_6b,
       UART_WordLength_7b, UART_WordLength_8b, UART_StopBits_1,
       UART_StopBits_1_5, UART_StopBits_2, UART_Parity_No, UART_Parity_Odd,
       UART_Parity_Even, UART0FIFO_BASE, UART1FIFO_BASE, UART2FIFO_BASE };
enum { UART_FramingError, UART_ParityError, UART_BreakError, UART_OverrunError };
enum { DISABLE, ENABLE, UART_TXDMA };
struct UART_TypeDef { uint32_t UARTRdDR, UARTDMACR; bool pending; } ports[3];
UART_TypeDef *UART0 = &ports[0], *UART1 = &ports[1], *UART2 = &ports[2];
bool irqEnabled[3], blockTx;
void serviceRx(unsigned n);
void eclic_irq_disable(unsigned n) {
    CHECK(!inCritical);
    if (irqEnabled[n] && ports[n].pending) serviceRx(n);
    irqEnabled[n] = false;
    runOnce(afterIrqDisable);
}
void eclic_irq_enable(unsigned n) { if (n < 3) irqEnabled[n] = true; }
bool UART_FLAGSTAT(UART_TypeDef *uart, int flag) {
    if (flag != UART_RXFE) return flag == UART_TXFE && !blockTx;
    bool empty = !uart->pending;
    uart->pending = false;
    return empty;
}
bool UART_MaskIntState(...) { return false; }
using DMACChannelx = int;
using DMAC_Peripherals = int;
using dma_callback_func_ptr_t = void (*)();
extern "C" void set_dma_int_callback(DMACChannelx, dma_callback_func_ptr_t) {}
enum { DMACChannel1, DMAC_Peripherals_UART0_TX, DMAC_Peripherals_UART1_TX,
       DMAC_Peripherals_UART2_TX, DMAC_AHBMaster1, LittleENDIANMODE,
       DMAC_ACCESS_USERMODE, NONBUFFERABLE, NONCACHEABLE, INCREMENT, NOINCREMENT,
       TRANSFERWIDTH_8b, BURSTSIZE1, CHANNELINTMASK_ITC, CHANNELINTMASK_IE, M2P_DMA };

#define STUB(name) void name(...) {}
STUB(pinModeOwned) STUB(detachInterrupt) STUB(eclic_clear_pending) STUB(delay)
STUB(ulTaskNotifyTake)
STUB(xTaskNotifyGive) STUB(vTaskNotifyGiveFromISR) STUB(portYIELD_FROM_ISR)
STUB(chipintelli_arduino_wake_from_isr) STUB(scu_set_device_gate)
STUB(UARTInterruptConfig) STUB(UART_EN) STUB(UART_IntMaskConfig) STUB(UART_IntClear)
STUB(UART_FIFOClear) STUB(UART_TXFIFOByteWordConfig) STUB(UART_LCRConfig)
STUB(UART_RXFIFOConfig) STUB(UART_TXFIFOConfig) STUB(UART_TimeoutConfig)
STUB(UART_CRConfig) STUB(UART_TXDATAConfig) STUB(UART_DMAByteWordConfig)
STUB(UART_TXRXDMAConfig) STUB(DMAC_ChannelHalt) STUB(DMAC_ChannelDisable)
STUB(DMAC_IntTCClear) STUB(DMAC_IntErrorClear) STUB(DMAC_ChannelPowerDown)
STUB(DMAC_Config) STUB(DMAC_EN) STUB(DMAC_ChannelSoureAddr) STUB(DMAC_ChannelDestAddr)
STUB(DMAC_ChannelLLI) STUB(DMAC_ChannelProtectionConfig) STUB(DMAC_ChannelTCInt)
STUB(DMAC_ChannelSourceConfig) STUB(DMAC_ChannelDestConfig) STUB(DMAC_ChannelTransferSize)
STUB(DMAC_ChannelInterruptMask) STUB(DMAC_ChannelConfig) STUB(DMAC_ChannelLock)
STUB(DMAC_ChannelEnable)

#include "HardwareSerial.cpp"

void serviceRx(unsigned n) {
    CHECK(irqEnabled[n]);
    void (*vectors[])() = {UART0_IRQHandler, UART1_IRQHandler, UART2_IRQHandler};
    vectors[n]();
    CHECK(!ports[n].pending);
}

void receive(HardwareSerial &port, uint8_t data) {
    unsigned n = port.uartNumber();
    ports[n].UARTRdDR = data;
    ports[n].pending = true;
    serviceRx(n);
}

void exercise(HardwareSerial &port, unsigned capacity) {
    uint8_t borrowed[4] = {};
    CHECK(port.setRxBuffer(borrowed, sizeof(borrowed)));
    CHECK(!port.setRxBuffer(borrowed, 3));
    CHECK(port.lastError() == HardwareSerialStartError::UnsupportedConfig && !inCritical);
    port.begin();
    receive(port, 0x55);
    CHECK(borrowed[0] == 0x55);
    port.begin(9600);  // Reconfigure without returning the caller's storage.
    receive(port, 0x66);
    CHECK(borrowed[0] == 0x66 && port.read() == 0x66);
    port.begin(123);
    CHECK(port && port.lastError() == HardwareSerialStartError::UnsupportedBaud);
    port.begin(9600, 0);
    CHECK(port && port.lastError() == HardwareSerialStartError::UnsupportedConfig);
    CHECK(!port.setRxBuffer(nullptr, 0));
    // One final IRQ can still run immediately before the interrupt is masked.
    ports[port.uartNumber()].UARTRdDR = 0x77;
    ports[port.uartNumber()].pending = true;
    port.end();
    CHECK(!port && !irqEnabled[port.uartNumber()]);
    CHECK(borrowed[1] == 0x77);
    memset(borrowed, 0xA5, sizeof(borrowed));
    port.begin();
    receive(port, 1);
    CHECK(borrowed[0] == 0xA5);
    CHECK(port.read() == 1);
    // Fill the default ring, overflow once, then read across the wrap.
    receive(port, 2);
    CHECK(port.read() == 2);
    for (unsigned i = 0; i < capacity; ++i) receive(port, i);
    CHECK(port.errorCounts().bufferOverflow == 1);
    uint8_t result[32];
    CHECK(port.readAvailable(result, sizeof(result)) == capacity - 1);
    for (unsigned i = 0; i < capacity - 1; ++i) CHECK(result[i] == i);
    for (uint8_t b : borrowed) CHECK(b == 0xA5);
    port.end();

    CHECK(port.setRxBuffer(borrowed, sizeof(borrowed)));
    port.end();  // Cancel a pending buffer before the first begin().
    port.begin();
    receive(port, 3);
    CHECK(borrowed[0] == 0xA5 && port.read() == 3);
    port.end();

    CHECK(port.setRxBuffer(borrowed, sizeof(borrowed)));
    PeripheralManager.busy = true;
    port.begin();
    CHECK(!port && port.lastError() == HardwareSerialStartError::ResourceBusy);
    port.end();
    CHECK(port.lastError() == HardwareSerialStartError::ResourceBusy);
    PeripheralManager.busy = false;
    port.begin();
    receive(port, 4);
    CHECK(borrowed[0] == 0xA5 && port.read() == 4);
    port.end();

    // A failed reconfiguration can be retried without an explicit end().
    CHECK(port.setRxBuffer(borrowed, sizeof(borrowed)));
    port.begin();
    PeripheralManager.busy = true;
    port.begin(9600);
    CHECK(!port && port.lastError() == HardwareSerialStartError::ResourceBusy);
    PeripheralManager.busy = false;
    port.begin(9600);
    receive(port, 0x44);
    CHECK(borrowed[0] == 0x44 && port.read() == 0x44);
    blockTx = true;
    port.end();
    CHECK(port.lastError() == HardwareSerialStartError::Timeout);
    blockTx = false;
    port.begin();
    receive(port, 5);
    CHECK(borrowed[0] == 0x44 && port.read() == 5);
    port.end();
}

void testBufferHandoff() {
    static uint8_t next[SERIAL1_RX_BUFFER_SIZE];
    Serial1.begin();
    afterIrqDisable = [] {
        beforeEnter = [] { CHECK(Serial1); };
        afterExit = [] {
            CHECK(!Serial1);
            CHECK(Serial1.setRxBuffer(next, 4));
        };
    };
    Serial1.end();
    CHECK(!afterIrqDisable && !beforeEnter && !afterExit);
    Serial1.begin();
    for (uint8_t b = 1; b <= 4; ++b) receive(Serial1, b);
    CHECK(next[0] == 1 && next[2] == 3 && next[3] == 0);
    CHECK(Serial1.available() == 3 && Serial1.peek() == 1);

    // A close that wins before peek() must prevent access to the old ring.
    beforeEnter = [] { Serial1.end(); };
    CHECK(Serial1.peek() == -1 && !Serial1);

    // Check the started state inside the buffer publication lock.
    beforeEnter = [] { Serial1.begin(); };
    CHECK(!Serial1.setRxBuffer(next, 4));
    CHECK(Serial1.lastError() == HardwareSerialStartError::Busy);
    receive(Serial1, 5);
    CHECK(Serial1.read() == 5 && next[0] == 1);
    Serial1.end();
    CHECK(!inCritical && !beforeEnter && !afterExit);
}

int main() {
    exercise(Serial, SERIAL0_RX_BUFFER_SIZE);
    exercise(Serial1, SERIAL1_RX_BUFFER_SIZE);
    exercise(Serial2, SERIAL2_RX_BUFFER_SIZE);
    testBufferHandoff();
    puts("HardwareSerial RX buffer lifetime passed");
    return 0;
}

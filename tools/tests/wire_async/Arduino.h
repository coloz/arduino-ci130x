#pragma once

#include <stddef.h>
#include <stdint.h>

class Print {
 public:
  virtual size_t write(uint8_t) = 0;
  virtual size_t write(const uint8_t *, size_t) = 0;
  virtual void flush() = 0;
  void setWriteError() {}
};
class Stream : public Print {
 public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() = 0;
};

// Single-threaded scheduler. The test delivers IRQs, timer expirations and
// queued callbacks separately so all interleavings are deterministic.
using TickType_t = uint32_t;
using BaseType_t = int;
using TaskHandle_t = void *;
using TimerHandle_t = void *;
enum { pdFALSE = 0, pdTRUE = 1, pdPASS = 1, portTICK_PERIOD_MS = 1,
       taskSCHEDULER_RUNNING = 1 };
static unsigned criticalDepth;
static void exitCritical();
#define taskENTER_CRITICAL() (++criticalDepth)
#define taskEXIT_CRITICAL() exitCritical()
static int xTaskGetSchedulerState() { return taskSCHEDULER_RUNNING; }
static TaskHandle_t xTaskGetCurrentTaskHandle() { return &criticalDepth; }
static void ulTaskNotifyTake(bool, TickType_t wait);
static void vTaskNotifyGiveFromISR(TaskHandle_t, BaseType_t *) {}
static void portYIELD_FROM_ISR(BaseType_t) {}
static uint32_t micros() { static uint32_t now; return ++now; }
static bool timerQueueFull;
static unsigned timerCreates, timerChanges;
static void (*duringTimerCreation)();
static void (*duringTimerSetup)();
static TimerHandle_t xTimerCreate(const char *, TickType_t, int, void *,
                                  void (*)(TimerHandle_t)) {
  ++timerCreates;
  if (duringTimerCreation) duringTimerCreation();
  return &timerQueueFull;
}
static int xTimerChangePeriod(TimerHandle_t, TickType_t, int) {
  ++timerChanges;
  if (duringTimerSetup) duringTimerSetup();
  return !timerQueueFull;
}
static int xTimerStop(TimerHandle_t, int) { return pdPASS; }
static int xTimerStopFromISR(TimerHandle_t, BaseType_t *) { return pdPASS; }

struct Event {
  void (*callback)(void *, uint32_t);
  void *context;
  uint32_t generation;
  void run() const { callback(context, generation); }
};
static Event queued;
static bool eventQueueFull;
static bool chipintelli_arduino_post_event(void (*callback)(void *, uint32_t),
                                          void *context, uint32_t generation) {
  if (eventQueueFull) return false;
  queued = {callback, context, generation};
  return true;
}
#define chipintelli_arduino_post_event_from_isr chipintelli_arduino_post_event

static uint32_t iicRegisters[16];
#define IIC0 reinterpret_cast<uintptr_t>(iicRegisters)
using IIC_SendStateType = int;
using IIC_AckType = int;
enum { SDA, SCL, IIC0_IRQn, INPUT, OUTPUT_OPEN_DRAIN, LOW, HIGH,
       IIC_SENDSTATE_STOP, IIC_ACKTYPE_NACK };
enum class PeripheralOwner { Wire };
enum class PeripheralResource { Iic0 };
static struct {
  bool claim(...) { return true; }
  void release(...) {}
} PeripheralManager;
static bool pinModeOwned(...) { return true; }
static void detachInterrupt(int) {}
static void digitalWrite(int, int) {}
static int digitalRead(int) { return HIGH; }
static void (*duringRecovery)();
static void delayMicroseconds(int) { if (duringRecovery) duringRecovery(); }
static void eclic_irq_disable(int) {}
static void eclic_irq_enable(int) {}
static void eclic_clear_pending(int) {}
#define scu_set_device_gate(...) ((void)0)
#define dpmu_set_adio_reuse(...) ((void)0)
#define dpmu_set_io_open_drain(...) ((void)0)
#define dpmu_set_io_pull(...) ((void)0)
#define dpmu_set_io_direction(...) ((void)0)
#define dpmu_set_io_reuse(...) ((void)0)
#define iic_interrupt_init(...) ((void)0)
#define iic_slave_interrupt_recv(...) ((void)0)
#define iic_slave_interrupt_send(...) ((void)0)

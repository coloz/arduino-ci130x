#include <stdio.h>
#include <stdlib.h>

// Include the complete driver to exercise its real interrupt state machine.
#include "Wire.cpp"

#define CHECK(expr) do { if (!(expr)) { \
  printf("Wire test failed at line %d: %s\n", __LINE__, #expr); exit(1); \
} } while (false)

static uint8_t first, second;
static unsigned calls;
static bool checkDelivery;

static void exitCritical() {
  CHECK(criticalDepth > 0);
  // At this boundary another task can acquire the bus and overwrite _rxBuffer.
  if (--criticalDepth == 0 && checkDelivery && !Wire.transferBusy()) {
    CHECK(first == 0x5a);
  }
}

static void irq(uint32_t flags, uint8_t data = 0) {
  registers()->interruptStatus = flags;
  registers()->receiveData = data;
  CHECK(chipintelli_wire_master_irq());
}

static void receive(uint8_t data) {
  irq(kInterruptTxReady);
  irq(kInterruptRxReady, data);
  irq(kInterruptStop);
}

static void ulTaskNotifyTake(bool, TickType_t wait) {
  if (wait) receive(0x37);  // synchronous requestFrom()
}

static void done(uint8_t status, size_t count, void *context) {
  CHECK(criticalDepth == 0 && !Wire.transferBusy());
  CHECK(status == 0 && count == 1);
  CHECK(context == &first ? first == 0x5a : context == &second && second == 0x42);
  ++calls;
}

static bool start(uint8_t &out, TwoWire::TransferCallback callback = done) {
  return Wire.transferAsync(0x23, nullptr, 0, &out, 1, true, callback, &out);
}

static void rejectedWhileBusy(bool afterIrq) {
  first = 0xa1;
  second = 0xb2;
  calls = 0;
  CHECK(start(first));
  if (afterIrq) receive(0x5a);
  CHECK(!start(second) && Wire.lastError() == 6);
  CHECK(!Wire.transferAsync(0x80, nullptr, 0, &second, 1, true, done));
  CHECK(!Wire.transferAsync(0x23, nullptr, 0, nullptr, 1, true, done));
  CHECK(Wire.transferBusy() && calls == 0);
  if (!afterIrq) receive(0x5a);
  CHECK(first == 0xa1 && second == 0xb2 && Wire.transferBusy());
  checkDelivery = true;
  queued.run();
  checkDelivery = false;
  CHECK(calls == 1 && first == 0x5a && second == 0xb2);
}

static void chain(uint8_t status, size_t count, void *context) {
  done(status, count, context);
  CHECK(start(second));
}

static void timedOut(uint8_t status, size_t count, void *) {
  CHECK(status == 5 && count == 0 && !Wire.transferBusy());
  ++calls;
}

static void preemptSubmitter() {
  CHECK(!criticalDepth && Wire.transferBusy());
  CHECK(!start(second) && Wire.lastError() == 6);
}

static void cancelDuringRecovery() {
  duringRecovery = nullptr;
  CHECK(!criticalDepth && Wire.cancelTransfer());
  CHECK(Wire.transferBusy() && !start(second) && Wire.lastError() == 6);
}

static void dropEvent(bool timeout) {
  first = second = 0;
  calls = 0;
  uint32_t drops = Wire.callbackDrops();
  CHECK(start(first));
  eventQueueFull = true;
  if (timeout) Wire.handleMasterTimeout();
  else receive(0x5a);
  eventQueueFull = false;
  CHECK(!Wire.transferBusy() && Wire.lastError() == 9);
  CHECK(Wire.callbackDrops() == drops + 1 && !calls && !first);
  CHECK(start(second));
  receive(0x42);
  queued.run();
  CHECK(calls == 1 && second == 0x42 && !first);
}

int main() {
  CHECK(Wire.begin());
  // A second submitter cannot allocate or reschedule the first timer.
  duringTimerCreation = preemptSubmitter;
  duringTimerSetup = preemptSubmitter;
  CHECK(start(first));
  CHECK(timerCreates == 1 && timerChanges == 1);
  duringTimerCreation = duringTimerSetup = nullptr;
  receive(0x5a);
  queued.run();
  CHECK(calls == 1 && first == 0x5a && !second);

  // A one-shot timer can expire while the submitting task is descheduled.
  duringTimerSetup = [] { Wire.handleMasterTimeout(); };
  registers()->command = 0;
  CHECK(!start(second) && Wire.lastError() == 5 && Wire.getWireTimeoutFlag());
  CHECK(!Wire.transferBusy() && registers()->command == 0 && calls == 1);
  duringTimerSetup = nullptr;
  Wire.clearWireTimeoutFlag();
  rejectedWhileBusy(false);
  rejectedWhileBusy(true);

  calls = 0;
  first = second = 0;
  CHECK(start(first, chain));
  receive(0x5a);
  queued.run();
  CHECK(Wire.transferBusy() && calls == 1);
  receive(0x42);
  queued.run();
  CHECK(calls == 2);

  // Cancelling after STOP must invalidate the queued event, even if a newer
  // generation has already reached its own callback.
  first = second = 0;
  calls = 0;
  CHECK(start(first));
  receive(0x5a);
  Event stale = queued;
  CHECK(Wire.cancelTransfer());
  CHECK(start(second));
  receive(0x42);
  stale.run();
  CHECK(Wire.transferBusy() && !calls && !first && !second);
  queued.run();
  CHECK(calls == 1 && second == 0x42 && !first);

  timerQueueFull = true;
  CHECK(!start(first) && Wire.lastError() == 9 && !Wire.transferBusy());
  timerQueueFull = false;
  CHECK(start(first));
  CHECK(Wire.cancelTransfer() && !Wire.transferBusy());
  uint32_t recoveries = Wire.recoveryCount();
  CHECK(start(first, timedOut));
  Wire.handleMasterTimeout();
  CHECK(!start(second));
  queued.run();
  CHECK(calls == 2 && Wire.recoveryCount() == recoveries + 1 && !first);
  CHECK(Wire.requestFrom(0x23, 1) == 1 && Wire.read() == 0x37);
  CHECK(!first && second == 0x42 && !Wire.transferBusy());

  CHECK(start(first, timedOut));
  Wire.handleMasterTimeout();
  duringRecovery = cancelDuringRecovery;
  queued.run();
  CHECK(!duringRecovery && !Wire.transferBusy() && calls == 2 && !first);
  dropEvent(false);
  dropEvent(true);
  Wire.end();
  puts("Wire async regression checks passed");
  return 0;
}

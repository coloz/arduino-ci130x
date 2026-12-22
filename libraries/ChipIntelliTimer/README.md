# ChipIntelliTimer

This library provides two timing APIs for CI1302, CI1303 and CI1306:

- `ChipIntelliTimer` drives TIMER0 through TIMER3. Its ISR clears the timer
  and posts the user callback to the Arduino event dispatcher. Profiles
  with `USE_BLE` enabled reserve TIMER3 for the BLE stack.
- `Ticker` (also available as `ChipIntelliTicker`) uses a FreeRTOS software
  timer. Its timer-service hook only posts to the same dispatcher and does not
  consume a hardware timer.

## Hardware timer

```cpp
#include <ChipIntelliTimer.h>

ChipIntelliTimer timer;
volatile bool elapsed = false;

void onTimer() {
  elapsed = true;
}

void setup() {
  timer.begin(100000, onTimer);  // 100 ms, repeating, automatic channel
}
```

`begin(periodMicros, callback, repeat)` automatically selects a free timer from
TIMER0 through TIMER3. Use `begin(timerNumber, periodMicros, callback, repeat)`
to request one of those timers explicitly. With BLE enabled, the SDK
uses TIMER3 as the RF time base, so an
explicit TIMER3 request returns `false` with `Error::ResourceBusy`. Other calls
return `false` if the period is invalid or the resource is already owned by
infrared or another timer object. Callback-with-argument overloads are also
provided.

`start()`, `stop()`, `restart()`, `setPeriod()`, `end()`, `running()`,
`timerNumber()` and `lastError()` are available. `end()` disables the interrupt
and releases the timer resource.

Hardware timer user callbacks execute in Arduino task context, not in the
interrupt. `Serial` and normal task APIs are therefore allowed, although a
callback must remain bounded because it shares the Arduino dispatcher. The
timer's own `begin()`, `end()`, `start()`, `stop()`, `restart()` and
`setPeriod()` methods are task-only: an ISR call is rejected with
`Error::InterruptContext`. Do not destroy a timer object from its callback.
Concurrent task control of the same object is rejected with `Error::Busy`.
If the fixed dispatcher is full, `lastError()` reports `Error::QueueFull` and
the global `chipintelli_arduino_event_dropped()` counter is incremented.
The machine timer used for the FreeRTOS scheduler and Arduino `millis()` is
separate. Channels 0 and 1 share a hardware reset line, as do 2 and 3.
The library configures only the selected channel so its partner keeps counting.

The library calculates the hardware divider from the runtime APB clock and
uses the smallest divider that fits the requested interval in the 32-bit
counter. The effective interval is rounded to the nearest hardware clock
tick. The period is calculated from the APB clock when `begin()` or
`setPeriod()` runs; a future low-power mode that changes APB frequency must
stop and reconfigure active timers.

## Ticker

```cpp
#include <Ticker.h>

Ticker ticker;

void poll() {}

void setup() {
  ticker.attach_ms(250, poll);
}
```

`attach()` and `once()` accept seconds; `attach_ms()` and `once_ms()` accept
milliseconds. `detach()`, `active()` and `lastError()` are also provided, with
no-argument and `void *` callback forms. At most eight Ticker objects can be
scheduled simultaneously.

Ticker uses the SDK's FreeRTOS software-timer service. The configured kernel
tick rate is 500 Hz, so intervals have 2 ms resolution and are rounded up to
the next tick. The timer-service task only posts a zero-wait event; the user
callback runs later in Arduino task context and cannot delay SDK software
timers. Keep it bounded because it shares the Arduino dispatcher. Create and
control Tickers from `setup()`, `loop()`, or another task, not from an ISR;
ISR calls fail safely with `Ticker::Error::InterruptContext`.
Calling `detach()` or attaching a new interval from the Ticker callback is
supported. Do not destroy the `Ticker` object from its callback. If the SDK's
five-entry timer command queue is temporarily full, `lastError()` reports
`Ticker::Error::QueueFull`; callbacks remain disabled and a later `detach()` or
attach call from a task safely retries the pending cleanup. Each FreeRTOS
timer-queue operation waits at most 100 ms for queue space. Concurrent control
of the same object is rejected with `Ticker::Error::Busy`.

See the `HardwareTimer` and `Ticker` examples; both diagnostic serial ports are
initialized at 115200 baud.

// Run on a bare easyVoice 1306 Dev with the default non-BLE profile.
// Serial monitor 115200. No wiring required. Each phase uses the Arduino
// dispatcher so long blocking work in loop() would invalidate the test.
#include <Arduino.h>
#include <ChipIntelliTimer.h>
#include <Ticker.h>

#if !defined(ARDUINO_EASYVOICE_1306_DEV) || (defined(USE_BLE) && USE_BLE)
#error Select easyVoice 1306 Dev with BLE disabled for this four-channel test.
#endif

static ChipIntelliTimer timers[4];
static Ticker ticker;
static uint32_t count[5];
static unsigned phase;
static unsigned long started;
static bool success = true;

static void increment(void *data) {
  ++*static_cast<uint32_t *>(data);
}

static void startPhase() {
  for (unsigned i = 0; i < 5; ++i) count[i] = 0;
  if (phase == 0 || phase == 1 || phase == 5) {
    for (unsigned i = 0; i < 4; ++i) {
      unsigned n = phase == 1 ? 3 - i : i;
      if (!timers[n].begin((uint8_t)n, 10000UL, increment, &count[n], phase != 5)) {
        Serial.print("begin failed "); Serial.println(n);
        success = false;
      }
    }
  } else if (phase == 2) {
    if (!timers[1].setPeriod(20000) || !timers[3].setPeriod(20000)) success = false;
  } else if (phase == 3) {
    timers[0].stop();
    if (!timers[0].setPeriod(20000) || timers[0].running()) success = false;
    timers[2].end();
  } else if (phase == 4) {
    if (!timers[0].restart() ||
        !timers[2].begin(2, 10000UL, increment, &count[2], true)) success = false;
  }
  if (!ticker.attach_ms(25, increment, &count[4])) success = false;
  started = millis();
}

void setup() {
  Serial.begin(115200);
  delay(1600);
  Serial.println("TIMER START");
  startPhase();
}

void loop() {
  if (phase == 6 || millis() - started < 500) return;
  unsigned long elapsed = millis() - started;
  ticker.detach();
  Serial.print("phase "); Serial.print(phase);
  for (unsigned i = 0; i < 5; ++i) {
    unsigned period = i == 4 ? 25 : (phase >= 2 && (i == 1 || i == 3 ||
                      (phase == 4 && i == 0)) ? 20 : 10);
    bool stopped = phase == 3 && (i == 0 || i == 2);
    unsigned expected = stopped ? 0 : (phase == 5 && i < 4 ? 1 : elapsed / period);
    unsigned tolerance = expected <= 1 ? 0 : 2;
    if (count[i] > expected + tolerance || count[i] + tolerance < expected) success = false;
    Serial.print(" "); Serial.print(count[i]); Serial.print("/"); Serial.print(expected);
  }
  Serial.println();
  if (phase == 0 || phase == 4 || phase == 5) {
    for (auto &timer : timers) timer.end();
  }
  ++phase;
  if (phase == 6) {
    Serial.println(success ? "TIMER PASS" : "TIMER FAIL");
    return;
  }
  startPhase();
}

#pragma once
#include <Arduino.h>

using byte = uint8_t;
enum { INPUT, OUTPUT, LOW = 0, HIGH = 1 };
inline unsigned long millis() { static unsigned long now; return now += 100; }
inline void digitalWrite(uint8_t, int) {}
inline void pinMode(uint8_t, int) {}
enum class PeripheralOwner { GPIO };
struct PinManager {
  unsigned releases = 0;
  void releasePin(PeripheralOwner, uint8_t) { ++releases; }
};
extern PinManager PeripheralManager;

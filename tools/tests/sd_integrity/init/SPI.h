#pragma once
#include <Arduino.h>

enum { SPI_MODE0 = 0, MSBFIRST = 1 };
struct SPISettings {
  SPISettings() = default;
  SPISettings(uint32_t, int, int) {}
};

struct SPIStub {
  bool busy = false;
  int clock = -1, depth = 0;
  bool begin(int sck = SCK, int = MISO, int = MOSI, int = SS) {
    if (busy) return false;
    clock = sck;
    return true;
  }
  int pinSCK() const { return clock; }
  void end() { clock = -1; }
  void beginTransaction(SPISettings) { ++depth; }
  void endTransaction() { --depth; }
  uint8_t transfer(uint8_t) { return 0xff; }  // No card, MISO pulled high.
  void transferBytes(const uint8_t *, uint8_t *, uint32_t) { abort(); }
  void writeBytes(const uint8_t *, uint32_t) { abort(); }
};
extern SPIStub SPI;

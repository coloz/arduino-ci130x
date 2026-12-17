#pragma once

struct SPIStub {
  bool begin(int, int, int, int) { return true; }
};
static SPIStub SPI;

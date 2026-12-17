#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t SS = 10, MOSI = 11, MISO = 12, SCK = 13;

class Print {
  int error = 0;
 protected:
  void setWriteError(int value = 1) { error = value; }
 public:
  void clearWriteError() { error = 0; }
  int getWriteError() const { return error; }
  virtual size_t write(uint8_t) = 0;
  virtual int availableForWrite() { return 0; }
};

class Stream : public Print {};
class String {
 public:
  const char *c_str() const { return ""; }
};

struct SerialStub {
  template <typename T> void print(T) {}
  void write(uint8_t) {}
  void println() {}
};
static SerialStub Serial;

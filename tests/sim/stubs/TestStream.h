// Test stand-in for Serial / Serial1: reads a buffer the test feeds.
#pragma once
#include <stdint.h>

class TestStream {
  public:
    void begin(unsigned long) {}
    int available() { return n; }
    int read()
    {
        if (!n) return -1;
        n--;
        return *p++;
    }
    void feed(const uint8_t *data, uint16_t length) { p = data; n = length; }
  private:
    const uint8_t *p = 0;
    uint16_t n = 0;
};

extern TestStream testSerial, testSerial1;

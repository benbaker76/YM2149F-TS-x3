#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
#define PROGMEM
#define pgm_read_word(p) (*(const uint16_t*)(p))
#define pgm_read_byte(p) (*(const uint8_t*)(p))
#define pgm_read_float(p) (*(const float*)(p))
#define LOW 0
#define HIGH 1
extern unsigned long g_ms;
inline unsigned long millis() { return g_ms; }

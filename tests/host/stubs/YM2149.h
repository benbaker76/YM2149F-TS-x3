#pragma once
#include <Arduino.h>
struct YM2149 {
    static const uint8_t REG_NOISE_FREQ = 0x06, REG_MIXER = 0x07, REG_ENV_SHAPE = 0x0D;
    uint8_t r[3][16] = {};
    void write(uint8_t chip, uint8_t reg, uint8_t v) { r[chip][reg] = v; }
    void setLED(uint8_t, bool) {}
};

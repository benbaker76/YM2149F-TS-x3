// benbaker76 (https://github.com/benbaker76)
// DigiDrum samples extracted from ST-Sound (YM files player library) by Arnaud Carre.
// See tools/pack_digidrums.py: 4-bit YM2149 volume steps, two per byte, high nibble first.

#pragma once

#include <Arduino.h>

constexpr uint8_t DIGIDRUM_COUNT = 32;

// Sample n is nibbles digiDrumStart[n] .. digiDrumStart[n + 1] - 1 of digiDrumData.
extern const uint16_t digiDrumStart[DIGIDRUM_COUNT + 1] PROGMEM;
extern const uint8_t digiDrumData[] PROGMEM;

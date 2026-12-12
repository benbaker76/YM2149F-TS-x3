// Test stand-in for the MIDIUSB library: read() returns queued packets.
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t header;
    uint8_t byte1;
    uint8_t byte2;
    uint8_t byte3;
} midiEventPacket_t;

class TestMidiUsb {
  public:
    midiEventPacket_t read()
    {
        midiEventPacket_t p = {0, 0, 0, 0};
        if (head != tail) p = q[tail++ & 31];
        return p;
    }
    void push(uint8_t header, uint8_t b1, uint8_t b2, uint8_t b3)
    {
        midiEventPacket_t p = {header, b1, b2, b3};
        q[head++ & 31] = p;
    }
  private:
    midiEventPacket_t q[32];
    uint8_t head = 0, tail = 0;
};

extern TestMidiUsb MidiUSB;

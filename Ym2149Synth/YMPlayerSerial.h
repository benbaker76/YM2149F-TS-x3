// benbaker76 (https://github.com/benbaker76)
//
// Serial register player: a host streams YM frames, one 17-byte packet per
// chip per frame:
//
//   [0]      chip 0..2; bit 7 set = the frame uses YM5 effect coding (see below)
//   [1..16]  R0..R15 of a YM5/YM6 frame. R13 = 0xFF: shape unchanged (R13 is
//            not written, as writing it restarts the envelope). R14/R15 are
//            the YM format's virtual registers, the timer counts of the
//            special effects.
//
// Special effects (YM5/YM6, as ST-Sound plays them): each frame stops the
// SID voices and the sync-buzzer, then starts up to two effects:
//   slot 1: code R1 b7-b4, MFP predivisor R6 b7-b5, count R14
//   slot 2: code R3 b7-b4, MFP predivisor R8 b7-b5, count R15
// code b5-b4 = voice + 1 (0 = none); code b7-b6 = type (YM6): 00 SID voice,
// 01 DigiDrum, 10 Sinus-SID, 11 Sync-Buzzer. YM5 has no type bits: slot 1 is
// always a SID voice and slot 2 a DigiDrum (packet byte 0 bit 7 asks for
// that). Timer rate = 2457600 / (predivisor * count) Hz; 0 = no effect.
// The parameter is in R8+voice: SID volume (& 15), DigiDrum number (& 31),
// envelope shape for the sync-buzzer (& 15).
//
// The effects run from a Timer1 interrupt every FX_TICK_US (YMEffectsISR.S).

#ifndef YMPlayerSerial_h
#define YMPlayerSerial_h

#include "Arduino.h"
#include "YM2149.h"
#include "YMEffects.h"

constexpr uint8_t YM_PACKET_SIZE = 17;
constexpr uint8_t YM_PACKET_YM5 = 0x80;   // packet[0] flag: YM5 effect coding

class YMPlayerSerialClass {
  public:
    explicit YMPlayerSerialClass(YM2149 &ym) : Ym(ym) {}

    void begin();                          // starts the effects timer
    void handlePacket(const uint8_t *packet);  // one 17-byte packet
    void stopEffects();                    // all effects off (another input took over)

  private:
    YM2149 &Ym;
};

typedef YMPlayerSerialClass YMPlayerSerial;

// --- the effects (YMEffects.h, YMEffectsISR.S) -------------------------------

// Events per tick in 8.16 fixed point for an MFP timer rate of
// 2457600 / divisor Hz: FX_RATE_K / divisor (divisor = predivisor * count).
constexpr uint32_t FX_RATE_K = (uint32_t)((2457600.0 * FX_TICK_US * 65536.0) / 1000000.0 + 0.5);

#endif

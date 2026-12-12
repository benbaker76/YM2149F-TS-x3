// benbaker76 (https://github.com/benbaker76)
//
// Serial register player and the YM5/YM6 special effects (see YMPlayerSerial.h).
// http://leonard.oxg.free.fr/ymformat.html
//
// Effects follow ST-Sound (Arnaud Carre, StSoundLibrary YmMusic.cpp /
// Ym2149Ex.cpp), with the YM2149 doing the mixing:
//  * SID voice: the voice's volume register alternates between 0 and the
//    voice's volume (R8+voice & 15) at the timer rate (a square at half the
//    rate), starting at 0. The phase carries on from frame to frame while the
//    SID keeps running on the voice, as ST-Sound's sidPos does.
//  * DigiDrum: sample R8+voice & 31 of the built-in set (DigiDrum.cpp), one
//    sample per timer period through the volume register, with the voice's
//    tone and noise off (R7), as ST-Sound does. It runs until the sample ends
//    (frames don't stop it); a new DigiDrum on the voice restarts it.
//  * Sinus-SID: ST-Sound leaves it unimplemented (sidSinStart is a TODO). The
//    YM6 notes call it "a little 4bit sample producing a sinus wave": done
//    here, best faith, as an 8-step sine of the voice's volume in amplitude
//    (ymSinusLevel), one step per timer period, phase kept across frames.
//  * Sync-Buzzer: R13 is rewritten with the shape R8+voice & 15 at the timer
//    rate, restarting the envelope (the voice's R8+voice, normally 0x10 |
//    shape, is written as usual). ST-Sound restarts its phase every frame.
//
// While a SID voice, DigiDrum or Sinus-SID runs on a voice, the interrupt owns
// that voice's volume register: the frame's R8+voice is the effect parameter,
// not a volume, and is not written (the frame rewrites the effect's current
// level instead). A timer rate of 0 (predivisor or count 0) starts nothing, as
// in ST-Sound; so does R1 b6 ("restart the timer"), which ST-Sound ignores too.
//
// Differences from ST-Sound:
//  * DigiDrums are the built-in samples 0..31 of ST-Sound's YM2 (Mad Max) set,
//    not the file's own, which the host doesn't send (and which wouldn't fit
//    in RAM): a file whose drums are that set in that order plays right,
//    others play the wrong drum sounds.
//  * Two effects on one voice in one frame: the second (slot 2) wins (in
//    ST-Sound a SID voice overrides, and pauses, a DigiDrum).
//  * Events happen on the tick after they fall due (see TIMING).
//
// TIMING. The interrupt runs every FX_TICK_US (32 us, 512 cycles). Each effect
// adds its rate (timer periods per tick, 8.16 fixed point) to a 16-bit phase
// every tick, so rates are exact on average and an event is late by less than
// a tick (plus interrupt latency). A rate above the tick rate (31250 Hz:
// predivisor 4 with a count under 20) gives several events in a tick: a
// DigiDrum skips samples (still playing at the right speed), a SID toggles if
// their number is odd (the square aliases), the sync-buzzer restarts once.
// SID voices and DigiDrums are usually 2-20 kHz. Interrupt costs: README.md.

#include "YMPlayerSerial.h"
#include "DigiDrum.h"
#include <stddef.h>
#include <util/atomic.h>

struct FxVoice {                // layout: YMEffects.h
    uint8_t  type;
    uint8_t  level;
    uint8_t  state;
    uint16_t frac;
    uint8_t  inc[3];
    uint16_t pos;
    uint16_t end;
};

struct FxBuzzer {
    uint8_t  on;
    uint8_t  shape;
    uint16_t frac;
    uint8_t  inc[3];
};

static_assert(offsetof(FxVoice, level) == FXV_LEVEL && offsetof(FxVoice, state) == FXV_STATE &&
              offsetof(FxVoice, frac) == FXV_FRAC && offsetof(FxVoice, inc) == FXV_INC &&
              offsetof(FxVoice, pos) == FXV_POS && offsetof(FxVoice, end) == FXV_END &&
              sizeof(FxVoice) == FXV_SIZE, "FxVoice layout: YMEffects.h");
static_assert(offsetof(FxBuzzer, shape) == FXB_SHAPE && offsetof(FxBuzzer, frac) == FXB_FRAC &&
              offsetof(FxBuzzer, inc) == FXB_INC && sizeof(FxBuzzer) == FXB_SIZE, "FxBuzzer layout: YMEffects.h");

// Shared with the interrupt (YMEffectsISR.S).
extern "C" {
FxVoice ymFxVoice[9];           // chip * 3 + voice
FxBuzzer ymFxBuzzer[3];
volatile uint8_t ymFxChips;     // bit c: chip c has an effect running
volatile uint8_t ymFxMissed;    // the interrupt ran into the next tick: count two

// Volume for Sinus-SID step k at volume L: the YM2149 step nearest (in
// amplitude, ST-Sound's ymVolumeTable) to level L * (1 + sin(2 pi k / 8)) / 2.
extern const uint8_t ymSinusLevel[16][8] PROGMEM;
const uint8_t ymSinusLevel[16][8] PROGMEM = {
    { 0,  0,  0,  0,  0,  0,  0,  0},
    { 0,  1,  1,  1,  0,  0,  0,  0},
    { 1,  2,  2,  2,  1,  0,  0,  0},
    { 1,  3,  3,  3,  1,  0,  0,  0},
    { 2,  4,  4,  4,  2,  0,  0,  0},
    { 3,  4,  5,  4,  3,  1,  0,  1},
    { 4,  6,  6,  6,  4,  1,  0,  1},
    { 5,  6,  7,  6,  5,  2,  0,  2},
    { 6,  8,  8,  8,  6,  3,  0,  3},
    { 7,  8,  9,  8,  7,  3,  0,  3},
    { 8, 10, 10, 10,  8,  4,  0,  4},
    { 9, 10, 11, 10,  9,  5,  0,  5},
    {10, 12, 12, 12, 10,  7,  0,  7},
    {11, 12, 13, 12, 11,  8,  0,  8},
    {12, 14, 14, 14, 12,  9,  0,  9},
    {13, 15, 15, 15, 13, 10,  0, 10},
};
}

namespace {

const uint8_t mfpPrediv[8] = {0, 4, 10, 16, 50, 64, 100, 200};

uint8_t digiDrumLevel(uint16_t pos)
{
    uint8_t b = pgm_read_byte(digiDrumData + (pos >> 1));
    return (pos & 1) ? (b & 0x0F) : (b >> 4);
}

uint8_t fxOutput(const FxVoice &f)
{
    switch (f.type) {
        case FX_SID:       return f.state ? f.level : 0;
        case FX_DIGIDRUM:  return digiDrumLevel(f.pos);
        case FX_SINUS_SID: return pgm_read_byte(&ymSinusLevel[f.level][f.state]);
        default:           return 0;
    }
}

struct Effect {
    uint8_t  type;
    uint8_t  voice;
    uint8_t  param;
    uint32_t inc;
};

// One effect slot of a frame. fixedType: the YM5 slot's type, or FX_NONE for
// YM6 coding (type in code b7-b6).
Effect decodeEffect(const uint8_t *r, uint8_t codeReg, uint8_t predivReg, uint8_t countReg, uint8_t fixedType)
{
    Effect e;
    e.type = FX_NONE;
    uint8_t code = r[codeReg];
    if (!(code & 0x30))
        return e;
    uint16_t divisor = mfpPrediv[r[predivReg] >> 5] * (uint16_t)r[countReg];
    if (!divisor)
        return e;
    e.voice = ((code >> 4) & 3) - 1;
    e.type = (fixedType != FX_NONE) ? fixedType : (uint8_t)((code >> 6) + 1);
    e.param = r[8 + e.voice];
    e.inc = FX_RATE_K / divisor;     // < 2^24 (divisor >= 4)
    return e;
}

void setInc(uint8_t *inc, uint32_t value)
{
    inc[0] = (uint8_t)value;
    inc[1] = (uint8_t)(value >> 8);
    inc[2] = (uint8_t)(value >> 16);
}

// Interrupts off.
void startEffect(uint8_t chip, const Effect &e, uint8_t keepPhase)
{
    if (e.type == FX_NONE)
        return;
    if (e.type == FX_SYNC_BUZZER) {
        FxBuzzer &b = ymFxBuzzer[chip];
        b.on = 1;
        b.shape = e.param & 0x0F;
        b.frac = 0;
        setInc(b.inc, e.inc);
        return;
    }
    FxVoice &f = ymFxVoice[chip * 3 + e.voice];
    if (!(keepPhase & (1 << e.voice)) || f.type != FX_NONE) {
        // a new SID / Sinus-SID (or a second effect on the voice this frame)
        f.frac = 0;
        f.state = 0;
    }
    f.type = e.type;
    setInc(f.inc, e.inc);
    if (e.type == FX_DIGIDRUM) {
        uint8_t n = e.param & 0x1F;
        f.pos = pgm_read_word(&digiDrumStart[n]);
        f.end = pgm_read_word(&digiDrumStart[n + 1]);
        f.frac = 0;
    } else {
        f.level = e.param & 0x0F;
    }
}

} // namespace

void YMPlayerSerialClass::begin()
{
    stopEffects();
    // Timer1, CTC on OCR1A, no prescaler, no output-compare pins (OC1A/OC1B
    // are data bit 7 and BC1).
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        TCCR1A = 0;
        TCCR1B = _BV(WGM12) | _BV(CS10);
        TCCR1C = 0;
        OCR1A = (uint16_t)(F_CPU / 1000000UL * FX_TICK_US - 1);
        TCNT1 = 0;
        TIFR1 = _BV(OCF1A);
        TIMSK1 = _BV(OCIE1A);
    }
}

void YMPlayerSerialClass::stopEffects()
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        for (uint8_t i = 0; i < 9; i++)
            ymFxVoice[i].type = FX_NONE;
        for (uint8_t c = 0; c < 3; c++)
            ymFxBuzzer[c].on = 0;
        ymFxChips = 0;
        ymFxMissed = 0;
    }
}

void YMPlayerSerialClass::handlePacket(const uint8_t *packet)
{
    static const uint8_t regMask[14] = {
        0xFF, 0x0F,   // R0, R1   A period (R1 b7-b4: effect 1 code)
        0xFF, 0x0F,   // R2, R3   B period (R3 b7-b4: effect 2 code)
        0xFF, 0x0F,   // R4, R5   C period
        0x1F,         // R6       noise period (b7-b5: effect 1 predivisor)
        0x3F,         // R7       mixer; the I/O ports stay inputs (as outputs this board is silent)
        0x1F,         // R8       A volume, bit 4 envelope (b7-b5: effect 2 predivisor)
        0x1F,         // R9       B volume
        0x1F,         // R10      C volume
        0xFF, 0xFF,   // R11, R12 envelope period
        0x0F          // R13      envelope shape (0xFF: unchanged)
    };

    uint8_t chip = packet[0] & (uint8_t)~YM_PACKET_YM5;
    if (chip > 2)
        return;
    const bool ym5 = (packet[0] & YM_PACKET_YM5) != 0;
    const uint8_t *r = packet + 1;

    Ym.setLED(chip, !Ym.getLED(chip));

    const Effect e1 = decodeEffect(r, 1, 6, 14, ym5 ? FX_SID : FX_NONE);
    const Effect e2 = decodeEffect(r, 3, 8, 15, ym5 ? FX_DIGIDRUM : FX_NONE);

    uint8_t owned = 0, drums = 0;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        FxVoice *fv = &ymFxVoice[chip * 3];

        // ST-Sound, every frame: stop the SID voices (and Sinus-SIDs) and the
        // sync-buzzer; DigiDrums carry on. A SID that starts again on the
        // same voice keeps its phase.
        uint8_t keepPhase = 0;
        for (uint8_t v = 0; v < 3; v++) {
            if (fv[v].type == FX_SID || fv[v].type == FX_SINUS_SID) {
                if ((e1.type == fv[v].type && e1.voice == v) || (e2.type == fv[v].type && e2.voice == v))
                    keepPhase |= 1 << v;
                fv[v].type = FX_NONE;
            }
        }
        ymFxBuzzer[chip].on = 0;

        startEffect(chip, e1, keepPhase);
        startEffect(chip, e2, keepPhase);

        for (uint8_t v = 0; v < 3; v++) {
            if (fv[v].type == FX_NONE)
                continue;
            owned |= 1 << v;
            if (fv[v].type == FX_DIGIDRUM)
                drums |= 1 << v;
            Ym.write(chip, 8 + v, fxOutput(fv[v]));
        }
        if (owned || ymFxBuzzer[chip].on)
            ymFxChips |= 1 << chip;
        else
            ymFxChips &= ~(1 << chip);
    }

    for (uint8_t i = 0; i < 14; i++) {
        uint8_t value = r[i] & regMask[i];
        if (i == 7) {
            // DigiDrum voices: tone and noise off (ST-Sound forces them while
            // the drum plays; the next frame's R7 restores them after it ends)
            value |= drums | (drums << 3);
        } else if (i >= 8 && i <= 10) {
            if (owned & (1 << (i - 8)))
                continue;
        } else if (i == 13 && r[13] == 0xFF) {
            continue;
        }
        Ym.write(chip, i, value);
    }
}

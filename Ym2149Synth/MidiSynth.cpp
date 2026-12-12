// benbaker76 (https://github.com/benbaker76)
//
// The YM2149F-Pi3's MONO mode (see MidiSynth.h). Function by function, from
// the Pi3's source, with its default settings (no detune, octave shift,
// vibrato, portamento, ADS envelope, tremolo, voice linking or FX); what the
// tracker doesn't send is left out (CC 1, 4, 5, 9, 10, 65, 68, 69, 71-73,
// 76-78, 85, the voice-settings CCs 14-16 and 18-60, samples, presets).
//
// Deliberate differences from the Pi3:
//  * only MONO: CC 70 is accepted and ignored (the 32u4 has no room for the
//    poly modes' voice allocation; MONO is what the tracker selects);
//  * a period bent past 4095 is clamped (the Pi3 masks it to 12 bits, which
//    jumps octaves);
//  * the per-channel CCs answer on channels 1-9 only (the Pi3 indexes its
//    9-entry arrays with any channel); CC 17/74/75 (chip-wide) on any;
//  * registers are written when they change instead of every 3 ms.

#include "MidiSynth.h"

namespace {

// Pi3 initNotePeriodLUT() at 2 MHz, and noteOn()'s velocity curve (gamma
// 0.15, volume 2..15): tools/gen_midi_tables.c.
const uint16_t notePeriod[128] PROGMEM = {
    15289, 14431, 13621, 12856, 12135, 11454, 10811, 10204, 9631, 9091, 8581, 8099,
    7645, 7215, 6810, 6428, 6067, 5727, 5405, 5102, 4816, 4545, 4290, 4050,
    3822, 3608, 3405, 3214, 3034, 2863, 2703, 2551, 2408, 2273, 2145, 2025,
    1911, 1804, 1703, 1607, 1517, 1432, 1351, 1276, 1204, 1136, 1073, 1012,
    956, 902, 851, 804, 758, 716, 676, 638, 602, 568, 536, 506,
    478, 451, 426, 402, 379, 358, 338, 319, 301, 284, 268, 253,
    239, 225, 213, 201, 190, 179, 169, 159, 150, 142, 134, 127,
    119, 113, 106, 100, 95, 89, 84, 80, 75, 71, 67, 63,
    60, 56, 53, 50, 47, 45, 42, 40, 38, 36, 34, 32,
    30, 28, 27, 25, 24, 22, 21, 20, 19, 18, 17, 16,
    15, 14, 13, 13, 12, 11, 11, 10,
};

const uint8_t velocityVolume[128] PROGMEM = {
    2, 8, 9, 9, 10, 10, 10, 10, 11, 11, 11, 11, 11, 11, 11, 11,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
    14, 14, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
};

constexpr uint8_t MIDI_NOTE_MIN = 9;        // config.h
constexpr uint8_t MIDI_NOTE_MAX = 108;
constexpr float EXPRESSION_AMOUNT = 0.3f;
constexpr uint8_t PITCH_MOD_UPDATE_MS = 3;
constexpr uint16_t LED_FLASH_MS = 100;
constexpr uint8_t MIXER_TONES = 0xF8;       // tones on, noise off (the Pi3's 0b00111000), I/O ports outputs
constexpr uint8_t ENV_FREQ_COARSE = 0;      // sid_mode.cpp sidEnvFreqCoarse (never changed by MIDI)

uint16_t periodOf(uint8_t note)
{
    return pgm_read_word(&notePeriod[note]);
}

// effects.cpp fastPow2Semi(): 2^(semitones / 12), interpolated per semitone.
const float semitoneMul[13] PROGMEM = {
    1.0f, 1.059463f, 1.122462f, 1.189207f, 1.259921f, 1.334840f, 1.414214f,
    1.498307f, 1.587401f, 1.681793f, 1.781797f, 1.887749f, 2.0f
};

float fastPow2Semi(float semitones)
{
    int oct12 = (int)(semitones / 12.0f);
    if (oct12 * 12.0f > semitones) oct12--;
    float rem = semitones - oct12 * 12.0f;
    int idx = (int)rem;
    if (idx > 11) idx = 11;
    float frac = rem - idx;
    float lo = pgm_read_float(&semitoneMul[idx]);
    float hi = pgm_read_float(&semitoneMul[idx + 1]);
    float result = lo + frac * (hi - lo);
    if (oct12 > 0) {
        for (int i = 0; i < oct12; i++) result *= 2.0f;
    } else if (oct12 < 0) {
        for (int i = 0; i < -oct12; i++) result *= 0.5f;
    }
    return result;
}

// noteOn()/noteOff(): the playable range, keeping the pitch class.
uint8_t playableNote(uint8_t note)
{
    while (note < MIDI_NOTE_MIN) note += 12;
    while (note > MIDI_NOTE_MAX) note -= 12;
    while (note <= MIDI_NOTE_MAX - 12 && periodOf(note) > 4095) note += 12;
    return note;
}

} // namespace

void MidiSynthClass::begin()
{
    for (uint8_t ch = 0; ch < 9; ch++) {
        chan[ch].sustain = false;
        resetAllControllers(ch);
    }
    takeOver();
}

void MidiSynthClass::takeOver()
{
    for (uint8_t c = 0; c < 3; c++) {
        Ym.write(c, YM2149::REG_MIXER, MIXER_TONES);
        Ym.setLED(c, true);
        ledOnTime[c] = 0;
    }
    for (uint8_t ch = 0; ch < 9; ch++) {
        chan[ch].active = false;
        chan[ch].pendingRelease = false;
        stopVoice(ch);
    }
}

void MidiSynthClass::forget()
{
    for (uint8_t ch = 0; ch < 9; ch++) {
        chan[ch].active = false;
        chan[ch].pendingRelease = false;
        chan[ch].writtenPeriod = -1;
        chan[ch].writtenVolume = -1;
    }
}

void MidiSynthClass::setVoice(uint8_t ch, uint16_t period, uint8_t volume)
{
    Channel &c = chan[ch];
    const uint8_t chip = ch / 3, v = ch % 3;
    if (volume > 15) volume = 15;           // voiceSettings maxVolume
    if (c.writtenPeriod != (int16_t)period) {
        Ym.write(chip, v * 2, period & 0xFF);
        Ym.write(chip, v * 2 + 1, (period >> 8) & 0x0F);
        c.writtenPeriod = period;
    }
    if (c.writtenVolume != (int8_t)volume) {
        Ym.write(chip, 8 + v, volume & 0x0F);
        c.writtenVolume = volume;
    }
}

void MidiSynthClass::stopVoice(uint8_t ch)
{
    const uint8_t chip = ch / 3, v = ch % 3;
    Ym.write(chip, v * 2, 0);
    Ym.write(chip, v * 2 + 1, 0);
    Ym.write(chip, 8 + v, 0);
    chan[ch].writtenPeriod = 0;
    chan[ch].writtenVolume = 0;
}

// effects.cpp updatePitchMod(), MONO, default voice settings.
void MidiSynthClass::updateChannel(uint8_t ch)
{
    Channel &c = chan[ch];
    if (!c.active)
        return;

    if (c.periodDirty) {
        float curPeriod = periodOf(c.note);    // tpBase: no detune / octave shift
        float finalPeriod = curPeriod / fastPow2Semi(c.bendSemis);
        float p = finalPeriod + 0.5f;
        c.period = p >= 4095.0f ? 4095 : (uint16_t)p;
        c.periodDirty = false;
    }

    c.expressionSmooth += ((float)c.expression - c.expressionSmooth) * 0.3f;
    uint8_t smoothedExpr = (uint8_t)(c.expressionSmooth + 0.5f);
    uint8_t effectiveExpr = 127 - (uint8_t)((127 - smoothedExpr) * EXPRESSION_AMOUNT);
    uint8_t vol = (c.volume * effectiveExpr + 63) / 127;

    setVoice(ch, c.period, vol);
}

// voice_manager.cpp noteOn(), MONO.
void MidiSynthClass::noteOn(uint8_t ch, uint8_t note, uint8_t vel)
{
    Channel &c = chan[ch];
    note = playableNote(note);
    c.active = true;
    c.note = note;
    c.volume = pgm_read_byte(&velocityVolume[vel & 0x7F]);
    c.periodDirty = true;
    updateChannel(ch);

    const uint8_t chip = ch / 3;
    Ym.setLED(chip, false);     // on
    ledOnTime[chip] = millis() | 1;
}

// voice_manager.cpp noteOff(), MONO: only the note the voice plays.
void MidiSynthClass::noteOff(uint8_t ch, uint8_t note)
{
    Channel &c = chan[ch];
    note = playableNote(note);
    if (!c.active || c.note != note)
        return;
    if (c.sustain) {
        c.pendingRelease = true;
        return;
    }
    c.pendingRelease = false;
    c.active = false;
    stopVoice(ch);
}

void MidiSynthClass::allNotesOffChannel(uint8_t ch)
{
    Channel &c = chan[ch];
    if (c.active) {
        c.active = false;
        c.pendingRelease = false;
        stopVoice(ch);
    }
}

void MidiSynthClass::allNotesOffPanic()
{
    for (uint8_t ch = 0; ch < 9; ch++) {
        chan[ch].active = false;
        chan[ch].pendingRelease = false;
        stopVoice(ch);
    }
}

// effects.cpp resetAllControllers()
void MidiSynthClass::resetAllControllers(uint8_t ch)
{
    Channel &c = chan[ch];
    c.bendSemis = 0;
    c.expression = 127;
    c.expressionSmooth = 127.0f;
    c.sustain = false;
    c.periodDirty = true;
}

// midi_handler.cpp handleMidiMsg()
void MidiSynthClass::message(uint8_t status, uint8_t d1, uint8_t d2)
{
    const uint8_t cmd = status & 0xF0;
    const uint8_t ch = status & 0x0F;

    if (cmd == 0x90 && d2 > 0) {
        if (ch < 9) noteOn(ch, d1, d2);
    } else if (cmd == 0x80 || cmd == 0x90) {
        if (ch < 9) noteOff(ch, d1);
    } else if (cmd == 0xE0) {
        if (ch < 9) {
            int val = (d2 << 7) | d1;
            chan[ch].bendSemis = ((float)val - 8192) / 8192 * 2.0f;
            chan[ch].periodDirty = true;
            updateChannel(ch);
        }
    } else if (cmd == 0xB0) {
        switch (d1) {
            // chip-wide
            case 17: {      // noise period, all chips (the Pi3 mixes noise into no voice)
                uint8_t val = d2 * 31 / 127;
                for (uint8_t c = 0; c < 3; c++) Ym.write(c, YM2149::REG_NOISE_FREQ, val);
                return;
            }
            case 70:        // poly mode: MONO only here
                return;
            case 74: {      // envelope period, fine (envelope mode of the Pi3's CC 74)
                uint8_t fine = 127 - d2;
                for (uint8_t c = 0; c < 3; c++) {
                    Ym.write(c, 0x0B, fine);
                    Ym.write(c, 0x0C, ENV_FREQ_COARSE);
                }
                return;
            }
            case 75: {      // envelope shape (envelope mode of the Pi3's CC 75)
                uint8_t shape = d2 < 32 ? 0b1000 : d2 < 64 ? 0b1010 : d2 < 96 ? 0b1100 : 0b1110;
                for (uint8_t c = 0; c < 3; c++) Ym.write(c, YM2149::REG_ENV_SHAPE, shape);
                return;
            }
        }
        if (ch >= 9)
            return;
        Channel &c = chan[ch];
        switch (d1) {
            case 7:
            case 11:
                c.expression = d2;
                updateChannel(ch);
                break;
            case 64:
                c.sustain = d2 >= 64;
                if (!c.sustain && c.pendingRelease && c.active) {
                    c.active = false;
                    stopVoice(ch);
                    c.pendingRelease = false;
                }
                break;
            case 120:
                allNotesOffChannel(ch);
                break;
            case 121:
                resetAllControllers(ch);
                break;
            case 123:
                if (c.sustain) {
                    if (c.active) c.pendingRelease = true;
                } else {
                    allNotesOffChannel(ch);
                }
                break;
        }
    }
}

// midi_handler.cpp parseSerialMidi() / processUsbMidi(), real-time
void MidiSynthClass::realtime(uint8_t b)
{
    switch (b) {
        case 0xFA:  // Start
        case 0xFB:  // Continue
            for (uint8_t ch = 0; ch < 9; ch++) resetAllControllers(ch);
            break;
        case 0xFC:  // Stop
            allNotesOffPanic();
            for (uint8_t ch = 0; ch < 9; ch++) resetAllControllers(ch);
            break;
    }
}

void MidiSynthClass::update()
{
    unsigned long now = millis();
    if (now - lastTick >= PITCH_MOD_UPDATE_MS) {
        lastTick = now;
        for (uint8_t ch = 0; ch < 9; ch++)
            updateChannel(ch);
    }
    for (uint8_t c = 0; c < 3; c++) {
        if (ledOnTime[c] && now - ledOnTime[c] >= LED_FLASH_MS) {
            Ym.setLED(c, true);     // off
            ledOnTime[c] = 0;
        }
    }
}

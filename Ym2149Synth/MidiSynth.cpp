// benbaker76 (https://github.com/benbaker76)
//
// The YM2149F-Pi3's MONO mode (see MidiSynth.h). Function by function, from
// the Pi3's source, with its MIDI_CC_MAP.md's controls that fit a 32u4:
// CC 1 (mod wheel vibrato), 5/65 (portamento), 7/11, 14-16 (detune, octave,
// max volume), 17 (noise), 18-21 (ADSR), 22-24 (tremolo), 64, 70, 74/75
// (envelope), 76/77/85 (vibrato rate, depth, delay), 120, 121, 123, pitch bend.
// Not here: CC 4, 9, 10, 25-27 (pitch envelopes), FX (28-60), laser,
// unison, SID mode, samples, presets, the poly modes.
//
// Deliberate differences from the Pi3:
//  * only MONO: CC 70 is accepted and ignored (the 32u4 has no room for the
//    poly modes' voice allocation; MONO is what the tracker selects);
//  * CC 76/77/85 set the channel's vibrato rate, depth and delay as
//    MIDI_CC_MAP.md says (the Pi3 stores them but its vibrato reads the
//    menu's voice settings: 7 Hz, 50 cents, no delay, which are the defaults here);
//  * a period bent past 4095 is clamped (the Pi3 masks it to 12 bits, which
//    jumps octaves);
//  * the per-channel CCs answer on channels 1-9 only (the Pi3 indexes its
//    9-entry arrays with any channel); the chip-wide and voice-setting CCs on any;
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
constexpr uint8_t MIXER_TONES = 0x38;       // tones on, noise off, I/O ports inputs (the Pi3's 0b00111000)
constexpr uint8_t ENV_FREQ_COARSE = 0;      // sid_mode.cpp sidEnvFreqCoarse (never changed by MIDI)
constexpr float PORTA_MIN = 0.005f, PORTA_MAX = 0.5f;

// effects.cpp fastSin01(): sin(2 pi phase), phase 0..1 (a parabola each half)
float sin01(float p)
{
    return p < 0.5f ? 16.0f * p * (0.5f - p) : -16.0f * (p - 0.5f) * (1.0f - p);
}

// a CC's 0..127 as 0..max (Arduino's map(d, 0, 127, 0, max))
int16_t scale(uint8_t d, int16_t max)
{
    return (int16_t)((int32_t)d * max / 127);
}

// the phase a 3 ms tick moves at `tenths` of a Hz
float stepOf(uint16_t tenths)
{
    return tenths * (PITCH_MOD_UPDATE_MS / 10000.0f);
}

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
    resetVoiceSettings();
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
        chan[ch].envStage = ENV_OFF;
        stopVoice(ch);
    }
}

// settings.cpp settingsInit(): the voice settings' defaults
void MidiSynthClass::resetVoiceSettings()
{
    detuneCents = 0;
    octaveShift = 0;
    maxVolume = 15;
    shiftSemis = 0;
    envAttack = envDecay = envRelease = 0;
    envSustain = 127;
    tremoloOn = 0;
    tremoloDepth = 50;
    tremoloStep = stepOf(70);
    tremoloAmount = 0;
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
    if (volume > maxVolume) volume = maxVolume;   // voiceSettings maxVolume (CC 16)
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

// effects.cpp updatePitchMod(), MONO: the period (detune, octave, glide,
// bend, vibrato) and the volume (expression, envelope, tremolo, cap).
void MidiSynthClass::updateChannel(uint8_t ch)
{
    Channel &c = chan[ch];
    if (!c.active)
        return;
    const unsigned long now = millis();

    // the period: worked out again only when something moves it (the float
    // maths for 9 voices every 3 ms would crowd out the MIDI input)
    const bool vibrato = c.modWheel > 0 && now - c.vibStart >= c.vibDelayMs;
    if (c.pitchDirty)
        c.basePeriod = periodOf(c.note) / fastPow2Semi(shiftSemis);
    const float tpBase = c.basePeriod;
    if (c.pitchDirty || vibrato || (c.portaOn && c.curPeriod != tpBase)) {
        c.pitchDirty = false;
        float lfo = 0;
        if (vibrato) {
            c.vibPhase += c.vibStep;
            if (c.vibPhase >= 1.0f) c.vibPhase -= 1.0f;
            lfo = sin01(c.vibPhase) * c.vibAmount;
        }
        if (c.portaOn && c.curPeriod >= 1.0f) {
            c.curPeriod += (tpBase - c.curPeriod) * c.portaSpeed;
            // bend centred and close: onto the note (no drift)
            if (c.bendSemis > -0.01f && c.bendSemis < 0.01f && fabsf(c.curPeriod - tpBase) < tpBase * 0.1f)
                c.curPeriod = tpBase;
        } else {
            c.curPeriod = tpBase;
        }
        if (c.curPeriod < 1.0f || c.curPeriod > 4095.0f)
            c.curPeriod = tpBase;
        float p = c.curPeriod / fastPow2Semi(c.bendSemis + lfo) + 0.5f;
        c.period = p >= 4095.0f ? 4095 : (uint16_t)p;
    }
    const uint16_t period = c.period;

    c.expressionSmooth += ((float)c.expression - c.expressionSmooth) * 0.3f;
    uint8_t smoothedExpr = (uint8_t)(c.expressionSmooth + 0.5f);
    uint8_t effectiveExpr = 127 - (uint8_t)((127 - smoothedExpr) * EXPRESSION_AMOUNT);
    uint8_t vol = (c.volume * effectiveExpr + 63) / 127;
    if (c.envStage != ENV_OFF)
        vol = (uint8_t)(((uint32_t)vol * c.envLevel + 32768) >> 16);
    // tremolo: the volume swung about its level
    if (tremoloOn > 0) {
        c.tremoloPhase += tremoloStep;
        if (c.tremoloPhase >= 1.0f) c.tremoloPhase -= 1.0f;
        vol = (uint8_t)(vol * (1.0f + sin01(c.tremoloPhase) * tremoloAmount) + 0.5f);
    }

    setVoice(ch, period, vol);
}

// effects.cpp updateAllEnvelopes(): the ADSR, per voice (a stage's time
// 1 + 15.6 ms a CC step)
void MidiSynthClass::updateEnvelope(uint8_t ch, unsigned long now)
{
    Channel &c = chan[ch];
    if (!c.active || c.envStage == ENV_OFF || c.envStage == ENV_SUSTAIN)
        return;
    const uint8_t time = c.envStage == ENV_ATTACK ? envAttack : c.envStage == ENV_DECAY ? envDecay : envRelease;
    // the level a tick moves: elapsed / (1 + 15.6 x time) of the whole range
    uint32_t step = (uint32_t)(now - c.envLast) * 655350UL / (10 + time * 156U);
    if (step > 65535) step = 65535;
    c.envLast = now;
    if (c.envStage == ENV_ATTACK) {
        if (c.envLevel + step >= 65535) {
            c.envLevel = 65535;
            c.envStage = envDecay > 0 ? ENV_DECAY : ENV_SUSTAIN;
        } else {
            c.envLevel += step;
        }
        return;
    }
    // decay to the sustain level, release to nothing
    const uint16_t floor = c.envStage == ENV_DECAY ? (uint16_t)(envSustain * 516U) : 0;
    if (c.envLevel <= floor + step) {
        c.envLevel = floor;
        if (c.envStage == ENV_DECAY) {
            c.envStage = ENV_SUSTAIN;
        } else {
            c.envStage = ENV_OFF;
            c.active = false;
            stopVoice(ch);
        }
    } else {
        c.envLevel -= step;
    }
}

// voice_manager.cpp noteOff()'s stop: effects.cpp releaseADSEnvelope()
void MidiSynthClass::releaseVoice(uint8_t ch)
{
    Channel &c = chan[ch];
    c.pendingRelease = false;
    if (envRelease > 0 && c.envStage != ENV_OFF) {
        c.envStage = ENV_RELEASE;
        c.envLast = millis();
        return;
    }
    c.envStage = ENV_OFF;
    c.active = false;
    stopVoice(ch);
}

// voice_manager.cpp noteOn(), MONO.
void MidiSynthClass::noteOn(uint8_t ch, uint8_t note, uint8_t vel)
{
    Channel &c = chan[ch];
    note = playableNote(note);
    const bool wasActive = c.active;
    c.active = true;
    c.note = note;
    c.volume = pgm_read_byte(&velocityVolume[vel & 0x7F]);
    c.vibStart = millis();
    c.vibPhase = 0;
    c.pitchDirty = true;
    // effects.cpp triggerADSEnvelope()
    if (envAttack > 0 || envDecay > 0) {
        if (c.envStage == ENV_OFF)
            c.envLevel = 0;
        c.envStage = ENV_ATTACK;
        c.envLast = c.vibStart;
    } else {
        c.envStage = ENV_SUSTAIN;
        c.envLevel = envSustain * 516U;   // 127 -> 65532
    }
    // portamento glides from the voice's last pitch (a fresh voice starts on the note)
    if (!wasActive && !c.portaOn)
        c.curPeriod = 0;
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
    releaseVoice(ch);
}

void MidiSynthClass::allNotesOffChannel(uint8_t ch)
{
    Channel &c = chan[ch];
    if (c.active) {
        c.active = false;
        c.pendingRelease = false;
        c.envStage = ENV_OFF;
        stopVoice(ch);
    }
}

void MidiSynthClass::allNotesOffPanic()
{
    for (uint8_t ch = 0; ch < 9; ch++) {
        chan[ch].active = false;
        chan[ch].pendingRelease = false;
        chan[ch].envStage = ENV_OFF;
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
    c.modWheel = 0;
    c.portaOn = false;
    c.portaSpeed = 0.05f;
    c.vibPhase = 0;
    c.tremoloPhase = 0;
    // CC 76/77/85: the Pi3's vibrato defaults (settingsInit: 7 Hz, 50 cents, no delay)
    c.vibStep = stepOf(70);
    c.vibDepth = 32;
    c.vibDelayMs = 0;
    c.vibAmount = 0;
    c.pitchDirty = true;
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
            chan[ch].pitchDirty = true;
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
            // the voice settings, all 9 voices (midi_handler.cpp)
            case 14: detuneCents = scale(d2, 100) - 50; break;
            case 15: octaveShift = scale(d2, 6) - 3; break;
            case 16: maxVolume = scale(d2, 15); return;
            case 18: envAttack = d2; return;
            case 19: envDecay = d2; return;
            case 20: envSustain = d2; return;
            case 21: envRelease = d2; return;
            case 22: tremoloOn = d2; break;
            case 23: tremoloStep = stepOf(10 + scale(d2, 140)); return;
            case 24: tremoloDepth = scale(d2, 100); break;
            default: goto perChannel;
        }
        // what the ticks need from the voice settings
        shiftSemis = detuneCents / 100.0f + octaveShift * 12.0f;
        tremoloAmount = tremoloDepth / 100.0f * (tremoloOn / 127.0f) * 0.5f;
        for (uint8_t i = 0; i < 9; i++) chan[i].pitchDirty = true;
        return;
    perChannel:
        if (ch >= 9)
            return;
        Channel &c = chan[ch];
        switch (d1) {
            case 1:
                c.modWheel = d2;
                break;
            case 76: c.vibStep = stepOf(scale(d2, 100)); return;   // 0..10 Hz
            case 77: c.vibDepth = d2; break;                        // 0..2 semitones
            case 85: c.vibDelayMs = scale(d2, 2000); return;
            case 5: {       // the glide speed, on a squared curve
                float n = d2 / 127.0f;
                c.portaSpeed = PORTA_MIN + (PORTA_MAX - PORTA_MIN) * n * n;
                break;
            }
            case 7:
            case 11:
                c.expression = d2;
                updateChannel(ch);
                break;
            case 64:
                c.sustain = d2 >= 64;
                if (!c.sustain && c.pendingRelease && c.active)
                    releaseVoice(ch);
                break;
            case 65:
                c.portaOn = d2 >= 64;
                break;
            case 120:
                allNotesOffChannel(ch);
                break;
            case 121:       // the channel's controllers (the Pi3 also clears FX; the voice settings stay)
                resetAllControllers(ch);
                updateChannel(ch);
                break;
            case 123:
                if (c.sustain) {
                    if (c.active) c.pendingRelease = true;
                } else {
                    allNotesOffChannel(ch);
                }
                break;
        }
        // the vibrato's peak (CC 1 x CC 77: 2 semitones at both 127)
        c.vibAmount = c.modWheel * (c.vibDepth * (2.0f / 127.0f / 127.0f));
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
        for (uint8_t ch = 0; ch < 9; ch++) {
            updateEnvelope(ch, now);
            updateChannel(ch);
        }
    }
    for (uint8_t c = 0; c < 3; c++) {
        if (ledOnTime[c] && now - ledOnTime[c] >= LED_FLASH_MS) {
            Ym.setLED(c, true);     // off
            ledOnTime[c] = 0;
        }
    }
}

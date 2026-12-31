// benbaker76 (https://github.com/benbaker76)
//
// MIDI synth: the MONO mode of the YM2149F-Pi3 firmware (Chiptune-Anamnesis/
// YM2149F-Pi3, src/midi_handler.cpp, voice_manager.cpp, effects.cpp), the
// descendant of the board maker's Pro Micro firmware (Chiptune-Anamnesis/
// ym2149f-turbo-sound-x3), cut down to what fits a 32u4: its MIDI_CC_MAP.md's
// performance, vibrato, voice-setting, ADSR and tremolo controls. MIDI
// channel 1..9 = chip (ch / 3), voice (ch % 3). See README.md.

#ifndef MidiSynth_h
#define MidiSynth_h

#include <Arduino.h>
#include "YM2149.h"

class MidiSynthClass {
  public:
    explicit MidiSynthClass(YM2149 &ym) : Ym(ym) {}

    void begin();                       // power-up: controllers reset, then takeOver()
    void takeOver();                    // chips for MIDI: tones on, noise off, voices silent
    void forget();                      // drop the voices without writing (the register player took over)
    void message(uint8_t status, uint8_t d1, uint8_t d2);   // a channel message
    void realtime(uint8_t b);           // 0xF8..0xFF
    void update();                      // call often: the 3 ms modulation tick, LEDs

  private:
    YM2149 &Ym;

    enum EnvStage : uint8_t { ENV_OFF, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };

    struct Channel {                    // channel ch = voice ch % 3 of chip ch / 3 (MONO)
        bool     active;                // voiceActive
        bool     pendingRelease;        // held by the sustain pedal
        bool     sustain;               // CC 64
        bool     portaOn;               // CC 65
        bool     pitchDirty;            // note, bend or shift changed: the period again
        uint8_t  note;                  // voiceNote
        uint8_t  volume;                // voiceVol (from the velocity)
        uint8_t  expression;            // CC 7 / CC 11
        uint8_t  modWheel;              // CC 1: the vibrato's intensity
        uint8_t  mixer;                 // CC 112: 1 tone, 2 noise, 4 envelope (AY voice controls)
        uint8_t  level;                 // CC 113: 1..15 a fixed YM level, 0 the velocity's
        uint8_t  vibDepth;              // CC 77: 0..127 = 0..2 semitones (default 32: 50 cents)
        uint16_t vibDelayMs;            // CC 85: 0..2000 ms
        uint16_t vibStep;               // CC 76: phase a tick (a cycle = 65536), 0..10 Hz (default 7.0)
        float    vibAmount;             // semitones at the peak: mod wheel x depth
        EnvStage envStage;              // the ADSR (CC 18-21)
        uint16_t expressionSmooth;      // x 256
        float    bendSemis;             // pitch bend, semitones
        uint16_t portaSpeed;            // CC 5: of the way a tick, x 65536
        uint16_t curPeriod;             // the gliding period (portamento), x 16
        uint16_t basePeriod;            // the note with detune and octave shift, x 16
        uint16_t period;                // the period written
        uint16_t vibPhase;              // a cycle = 65536
        uint16_t tremoloPhase;          // a cycle = 65536
        uint16_t envLevel;              // 0..65535 (the Pi3's 0..1)
        unsigned long vibStart;         // the note's start (the vibrato delay)
        unsigned long envLast;
        int16_t  writtenPeriod;         // what the chip has (-1: unknown)
        int8_t   writtenVolume;
    };
    Channel chan[9];
    uint8_t  chipMixer[3];              // R7 as written (takeOver: tones on, noise off, ports inputs)
    uint8_t  envMsb[3];                 // CC 115, until CC 116

    // the voice settings, all 9 voices at once (CC 14-16, 18-24), kept as
    // what each tick needs (set by begin(): the object is a global, zeroed first)
    float    shiftSemis;            // CC 14 detune (-50..+50 cents) + CC 15 octave (-3..+3)
    int8_t   detuneCents, octaveShift;
    uint8_t  maxVolume;                 // CC 16
    uint8_t  envAttack, envDecay, envSustain, envRelease;  // CC 18-21
    uint8_t  tremoloOn, tremoloDepth;  // CC 22 intensity, CC 24 percent
    uint16_t tremoloStep;               // CC 23: phase a tick, 1.0..15.0 Hz (default 7.0)
    uint16_t tremoloAmount;             // the volume's swing, depth x intensity / 2, x 32768
    unsigned long lastTick = 0;
    unsigned long ledOnTime[3] = {0, 0, 0};

    void noteOn(uint8_t ch, uint8_t note, uint8_t vel);
    void noteOff(uint8_t ch, uint8_t note);
    void updateChannel(uint8_t ch);
    void setVoice(uint8_t ch, uint16_t period, uint8_t volume);
    void stopVoice(uint8_t ch);
    void allNotesOffChannel(uint8_t ch);
    void allNotesOffPanic();
    void resetAllControllers(uint8_t ch);
    void resetVoiceSettings();
    void updateEnvelope(uint8_t ch, unsigned long now);
    void releaseVoice(uint8_t ch);
};

typedef MidiSynthClass MidiSynth;

#endif

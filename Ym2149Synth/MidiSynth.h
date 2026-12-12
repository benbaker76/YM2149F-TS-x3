// benbaker76 (https://github.com/benbaker76)
//
// MIDI synth: the MONO mode of the YM2149F-Pi3 firmware (Chiptune-Anamnesis/
// YM2149F-Pi3, src/midi_handler.cpp, voice_manager.cpp, effects.cpp), the
// descendant of the board maker's Pro Micro firmware (Chiptune-Anamnesis/
// ym2149f-turbo-sound-x3), cut down to what fits a 32u4 and what VortexTracker
// sends. MIDI channel 1..9 = chip (ch / 3), voice (ch % 3). See README.md.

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

    struct Channel {                    // channel ch = voice ch % 3 of chip ch / 3 (MONO)
        bool     active;                // voiceActive
        bool     pendingRelease;        // held by the sustain pedal
        bool     sustain;               // CC 64
        bool     periodDirty;           // note or bend changed
        uint8_t  note;                  // voiceNote
        uint8_t  volume;                // voiceVol (from the velocity)
        uint8_t  expression;            // CC 7 / CC 11
        float    expressionSmooth;
        float    bendSemis;             // pitch bend, semitones
        uint16_t period;                // period to write
        int16_t  writtenPeriod;         // what the chip has (-1: unknown)
        int8_t   writtenVolume;
    };
    Channel chan[9];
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
};

typedef MidiSynthClass MidiSynth;

#endif

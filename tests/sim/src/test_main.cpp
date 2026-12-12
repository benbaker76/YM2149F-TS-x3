// Test scenarios for the simavr runner. Each scenario starts with a marker
// (GPIOR0); tests/sim/check.py checks the bus writes the runner decodes
// between markers. The sketch runs as on the board: setup(), then loop() with
// the test feeding its serial ports and USB MIDI.

#include <Arduino.h>
#include <string.h>
#include "TestStream.h"
#include "MIDIUSB.h"
#include "../../../Ym2149Synth/YMPlayerSerial.h"

TestStream testSerial, testSerial1;
TestMidiUsb MidiUSB;

void sketch_setup();
void sketch_loop();

#define MARK(x) (GPIOR0 = (x))

static void runFor(uint16_t ms)
{
    uint32_t t0 = millis();
    while (millis() - t0 < ms)
        sketch_loop();
}

static uint8_t pk[YM_PACKET_SIZE];
static uint8_t fr[16];

static void frameReset()
{
    memset(fr, 0, sizeof fr);
    fr[0] = 0x1C; fr[1] = 0x01;     // A period 0x11C
    fr[2] = 0x40; fr[3] = 0x02;     // B period 0x240
    fr[4] = 0x80; fr[5] = 0x03;     // C period 0x380
    fr[7] = 0x38;                   // tones on
    fr[13] = 0xFF;                  // shape unchanged
}

static void sendFrame(uint8_t b0)
{
    pk[0] = b0;
    memcpy(pk + 1, fr, 16);
    testSerial.feed(pk, YM_PACKET_SIZE);
    sketch_loop();
}

static void usb(uint8_t s, uint8_t d1, uint8_t d2)
{
    MidiUSB.push(s >> 4, s, d1, d2);
    sketch_loop();
}

static void usbRt(uint8_t b)
{
    MidiUSB.push(0x0F, b, 0, 0);
    sketch_loop();
}

int main()
{
    init();                 // Arduino timers (millis); no USB
    sketch_setup();
    MARK(1);
    runFor(5);

    // ---- phase 1: effects ---------------------------------------------------

    // 10: SID voice, chip 0 voice A, level 12, predivisor 4, count 77
    // (7979.2 Hz), three frames, then a frame without it (11)
    MARK(10);
    for (uint8_t i = 0; i < 3; i++) {
        frameReset();
        fr[1] |= 0x10;              // slot 1: SID (type 00), voice A
        fr[6] = (1 << 5) | 5;       // predivisor 4, noise 5
        fr[14] = 77;
        fr[8] = 12;
        sendFrame(0);
        runFor(20);
    }
    MARK(11);
    frameReset();
    fr[8] = 9;
    sendFrame(0);
    runFor(20);

    // 20: DigiDrum (YM6), chip 1 voice B, sample 21 (85 samples),
    // predivisor 4, count 56 (10971.4 Hz), one frame
    MARK(20);
    frameReset();
    fr[3] |= 0x60;                  // slot 2: DigiDrum (type 01), voice B
    fr[8] = (1 << 5) | 3;           // slot 2 predivisor 4; A volume 3
    fr[15] = 56;
    fr[9] = 21;
    sendFrame(1);
    runFor(20);

    // 21: DigiDrum across frames: chip 1 voice B, sample 8 (2108 samples),
    // predivisor 4, count 28 (21942.9 Hz, ~96 ms); frames every 20 ms
    // without effects (B volume 7)
    MARK(21);
    frameReset();
    fr[3] |= 0x60;
    fr[8] = (1 << 5) | 3;
    fr[15] = 28;
    fr[9] = 8;
    sendFrame(1);
    runFor(20);
    for (uint8_t i = 0; i < 6; i++) {
        frameReset();
        fr[9] = 7;
        sendFrame(1);
        runFor(20);
    }

    // 22: YM5 coding (packet bit 7), chip 2: slot 1 SID on A, level 10,
    // predivisor 16, count 200 (768 Hz); slot 2 DigiDrum on C, sample 19
    // (147 samples), predivisor 4, count 100 (6144 Hz); then a restart of
    // the drum 10 ms later (23)
    MARK(22);
    frameReset();
    fr[1] |= 0x10;
    fr[6] = (3 << 5);
    fr[14] = 200;
    fr[8] = (1 << 5) | 10;          // slot 2 predivisor 4 | A level 10
    fr[3] |= 0x30;
    fr[15] = 100;
    fr[10] = 19;
    sendFrame(0x80 | 2);
    runFor(10);
    MARK(23);
    sendFrame(0x80 | 2);
    runFor(40);
    frameReset();
    sendFrame(0x80 | 2);
    runFor(5);

    // 30: rate 0: predivisor 0 (SID) and count 0 (DigiDrum): no effect
    MARK(30);
    frameReset();
    fr[1] |= 0x10;
    fr[6] = 0x05;                   // predivisor 0
    fr[14] = 77;
    fr[8] = 12;
    fr[3] |= 0x60;                  // DigiDrum on B, count 0
    fr[15] = 0;
    fr[9] = 0x14;                   // B: envelope | 4
    fr[13] = 0x0A;
    sendFrame(0);
    runFor(10);

    // 40: Sinus-SID chip 2 voice C level 15, predivisor 10, count 50
    // (4915.2 Hz), and Sync-Buzzer on voice A, R8 0x1E (envelope, shape 14),
    // predivisor 50, count 100 (491.52 Hz); two frames, then none (41)
    MARK(40);
    for (uint8_t i = 0; i < 2; i++) {
        frameReset();
        fr[1] |= 0x80 | 0x30;       // slot 1: Sinus-SID, voice C
        fr[6] = (2 << 5);
        fr[14] = 50;
        fr[10] = 15;
        fr[3] |= 0xC0 | 0x10;       // slot 2: Sync-Buzzer, voice A
        fr[8] = (4 << 5) | 0x1E;
        fr[15] = 100;
        sendFrame(2);
        runFor(20);
    }
    MARK(41);
    frameReset();
    sendFrame(2);
    runFor(10);

    // 50: interrupt worst case: on every chip, DigiDrums on A, B and C and
    // the Sync-Buzzer, all at predivisor 4, count 1 (614400 Hz): 12
    // register writes every interrupt
    MARK(50);
    cli();                          // start them all in the same tick
    for (uint8_t c = 0; c < 3; c++) {
        frameReset();
        fr[1] |= 0x40 | 0x10;       // DigiDrum A
        fr[6] = (1 << 5);
        fr[14] = 1;
        fr[3] |= 0x40 | 0x20;       // DigiDrum B
        fr[8] = (1 << 5) | 9;       // predivisor 4 | sample 9
        fr[15] = 1;
        fr[9] = 9;
        sendFrame(c);
        frameReset();
        fr[1] |= 0x40 | 0x30;       // DigiDrum C
        fr[6] = (1 << 5);
        fr[14] = 1;
        fr[10] = 9;
        fr[3] |= 0xC0 | 0x10;       // Sync-Buzzer (A's R8 & 15 = 9)
        fr[8] = (1 << 5) | 9;
        fr[15] = 1;
        sendFrame(c);
    }
    sei();
    runFor(4);
    MARK(51);
    // 51: the realistic maximum: two effects per chip (YM6 starts two per
    // frame), DigiDrums on A and B at 21942.9 Hz
    for (uint8_t c = 0; c < 3; c++) {
        frameReset();
        fr[1] |= 0x40 | 0x10;
        fr[6] = (1 << 5);
        fr[14] = 28;
        fr[3] |= 0x40 | 0x20;
        fr[8] = (1 << 5) | 9;
        fr[15] = 28;
        fr[9] = 9;
        sendFrame(c);
    }
    runFor(20);
    // 52: a heavy but plausible load: on every chip a SID voice on A
    // (predivisor 4, count 154: 3990 Hz, level 13) and a DigiDrum on B
    // (predivisor 4, count 77: 7979 Hz)
    MARK(52);
    for (uint8_t c = 0; c < 3; c++) {
        frameReset();
        fr[1] |= 0x10;
        fr[6] = (1 << 5);
        fr[14] = 154;
        fr[3] |= 0x40 | 0x20;
        fr[8] = (1 << 5) | 13;
        fr[15] = 77;
        fr[9] = 9;
        sendFrame(c);
    }
    runFor(30);

    // ---- phase 2: MIDI ------------------------------------------------------

    // 60: the tracker's start: Start, CC 70 = 80 (MONO) on channel 1
    MARK(60);
    usbRt(0xFA);
    usb(0xB0, 70, 80);
    runFor(5);

    // 61: Note On ch 1, A4 (69), velocity 127
    MARK(61);
    usb(0x90, 69, 127);
    runFor(5);

    // 62: bends: +1 semitone (12288), then -2 (0), then centre
    MARK(62);
    usb(0xE0, 12288 & 0x7F, 12288 >> 7);
    runFor(5);
    MARK(162);
    usb(0xE0, 0, 0);
    runFor(5);
    MARK(163);
    usb(0xE0, 0, 64);
    runFor(5);

    // 63: CC 7 = 64 on ch 1 (expression, smoothed every 3 ms)
    MARK(63);
    usb(0xB0, 7, 64);
    runFor(60);

    // 64: ch 5 (chip 1 B): note 60 vel 64, then legato as the tracker does
    // it: Note On 62 vel 100, then Note Off 60 (ignored in MONO)
    MARK(64);
    usb(0x94, 60, 64);
    runFor(5);
    MARK(164);
    usb(0x94, 62, 100);
    usb(0x84, 60, 0);
    runFor(5);

    // 65: CC 17 = 100 (noise) on ch 4
    MARK(65);
    usb(0xB3, 17, 100);
    runFor(2);

    // 66: CC 74 = 27, CC 75 = 80 (envelope)
    MARK(66);
    usb(0xB0, 74, 27);
    usb(0xB0, 75, 80);
    runFor(2);

    // 67: Note Off ch 1 note 69
    MARK(67);
    usb(0x80, 69, 0);
    runFor(2);

    // 68: CC 123 on ch 5
    MARK(68);
    usb(0xB4, 123, 0);
    runFor(2);

    // 69: range: ch 9 (chip 2 C) note 5 (-> 29), then note 120 (-> 108)
    MARK(69);
    usb(0x98, 5, 127);
    runFor(2);
    MARK(169);
    usb(0x98, 120, 127);
    runFor(2);

    // 70: Stop: all voices silenced
    MARK(70);
    usbRt(0xFC);
    runFor(2);

    // 71: a note, then a register packet takes over; MIDI writes nothing more
    MARK(71);
    usb(0x90, 72, 127);
    runFor(5);
    MARK(171);
    frameReset();
    fr[8] = 11;
    sendFrame(0);
    runFor(20);
    // 72: a MIDI note takes the chips back
    MARK(72);
    usb(0x91, 64, 127);
    runFor(5);

    // 73: a partial packet (5 bytes), a 20 ms gap, then a whole one: the
    // partial one is dropped
    MARK(73);
    frameReset();
    fr[9] = 13;
    pk[0] = 1;
    memcpy(pk + 1, fr, 16);
    testSerial.feed(pk, 5);
    sketch_loop();
    runFor(20);
    sendFrame(1);
    runFor(5);

    // 74: DIN MIDI on Serial1: ch 2 Note On 69 vel 127, running status Note
    // Off (vel 0); a program change in between is skipped
    MARK(74);
    {
        static const uint8_t din[] = {0x91, 69, 127, 0xC1, 5, 0x91, 69, 0};
        testSerial1.feed(din, 3);
        runFor(3);
        MARK(174);
        testSerial1.feed(din + 3, 5);
        runFor(3);
    }

    // 75: CC 121 after a bend: the controllers reset, the next 3 ms update
    // re-centres the pitch (ch 3 = chip 0 C, note 69)
    MARK(75);
    usb(0x92, 69, 127);
    usb(0xE2, 0, 96);               // +1 semitone
    runFor(5);
    MARK(175);
    usb(0xB2, 121, 0);
    runFor(5);

    // 76: sustain: Note Off held, CC 123 held, released by CC 64 off
    MARK(76);
    usb(0xB2, 64, 127);
    usb(0x82, 69, 0);
    usb(0xB2, 123, 0);
    runFor(5);
    MARK(176);
    usb(0xB2, 64, 0);
    runFor(2);

    // 77: the tracker's Panic: CC 120 + 123 on channels 1-16, then Stop
    MARK(77);
    usb(0x95, 50, 127);             // something playing on ch 6 (chip 1 C)
    runFor(2);
    MARK(177);
    for (uint8_t ch = 0; ch < 16; ch++) {
        usb(0xB0 | ch, 120, 0);
        usb(0xB0 | ch, 123, 0);
    }
    usbRt(0xFC);
    runFor(2);

    MARK(255);
    cli();
    for (;;) {}
}

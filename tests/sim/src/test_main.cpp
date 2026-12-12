// Test scenarios for the simavr runner. Each scenario starts with a marker
// (GPIOR0); tests/sim/check.py checks the bus writes the runner decodes
// between markers. The sketch runs as on the board: setup(), then loop() with
// the test feeding its serial port.

#include <Arduino.h>
#include <string.h>
#include "TestStream.h"
#include "../../../Ym2149Synth/YMPlayerSerial.h"

TestStream testSerial;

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

    MARK(255);
    cli();
    for (;;) {}
}

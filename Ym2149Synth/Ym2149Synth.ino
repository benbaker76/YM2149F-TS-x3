/*
 * YM2149F Turbo Sound x3 firmware (ATmega32u4, three YM2149F at 2 MHz)
 *
 * Two inputs, one firmware:
 *  - the serial register player: 17-byte packets on the USB serial port
 *    (CDC), see YMPlayerSerial.h;
 *  - MIDI on USB (MIDIUSB, a class-compliant MIDI port next to the serial
 *    port) and on DIN (Serial1, 31250 baud), see MidiSynth.h.
 * The last input to arrive drives the chips: a register packet takes them
 * over from MIDI (held notes are dropped), a MIDI channel message or
 * Start/Continue/Stop takes them over from the player (effects stop, the
 * chips are silenced and set up for notes). MIDI clock and active sensing
 * change nothing.
 *
 * Based on Ym2149Synth, Copyright (c) 2016 Timothy Lamb (trash80), http://trash80.com
 * benbaker76 (https://github.com/benbaker76)
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 */

#include <MIDIUSB.h>
#include "YM2149.h"
#include "YMPlayerSerial.h"
#include "MidiSynth.h"

YM2149 ym;
YMPlayerSerial player(ym);
MidiSynth synth(ym);

enum class Input : uint8_t { Midi, Player };
Input input = Input::Midi;

// A packet's bytes arrive together (the host writes each frame's packets in
// one go); a partial packet older than this is dropped, so a lost byte costs
// one frame instead of shifting every packet after it.
constexpr uint8_t PACKET_GAP_MS = 8;

uint8_t packet[YM_PACKET_SIZE];
uint8_t packetLength = 0;
unsigned long packetTime = 0;

void midiInput()
{
    if (input != Input::Midi) {
        player.stopEffects();
        synth.takeOver();
        input = Input::Midi;
    }
}

void midiMessage(uint8_t status, uint8_t d1, uint8_t d2)
{
    midiInput();
    synth.message(status, d1, d2);
}

void midiRealtime(uint8_t b)
{
    if (b == 0xFA || b == 0xFB || b == 0xFC) {
        midiInput();
        synth.realtime(b);
    }
}

void pollPlayer()
{
    int n = Serial.available();
    if (packetLength && n <= 0 && millis() - packetTime > PACKET_GAP_MS)
        packetLength = 0;
    while (n-- > 0) {
        packet[packetLength++] = (uint8_t)Serial.read();
        packetTime = millis();
        if (packetLength == YM_PACKET_SIZE) {
            packetLength = 0;
            if ((packet[0] & (uint8_t)~YM_PACKET_YM5) > 2)
                continue;
            if (input != Input::Player) {
                synth.forget();
                input = Input::Player;
            }
            player.handlePacket(packet);
        }
    }
}

void pollUsbMidi()
{
    for (;;) {
        midiEventPacket_t rx = MidiUSB.read();
        if (!rx.header)
            break;
        switch (rx.header & 0x0F) {         // code index number
            case 0x8: case 0x9: case 0xB: case 0xE:
                midiMessage(rx.byte1, rx.byte2, rx.byte3);
                break;
            case 0x5: case 0xF:             // single byte (real-time)
                if (rx.byte1 >= 0xF8)
                    midiRealtime(rx.byte1);
                break;
        }
    }
}

// DIN MIDI: the Pi3's parseSerialMidi (running status), with program change
// and channel pressure (one data byte) skipped properly.
void pollDinMidi()
{
    static uint8_t status = 0, d1 = 0, state = 0;   // state: 0 wait status, 1 wait d1, 2 wait d2
    while (Serial1.available() > 0) {
        uint8_t b = (uint8_t)Serial1.read();
        if (b >= 0xF8) {
            midiRealtime(b);
        } else if (b >= 0xF0) {
            state = 0;
        } else if (b & 0x80) {
            status = b;
            state = 1;
        } else if (state == 1) {
            if ((status & 0xE0) == 0xC0) {      // 0xC0, 0xD0: one data byte, ignored
                continue;
            }
            d1 = b;
            state = 2;
        } else if (state == 2) {
            midiMessage(status, d1, b);
            state = 1;
        }
    }
}

void setup()
{
    ym.begin();
    for (uint8_t c = 0; c < 3; c++) {
        ym.setPortIO(c, 1, 1);     // both I/O ports outputs
        ym.setPin(c, 0, 1);        // port A bit 0 high
    }
    synth.begin();
    player.begin();

    Serial.begin(2000000);         // USB CDC: the rate is ignored
    Serial1.begin(31250);
}

void loop()
{
    pollPlayer();
    pollUsbMidi();
    pollDinMidi();
    synth.update();
}

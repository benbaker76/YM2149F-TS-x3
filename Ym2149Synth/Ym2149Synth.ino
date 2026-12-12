/*
 * YM2149F Turbo Sound x3 firmware (ATmega32u4, three YM2149F at 2 MHz)
 *
 * The serial register player: 17-byte packets on the USB serial port (CDC),
 * see YMPlayerSerial.h, with the YM5/YM6 special effects.
 *
 * Based on Ym2149Synth, Copyright (c) 2016 Timothy Lamb (trash80), http://trash80.com
 * benbaker76 (https://github.com/benbaker76)
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your option)
 * any later version.
 */

#include "YM2149.h"
#include "YMPlayerSerial.h"

YM2149 ym;
YMPlayerSerial player(ym);

// A packet's bytes arrive together (the host writes each frame's packets in
// one go); a partial packet older than this is dropped, so a lost byte costs
// one frame instead of shifting every packet after it.
constexpr uint8_t PACKET_GAP_MS = 8;

uint8_t packet[YM_PACKET_SIZE];
uint8_t packetLength = 0;
unsigned long packetTime = 0;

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
            player.handlePacket(packet);
        }
    }
}

void setup()
{
    ym.begin();
    for (uint8_t c = 0; c < 3; c++) {
        ym.setPortIO(c, 1, 1);     // both I/O ports outputs
        ym.setPin(c, 0, 1);        // port A bit 0 high
        ym.mute(c);
        ym.write(c, YM2149::REG_MIXER, 0xF8);
    }
    player.begin();

    Serial.begin(2000000);         // USB CDC: the rate is ignored
}

void loop()
{
    pollPlayer();
}

# YM2149F Turbo Sound x3
YM2149F Turbo Sound x3 Synthesizer: three YM2149F (2 MHz) on an ATmega32u4 (Pro Micro).

![](/images/YM2149FTSX3.png)

One firmware (`Ym2149Synth/`) does both:

* the **serial register player**: a PC streams YM frames over the USB serial port, with
  the Atari ST special effects of YM5/YM6 files (SID voice, DigiDrum, Sinus-SID,
  Sync-Buzzer);
* a **MIDI synth**: the MONO mode of the YM2149F-Pi3 firmware and the controls of its
  [MIDI_CC_MAP.md](https://github.com/Chiptune-Anamnesis/YM2149F-Pi3/blob/main/MIDI_CC_MAP.md)
  that fit the 32u4, on USB MIDI and DIN MIDI.

The board shows up as a USB serial port *and* a USB MIDI port. Whichever input spoke last
drives the chips: a register packet takes them over from MIDI (held notes are dropped); a
MIDI channel message or Start / Continue / Stop takes them back (the effects stop, the
chips are silenced and set up for notes). MIDI clock and active sensing change nothing.
(The old `YMPLAYER` compile switch is gone: there is nothing to choose at build time.)

## Building

Arduino IDE or PlatformIO, board Arduino Micro or Leonardo (the Pro Micro's bootloader
and pinout), library [MIDIUSB](https://github.com/arduino-libraries/MIDIUSB). The two
give the same firmware under different USB names: Micro (2341:8037, "Arduino Micro") keeps
the port Windows gave a board that had Micro firmware, Leonardo (2341:8036) gets a new one.
The firmware fills all but about 150 bytes of the 28 KB below the bootloader (0x7000): never write there.
With PlatformIO:

```ini
[platformio]
src_dir = Ym2149Synth

[env:leonardo]
platform = atmelavr
board = leonardo
framework = arduino
lib_deps = arduino-libraries/MIDIUSB
```

Flash 25.7 KB of 28 KB, RAM 1020 bytes of 2.5 KB (the rest is stack).

## Playing YM files: `player/ymplay.py`

A Python player for the serial register player (Windows, Linux, macOS; Python 3.8+,
`pip install pyserial`):

```
python player/ymplay.py player/songs/WARHAWK.YM       one song, on chip 0 (--chip N)
python player/ymplay.py tune.1.ym tune.2.ym          tune.1/2/3.ym: one chip each, together
python player/ymplay.py player/songs --shuffle       a folder, in random order
python player/ymplay.py --list                       serial ports (the board is marked)
```

Keys: space pause, n next, p previous, q quit. `--loop` loops each song at its loop frame.
The board's port is found by its USB ID; `--port COM5` picks one.

* Formats: YM2!, YM3!, YM3b, YM5!, YM6!, LHA-compressed (as YM files usually are; the
  decoder is built in) or not. YM4 isn't supported (nor by ST-Sound).
* YM5 files are sent with bit 7 of the chip byte (their fixed effect slots); YM2's Mad Max
  DigiDrums are recoded as YM6 DigiDrums.
* Songs made for another clock (1.7734 MHz ZX Spectrum, 1 MHz Amstrad CPC...) are retuned
  for the board's 2 MHz: tone, noise and envelope periods scaled (`--no-retune` sends
  them as they are).
* Frames are timed against `time.perf_counter` (within 0.1 ms of the 20 ms at 50 Hz).

## Serial register player

USB serial (CDC; the baud rate is ignored). One 17-byte packet per chip per frame, no
framing:

| Byte | Contents |
|------|----------|
| 0 | chip 0..2; bit 7 set: the frame uses YM5 effect coding (below). Other values: the packet is ignored |
| 1..14 | R0..R13 of the frame. Each is masked to its field; R7 & 0x3F: the I/O ports stay inputs, as in the maker's firmware (set to outputs, as Atari ST YM files often have them, the board is silent). **R13 = 0xFF: the shape is unchanged** and R13 is not written (writing R13 restarts the envelope), as in YM files |
| 15, 16 | R14, R15: the YM format's virtual registers, the timer counts of the special effects (0 = none) |

A packet's bytes are expected together: a partial packet is dropped after 8 ms without
bytes, so a lost byte costs one frame.

### Special effects

As [ST-Sound](https://github.com/arnaud-carre/StSound) plays them. Each frame stops the
SID voices and the sync-buzzer, then starts up to two effects:

| | code | MFP predivisor | count |
|---|---|---|---|
| slot 1 | R1 b7-b4 | R6 b7-b5 | R14 |
| slot 2 | R3 b7-b4 | R8 b7-b5 | R15 |

Code b5-b4: voice A/B/C (0 = no effect). Code b7-b6 (YM6): 00 SID voice, 01 DigiDrum,
10 Sinus-SID, 11 Sync-Buzzer. YM5 files have no type bits: slot 1 is always a SID voice,
slot 2 a DigiDrum; set bit 7 of byte 0 for them (a host that sends 0..2 gets YM6 coding).
Predivisors {stop, 4, 10, 16, 50, 64, 100, 200}; timer rate = 2457600 / (predivisor ×
count) Hz; a rate of 0 starts nothing. The parameter is in R8+voice:

* **SID voice**: the voice's volume register alternates between R8+voice & 15 and 0 at the
  timer rate. The phase carries over while the next frames keep the SID on the voice.
* **DigiDrum**: sample R8+voice & 31, one sample per timer period through the volume
  register, the voice's tone and noise off, until the sample ends (frames don't stop it; a
  new DigiDrum restarts it). The samples are the 32 of ST-Sound's built-in (YM2 "Mad
  Max") set, stored as YM2149 volume steps (`tools/pack_digidrums.py`); a YM5/YM6 file's
  own samples are not sent by the host, so a file with other drums plays the wrong ones.
* **Sinus-SID**: not implemented in ST-Sound; here an 8-step sine of the voice's volume at
  the timer rate (best faith, from the YM6 notes).
* **Sync-Buzzer**: R13 is rewritten with the shape R8+voice & 15 at the timer rate,
  restarting the envelope.

While a SID voice, DigiDrum or Sinus-SID runs on a voice, the frame's R8+voice is the
effect's parameter and is not written to the chip.

The effects run in a Timer1 interrupt every 32 µs (`YMEffectsISR.S`), each with a
fractional phase stepped by its exact rate: rates are exact, events are late by under
one tick. Rates above 31.25 kHz (predivisor 4, count < 20) alias. Interrupt cost, measured
in simavr (cycles of 512 per tick): 21 with no effect; about 110 with one or two effects
running, +50 to 70 per register write; three chips each running a SID voice (4 kHz) and a
DigiDrum (8 kHz) average 420 (80% of the CPU). A tick whose interrupt runs past the next
one (several effects writing at once) is folded into the next interrupt, so rates hold and
the main loop keeps running.

## MIDI

USB MIDI and DIN MIDI (Serial1, 31250 baud). The MIDI code follows the
[YM2149F-Pi3](https://github.com/Chiptune-Anamnesis/YM2149F-Pi3) firmware, itself grown
from the board maker's own Pro Micro firmware,
[ym2149f-turbo-sound-x3](https://github.com/Chiptune-Anamnesis/ym2149f-turbo-sound-x3)
(Chiptune-Anamnesis / HobbyChop): its MONO mode, with the controls of the Pi3's
[MIDI_CC_MAP.md](https://github.com/Chiptune-Anamnesis/YM2149F-Pi3/blob/main/MIDI_CC_MAP.md)
that fit: vibrato, portamento, detune, octave, maximum volume, ADSR and tremolo. The 32u4
has no room for the Pi3's poly modes, pitch envelopes (CC 4, 9, 10, 25-27), FX (CC 28-60),
laser, unison, SID mode, samples, presets or display.

MIDI channel 1..9 = one voice each: chip (channel − 1) / 3, voice A/B/C = (channel − 1) % 3.

| Message | Effect |
|---------|--------|
| Note On | the voice plays the note: period = 2 MHz / (16 × f), notes below 9 or above 108 moved by octaves into 9..108, then up an octave while the period exceeds 4095 (lowest playable: B0). Volume from the velocity: 2 + 13 × (velocity / 127)^0.15, rounded (velocity 1 is already volume 8) |
| Note Off, Note On velocity 0 | stops the voice if it plays that note (MONO: the Note Off of a note already replaced is ignored) |
| Pitch Bend | ±2 semitones (centre 8192) on the voice's period (periods past 4095 are clamped) |
| CC 1 | mod wheel: vibrato intensity (with CC 76, 77, 85) |
| CC 5 | portamento time: the glide moves 0.005 + 0.495 × (value / 127)² of the way each 3 ms (default 0.05) |
| CC 7, CC 11 | expression: volume × (127 − (127 − e) × 0.3) / 127, with e smoothed (30% of the way per 3 ms update) |
| CC 14 | detune, −50..+50 cents (64 = none), all voices |
| CC 15 | octave shift, −3..+3 (64 = none), all voices |
| CC 16 | maximum volume, value × 15 / 127, all voices |
| CC 18, 19, 21 | attack, decay, release, all voices: a stage takes 1 + 15.6 × value ms (0: instant) |
| CC 20 | sustain level, value / 127 of the volume (127 = full), all voices |
| CC 22, 23, 24 | tremolo intensity (0 off), rate 1.0..15.0 Hz (default 7), depth 0..100% (default 50), all voices: the volume × (1 + sin × depth × intensity / 2) |
| CC 65 | portamento on (64..127) or off |
| CC 76, 77, 85 | the channel's vibrato rate 0..10 Hz (default 7), depth 0..2 semitones at full mod wheel (default 50 cents), delay 0..2 s from the note's start |
| CC 17 | noise period R6 = value × 31 / 127, all chips (no voice mixes noise in: the Pi3 doesn't either) |
| CC 64 | sustain: Note Offs (and CC 123) wait for the pedal's release |
| CC 70 | poly mode: accepted, MONO only (the Pi3's 64..95) |
| CC 74 | envelope period R11 = 127 − value, R12 = 0, all chips (the Pi3's envelope mode of CC 74) |
| CC 75 | envelope shape R13, all chips: value < 32 `\\\\`, < 64 `\/\/`, < 96 `////`, else `/\/\` (shapes 8, 10, 12, 14) |
| CC 112 | AY voice controls: the voice's mixer, value & 7: 1 tone, 2 noise, 4 the hardware envelope as its volume (default 1, tone only) |
| CC 113 | AY voice controls: the voice's exact YM level 1..15 (velocity, expression, ADSR and tremolo then don't apply); 0 = from the velocity (default) |
| CC 114 | AY voice controls: the noise period R6 of the channel's chip, 0..31 (CC 17 sets all chips) |
| CC 115, 116 | AY voice controls: the envelope period of the channel's chip, bits 7..13 then 0..6; written on CC 116 |
| CC 117 | AY voice controls: the envelope shape R13 of the channel's chip, 0..15 (restarts the envelope) |
| CC 120 | all sound off (the channel's voice) |
| CC 121 | reset controllers: bend, expression, sustain, mod wheel, portamento, the vibrato's rate, depth and delay, CC 112 and 113 (the voice settings, CC 14-24, stay) |
| CC 123 | all notes off (respecting sustain) |
| Start 0xFA, Continue 0xFB | reset controllers on channels 1-9 |
| Stop 0xFC | all voices silenced, controllers reset |

### AY voice controls (CC 112-117)

The Pi3's MIDI gives a voice a pitch and a volume: a square wave. AY music also mixes noise
into notes (drums, breathy sounds), plays the hardware envelope as a voice's volume (buzz
basses) and uses volumes 1..5, which the velocity curve can't reach (velocity 1 is already 8,
CC 7 takes off 30%). CC 112-117 add those, on numbers that MIDI leaves undefined and the
Pi3's map doesn't use, so a device without them ignores them and every other control means
what it did. Without them no voice mixes in noise or the envelope, as on the Pi3, and CC 17,
74 and 75 only set the chips' registers. The same controls are proposed for the YM2149F-Pi3
([pull request 2](https://github.com/Chiptune-Anamnesis/YM2149F-Pi3/pull/2)).

VortexTracker's notes mode sends them, which makes it play a module as exactly as the
register stream.

Differences from the Pi3: MONO only; CC 76, 77 and 85 set the vibrato as MIDI_CC_MAP.md
says (the Pi3 stores them, but its vibrato uses the menu's voice settings: 7 Hz, 50 cents, no
delay, the defaults here); bent periods are clamped rather than wrapped to 12 bits;
per-channel controllers answer on channels 1-9 only; registers are written when they
change rather than every 3 ms.

## Tests

`tests/host/run.sh` builds the MIDI synth on the PC against stubs that keep the register
writes, and checks notes, vibrato, detune, octave, maximum volume, portamento, ADSR,
tremolo, the vibrato delay and the AY voice controls.

`tests/sim/run.sh` builds a test firmware (the sketch with its serial ports and USB MIDI
fed by the test), runs it in [simavr](https://github.com/buserror/simavr) with a runner
that decodes the YM2149 bus from the pins, and checks the register writes: effect rates,
DigiDrum sample order, start/stop rules, MIDI periods, volumes and controllers, the input
switching, and the interrupt's cycle counts.

```sh
SIMAVR=/path/to/simavr PIO=pio tests/sim/run.sh
```

## Links
- [Ym2149Synth](https://github.com/trash80/Ym2149Synth) by [trash80](https://github.com/trash80) - Original project on which this is based
- [ym2149f-turbo-sound-x3](https://github.com/Chiptune-Anamnesis/ym2149f-turbo-sound-x3) - The board maker's firmware, the origin of the MIDI implementation
- [YM2149F-Pi3](https://github.com/Chiptune-Anamnesis/YM2149F-Pi3) - The maker's RP2040 board, whose MIDI implementation this follows
- [ST-Sound](https://github.com/arnaud-carre/StSound) by Arnaud Carré - YM file player, the reference for the special effects and the source of the DigiDrum samples
- [turbosound-x3-three-chip-ym2149f-sound](https://www.etsy.com/listing/4321064269/turbosound-x3-three-chip-ym2149f-sound) - Product page
- [HobbyChop](https://www.etsy.com/shop/HobbyChop) - Shop of the hardware creator
- [Chiptune-Anamnesis](https://github.com/Chiptune-Anamnesis) - GitHub home of the hardware creator

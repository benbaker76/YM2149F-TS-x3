#!/bin/sh
# Builds MidiSynth.cpp against the stubs (Arduino, YM2149: register writes kept)
# and runs midisynth_test: notes, vibrato, detune, octave, max volume, portamento,
# ADSR, tremolo, vibrato delay.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${BUILD:-$here/build}
mkdir -p "$out/src"
# the sketch's MidiSynth with the stubs' Arduino.h and YM2149.h
cp "$here/../../Ym2149Synth/MidiSynth.h" "$here/../../Ym2149Synth/MidiSynth.cpp" "$out/src/"
cp "$here/stubs/"*.h "$out/src/"
${CXX:-c++} -std=c++17 -O1 -Wall -I"$out/src" -o "$out/midisynth_test" "$here/midisynth_test.cpp" "$out/src/MidiSynth.cpp"
"$out/midisynth_test"

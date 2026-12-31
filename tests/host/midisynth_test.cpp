// MidiSynth on the host: the Pi3 MIDI controls, checked on the register
// writes it makes (tests/host/run.sh). Stubs stand in for Arduino and the chips.
#include "MidiSynth.h"
#include <cstdio>
unsigned long g_ms = 0;
static int checks = 0, failed = 0;
#define CHECK(c) do { checks++; if (!(c)) { failed++; std::printf("%d: CHECK failed: %s\n", __LINE__, #c); } } while (0)
YM2149 ym;
MidiSynth synth(ym);
int period(int ch) { return ym.r[ch / 3][(ch % 3) * 2] | (ym.r[ch / 3][(ch % 3) * 2 + 1] << 8); }
int vol(int ch) { return ym.r[ch / 3][8 + ch % 3]; }
void run(unsigned long ms) { for (unsigned long t = 0; t < ms; t++) { g_ms++; synth.update(); } }
void cc(int ch, int n, int v) { synth.message(0xB0 | ch, n, v); }
int main() {
    synth.begin();
    // a plain note: A4 on channel 1 at velocity 127 = 2 MHz / 16 / 440 = 284
    synth.message(0x90, 69, 127);
    run(10);
    CHECK(period(0) == 284);
    CHECK(vol(0) == 15);
    synth.message(0x80, 69, 0);
    CHECK(vol(0) == 0);

    // the mod wheel: vibrato of 50 cents at 7 Hz around 284
    synth.message(0x90, 69, 127);
    cc(0, 1, 127);
    int lo = 9999, hi = 0;
    for (int i = 0; i < 400; i++) { run(1); lo = std::min(lo, period(0)); hi = std::max(hi, period(0)); }
    std::printf("vibrato %d..%d\n", lo, hi);
    CHECK(lo < 284 && hi > 284);
    CHECK(hi - lo >= 12 && hi - lo <= 20);   // +-50 cents of 284: 276..292
    // CC 77 0: no depth
    cc(0, 77, 0); run(20);
    lo = 9999; hi = 0;
    for (int i = 0; i < 200; i++) { run(1); lo = std::min(lo, period(0)); hi = std::max(hi, period(0)); }
    CHECK(lo == 284 && hi == 284);
    cc(0, 121, 0);
    synth.message(0x80, 69, 0);

    // detune +50 cents, octave -1
    cc(0, 14, 127);
    synth.message(0x90, 69, 127); run(5);
    std::printf("detune +50: %d\n", period(0));
    CHECK(period(0) >= 274 && period(0) <= 278);   // 284 / 2^(50/1200) = 276
    cc(0, 14, 64); cc(0, 15, 43);  // octave: map(43,0,127,-3,3) = -1
    run(5);
    std::printf("octave -1: %d\n", period(0));
    CHECK(period(0) == 568);
    cc(0, 15, 64);
    synth.message(0x80, 69, 0);

    // max volume 127 -> 15, 64 -> 7
    cc(0, 16, 64);
    synth.message(0x90, 69, 127); run(5);
    CHECK(vol(0) == 7);
    cc(0, 16, 127);
    synth.message(0x80, 69, 0);

    // portamento: A4 -> A5 glides
    cc(0, 65, 127); cc(0, 5, 20);
    synth.message(0x90, 69, 127); run(10);
    CHECK(period(0) == 284);
    synth.message(0x90, 81, 127);
    run(3);
    int mid = period(0);
    run(2000);
    std::printf("glide: %d then %d\n", mid, period(0));
    CHECK(mid > 142 && mid < 284);
    CHECK(period(0) == 142);
    cc(0, 65, 0);
    synth.message(0x80, 81, 0);

    // ADSR: attack 64 (~1 s), sustain 64, release 32
    cc(0, 18, 64); cc(0, 19, 32); cc(0, 20, 64); cc(0, 21, 32);
    synth.message(0x90, 69, 127);
    run(3);
    int early = vol(0);
    run(500);
    int half = vol(0);
    run(3000);
    int sus = vol(0);
    std::printf("adsr: %d %d %d\n", early, half, sus);
    CHECK(early <= 1);
    CHECK(half >= 5 && half <= 10);
    CHECK(sus == 8);    // 15 x 64/127
    synth.message(0x80, 69, 0);
    run(100);
    CHECK(vol(0) > 0 && vol(0) < 8);  // releasing
    run(2000);
    CHECK(vol(0) == 0);
    cc(0, 18, 0); cc(0, 19, 0); cc(0, 20, 127); cc(0, 21, 0);

    // tremolo: on, 50% depth
    cc(0, 22, 127);
    synth.message(0x90, 69, 127);
    lo = 99; hi = 0;
    for (int i = 0; i < 400; i++) { run(1); lo = std::min(lo, vol(0)); hi = std::max(hi, vol(0)); }
    std::printf("tremolo %d..%d\n", lo, hi);
    CHECK(lo <= 12 && hi == 15);
    cc(0, 22, 0);
    synth.message(0x80, 69, 0);

    // CC 85: the vibrato waits
    cc(0, 1, 127); cc(0, 85, 64);  // ~1 s
    synth.message(0x90, 69, 127);
    lo = 9999; hi = 0;
    for (int i = 0; i < 800; i++) { run(1); lo = std::min(lo, period(0)); hi = std::max(hi, period(0)); }
    CHECK(lo == 284 && hi == 284);
    run(1000);
    lo = 9999; hi = 0;
    for (int i = 0; i < 300; i++) { run(1); lo = std::min(lo, period(0)); hi = std::max(hi, period(0)); }
    CHECK(hi - lo >= 12);
    cc(0, 1, 0); cc(0, 85, 0);
    synth.message(0x80, 69, 0);

    // the AY voice controls (CC 112-117): channel 5 = chip 1, voice B
    synth.message(0x94, 60, 127); run(5);
    CHECK((ym.r[1][7] & 0x12) == 0x10);             // tone on, noise off (the default, as before)
    cc(4, 112, 3); run(1);                           // tone + noise
    CHECK((ym.r[1][7] & 0x12) == 0x00);
    CHECK((ym.r[0][7] & 0x3F) == 0x38);              // the other chips untouched
    cc(4, 112, 2); run(1);                           // noise only
    CHECK((ym.r[1][7] & 0x12) == 0x02);
    cc(4, 113, 3); run(5);                           // exactly level 3 (unreachable by velocity)
    CHECK(vol(4) == 3);
    cc(4, 112, 5); run(1);                           // tone + envelope: the envelope as volume
    CHECK(ym.r[1][9] == 0x10);
    cc(4, 114, 9); CHECK(ym.r[1][6] == 9 && ym.r[0][6] != 9);   // this chip's noise period
    cc(4, 114, 100); CHECK(ym.r[1][6] == 31);
    cc(4, 115, 2); cc(4, 116, 5);                    // envelope period (2 << 7) | 5 = 261
    CHECK(ym.r[1][11] == (261 & 0xFF) && ym.r[1][12] == (261 >> 8));
    cc(4, 117, 12); CHECK(ym.r[1][13] == 12);
    cc(4, 121, 0); run(5);                           // reset: tone only, the velocity's volume
    CHECK((ym.r[1][7] & 0x12) == 0x10);
    CHECK(vol(4) == 15);
    synth.message(0x84, 60, 0);

    std::printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}

/* Prints MidiSynth.cpp's note period and velocity tables, computed in single
 * precision as YM2149F-Pi3 computes them at run time:
 *   voice_manager.cpp initNotePeriodLUT():
 *     freq = 440.0f * powf(2.0f, (n - 69) / 12.0f);
 *     period = (uint16_t)(YM_CLOCK_HZ / (16.0f * freq) + 0.5f);   YM_CLOCK_HZ = 2000000.0f
 *   voice_manager.cpp noteOn():
 *     volume = uint8_t(velocityMin + powf(vel / 127.0f, velocityGamma) * (VELOCITY_MAX - velocityMin) + 0.5f)
 *     config.h: VELOCITY_GAMMA_DEFAULT 0.15f, VELOCITY_MIN_DEFAULT 2, VELOCITY_MAX 15
 * build: cc -O0 -ffloat-store -o gen gen_midi_tables.c -lm */
#include <math.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    const float clock = 2000000.0f;
    printf("const uint16_t notePeriod[128] PROGMEM = {");
    for (int n = 0; n < 128; n++) {
        volatile float freq = 440.0f * powf(2.0f, (n - 69) / 12.0f);
        volatile float p = clock / (16.0f * freq) + 0.5f;
        float frac = p - floorf(p);
        if (frac < 1e-4f || frac > 1 - 1e-4f) fprintf(stderr, "note %d close to a rounding edge: %f\n", n, p);
        printf("%s%u,", n % 12 ? " " : "\n    ", (unsigned)(uint16_t)p);
    }
    printf("\n};\n\nconst uint8_t velocityVolume[128] PROGMEM = {");
    for (int v = 0; v < 128; v++) {
        volatile float x = 2 + powf(v / 127.0f, 0.15f) * (15 - 2) + 0.5f;
        float frac = x - floorf(x);
        if (frac < 1e-4f || frac > 1 - 1e-4f) fprintf(stderr, "velocity %d close to a rounding edge: %f\n", v, x);
        printf("%s%u,", v % 16 ? " " : "\n    ", (unsigned)(uint8_t)x);
    }
    printf("\n};\n");
    return 0;
}

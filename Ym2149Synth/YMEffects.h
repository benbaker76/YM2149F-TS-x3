/* benbaker76 (https://github.com/benbaker76)
 *
 * The special-effects state shared by YMPlayerSerial.cpp (frames start and
 * stop effects) and YMEffectsISR.S (the Timer1 interrupt that runs them).
 * Plain #defines: included by both C++ and the assembler. */

#ifndef YMEffects_h
#define YMEffects_h

#define FX_TICK_US      32      /* Timer1 interrupt period (512 cycles at 16 MHz) */

#define FX_NONE         0
#define FX_SID          1
#define FX_DIGIDRUM     2
#define FX_SINUS_SID    3
#define FX_SYNC_BUZZER  4

/* struct FxVoice (ymFxVoice[9], chip * 3 + voice) */
#define FXV_TYPE        0       /* FX_NONE / FX_SID / FX_DIGIDRUM / FX_SINUS_SID */
#define FXV_LEVEL       1       /* SID / Sinus-SID volume 0..15 */
#define FXV_STATE       2       /* SID: 1 = at the volume, 0 = at 0; Sinus-SID: step 0..7 */
#define FXV_FRAC        3       /* 16 bits: timer phase, in 1/65536 of a timer period */
#define FXV_INC         5       /* 24 bits: timer periods per tick, 8.16 fixed point */
#define FXV_POS         8       /* 16 bits: DigiDrum sample (nibble index into digiDrumData) */
#define FXV_END         10      /* 16 bits: one past the drum's last sample */
#define FXV_SIZE        12

/* struct FxBuzzer (ymFxBuzzer[3], per chip) */
#define FXB_ON          0
#define FXB_SHAPE       1       /* R13 value */
#define FXB_FRAC        2
#define FXB_INC         4
#define FXB_SIZE        7

#endif

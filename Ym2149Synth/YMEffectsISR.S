; benbaker76 (https://github.com/benbaker76)
;
; Timer1 compare A interrupt (every FX_TICK_US): runs the YM5/YM6 special
; effects of YMPlayerSerial.cpp (state: YMEffects.h).
;
; For each chip with an effect (ymFxChips bit), for each voice with an
; effect: phase += increment (16-bit fraction, 24-bit 8.16 increment); the
; integer part n is the number of timer periods that ended in this tick:
;   SID        n odd: toggle between the volume and 0, write R8+voice
;   DigiDrum   pos += n; past the end: stop (the volume keeps the last
;              sample); else write the sample to R8+voice
;   Sinus-SID  step = (step + n) & 7, write ymSinusLevel[volume][step]
; then the sync-buzzer of the chip: n > 0: write R13 = shape (restarts the envelope).
;
; Written in assembly because the C++ version took 300 cycles per tick with
; one effect running and no write, and 600-830 with three or four writes
; (GCC saved two dozen registers and kept the loop state in memory); the tick
; is 512 cycles. Timings are in the README (measured with simavr, tests/sim).
;
; If an interrupt runs past the next compare match (many effects writing in
; the same tick), that pending match is cleared and the next interrupt counts
; two ticks (ymFxMissed): rates stay exact and the main loop keeps running.
;
; The bus: the interrupt only writes registers 8, 9, 10 and 13 with values
; 0..15, so data bits 4-7 (PD7, PE6, PB4, PB5) are cleared once and each byte
; only drives bit 0 PD1, bit 1 PD0, bit 2 PD4 and bit 3 PC6. The main
; program register writes run with interrupts off, so the bus is never
; mid-write here. Strobes as YM2149Class::write: BC1 PB6, BDIR PF5 (pulses
; of at least 4 cycles, 4 cycles between the address and data phases); chip
; select PF4/PF6/PF7 = 2 - chip (YM2149Class::selectYM).
;
; AVR GCC ABI: everything used is saved, r1 is cleared (the interrupted code
; may be between a MUL and its CLR R1).

#include <avr/io.h>
#include "YMEffects.h"

#define IO(x) _SFR_IO_ADDR(x)

    .extern ymFxVoice
    .extern ymFxBuzzer
    .extern ymFxChips
    .extern ymFxMissed
    .extern ymSinusLevel
    .extern digiDrumData
    .extern _ZN11YM2149Class11currentChipE      ; YM2149Class::currentChip

; PORTD bits for data bits 0..2 of a nibble (bit 0 PD1, bit 1 PD0, bit 2 PD4),
; 16-byte aligned so that lo8(nibbleD) + nibble does not carry.
    .section .progmem.data,"a",@progbits
    .balign 16
nibbleD:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    .byte ((\n & 1) << PD1) | (((\n >> 1) & 1) << PD0) | (((\n >> 2) & 1) << PD4)
    .endr

    .text

; Write r21 (0..15) to register \reg (8, 9, 10 or 13) of the selected chip.
; Uses r22, r23, r30, r31. 36 cycles.
.macro YMWRITE reg
    in    r22, IO(PORTD)                ; address phase
    andi  r22, ~(_BV(PD0) | _BV(PD1) | _BV(PD4))
    .if ((\reg & 1) << PD1) | (((\reg >> 1) & 1) << PD0) | (((\reg >> 2) & 1) << PD4)
    ori   r22, ((\reg & 1) << PD1) | (((\reg >> 1) & 1) << PD0) | (((\reg >> 2) & 1) << PD4)
    .endif
    out   IO(PORTD), r22
    sbi   IO(PORTC), PC6                ; register bit 3: 1 for 8..13
    sbi   IO(PORTB), PB6                ; BC1
    sbi   IO(PORTF), PF5                ; BDIR: latch the address
    ldi   r30, lo8(nibbleD)             ; (7 cycles: PORTD bits of the data)
    add   r30, r21
    ldi   r31, hi8(nibbleD)
    lpm   r23, Z
    andi  r22, ~(_BV(PD0) | _BV(PD1) | _BV(PD4))
    cbi   IO(PORTF), PF5
    cbi   IO(PORTB), PB6
    or    r22, r23                      ; (4 cycles between the phases)
    nop
    nop
    nop
    out   IO(PORTD), r22                ; data phase
    sbrs  r21, 3
    cbi   IO(PORTC), PC6
    sbi   IO(PORTF), PF5                ; BDIR: write
    nop
    nop
    nop
    nop
    cbi   IO(PORTF), PF5
.endm

; Select chip \chip (and tell YM2149Class::write about it). Uses r22.
.macro SELECT chip
    in    r22, IO(PORTF)
    andi  r22, ~(_BV(PF4) | _BV(PF6) | _BV(PF7))
    .if \chip == 0
    ori   r22, _BV(PF6)
    .elseif \chip == 1
    ori   r22, _BV(PF4)
    .endif
    out   IO(PORTF), r22
    ldi   r22, \chip
    sts   _ZN11YM2149Class11currentChipE, r22
.endm

; r18:r19 = phase + increment (stored back), r20 = timer periods ended
; (twice the increment when a tick was missed: r24 bit 0). Z flag: r20 == 0.
; Uses r17, r22, r23.
.macro ACCUMULATE frac, inc
    lds   r18, \frac
    lds   r19, \frac + 1
    lds   r22, \inc
    lds   r23, \inc + 1
    lds   r17, \inc + 2
    add   r18, r22
    adc   r19, r23
    mov   r20, r17
    adc   r20, r1
    sbrs  r24, 0
    rjmp  .Lone\@
    add   r18, r22
    adc   r19, r23
    adc   r20, r17
.Lone\@:
    sts   \frac, r18
    sts   \frac + 1, r19
    tst   r20
.endm

.macro VOICE chip, voice
    .set  V, ymFxVoice + ((\chip * 3 + \voice) * FXV_SIZE)
    lds   r21, V + FXV_TYPE
    tst   r21
    brne  .Lrun\@
    rjmp  .Lnext\@
.Lrun\@:
    ldi   r25, 1                        ; the chip has an effect running
    ACCUMULATE V + FXV_FRAC, V + FXV_INC
    brne  .Levent\@
    rjmp  .Lnext\@
.Levent\@:
    cpi   r21, FX_SID
    brne  .Lnotsid\@
    ; SID: toggle on an odd count
    sbrs  r20, 0
    rjmp  .Lnext\@
    lds   r21, V + FXV_STATE
    ldi   r22, 1
    eor   r21, r22
    sts   V + FXV_STATE, r21
    breq  .Lwrite\@                     ; now at 0 (r21 = 0)
    lds   r21, V + FXV_LEVEL
    rjmp  .Lwrite\@
.Lnotsid\@:
    cpi   r21, FX_DIGIDRUM
    brne  .Lsinus\@
    ; DigiDrum: advance, stop past the end
    lds   r18, V + FXV_POS
    lds   r19, V + FXV_POS + 1
    add   r18, r20
    adc   r19, r1
    lds   r22, V + FXV_END
    lds   r23, V + FXV_END + 1
    cp    r18, r22
    cpc   r19, r23
    brlo  .Lplay\@
    sts   V + FXV_TYPE, r1              ; ended
    rjmp  .Lnext\@
.Lplay\@:
    sts   V + FXV_POS, r18
    sts   V + FXV_POS + 1, r19
    movw  r30, r18                      ; byte pos / 2, high nibble first
    lsr   r31
    ror   r30
    subi  r30, lo8(-(digiDrumData))
    sbci  r31, hi8(-(digiDrumData))
    lpm   r21, Z
    sbrs  r18, 0
    swap  r21
    andi  r21, 0x0F
    rjmp  .Lwrite\@
.Lsinus\@:
    ; Sinus-SID: step the sine
    lds   r21, V + FXV_STATE
    add   r21, r20
    andi  r21, 7
    sts   V + FXV_STATE, r21
    lds   r30, V + FXV_LEVEL
    lsl   r30
    lsl   r30
    lsl   r30
    add   r30, r21
    clr   r31
    subi  r30, lo8(-(ymSinusLevel))
    sbci  r31, hi8(-(ymSinusLevel))
    lpm   r21, Z
.Lwrite\@:
    YMWRITE (8 + \voice)
.Lnext\@:
.endm

.macro BUZZER chip
    .set  B, ymFxBuzzer + (\chip * FXB_SIZE)
    lds   r21, B + FXB_ON
    tst   r21
    breq  .Lnext\@
    ldi   r25, 1
    ACCUMULATE B + FXB_FRAC, B + FXB_INC
    breq  .Lnext\@
    lds   r21, B + FXB_SHAPE
    YMWRITE 13
.Lnext\@:
.endm

.macro CHIP chip
    sbrs  r16, \chip
    rjmp  .Lnext\@
    SELECT \chip
    clr   r25
    VOICE \chip, 0
    VOICE \chip, 1
    VOICE \chip, 2
    BUZZER \chip
    tst   r25
    brne  .Lnext\@
    andi  r16, ~(1 << \chip)            ; nothing left on this chip
.Lnext\@:
.endm

    .global TIMER1_COMPA_vect
    .type   TIMER1_COMPA_vect, @function
TIMER1_COMPA_vect:
    push  r24
    in    r24, IO(SREG)
    push  r24
    lds   r24, ymFxChips
    tst   r24
    brne  service
    pop   r24                           ; no effect: 22 cycles from the vector
    out   IO(SREG), r24
    pop   r24
    reti

service:
    push  r1
    push  r16
    push  r17
    push  r18
    push  r19
    push  r20
    push  r21
    push  r22
    push  r23
    push  r25
    push  r30
    push  r31
    clr   r1
    mov   r16, r24                      ; r16: chips with effects
    lds   r24, ymFxMissed               ; r24 bit 0: count two ticks

    cbi   IO(PORTD), PD7                ; data bits 4-7 = 0
    cbi   IO(PORTE), PE6
    cbi   IO(PORTB), PB4
    cbi   IO(PORTB), PB5

    CHIP 0
    CHIP 1
    CHIP 2

    sts   ymFxChips, r16
    clr   r24
    tst   r16
    breq  .Ldone
    sbis  IO(TIFR1), OCF1A              ; ran past the next tick?
    rjmp  .Ldone
    sbi   IO(TIFR1), OCF1A              ; count it in the next interrupt instead
    ldi   r24, 1
.Ldone:
    sts   ymFxMissed, r24

    pop   r31
    pop   r30
    pop   r25
    pop   r23
    pop   r22
    pop   r21
    pop   r20
    pop   r19
    pop   r18
    pop   r17
    pop   r16
    pop   r1
    pop   r24
    out   IO(SREG), r24
    pop   r24
    reti
    .size TIMER1_COMPA_vect, . - TIMER1_COMPA_vect

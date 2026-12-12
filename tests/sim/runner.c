/* simavr runner for the YM2149F Turbo Sound x3 firmware tests.
 *
 * Runs an ATmega32u4 ELF at 16 MHz and decodes the YM2149 bus from the port
 * pins: on each falling edge of BDIR (PF5) it reads BC1 (PB6), the data bus
 * (bit0 PD1, bit1 PD0, bit2 PD4, bit3 PC6, bit4 PD7, bit5 PE6, bit6 PB4,
 * bit7 PB5) and the chip select (PF4/PF6/PF7: 2 - chip). Prints
 *   W <cycle> <chip> <reg> <value> <isr>   a register write (isr: 1 = from TIMER1_COMPA)
 *   M <cycle> <id>                        a marker (the test wrote GPIOR0)
 *   I <cycle> <cycles> <writes>           a TIMER1_COMPA interrupt: vector to after RETI
 *   E <cycle> <text>                      a bus protocol error
 *   S ...                                 summary
 * The test ends when it writes 0xFF to GPIOR0.
 *
 * build: cc -O2 -o runner runner.c -I<simavr>/simavr/sim -I<simavr>/simavr/cores \
 *            <simavr>/simavr/obj-<arch>/libsimavr.a -lelf -lpthread -lrt -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim_avr.h"
#include "sim_elf.h"
#include "sim_core.h"
#include "avr_ioport.h"

#define A_PORTB 0x25
#define A_PORTC 0x28
#define A_PORTD 0x2B
#define A_PORTE 0x2E
#define A_PORTF 0x31
#define A_GPIOR0 0x3E

static avr_t *avr;
static int done = 0;
static int inIsr = 0;
static unsigned isrWrites = 0;
static int latched[3] = {-1, -1, -1};
static uint64_t bdirRise = 0;
static int riseBus = -1, riseBc1 = -1, riseChip = -1;
static uint64_t minPulse = ~0ull;
static unsigned long errors = 0, writes = 0;
static uint32_t vectorAddr;

static int bit(uint8_t a, int b) { return (avr->data[a] >> b) & 1; }

static int bus(void)
{
    return bit(A_PORTD, 1) | bit(A_PORTD, 0) << 1 | bit(A_PORTD, 4) << 2 | bit(A_PORTC, 6) << 3 |
           bit(A_PORTD, 7) << 4 | bit(A_PORTE, 6) << 5 | bit(A_PORTB, 4) << 6 | bit(A_PORTB, 5) << 7;
}

static int chip(void)
{
    int sel = bit(A_PORTF, 4) | bit(A_PORTF, 6) << 1 | bit(A_PORTF, 7) << 2;
    return 2 - sel;
}

static void bdir_changed(struct avr_irq_t *irq, uint32_t value, void *param)
{
    (void)irq; (void)param;
    int b = bus(), bc1 = bit(A_PORTB, 6), c = chip();
    if (value) {
        bdirRise = avr->cycle;
        riseBus = b; riseBc1 = bc1; riseChip = c;
        return;
    }
    uint64_t width = avr->cycle - bdirRise;
    if (width < minPulse) minPulse = width;
    if (b != riseBus || bc1 != riseBc1 || c != riseChip) {
        printf("E %llu bus/BC1/select changed while BDIR high\n", (unsigned long long)avr->cycle);
        errors++;
    }
    if (c < 0 || c > 2) {
        printf("E %llu no chip selected\n", (unsigned long long)avr->cycle);
        errors++;
        return;
    }
    if (bc1) {
        latched[c] = b;
    } else {
        if (latched[c] < 0) {
            printf("E %llu data write with no address latched\n", (unsigned long long)avr->cycle);
            errors++;
            return;
        }
        printf("W %llu %d %d %d %d\n", (unsigned long long)avr->cycle, c, latched[c], b, inIsr);
        writes++;
        if (inIsr) isrWrites++;
    }
}

static void gpior_write(struct avr_t *a, avr_io_addr_t addr, uint8_t v, void *param)
{
    (void)param;
    a->data[addr] = v;
    printf("M %llu %u\n", (unsigned long long)a->cycle, v);
    if (v == 0xFF) done = 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: runner firmware.elf [max_seconds]\n"); return 2; }
    double maxSeconds = argc > 2 ? atof(argv[2]) : 30.0;
    elf_firmware_t f;
    memset(&f, 0, sizeof f);
    if (elf_read_firmware(argv[1], &f)) { fprintf(stderr, "can't read %s\n", argv[1]); return 2; }
    avr = avr_make_mcu_by_name("atmega32u4");
    if (!avr) { fprintf(stderr, "no atmega32u4\n"); return 2; }
    avr_init(avr);
    avr->log = 0;
    avr_load_firmware(avr, &f);
    avr->frequency = 16000000;

    avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('F'), 5), bdir_changed, NULL);
    avr_register_io_write(avr, A_GPIOR0, gpior_write, NULL);

    vectorAddr = 17 * 4;    /* TIMER1_COMPA_vect_num 17, 4-byte vectors */
    uint64_t isrStart = 0, maxIsr = 0, isrCount = 0, isrTotal = 0;
    unsigned maxIsrWrites = 0;
    uint64_t limit = (uint64_t)(maxSeconds * 16e6);

    while (!done) {
        uint32_t pc = avr->pc;
        if (!inIsr && pc == vectorAddr) {
            inIsr = 1; isrStart = avr->cycle; isrWrites = 0;
        }
        int reti = inIsr && avr->flash[pc] == 0x18 && avr->flash[pc + 1] == 0x95;
        int state = avr_run(avr);
        if (reti) {
            uint64_t d = avr->cycle - isrStart;
            printf("I %llu %llu %u\n", (unsigned long long)isrStart, (unsigned long long)d, isrWrites);
            if (d > maxIsr) { maxIsr = d; maxIsrWrites = isrWrites; }
            isrCount++; isrTotal += d;
            inIsr = 0;
        }
        if (state == cpu_Done || state == cpu_Crashed) { fprintf(stderr, "cpu stopped: %d\n", state); break; }
        if (avr->cycle > limit) { fprintf(stderr, "time limit\n"); break; }
    }
    printf("S cycles %llu writes %lu errors %lu min_bdir_pulse %llu isr_count %llu isr_max %llu isr_max_writes %u isr_mean %.1f\n",
           (unsigned long long)avr->cycle, writes, errors, (unsigned long long)minPulse,
           (unsigned long long)isrCount, (unsigned long long)maxIsr, maxIsrWrites,
           isrCount ? (double)isrTotal / isrCount : 0.0);
    return done ? 0 : 1;
}

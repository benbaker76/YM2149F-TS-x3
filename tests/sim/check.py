#!/usr/bin/env python3
"""Checks the runner's log of the test firmware (src/test_main.cpp).

usage: check.py <runner log> <Ym2149Synth/DigiDrum.cpp>
Prints each check and the interrupt timings; exits 1 if a check fails.
"""
import re
import struct
import sys

CPU = 16_000_000
TICK = 512                      # FX_TICK_US * 16
# Events are late by up to one tick, plus the interrupt's own time to reach the
# write (up to ~300 cycles with 2 writes) and the time the main program runs
# with interrupts off (a YM2149Class::write, ~150 cycles; a frame's effect
# update with its volume writes, ~600).
JITTER = TICK + 300 + 600
MFP = 2_457_600

failures = 0


def check(name, ok, detail=""):
    global failures
    print("%s  %s%s" % ("ok  " if ok else "FAIL", name, ("  (" + detail + ")") if detail else ""))
    if not ok:
        failures += 1


def f32(x):
    return struct.unpack("f", struct.pack("f", x))[0]


# --- the log -----------------------------------------------------------------

marks, writes, isrs = [], [], []
summary = ""
for line in open(sys.argv[1]):
    p = line.split()
    if not p:
        continue
    if p[0] == "M":
        marks.append((int(p[1]), int(p[2])))
    elif p[0] == "W":
        writes.append((int(p[1]), int(p[2]), int(p[3]), int(p[4]), int(p[5])))
    elif p[0] == "I":
        isrs.append((int(p[1]), int(p[2]), int(p[3])))
    elif p[0] == "S":
        summary = line.strip()
    elif p[0] == "E":
        check("bus protocol", False, line.strip())

mark_at = {m: c for c, m in marks}
order = [m for _, m in marks]


def span(m):
    """Cycles from marker m to the next marker."""
    i = order.index(m)
    return mark_at[m], marks[i + 1][0] if i + 1 < len(marks) else 1 << 62


def span_to(m, last):
    return mark_at[m], span(last)[1]


def frame_start(m):
    """Cycle of the first main-program write after marker m (the frame's decode
    has run by then; interrupt writes before it belong to the previous frame)."""
    s, e = span(m)
    return next(x[0] for x in writes if s <= x[0] < e and x[4] == 0)


def w(start, end, chip=None, reg=None, isr=None):
    return [x for x in writes if start <= x[0] < end and (chip is None or x[1] == chip)
            and (reg is None or x[2] == reg) and (isr is None or x[4] == isr)]


def regs(ws):
    return [(c, r, v) for _, c, r, v, _ in ws]


# --- DigiDrum samples ----------------------------------------------------------

src = open(sys.argv[2]).read()
starts = [int(x) for x in re.search(r"digiDrumStart\[[^\]]*\] PROGMEM = \{([^}]*)\}", src).group(1).replace("\n", "").split(",") if x.strip()]
data = [int(x, 16) for x in re.search(r"digiDrumData\[\d+\] PROGMEM = \{([^}]*)\}", src).group(1).replace("\n", "").split(",") if x.strip()]
nibbles = []
for b in data:
    nibbles += [b >> 4, b & 15]


def drum(n):
    return nibbles[starts[n]:starts[n + 1]]


def rate(prediv, count):
    return MFP / (prediv * count)


def timing(name, ts, hz, start=None):
    """Events ts (cycles) at hz: the mean period, and each event within one
    tick (+ interrupt latency) after its ideal time on a line fitted to them."""
    period = CPU / hz
    n = len(ts)
    if n < 3:
        check(name + " timing", False, "%d events" % n)
        return
    mean = (ts[-1] - ts[0]) / (n - 1)
    check(name + " mean period", abs(mean - period) / period < 0.003,
          "%.1f cycles, ideal %.1f (%.3f%%)" % (mean, period, 100 * (mean - period) / period))
    # phase: the best offset; events are late by 0..1 tick plus the interrupt's own time
    lates = [t - i * period for i, t in enumerate(ts)]
    spread = max(lates) - min(lates)
    check(name + " jitter <= 1 tick + latency", spread <= JITTER, "spread %d cycles" % spread)


# --- 10: SID voice --------------------------------------------------------------

s, e = span(10)
sid = w(s, e, 0, 8, 1)
vals = [x[3] for x in sid]
check("SID alternates 12 / 0", all(v == (12 if i % 2 == 0 else 0) for i, v in enumerate(vals)) and len(vals) > 100,
      "%d toggles" % len(vals))
timing("SID 7979 Hz", [x[0] for x in sid], rate(4, 77))
main8 = w(s, e, 0, 8, 0)
ok = True
for t, _, _, v, _ in main8[1:]:     # each later frame rewrites the current level, no restart
    before = [x[3] for x in sid if x[0] < t]
    ok &= bool(before) and before[-1] == v
check("SID continues across frames (frame writes the current level)", ok and len(main8) == 3,
      "frame R8 writes %s" % [x[3] for x in main8])
s, e = span(11)
s = frame_start(11)
check("SID stops when a frame has none", not w(s, e, isr=1) and regs(w(s, e, 0, 8)) == [(0, 8, 9)])

# --- 20: DigiDrum ---------------------------------------------------------------

s, e = span(20)
dd = w(s, e, 1, 9)
seq = [x[3] for x in dd]
check("DigiDrum 21 plays its 85 samples in order, then stops", seq == drum(21),
      "%d writes, first %s" % (len(seq), seq[:6]))
check("DigiDrum: first sample from the frame, the rest from the interrupt",
      dd[0][4] == 0 and all(x[4] == 1 for x in dd[1:]))
timing("DigiDrum 10971 Hz", [x[0] for x in dd[1:]], rate(4, 56))
check("DigiDrum: tone and noise off on B (R7 = 0x3A)", (1, 7, 0x3A) in regs(w(s, e, 1, 7)))

s, e = span(21)
dd = w(s, e, 1, 9)
seq = [x[3] for x in dd if x[4] == 1 or x is dd[0]]
check("DigiDrum 8 (2108 samples, 21943 Hz) across frames: every sample in order", seq == drum(8),
      "%d of %d" % (len(seq), len(drum(8))))
timing("DigiDrum 21943 Hz", [x[0] for x in dd if x[4] == 1], rate(4, 28))
end_t = [x for x in dd if x[4] == 1][-1][0]
frames_r9 = w(s, e, 1, 9, 0)[1:]
during = [x for x in frames_r9 if x[0] < end_t]
after = [x for x in frames_r9 if x[0] > end_t]
check("frames don't put their R9 (7) in while the drum plays (they rewrite the current sample), do after",
      all(x[3] == [y[3] for y in dd if y[0] < x[0]][-1] for x in during) and len(after) >= 1 and all(x[3] == 7 for x in after),
      "%d during, %d after" % (len(during), len(after)))
r7 = w(s, e, 1, 7)
check("R7 forced while playing, restored after", all((x[3] == 0x3A) == (x[0] < end_t) for x in r7),
      str([(x[3], x[0] < end_t) for x in r7]))

# --- 22/23: YM5 coding --------------------------------------------------------------

s, e = span(22)
sid = w(s, e, 2, 8, 1)
check("YM5 slot 1 = SID: chip 2 A toggles 10 / 0", [x[3] for x in sid] == [10, 0] * (len(sid) // 2) + [10] * (len(sid) % 2)
      and len(sid) > 5, "%d toggles" % len(sid))
ddw = w(s, e, 2, 10)
check("YM5 slot 2 = DigiDrum: chip 2 C plays sample 19 from the start", [x[3] for x in ddw] == drum(19)[:len(ddw)]
      and len(ddw) > 30, "%d samples before the restart" % len(ddw))
s2, e2 = frame_start(23), span(23)[1]
ddw = [x for x in w(s2, e2, 2, 10) if x[4] == 1 or x[0] < s2 + 3000]
check("a new DigiDrum on the voice restarts it", [x[3] for x in ddw] == drum(19), "%d samples" % len(ddw))
timing("YM5 DigiDrum 6144 Hz", [x[0] for x in ddw[1:]], rate(4, 100))
sid = w(s, e2, 2, 8, 1)
timing("YM5 SID 768 Hz", [x[0] for x in sid], rate(16, 200))

# --- 30: rate 0 -----------------------------------------------------------------------

s, e = span(30)
r = regs(w(s, e))
check("rate 0: no effect, no interrupt writes", not w(s, e, isr=1))
check("rate 0: the frame's registers as they are (masked)",
      (0, 8, 12) in r and (0, 9, 0x14) in r and (0, 13, 0x0A) in r and (0, 6, 5) in r and (0, 7, 0x38) in r, str(r))

# --- 40: Sinus-SID, Sync-Buzzer -------------------------------------------------------

SIN15 = [13, 15, 15, 15, 13, 10, 0, 10]
s, e = span(40)
sn = w(s, e, 2, 10)
sn = sn[:1] + [x for x in sn[1:] if x[4] == 1]    # later frames rewrite the current step
check("Sinus-SID steps the sine of volume 15", [x[3] for x in sn] == [SIN15[i % 8] for i in range(len(sn))]
      and len(sn) > 100, "%d writes, %s" % (len(sn), [x[3] for x in sn[:10]]))
check("Sinus-SID: the second frame keeps its phase (writes the current step)",
      [x[3] for x in w(s, e, 2, 10, 0)][1:] == [[y[3] for y in sn if y[0] < x[0]][-1] for x in w(s, e, 2, 10, 0)[1:]])
timing("Sinus-SID 4915 Hz", [x[0] for x in sn if x[4] == 1], rate(10, 50))
bz = w(s, e, 2, 13)
expect = 2 * 0.020 * rate(50, 100)
check("Sync-Buzzer rewrites R13 = 14 at 491.5 Hz", all(x[3] == 14 and x[4] == 1 for x in bz) and abs(len(bz) - expect) <= 2,
      "%d writes, ~%.1f expected" % (len(bz), expect))
check("Sync-Buzzer voice: R8 written by the frame (0x1E)", (2, 8, 0x1E) in regs(w(s, e, 2, 8, 0)))
s, e = span(41)
s = frame_start(41)
check("Sinus-SID and Sync-Buzzer stop with the next frame", not w(s, e, isr=1))

# --- interrupt timings ------------------------------------------------------------------


def isr_stats(m_from, m_to):
    s, e = span_to(m_from, m_to)
    return [x for x in isrs if s <= x[0] < e]


print()
print("interrupt (cycles from the vector to after RETI; add 5 for the response):")
idle = [x[1] for x in isrs if span(1)[0] <= x[0] < span(1)[1] or x[0] >= span(61)[0]]
print("  no effect running:            max %d" % max(idle))
by_writes = {}
for x in isr_stats(10, 41):
    by_writes.setdefault(x[2], []).append(x[1])
for k in sorted(by_writes):
    v = by_writes[k]
    print("  scenarios 10-41, %2d writes:   max %d, mean %.0f (%d interrupts)" % (k, max(v), sum(v) / len(v), len(v)))
for m, label in [(50, "9 DigiDrums + 3 buzzers, all every tick"),
                 (51, "6 DigiDrums at 21.9 kHz (2 per chip)"),
                 (52, "3 SIDs at 4 kHz + 3 DigiDrums at 8 kHz")]:
    s, e = span(m)
    s = max(x[0] for x in w(s, e, isr=0)) + 2000     # all the frames are in
    v = [x for x in isrs if s <= x[0] < e]
    gaps = [b[0] - a[0] for a, b in zip(v, v[1:])]
    print("  %s:" % label)
    print("      max %d cycles (%d writes), mean %.0f; CPU in the interrupt %.0f%%; %d of %d intervals merged two ticks" % (
        max(x[1] for x in v), max(v, key=lambda x: x[1])[2], sum(x[1] for x in v) / len(v),
        100 * sum(x[1] for x in v) / (v[-1][0] + v[-1][1] - v[0][0]), sum(1 for g in gaps if g > TICK + TICK // 2), len(gaps)))
print()

# --- MIDI -------------------------------------------------------------------------------


def main_regs(m):
    s, e = span(m)
    return regs(w(s, e, isr=0))


def zeros(chip, v):
    return [(chip, 2 * v, 0), (chip, 2 * v + 1, 0), (chip, 8 + v, 0)]


def period(p):
    return [p & 0xFF, p >> 8]


takeover = [(c, 7, 0x38) for c in range(3)] + [z for ch in range(9) for z in zeros(ch // 3, ch % 3)]
s, e = span(60)
check("Start takes the chips from the player: effects stop, chips set up for notes",
      main_regs(60) == takeover and not w(frame_start(60), e, isr=1), str(main_regs(60)[:6]))
check("Note On A4 vel 127: period 284 (2 MHz), volume 15", main_regs(61) == [(0, 0, 28), (0, 1, 1), (0, 8, 15)], str(main_regs(61)))
check("Bend +1 semitone: period 268", main_regs(62) == [(0, 0, 12), (0, 1, 1)], str(main_regs(62)))
check("Bend -2 semitones: period 319", main_regs(162) == [(0, 0, 63), (0, 1, 1)], str(main_regs(162)))
check("Bend centre: period 284", main_regs(163) == [(0, 0, 28), (0, 1, 1)], str(main_regs(163)))

# CC 7 = 64: the Pi3's smoothing, once on the CC and every 3 ms
smooth, vols = f32(127.0), []
for _ in range(25):
    smooth = f32(smooth + f32(f32(64.0 - smooth) * f32(0.3)))
    se = int(f32(smooth + 0.5))
    eff = 127 - int(f32((127 - se) * f32(0.3)))
    v = (15 * eff + 63) // 127
    if not vols or vols[-1] != v:
        vols.append(v)
got = [x[2] for x in main_regs(63)]
check("CC 7 = 64: volume follows the Pi3 smoothing", got == vols, "got %s, expected %s" % (got, vols))
check("Note On ch 5 note 60 vel 64: chip 1 B period 478, volume 14", main_regs(64) == [(1, 2, 222), (1, 3, 1), (1, 9, 14)], str(main_regs(64)))
check("legato: Note On 62 vel 100 (volume 15), then Note Off 60 (ignored)", main_regs(164) == [(1, 2, 170), (1, 3, 1), (1, 9, 15)], str(main_regs(164)))
check("CC 17 = 100: R6 = 24 on all chips", main_regs(65) == [(c, 6, 24) for c in range(3)], str(main_regs(65)))
check("CC 74 = 27, CC 75 = 80: R11 = 100, R12 = 0; R13 = 12, all chips",
      main_regs(66) == [(c, r, v) for c in range(3) for r, v in ((11, 100), (12, 0))] + [(c, 13, 12) for c in range(3)],
      str(main_regs(66)))
check("Note Off: chip 0 A silenced", main_regs(67) == zeros(0, 0), str(main_regs(67)))
check("CC 123: chip 1 B silenced", main_regs(68) == zeros(1, 1), str(main_regs(68)))
check("note 5 plays as 29 (period 2863)", main_regs(69) == [(2, 4, 47), (2, 5, 11), (2, 10, 15)], str(main_regs(69)))
check("note 120 plays as 108 (period 30)", main_regs(169) == [(2, 4, 30), (2, 5, 0)], str(main_regs(169)))
check("Stop: every voice silenced", main_regs(70) == [z for ch in range(9) for z in zeros(ch // 3, ch % 3)], str(len(main_regs(70))))
check("note before the packet", main_regs(71) == [(0, 0, 239), (0, 1, 0), (0, 8, 15)], str(main_regs(71)))
r = main_regs(171)
check("a register packet takes over: its registers, then no MIDI writes",
      [x[1] for x in r] == [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12] and (0, 8, 11) in r, str(r))
check("a MIDI note takes the chips back", main_regs(72) == takeover + [(0, 2, 123), (0, 3, 1), (0, 9, 15)], str(main_regs(72)[-4:]))
r = main_regs(73)
check("a partial packet is dropped after a gap; the next one plays",
      [x[1] for x in r] == [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12] and all(x[0] == 1 for x in r) and (1, 9, 13) in r, str(r))
check("DIN MIDI: Note On ch 2 takes over, plays", main_regs(74) == takeover + [(0, 2, 28), (0, 3, 1), (0, 9, 15)], str(main_regs(74)[-4:]))
check("DIN MIDI: program change skipped, running-status Note Off", main_regs(174) == zeros(0, 1), str(main_regs(174)))

check("CC 121: next update re-centres the bend", main_regs(75) == [(0, 4, 28), (0, 5, 1), (0, 10, 15), (0, 4, 12), (0, 5, 1)]
      and main_regs(175) == [(0, 4, 28), (0, 5, 1)], "%s / %s" % (main_regs(75), main_regs(175)))
check("sustain holds Note Off and CC 123", main_regs(76) == [], str(main_regs(76)))
check("CC 64 off releases the held note", main_regs(176) == zeros(0, 2), str(main_regs(176)))
check("Panic: CC 120 silences ch 6 at once, channels 10-16 ignored, Stop silences all",
      main_regs(177) == zeros(1, 2) + [z for ch in range(9) for z in zeros(ch // 3, ch % 3)], str(main_regs(177)[:4]))

print()
print(summary)
print("FAILED: %d" % failures if failures else "all checks passed")
sys.exit(1 if failures else 0)

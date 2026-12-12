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
check("DigiDrum: tone and noise off on B (R7 = 0xFA)", (1, 7, 0xFA) in regs(w(s, e, 1, 7)))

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
check("R7 forced while playing, restored after", all((x[3] == 0xFA) == (x[0] < end_t) for x in r7),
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
      (0, 8, 12) in r and (0, 9, 0x14) in r and (0, 13, 0x0A) in r and (0, 6, 5) in r and (0, 7, 0xF8) in r, str(r))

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
idle = [x[1] for x in isrs if span(1)[0] <= x[0] < span(1)[1]]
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

print()
print(summary)
print("FAILED: %d" % failures if failures else "all checks passed")
sys.exit(1 if failures else 0)

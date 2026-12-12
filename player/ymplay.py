#!/usr/bin/env python3
"""ymplay: play YM files on a YM2149F Turbo Sound x3 over USB serial.

    python ymplay.py song.ym                 one chip (chip 0, or --chip N)
    python ymplay.py tune.1.ym tune.2.ym     tune.1/2/3.ym: one chip each, together
    python ymplay.py songs/                  every YM file in a folder, in turn
    python ymplay.py --list                  the serial ports

Keys while playing: space pause, n next, p previous, q quit.

Formats: YM2!, YM3!, YM3b, YM5!, YM6!, LHA-compressed (as YM files usually are) or
not. Each frame goes out as one 17-byte packet per chip: [chip, R0..R13, R14, R15]
(the firmware's serial player; see the README). Needs pyserial: pip install pyserial
"""

import argparse
import os
import random
import re
import struct
import sys
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    serial = None

BOARD_CLOCK = 2_000_000          # the TS-x3's YM2149s
BOARD_IDS = {(0x2341, 0x8037), (0x2341, 0x8036), (0x2341, 0x0037), (0x1B4F, 0x9206)}
YM5_FLAG = 0x80                  # chip byte bit 7: the frame uses YM5 effect coding
MFP_CLOCK = 2_457_600
PREDIVISORS = (4, 10, 16, 50, 64, 100, 200)
SILENCE = bytes([0] * 7 + [0x3F] + [0] * 5 + [0xFF, 0, 0])   # R0..R15


# ---------------------------------------------------------------- LHA (-lh0/4/5/6/7-)

def _crc16(data):
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


class _Bits:
    def __init__(self, data):
        self.data = data + b"\0\0\0\0"
        self.pos = 0

    def peek(self, n):
        p = self.pos
        v = int.from_bytes(self.data[p >> 3:(p >> 3) + 4], "big")
        return (v >> (32 - (p & 7) - n)) & ((1 << n) - 1)

    def get(self, n):
        if n == 0:
            return 0
        v = self.peek(n)
        self.pos += n
        return v


class _Huffman:
    """Canonical code from code lengths, decoded through one lookup table."""

    def __init__(self, lengths):
        used = [l for l in lengths if l]
        if not used:
            raise ValueError("LHA: empty Huffman table")
        self.bits = max(used)
        table = [None] * (1 << self.bits)
        code = 0
        for length in range(1, self.bits + 1):
            for sym, l in enumerate(lengths):
                if l == length:
                    span = 1 << (self.bits - length)
                    start = code << (self.bits - length)
                    if start + span > len(table):
                        raise ValueError("LHA: bad Huffman table")
                    table[start:start + span] = [(sym, length)] * span
                    code += 1
            code <<= 1
        self.table = table

    def decode(self, bits):
        entry = self.table[bits.peek(self.bits)]
        if entry is None:
            raise ValueError("LHA: bad Huffman code")
        bits.pos += entry[1]
        return entry[0]


class _Single:
    def __init__(self, sym):
        self.sym = sym

    def decode(self, bits):
        return self.sym


def _read_pt(bits, count, nbit, special):
    n = bits.get(nbit)
    if n == 0:
        return _Single(bits.get(nbit))
    lengths = []
    while len(lengths) < n:
        c = bits.peek(3)
        if c == 7:
            bits.pos += 3
            while bits.get(1):
                c += 1
        else:
            bits.pos += 3
        lengths.append(c)
        if len(lengths) == special:
            lengths += [0] * bits.get(2)
    return _Huffman((lengths + [0] * count)[:count])


def _read_c(bits, pt):
    n = bits.get(9)
    if n == 0:
        return _Single(bits.get(9))
    lengths = []
    while len(lengths) < n:
        c = pt.decode(bits)
        if c == 0:
            lengths.append(0)
        elif c == 1:
            lengths += [0] * (bits.get(4) + 3)
        elif c == 2:
            lengths += [0] * (bits.get(9) + 20)
        else:
            lengths.append(c - 2)
    return _Huffman((lengths + [0] * 510)[:510])


def _lh_decode(data, size, dicbit):
    np_, pbit = dicbit + 1, (5 if dicbit > 13 else 4)
    bits = _Bits(data)
    out = bytearray()
    block = 0
    while len(out) < size:
        if block == 0:
            block = bits.get(16)
            pt = _read_pt(bits, 19, 5, 3)
            c_tree = _read_c(bits, pt)
            p_tree = _read_pt(bits, np_, pbit, -1)
        block -= 1
        c = c_tree.decode(bits)
        if c < 256:
            out.append(c)
            continue
        length = c - 253
        p = p_tree.decode(bits)
        if p > 1:
            p = (1 << (p - 1)) + bits.get(p - 1)
        src = len(out) - p - 1
        for _ in range(length):
            out.append(out[src] if src >= 0 else 0x20)
            src += 1
    return bytes(out[:size])


def lha_extract(data):
    """The first file of an LHA archive (header levels 0, 1 and 2)."""
    level = data[20]
    method = data[2:7]
    packed, size = struct.unpack_from("<II", data, 7)
    if level in (0, 1):
        hsize = data[0] + 2
        name_len = data[21]
        crc = struct.unpack_from("<H", data, 22 + name_len)[0]
        start = hsize
        if level == 1:
            nxt = struct.unpack_from("<H", data, hsize - 2)[0]
            while nxt:
                start += nxt
                packed -= nxt
                nxt = struct.unpack_from("<H", data, start - 2)[0]
    elif level == 2:
        start = struct.unpack_from("<H", data, 0)[0]
        crc = struct.unpack_from("<H", data, 21)[0]
    else:
        raise ValueError("LHA header level %d" % level)
    body = data[start:start + packed]
    dicbits = {b"-lh4-": 12, b"-lh5-": 13, b"-lh6-": 15, b"-lh7-": 16}
    if method == b"-lh0-":
        out = body[:size]
    elif method in dicbits:
        out = _lh_decode(body, size, dicbits[method])
    else:
        raise ValueError("LHA method %s" % method.decode("latin-1"))
    if _crc16(out) != crc:
        raise ValueError("LHA: CRC error (damaged file)")
    return out


# ---------------------------------------------------------------- YM files

class Song:
    """frames: one 16-byte register set (R0..R15) per frame."""

    def __init__(self, path):
        self.path = path
        data = open(path, "rb").read()
        if data[2:5] == b"-lh" and data[6:7] == b"-":
            data = lha_extract(data)
        self.kind = data[:4].decode("latin-1")
        self.title = self.author = self.comment = ""
        self.clock, self.rate, self.loop = BOARD_CLOCK, 50, 0
        self.drums = 0
        self.ym5 = False
        if self.kind in ("YM2!", "YM3!", "YM3b"):
            body = data[4:]
            if self.kind == "YM3b":
                self.loop = struct.unpack_from("<I", body, len(body) - 4)[0]
                body = body[:-4]
            n = len(body) // 14
            regs = [body[r * n:(r + 1) * n] for r in range(14)]
            self.frames = [bytes(regs[r][f] for r in range(14)) + b"\0\0" for f in range(n)]
            if self.kind == "YM2!":
                self._madmax()
            else:
                self.frames = [_clear_codes(f) for f in self.frames]
        elif self.kind in ("YM5!", "YM6!"):
            if data[4:12] != b"LeOnArD!":
                raise ValueError("not a YM5/YM6 file")
            n, attrs, self.drums, self.clock, self.rate, self.loop, skip = \
                struct.unpack_from(">IIHIHIH", data, 12)
            pos = 34 + skip
            for _ in range(self.drums):
                pos += 4 + struct.unpack_from(">I", data, pos)[0]
            strings = []
            for _ in range(3):
                end = data.index(b"\0", pos)
                strings.append(data[pos:end].decode("latin-1"))
                pos = end + 1
            self.title, self.author, self.comment = strings
            body = data[pos:pos + n * 16]
            if len(body) < n * 16:
                raise ValueError("truncated: %d of %d frames" % (len(body) // 16, n))
            if attrs & 1:
                regs = [body[r * n:(r + 1) * n] for r in range(16)]
                self.frames = [bytes(regs[r][f] for r in range(16)) for f in range(n)]
            else:
                self.frames = [body[f * 16:(f + 1) * 16] for f in range(n)]
            self.ym5 = self.kind == "YM5!"
            self.rate = self.rate or 50
            self.clock = self.clock or BOARD_CLOCK
        elif self.kind == "YM4!":
            raise ValueError("YM4 is not supported (nor by ST-Sound): convert it to YM5/YM6")
        else:
            raise ValueError("not a YM file (%r)" % self.kind)
        if not self.frames:
            raise ValueError("no frames")
        if self.loop >= len(self.frames):
            self.loop = 0

    def _madmax(self):
        """YM2: Mad Max's DigiDrums (R10 bit 7: sample R10 & 127 on voice C at
        2457600 / R12 Hz) and envelope (R13 != 0xFF: R11, R12 = 0, shape 10), as
        ST-Sound plays them, recoded as the firmware's YM6 DigiDrum in slot 2."""
        frames = []
        env = (0, 0)
        for f in self.frames:
            r = bytearray(_clear_codes(f))
            if f[13] != 0xFF:
                env = (f[11], 0)
                r[13] = 10
            r[11], r[12] = env
            if f[10] & 0x80:
                sample = f[10] & 0x7F
                r[10] = sample & 0x1F
                if f[12]:
                    pre, count = _timer_for(MFP_CLOCK / f[12])
                    r[3] |= 0x70                            # DigiDrum, voice C
                    r[8] = (r[8] & 0x1F) | ((PREDIVISORS.index(pre) + 1) << 5)
                    r[15] = count
            frames.append(bytes(r))
        self.frames = frames

    @property
    def seconds(self):
        return len(self.frames) / self.rate


def _clear_codes(f):
    """YM2/YM3 have no effects: clear the effect bits, so stray ones start nothing."""
    r = bytearray(f)
    r[1] &= 0x0F
    r[3] &= 0x0F
    r[6] &= 0x1F
    r[8] &= 0x1F
    r[14] = r[15] = 0
    return bytes(r)


def _timer_for(hz):
    best = None
    for pre in PREDIVISORS:
        count = round(MFP_CLOCK / (pre * hz))
        if 1 <= count <= 255:
            err = abs(MFP_CLOCK / (pre * count) - hz)
            if best is None or err < best[0]:
                best = (err, pre, count)
    return best[1:] if best else (200, 255)


def retune(frame, ratio):
    """Periods for the board's clock: tones, noise and envelope × ratio (the
    effect bits in R1, R3, R6 kept)."""
    r = bytearray(frame)
    for v in range(3):
        lo, hi = 2 * v, 2 * v + 1
        p = min(4095, max(1, round(((r[hi] & 0x0F) << 8 | r[lo]) * ratio)))
        r[lo], r[hi] = p & 0xFF, (r[hi] & 0xF0) | (p >> 8)
    r[6] = (r[6] & 0xE0) | min(31, round((r[6] & 0x1F) * ratio))
    e = min(65535, round((r[12] << 8 | r[11]) * ratio))
    r[11], r[12] = e & 0xFF, e >> 8
    return bytes(r)


# ---------------------------------------------------------------- playlist

class Tune:
    """One to three songs played together, song i on chip chips[i]."""

    def __init__(self, paths, chip):
        self.parts = []
        for p in paths:
            m = re.search(r"\.([123])\.ym$", p, re.I)
            self.parts.append((int(m.group(1)) - 1 if m else chip, Song(p)))
        self.parts.sort(key=lambda x: x[0])
        lead = self.parts[0][1]
        self.rate, self.loop = lead.rate, lead.loop
        self.length = max(len(s.frames) for _, s in self.parts)
        self.name = re.sub(r"\.[123]\.ym$", ".ym", os.path.basename(paths[0]), flags=re.I) \
            if len(paths) > 1 else os.path.basename(paths[0])

    def packets(self, frame, retune_on):
        out = bytearray()
        for chip, s in self.parts:
            if frame < len(s.frames):
                regs = s.frames[frame]
                if retune_on and abs(s.clock - BOARD_CLOCK) > BOARD_CLOCK * 0.005:
                    regs = retune(regs, BOARD_CLOCK / s.clock)
                # R7's I/O ports as inputs: set to outputs (as Atari ST files often
                # have them: the ST used the ports for its floppy drive) the board is silent
                regs = regs[:7] + bytes([regs[7] & 0x3F]) + regs[8:]
                out.append(chip | (YM5_FLAG if s.ym5 else 0))
            else:
                regs = SILENCE
                out.append(chip)
            out += regs
        return bytes(out)

    def describe(self, retune_on):
        lines = []
        for chip, s in self.parts:
            info = "%s, %d frames at %d Hz, %d:%02d" % (
                s.kind.rstrip("!"), len(s.frames), s.rate, s.seconds // 60, s.seconds % 60)
            if s.clock != BOARD_CLOCK:
                info += ", %.4g MHz" % (s.clock / 1e6) + (
                    " (retuned)" if retune_on and abs(s.clock - BOARD_CLOCK) > BOARD_CLOCK * 0.005 else "")
            lines.append("  chip %d: %s  [%s]" % (chip, os.path.basename(s.path), info))
            for label, text in (("title", s.title), ("author", s.author), ("comment", s.comment)):
                if text.strip():
                    lines.append("          %-7s %s" % (label, text.strip()))
            if s.drums:
                lines.append("          note: the file's own %d DigiDrum samples are not sent; "
                             "the board plays its built-in set" % s.drums)
        return "\n".join(lines)


def build_playlist(args):
    files = []
    for p in args.files:
        if os.path.isdir(p):
            files += sorted(os.path.join(p, f) for f in os.listdir(p) if f.lower().endswith(".ym"))
        else:
            files.append(p)
    groups, order = {}, []
    for f in files:
        key = re.sub(r"\.[123]\.ym$", "", f, flags=re.I) if re.search(r"\.[123]\.ym$", f, re.I) else f
        if key not in groups:
            groups[key] = []
            order.append(key)
        groups[key].append(f)
    playlist = [groups[k] for k in order]
    if args.shuffle:
        random.shuffle(playlist)
    return playlist


# ---------------------------------------------------------------- keys

class Keys:
    def __enter__(self):
        self.old = None
        if os.name != "nt" and sys.stdin.isatty():
            import termios
            import tty
            self.old = termios.tcgetattr(sys.stdin)
            tty.setcbreak(sys.stdin.fileno())
        return self

    def __exit__(self, *exc):
        if self.old is not None:
            import termios
            termios.tcsetattr(sys.stdin, termios.TCSADRAIN, self.old)

    def get(self):
        if os.name == "nt":
            import msvcrt
            if msvcrt.kbhit():
                c = msvcrt.getwch()
                if c in ("\x00", "\xe0"):
                    msvcrt.getwch()
                    return None
                return c
            return None
        import select
        if sys.stdin.isatty() and select.select([sys.stdin], [], [], 0)[0]:
            return sys.stdin.read(1)
        return None


# ---------------------------------------------------------------- playing

def find_port():
    ports = [p for p in serial.tools.list_ports.comports() if (p.vid, p.pid) in BOARD_IDS]
    return ports[0].device if len(ports) == 1 else None


def silence(port):
    port.write(b"".join(bytes([c]) + SILENCE for c in range(3)))
    port.flush()


def play(port, tune, args, keys):
    """Returns 'next', 'prev' or 'quit'."""
    frame = 0
    t0 = time.perf_counter()
    period = 1.0 / tune.rate
    shown = -1
    while True:
        key = keys.get()
        if key in ("q", "Q", "\x1b"):
            return "quit"
        if key in ("n", "N"):
            return "next"
        if key in ("p", "P"):
            return "prev"
        if key == " ":
            silence(port)
            sys.stdout.write("  [paused]")
            sys.stdout.flush()
            while True:
                k = keys.get()
                if k in ("q", "Q", "\x1b"):
                    return "quit"
                if k == " ":
                    break
                time.sleep(0.02)
            t0 = time.perf_counter() - frame * period
        if frame >= tune.length:
            if not args.loop:
                return "next"
            frame = tune.loop
            t0 = time.perf_counter() - frame * period
        due = t0 + frame * period
        now = time.perf_counter()
        if now < due:
            if due - now > 0.002:
                time.sleep(due - now - 0.0015)
            while time.perf_counter() < due:
                pass
        elif now - due > 0.25:                   # stalled: carry on from here
            t0 = now - frame * period
        port.write(tune.packets(frame, not args.no_retune))
        sec = frame // tune.rate
        if sec != shown:
            shown = sec
            total = tune.length / tune.rate
            sys.stdout.write("\r  %d:%02d / %d:%02d " % (sec // 60, sec % 60, total // 60, total % 60))
            sys.stdout.flush()
        frame += 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], epilog=__doc__.split("\n", 2)[2],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="*", help="YM files or folders")
    ap.add_argument("--port", help="serial port (default: the board, if exactly one is found)")
    ap.add_argument("--chip", type=int, default=0, choices=(0, 1, 2),
                    help="chip for a single song (default 0)")
    ap.add_argument("--loop", action="store_true", help="loop each song (at its loop frame)")
    ap.add_argument("--shuffle", action="store_true", help="play in random order")
    ap.add_argument("--no-retune", action="store_true",
                    help="send periods as they are, even for songs written for another clock")
    ap.add_argument("--list", action="store_true", help="list the serial ports")
    args = ap.parse_args()

    if serial is None:
        sys.exit("ymplay needs pyserial: pip install pyserial")
    if args.list:
        for p in serial.tools.list_ports.comports():
            mark = "  <- board" if (p.vid, p.pid) in BOARD_IDS else ""
            print("%-12s %s%s" % (p.device, p.description, mark))
        return 0
    if not args.files:
        ap.print_help()
        return 2
    playlist = build_playlist(args)
    if not playlist:
        sys.exit("no YM files")
    name = args.port or find_port()
    if not name:
        sys.exit("no board found (or several): give --port (see --list)")
    # 115200: any rate but 1200, which would restart the board into its bootloader
    port = serial.Serial(name, 115200, write_timeout=1)
    print("Playing on %s. Keys: space pause, n next, p previous, q quit" % name)
    i = 0
    with Keys() as keys:
        try:
            silence(port)
            while 0 <= i < len(playlist):
                try:
                    tune = Tune(playlist[i], args.chip)
                except (OSError, ValueError) as e:
                    print("\n%s: %s" % (", ".join(playlist[i]), e))
                    i += 1
                    continue
                print("\n%s\n%s" % (tune.name, tune.describe(not args.no_retune)))
                what = play(port, tune, args, keys)
                silence(port)
                if what == "quit":
                    break
                i = max(0, i - 1) if what == "prev" else i + 1
        except KeyboardInterrupt:
            pass
        finally:
            try:
                silence(port)
            except Exception:
                pass
            port.close()
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())

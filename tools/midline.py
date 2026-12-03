#!/usr/bin/env python3
"""CHBASE changed in the middle of a scan line, against the Altirra Hardware
Reference Manual's rule.

    midline.py make <out.xex>
    midline.py check <xl_host> <os.rom> <out folder> [ntsc]

The program: a normal-width mode 2 screen (lines 32-223), every character
solid in character set A ($3000: all $FF) and blank in B ($3400: all $00),
P/M DMA and interrupts off. Each frame, from VCOUNT 16, 30 times: STA WSYNC,
a delay loop of n (1-30) DEY/BNE passes, CHBASE = B, STA WSYNC, CHBASE = A:
on each switching line A shows up to some column, B after it; the line after
is A again (the second write comes at cycle 105 or later, after the line's
last character data fetch).

The rule (the manual, 4.4 "Character set storage"): a change of CHBASE "will
not take effect until two cycles past when the register is changed". With
character data fetched three cycles after the names (4.11), from cycle 21 at
normal width, one every two cycles, column k's data comes at cycle 21 + 2k:
a write at cycle w gives B to the columns with 21 + 2k >= w + 2. Column k is
shown at colour clocks $30 + 4k (normal width: $30-$CF).

check runs the program (XL_XEX, XL_IOLOG=D409: each write's line and cycle),
takes the picture of frame 201, and for each switching line compares the
first column showing B with the rule's; it also checks that B shows nowhere
else.
"""
import os
import re
import subprocess
import sys

CODE, DL, SCREEN, SET_A, SET_B = 0x2000, 0x2100, 0x4000, 0x3000, 0x3400
COUNT = 30


def word(v):
    return bytes([v & 0xFF, v >> 8])


def seg(start, data):
    return word(start) + word(start + len(data) - 1) + bytes(data)


def program():
    delays = CODE + 0x55
    code = bytes([
        0x78,                               # 2000 SEI
        0xA9, 0x00,                         # 2001 LDA #0
        0x8D, 0x0E, 0xD4,                   # 2003 STA NMIEN
        0x8D, 0x00, 0xD4,                   # 2006 STA DMACTL
        0x8D, 0x1B, 0xD0,                   # 2009 STA PRIOR
        0x8D, 0x1D, 0xD0,                   # 200C STA GRACTL
        0x8D, 0x18, 0xD0,                   # 200F STA COLPF2 (mode 2's background: black)
        0x8D, 0x1A, 0xD0,                   # 2012 STA COLBK
        0xA9, 0x0E,                         # 2015 LDA #$0E
        0x8D, 0x17, 0xD0,                   # 2017 STA COLPF1 (lit pixels: white)
        0xA9, DL & 0xFF, 0x8D, 0x02, 0xD4,  # 201A DLISTL
        0xA9, DL >> 8, 0x8D, 0x03, 0xD4,    # 201F DLISTH
        0xA9, SET_A >> 8, 0x8D, 0x09, 0xD4,  # 2024 CHBASE = A
        0xA9, 0x22, 0x8D, 0x00, 0xD4,       # 2029 DMACTL: normal playfield, display list
        0xAD, 0x0B, 0xD4,                   # 202E frame: LDA VCOUNT
        0xC9, 0x10,                         # 2031 CMP #16
        0xD0, 0xF9,                         # 2033 BNE frame
        0xA2, 0x00,                         # 2035 LDX #0
        0x8D, 0x0A, 0xD4,                   # 2037 row: STA WSYNC
        0xBC]) + word(delays) + bytes([     # 203A LDY delays,X
        0x88,                               # 203D d: DEY
        0xD0, 0xFD,                         # 203E BNE d
        0xA9, SET_B >> 8,                   # 2040 LDA #B
        0x8D, 0x09, 0xD4,                   # 2042 STA CHBASE (mid-line)
        0x8D, 0x0A, 0xD4,                   # 2045 STA WSYNC
        0xA9, SET_A >> 8,                   # 2048 LDA #A
        0x8D, 0x09, 0xD4,                   # 204A STA CHBASE (at 105+: the next line A)
        0xE8,                               # 204D INX
        0xE0, COUNT,                        # 204E CPX #COUNT
        0xD0, 0xE5,                         # 2050 BNE row
        0x4C, 0x2E, 0x20,                   # 2052 JMP frame
    ])
    assert len(code) == 0x55
    code += bytes(range(1, COUNT + 1))
    dl = bytes([0x70, 0x70, 0x70, 0x42]) + word(SCREEN) + bytes([0x02] * 23) + bytes([0x41]) + word(DL)
    return (b"\xff\xff" + seg(CODE, code) + seg(DL, dl) + seg(SCREEN, bytes(960)) + seg(SET_A, b"\xff" * 1024)
            + seg(SET_B, bytes(1024)) + seg(0x02E0, word(CODE)))


def rule(w):
    """The first column showing B for a write at cycle w (40: none on this line)"""
    for k in range(40):
        if 21 + 2 * k >= w + 2:
            return k
    return 40


def check(host, rom, out, ntsc):
    os.makedirs(out, exist_ok=True)
    xex = os.path.join(out, "midline.xex")
    open(xex, "wb").write(program())
    shot = os.path.join(out, f"midline-{'ntsc' if ntsc else 'pal'}.ppm")
    script = os.path.join(out, "s.txt")
    open(script, "w").write(f"202 shot {shot}\n")
    env = dict(os.environ, XL_XEX=xex, XL_IOLOG="D409", XL_SCRIPT=script)
    for k in ("XL_NTSC", "XL_DISK1", "XL_NOPATCH"):
        env.pop(k, None)
    if ntsc:
        env["XL_NTSC"] = "1"
    log = subprocess.run([host, rom, "203", os.devnull], env=env, capture_output=True, text=True).stdout
    writes = [(int(v, 16), int(l), int(c)) for v, f, l, c in
              re.findall(r"write \$D409 = \$(..) \(frame (\d+), line (\d+), cycle (\d+)\)", log) if f == "201"]
    from PIL import Image
    im = Image.open(shot).convert("RGB")
    px = im.load()

    def columns(line):
        y = line - 8
        return ["A" if px[36 + 8 * k, y] != (0, 0, 0) else "B" for k in range(40)]

    # every column of every mode 2 line: the set of the last write at least two
    # cycles before its data fetch (cycle 21 + 2k); A as the frame begins
    events = []
    for v, line, cyc in writes:
        events.append((line * 114 + cyc, "B" if v == SET_B >> 8 else "A"))
    events.sort()

    def predicted(line):
        out = []
        for k in range(40):
            t = line * 114 + 21 + 2 * k
            cur = "A"
            for at, which in events:
                if at + 2 <= t:
                    cur = which
                else:
                    break
            out.append(cur)
        return out

    same, rows, b_lines = 0, [], 0
    for line in range(32, 224):
        got, want = columns(line), predicted(line)
        mine = [f"cycle {c - line * 114}" for c, w in events if line * 114 <= c < (line + 1) * 114 and w == "B"]
        if "B" in got or "B" in want or mine:
            b_lines += 1
            first = lambda cols: cols.index("B") if "B" in cols else 40
            rows.append(f"line {line:3d}: {'B written at ' + ', '.join(mine) if mine else 'no write':24s} "
                        f"B from column {first(got):2d} ({got.count('B'):2d}), the rule {first(want):2d} "
                        f"({want.count('B'):2d})" + ("" if got == want else "  DIFFERENT"))
        same += got == want
    print(f"{'NTSC' if ntsc else 'PAL'}: {len([e for e in events if e[1] == 'B'])} writes of B; {same} of 192 "
          f"lines as the rule, column by column; {b_lines} lines with B written, shown or due")
    for r in rows:
        print("  " + r)
    return 0 if same == 192 else 1


def main(argv):
    if argv[1] == "make":
        open(argv[2], "wb").write(program())
        return 0
    return check(*(os.path.abspath(a) for a in argv[2:5]), len(argv) > 5 and argv[5] == "ntsc")


if __name__ == "__main__":
    sys.exit(main(sys.argv))

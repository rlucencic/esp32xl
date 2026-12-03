#!/usr/bin/env python3
"""Test XEX files (Atari DOS binary loads), and DOS 2.5's loader as the reference.

    xexcases.py make <dos25.xfd> <out>          the cases as out/<name>.xex, and
                                                out/dos.xfd: the DOS disk with them all
    xexcases.py dup <xl_host> <os.rom> <out>    each through DUP's L (binary load)
    xexcases.py autorun <xl_host> <os.rom> <out>  each as AUTORUN.SYS, loaded at boot
    xexcases.py native <xl_host> <os.rom> <out> each launched by the firmware's loader (XL_XEX)
    xexcases.py check <xl_host> <os.rom> <out>  dup against native: the same routines with the
                                                same bytes, the same data, the same outcome
    xexcases.py survey <folder>                 real files parsed by DOS 2.5's rules: how
                                                often each case comes up
    xexcases.py smoke <xl_host> <os.rom> <folder> <out> [frames]
                                                (XL_BASIC=<basic.rom> as on the boards: the ROM
                                                there, off at the start, PORTB can turn it on)
                                                each file launched natively (8 at once), pictures
                                                at 300, 900 and the end; flags: refused, ERROR
                                                136, the CPU jammed, the Self Test reached, a
                                                blank or a still picture; out/flags.txt

Each case's routines log to page 6 as they run: $0600 the bytes logged, then
nine a call: the routine's letter, the byte at $4000 (what the segments
before left there), the stack pointer inside the log routine, the
routine's return address (as JSR pushed it: the caller's last byte), and
RUNAD and INITAD as they are then.
INIT routines are A and B, RUN routines C and D. The run prints each case's
log, $4000, and the screen's last lines (DUP's error, if any).
"""
import os
import re
import shutil
import subprocess
import sys

CODE = 0x4100           # the log routine, then A B C D 16 bytes apart
DATA = 0x4000           # the byte the routines log
LOG = 0x0600


def word(v):
    return bytes([v & 0xFF, v >> 8])


def seg(start, data, header=False):
    return (b"\xff\xff" if header else b"") + word(start) + word(start + len(data) - 1) + bytes(data)


def routine(letter):
    """LDX DATA / LDA #letter / JSR log / RTS"""
    return bytes([0xAE]) + word(DATA) + bytes([0xA9, ord(letter), 0x20]) + word(CODE) + b"\x60"


def code():
    log = bytes([
        0xAC, 0x00, 0x06,               # LDY $0600
        0x99, 0x01, 0x06,               # STA $0601,Y   the letter
        0xC8, 0x8A,                     # INY / TXA
        0x99, 0x01, 0x06,               # STA $0601,Y   the byte at DATA
        0xC8, 0xBA, 0x8A,               # INY / TSX / TXA
        0x99, 0x01, 0x06,               # STA $0601,Y   S
        0xC8,
        0xBD, 0x03, 0x01,               # LDA $0103,X   the routine's return address
        0x99, 0x01, 0x06,
        0xC8,
        0xBD, 0x04, 0x01,               # LDA $0104,X
        0x99, 0x01, 0x06,
        0xC8,
    ])
    for a in range(0x02E0, 0x02E4):     # RUNAD, INITAD
        log += bytes([0xAD]) + word(a) + bytes([0x99, 0x01, 0x06, 0xC8])
    log += bytes([0x8C, 0x00, 0x06, 0x60])  # STY $0600 / RTS
    out = bytearray(log.ljust(0x50, b"\xea"))
    for k, letter in enumerate("ABCD"):
        out += routine(letter).ljust(16, b"\xea")
    out += sio_init(False).ljust(0x40, b"\xea")      # CODE + $90: JSR SIOV, then B
    out += sio_init(True).ljust(0x40, b"\xea")       # CODE + $D0: $42 at DATA, then JMP SIOV
    return bytes(out)


def sio_init(tail):
    """An INIT routine calling SIO itself: a status to D4: (no drive there: the
    same answer under DOS and natively), then its status logged by B; or, as
    a tail call (JMP SIOV), $42 put at DATA first"""
    dcb = [(0x0300, 0x31), (0x0301, 0x04), (0x0302, 0x53), (0x0303, 0x40), (0x0304, 0xEA), (0x0305, 0x02),
           (0x0306, 0x01), (0x0308, 0x04), (0x0309, 0x00)]
    b = bytearray()
    if tail:
        b += bytes([0xA9, 0x42, 0x8D]) + word(DATA)          # LDA #$42 / STA DATA
    for a, v in dcb:
        b += bytes([0xA9, v, 0x8D]) + word(a)                # LDA #v / STA a
    if tail:
        b += bytes([0x4C]) + word(0xE459)                    # JMP SIOV
    else:
        b += bytes([0x20]) + word(0xE459)                    # JSR SIOV
        b += bytes([0x8C]) + word(DATA)                      # STY DATA (the status)
        b += bytes([0x4C]) + word(addr("B"))                 # JMP B (its RTS: the INIT's)
    assert len(b) <= 0x40
    return bytes(b)


def addr(letter):
    return CODE + 0x50 + 16 * "ABCD".index(letter)


INITAD, RUNAD = 0x02E2, 0x02E0
CLEAR = seg(LOG, [0])                   # the log emptied: the first segment


def body():
    return CLEAR + seg(CODE, code())


CASES = {
    # ordered segments, INITAD twice with the same value, a segment without
    # one, RUNAD twice: which INITs run, after which segment, which RUN
    "order": b"\xff\xff" + body() + seg(DATA, [0x11]) + seg(INITAD, word(addr("A"))) + seg(INITAD, word(addr("A")))
             + seg(DATA, [0x22]) + seg(INITAD, word(addr("B"))) + seg(DATA, [0x33]) + seg(RUNAD, word(addr("C")))
             + seg(RUNAD, word(addr("D"))) + seg(DATA, [0x44]),
    # RUNAD and INITAD in one segment
    "both": b"\xff\xff" + body() + seg(DATA, [0x55]) + seg(RUNAD, word(addr("C")) + word(addr("A")))
            + seg(DATA, [0x66]),
    # an $FFFF before every segment
    "headers": seg(LOG, [0], True) + seg(CODE, code(), True) + seg(DATA, [0x77], True)
               + seg(RUNAD, word(addr("C")), True),
    # INIT routines calling SIO themselves: JSR SIOV inside, JMP SIOV as their end
    "initsio": b"\xff\xff" + body() + seg(INITAD, word(CODE + 0x90)) + seg(RUNAD, word(addr("C"))),
    "initjmp": b"\xff\xff" + body() + seg(INITAD, word(CODE + 0xD0)) + seg(RUNAD, word(addr("C"))),
    # neither: loaded, not run
    "norun": b"\xff\xff" + body() + seg(DATA, [0x88]),
    # malformed: no $FFFF first
    "nohdr": body() + seg(DATA, [0x99]) + seg(RUNAD, word(addr("C"))),
    # an end before its start (then what would be its byte, then a RUNAD)
    "backwards": b"\xff\xff" + body() + seg(DATA, [0xAA]) + seg(INITAD, word(addr("A"))) + word(0x5000)
                 + word(0x4FFF) + b"\x00" + seg(RUNAD, word(addr("C"))),
    # an end well before its start (then four bytes, then a RUNAD)
    "farback": b"\xff\xff" + body() + seg(DATA, [0xAB]) + word(0x5000) + word(0x4000) + b"\x5a" * 4
               + seg(RUNAD, word(addr("C"))),
    # the file ends inside a segment's data (5 of its 16 bytes there: $4200)
    "truncdata": b"\xff\xff" + body() + seg(DATA, [0xBB]) + seg(INITAD, word(addr("A"))) + seg(RUNAD, word(addr("C")))
                 + word(0x4200) + word(0x420F) + b"\x5a" * 5,
    # the file ends inside a segment's header (its start address only)
    "trunchdr": b"\xff\xff" + body() + seg(DATA, [0xCC]) + seg(INITAD, word(addr("A"))) + seg(RUNAD, word(addr("C")))
                + word(0x4200),
    # one byte after the last segment
    "trailing": b"\xff\xff" + body() + seg(DATA, [0xDD]) + seg(RUNAD, word(addr("C"))) + b"\x00",
    # an $FFFF at the very end
    "endffff": b"\xff\xff" + body() + seg(DATA, [0xEE]) + seg(RUNAD, word(addr("C"))) + b"\xff\xff",
}


# ---- Atari DOS 2 (single density): files added to a disk ----

def sector(img, n):
    return (n - 1) * 128


def add_file(img, name, data):
    """img: a bytearray of a single-density DOS 2.0/2.5 disk"""
    vtoc = sector(img, 360)
    free = [n for n in range(4, 720) if not 360 <= n <= 368 and img[vtoc + 10 + n // 8] & (0x80 >> (n % 8))]
    chunks = [data[i:i + 125] for i in range(0, len(data), 125)] or [b""]
    if len(chunks) > len(free):
        raise SystemExit(f"{name}: the disk is full")
    slot = None
    for s in range(64):
        e = sector(img, 361 + s // 8) + 16 * (s % 8)
        if img[e] == 0 or img[e] & 0x80:
            slot = s
            break
    if slot is None:
        raise SystemExit("the directory is full")
    used = free[:len(chunks)]
    for i, (n, chunk) in enumerate(zip(used, chunks)):
        nxt = used[i + 1] if i + 1 < len(used) else 0
        o = sector(img, n)
        img[o:o + 128] = chunk.ljust(125, b"\0") + bytes([(slot << 2) | (nxt >> 8), nxt & 0xFF, len(chunk)])
        img[vtoc + 10 + n // 8] &= ~(0x80 >> (n % 8)) & 0xFF
    count = img[vtoc + 3] | img[vtoc + 4] << 8
    count -= len(used)
    img[vtoc + 3:vtoc + 5] = word(count)
    base, ext = (name.split(".") + [""])[:2]
    e = sector(img, 361 + slot // 8) + 16 * (slot % 8)
    img[e:e + 16] = bytes([0x42]) + word(len(used)) + word(used[0]) + base.ljust(8).encode() + ext.ljust(3).encode()


# ---- DOS 2.5's rules (as the cases measured them) ----

def dos_parse(b):
    """The segments DOS 2.5's loader would store, which INITs and whether RUN:
    {'error': None | 'nohdr' | 136, 'segs': [(start, bytes stored)], 'inits': [segment
    index], 'run': bool, 'rest': bytes left after the last segment}"""
    r = {"error": None, "segs": [], "inits": [], "run": False, "rest": 0, "runad_writes": 0, "ffff_end": False}
    if len(b) < 2 or b[:2] != b"\xff\xff":
        r["error"] = "nohdr"
        return r
    p = 2
    while True:
        if len(b) - p < 2:                  # EOF in a header: the end
            r["rest"] = len(b) - p
            break
        start = b[p] | b[p + 1] << 8
        p += 2
        if start == 0xFFFF:                 # another $FFFF: the start comes next
            if len(b) - p < 2:
                r["ffff_end"] = True
                r["rest"] = len(b) - p
                break
            start = b[p] | b[p + 1] << 8
            p += 2
        if len(b) - p < 2:
            r["rest"] = len(b) - p + 2
            break
        end = b[p] | b[p + 1] << 8
        p += 2
        n = (end - start + 1) & 0xFFFF
        if n == 0:                          # CIO's zero length: one byte, not stored
            p += 1
            continue
        got = min(n, len(b) - p)
        r["segs"].append((start, got))
        p += got
        hit = lambda a: (a - start) & 0xFFFF < got
        if hit(INITAD) or hit(INITAD + 1):
            r["inits"].append(len(r["segs"]) - 1)
        if hit(RUNAD) or hit(RUNAD + 1):
            r["runad_writes"] += 1
            r["run"] = True
        if got < n:
            r["error"] = 136
            r["run"] = False
            break
    return r


def survey(folder):
    names = sorted(f for f in os.listdir(folder) if os.path.isfile(os.path.join(folder, f)))
    c = {}
    def count(k, name):
        c.setdefault(k, []).append(name)
    sizes, segcounts = [], []
    for name in names:
        b = open(os.path.join(folder, name), "rb").read()
        r = dos_parse(b)
        if r["error"] == "nohdr":
            count("refused: no $FFFF first", name)
            continue
        if r["error"] == 136:
            count("ERROR 136: ends inside a segment (no RUN)", name)
        if r["rest"]:
            count("bytes after the last segment (ignored)", name)
        if r["ffff_end"]:
            count("an $FFFF at the end (ignored)", name)
        sizes.append(len(b))
        segcounts.append(len(r["segs"]))
        if r["inits"]:
            count("INIT segments", name)
            if len(r["inits"]) >= 2:
                count("INIT segments: 2 or more", name)
        if r["run"]:
            count("RUN", name)
            if r["runad_writes"] >= 2:
                count("RUNAD written 2 or more times", name)
        elif not r["error"]:
            count("no RUN (INIT only, or neither)", name)
            if not r["inits"]:
                count("neither INIT nor RUN", name)
        areas = set()
        for start, got in r["segs"]:
            for a0 in (start, (start + got - 1) & 0xFFFF):
                pass
            lo, hi = start, start + got - 1
            def over(a, b):
                return lo <= b and hi >= a
            if hi > 0xFFFF:
                areas.add("wraps past $FFFF")
            if over(0x0000, 0x00FF): areas.add("page 0")
            if over(0x0100, 0x01FF): areas.add("page 1 (the stack)")
            if over(0x0100, 0x0105): areas.add("$0100-$0105")
            if over(0x0200, 0x02DF) or over(0x02E4, 0x03FF): areas.add("$0200-$03FF but RUNAD/INITAD (OS variables)")
            if over(0x0400, 0x047F): areas.add("$0400-$047F (cassette buffer)")
            if over(0x0480, 0x0485): areas.add("$0480-$0485")
            if over(0x0480, 0x06FF): areas.add("$0480-$06FF")
            if over(0x0700, 0x1FFF): areas.add("$0700-$1FFF (where DOS 2.5 sits)")
            if over(0xA000, 0xBFFF): areas.add("$A000-$BFFF (BASIC's)")
            if over(0xC000, 0xCFFF) or over(0xD800, 0xFFFF): areas.add("$C000-$CFFF, $D800-$FFFF (under the OS ROM)")
            if over(0xD000, 0xD7FF): areas.add("$D000-$D7FF (I/O)")
            if over(0xD301, 0xD301): areas.add("PORTB ($D301)")
        for a in areas:
            count(a, name)
    print(f"{len(names)} files")
    for k in sorted(c, key=lambda k: -len(c[k])):
        ex = ", ".join(c[k][:3])
        print(f"  {len(c[k]):5d}  {k}  (e.g. {ex})")
    if sizes:
        sizes.sort()
        segcounts.sort()
        print(f"  size: median {sizes[len(sizes) // 2]} bytes, largest {sizes[-1]}; segments: median "
              f"{segcounts[len(segcounts) // 2]}, most {segcounts[-1]}")


# ---- Running ----

def host_run(host, rom, disk, script, frames, xex=None):
    env = dict(os.environ, XL_SCRIPT=script)
    for k in ("XL_NOPATCH", "XL_BASIC", "XL_DISK1", "XL_XEX"):
        env.pop(k, None)
    if disk:
        env["XL_DISK1"] = disk
    if xex:
        env["XL_XEX"] = xex
    r = subprocess.run([host, rom, str(frames), os.devnull], env=env, capture_output=True, text=True)
    return r.stdout + r.stderr


def outcome(name, out):
    """What a run did: the routines (letter and byte), $4000, $4200's bytes, how it ended"""
    m = re.search(r"\$0600:((?: [0-9A-F]{2})+)", out)
    log = bytes(int(x, 16) for x in m.group(1).split()) if m else b""
    n = log[0] if log else 0
    calls = [(chr(log[i]), log[i + 1]) for i in range(1, 1 + n, 9) if len(log[i:i + 9]) == 9]
    d = re.search(r"\$4000: ([0-9A-F]{2})", out)
    t = re.search(r"\$4200:((?: [0-9A-F]{2})+)", out)
    if "BAD LOAD FILE" in out or "not an Atari binary file" in out:
        end = "refused"
    elif re.search(r"ERROR-\s+136|ERROR 136", out):
        end = "ERROR 136"
    else:
        end = "normal"
    return calls, d.group(1) if d else None, t.group(1).strip() if t else None, end


def report(name, out):
    m = re.search(r"\$0600:((?: [0-9A-F]{2})+)", out)
    log = bytes(int(x, 16) for x in m.group(1).split()) if m else b""
    calls = []
    n = log[0] if log else 0
    for i in range(1, 1 + n, 9):
        e = log[i:i + 9]
        if len(e) == 9:
            calls.append(f"{chr(e[0])} ${e[1]:02X} (S ${e[2]:02X}, from ${e[3] | e[4] << 8:04X}, "
                         f"RUNAD ${e[5] | e[6] << 8:04X}, INITAD ${e[7] | e[8] << 8:04X})")
    d = re.search(r"\$4000: ([0-9A-F]{2})", out)
    t = re.search(r"\$4200:((?: [0-9A-F]{2})+)", out)
    text = [l[1:].rstrip() for l in out.splitlines() if l.startswith("|")]
    text = [l for l in text if l.strip()]
    print(f"{name}: $4000 = ${d.group(1) if d else '??'}, $4200:{t.group(1) if t else ' ??'}")
    for c in calls or ["nothing ran"]:
        print(f"    {c}")
    for l in text[-3:]:
        print(f"    | {l.strip()}")


def smoke_one(job):
    host, rom, path, out, frames = job
    os.makedirs(out, exist_ok=True)
    shots = [300, 900, frames]
    script = os.path.join(out, "s.txt")
    with open(script, "w") as f:
        for t in shots:
            f.write(f"{t} shot {os.path.join(out, f'{t}.ppm')}\n")
    env = dict(os.environ, XL_XEX=path, XL_SCRIPT=script, XL_STATUS="1")
    for k in ("XL_NOPATCH", "XL_DISK1"):       # (XL_BASIC kept: the ROM there, as on the boards)
        env.pop(k, None)
    try:
        r = subprocess.run([host, rom, str(frames + 1), os.devnull], env=env, capture_output=True, text=True,
                           timeout=300)
        log = r.stdout + r.stderr
    except subprocess.TimeoutExpired:
        log = "timeout"
    open(os.path.join(out, "log.txt"), "w").write(log)
    flags = []
    if "not an Atari binary file" in log:
        flags.append("refused")
    if "ERROR 136" in log:
        flags.append("ERROR 136")
    if "RUN returned" in log:
        flags.append("RUN returned")
    elif "; no RUN" in log:
        flags.append("no RUN")
    if "jammed" in log:
        flags.append("jammed")
    if log == "timeout":
        flags.append("timeout")
    st = re.findall(r"PORTB \$([0-9A-F]{2}) .*DL \$([0-9A-F]{4})", log)
    if st:
        pb, dl = int(st[-1][0], 16), int(st[-1][1], 16)
        if not pb & 0x80 and pb & 0x01 and 0x5000 <= dl < 0x5800:
            flags.append("Self Test")
    try:
        from PIL import Image
        pics = [Image.open(os.path.join(out, f"{t}.ppm")).convert("RGB") for t in shots]
        if len(pics[-1].getcolors(4) or [0, 0]) == 1:
            flags.append("blank")
        if pics[-2].tobytes() == pics[-1].tobytes():
            flags.append("still")
    except Exception:
        flags.append("no picture")
    return os.path.basename(path), flags


def smoke(argv):
    host, rom, folder, out = (os.path.abspath(a) for a in argv[2:6])
    frames = int(argv[6]) if len(argv) > 6 else 1800
    names = sorted(f for f in os.listdir(folder) if os.path.isfile(os.path.join(folder, f)))
    jobs = [(host, rom, os.path.join(folder, n), os.path.join(out, f"{i:04d}"), frames) for i, n in enumerate(names)]
    from multiprocessing import Pool
    with Pool(8) as pool:
        results = pool.map(smoke_one, jobs)
    counts = {}
    with open(os.path.join(out, "flags.txt"), "w") as f:
        for i, (name, flags) in enumerate(results):
            f.write(f"{i:04d} {name}: {', '.join(flags) or '-'}\n")
            for fl in flags or ["none"]:
                counts[fl] = counts.get(fl, 0) + 1
    print(f"{len(results)} files, {frames} frames each")
    for k in sorted(counts, key=lambda k: -counts[k]):
        print(f"  {counts[k]:5d}  {k}")


def main(argv):
    what = argv[1]
    if what == "survey":
        survey(argv[2])
        return 0
    if what == "smoke":
        smoke(argv)
        return 0
    if what == "make":
        src, out = argv[2], argv[3]
        os.makedirs(out, exist_ok=True)
        img = bytearray(open(src, "rb").read())
        for name, data in CASES.items():
            open(os.path.join(out, name + ".xex"), "wb").write(data)
            add_file(img, name.upper()[:8] + ".XEX", data)
        open(os.path.join(out, "dos.xfd"), "wb").write(img)
        for name, data in CASES.items():
            one = bytearray(open(src, "rb").read())
            add_file(one, "AUTORUN.SYS", data)
            open(os.path.join(out, f"auto-{name}.xfd"), "wb").write(one)
        print(f"{len(CASES)} cases in {out}")
        return 0
    host, rom, out = (os.path.abspath(a) for a in argv[2:5])
    if what == "check":
        bad = 0
        for name in CASES:
            a = outcome(name, run_case("dup", name, host, rom, out))
            b = outcome(name, run_case("native", name, host, rom, out))
            same = a == b
            bad += not same
            calls = " ".join(f"{c}${v:02X}" for c, v in b[0]) or "-"
            print(f"{name:10s} {'same' if same else 'DIFFERENT'}: {calls}, $4000 ${b[1]}, {b[3]}"
                  + ("" if same else f"  (DOS: {' '.join(f'{c}${v:02X}' for c, v in a[0]) or '-'}, "
                                     f"$4000 ${a[1]}, $4200 {a[2]}, {a[3]}; native $4200 {b[2]})"))
        print(f"{len(CASES) - bad} of {len(CASES)} as DOS 2.5")
        return 1 if bad else 0
    for name in CASES:
        report(name, run_case(what, name, host, rom, out))
    return 0


def run_case(what, name, host, rom, out):
    script = os.path.join(out, f"{what}-{name}.txt")
    xex = None
    if what == "native":
        disk = None
        xex = os.path.join(out, name + ".xex")
        lines = ["300 dump 0600 64", "300 dump 4000 1", "300 dump 4200 8", "300 text"]
        frames = 301
    elif what == "dup":
        disk = os.path.join(out, "run.xfd")
        shutil.copy(os.path.join(out, "dos.xfd"), disk)
        lines = ["250 type L\\n", f"330 type {name.upper()[:8]}.XEX\\n", "700 dump 0600 64", "700 dump 4000 1",
                 "700 dump 4200 8", "700 text"]
        frames = 701
    else:
        disk = os.path.join(out, "run.xfd")
        shutil.copy(os.path.join(out, f"auto-{name}.xfd"), disk)
        lines = ["400 dump 0600 64", "400 dump 4000 1", "400 dump 4200 8", "400 text"]
        frames = 401
    open(script, "w").write("\n".join(lines) + "\n")
    return host_run(host, rom, disk, script, frames, xex)


if __name__ == "__main__":
    sys.exit(main(sys.argv))

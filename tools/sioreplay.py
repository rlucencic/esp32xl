#!/usr/bin/env python3
"""A game replayed through both SIO paths: the patch and POKEY's serial port.

    sioreplay.py <xl_host> <os.rom> <disk.atr> <script> <out> [frames]

<script> is an XL_SCRIPT for the patched run (`<frame> <command>` lines,
shots as `<frame> shot <name>`: written under <out>/patch and <out>/pokey).
The POKEY run takes longer for each burst of disk reads; each command of the
script moves later by the extra time of the bursts that ended before it
(the SIO logs give their times), and as the script's own input can cause
loads, the POKEY run is repeated until the shifts settle. Then:

- the drive commands: the same ones in the same order?
- their timing: each burst's length both ways, the POKEY path's time per
  sector against the serial floor at 19,040 baud (10 bits a byte, the 5-byte
  command frame and 129-byte data frame, 1 ms to ACK and 0.5 ms to Complete)
- the pictures: identical, or how many pixels differ (time-dependent
  things differ anyway: RANDOM counts CPU cycles from power-on, RTCLOK
  frames, and a game's VBI runs on while the POKEY path loads)
- the sound (<out>/patch.wav, <out>/pokey.wav): each stretch between bursts,
  aligned by its shift, as the loudness of each frame both ways (their
  correlation, and the POKEY run's loudness against the patch's)
"""
import array
import os
import re
import subprocess
import sys
import wave

PAL_HZ = 1773447
FRAME_CYCLES = 312 * 114
GAP = PAL_HZ                          # a second without commands ends a burst
FLOOR_S = (5 + 129) * 10 / 19040 + 0.0015   # a sector read on the bus: frames, ACK and Complete


def run(host, rom, disk, script, frames, pokey, wav):
    env = dict(os.environ, XL_DISK1=disk, XL_SCRIPT=script, XL_SIOLOG="1", XL_WAV=wav)
    env.pop("XL_NOPATCH", None)
    if pokey:
        env["XL_NOPATCH"] = "1"
    r = subprocess.run([host, rom, str(frames), os.devnull], env=env, capture_output=True, text=True)
    cmds = []
    for line in (r.stdout + r.stderr).splitlines():
        m = re.search(r"command \$(..) aux (\d+).*cycle (\d+)\)", line)
        if "sio" in line and m:
            cmds.append((m.group(1), int(m.group(2)), int(m.group(3))))
    return cmds


def loudness(path):
    """Each frame's loudness (RMS of both channels)"""
    with wave.open(path) as w:
        rate, data = w.getframerate(), array.array("h", w.readframes(w.getnframes()))
    if sys.byteorder == "big":
        data.byteswap()
    per = rate * FRAME_CYCLES / PAL_HZ * 2           # values a frame, both channels
    out = []
    for f in range(int(len(data) / per)):
        seg = data[int(f * per):int((f + 1) * per)]
        out.append((sum(v * v for v in seg) / max(1, len(seg))) ** 0.5)
    return out


def correlation(a, b):
    n = len(a)
    ma, mb = sum(a) / n, sum(b) / n
    va = sum((x - ma) ** 2 for x in a)
    vb = sum((y - mb) ** 2 for y in b)
    if not va or not vb:
        return None
    return sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (va * vb) ** 0.5


def bursts(cmds):
    out = []
    for c in cmds:
        if out and c[2] - out[-1][-1][2] < GAP:
            out[-1].append(c)
        else:
            out.append([c])
    return out


def shifted(lines, ends, extra):
    """The script with each command moved by the extra time of the bursts before it"""
    out = []
    for frame, rest in lines:
        k = sum(1 for e in ends if e <= frame * FRAME_CYCLES)
        add = sum(extra[:k])
        out.append((frame + round(add / FRAME_CYCLES), rest))
    return sorted(out, key=lambda x: x[0])


def write_script(path, lines, shots):
    with open(path, "w") as f:
        for frame, rest in lines:
            if rest.startswith("shot "):
                rest = "shot " + os.path.join(shots, rest[5:].strip())
            f.write(f"{frame} {rest}\n")


def main(argv):
    host, rom, disk, script, out = (os.path.abspath(a) for a in argv[1:6])
    frames = int(argv[6]) if len(argv) > 6 else None
    lines = []
    for l in open(script):
        if l.strip() and not l.startswith("#"):
            f, rest = l.split(None, 1)
            lines.append((int(f), rest.strip()))
    last = max(f for f, _ in lines)
    os.makedirs(os.path.join(out, "patch"), exist_ok=True)
    os.makedirs(os.path.join(out, "pokey"), exist_ok=True)
    ps = os.path.join(out, "patch.txt")
    write_script(ps, sorted(lines), os.path.join(out, "patch"))
    pw, kw = os.path.join(out, "patch.wav"), os.path.join(out, "pokey.wav")
    pc = run(host, rom, disk, ps, frames or last + 1, False, pw)
    pb = bursts(pc)
    ends = [b[-1][2] for b in pb]
    extra = []
    for _ in range(len(pb) + 1):
        moved = shifted(lines, ends, extra)
        ks = os.path.join(out, "pokey.txt")
        write_script(ks, moved, os.path.join(out, "pokey"))
        kc = run(host, rom, disk, ks, (frames or last + 1) + round(sum(extra) / FRAME_CYCLES) + 50 * len(pb) + 1000,
                 True, kw)
        kb = bursts(kc)
        # each burst's extra time: when it ended (POKEY's last read: its sector still to come
        # over the bus), against the patch's, less the extra before it
        new = []
        for i in range(min(len(pb), len(kb))):
            tail = round(FLOOR_S * PAL_HZ) if kb[i][-1][0] == "52" else 0
            new.append((kb[i][-1][2] + tail - pb[i][-1][2]) - sum(new))
        if new == extra:
            break
        extra = new
    same = [c[:2] for c in pc] == [c[:2] for c in kc]
    print(f"drive commands: {len(pc)} patched, {len(kc)} through POKEY, {'the same' if same else 'NOT the same'} in order")
    floor = FLOOR_S * 1000
    for i, (a, b) in enumerate(zip(pb, kb)):
        reads = [b[j + 1][2] - b[j][2] for j in range(len(b) - 1)
                 if b[j][0] == "52" and b[j + 1][0] == "52" and b[j + 1][1] == b[j][1] + 1]
        reads.sort()
        per = f", {reads[len(reads) // 2] / PAL_HZ * 1000:.1f} ms a sector (floor {floor:.1f})" if reads else ""
        print(f"burst {i + 1}: {len(b)} commands from frame {a[0][2] // FRAME_CYCLES}: patched "
              f"{(a[-1][2] - a[0][2]) / PAL_HZ:.2f} s, POKEY {(b[-1][2] - b[0][2]) / PAL_HZ:.2f} s{per}; "
              f"later from then on by {sum(extra[:i + 1]) / FRAME_CYCLES:.1f} frames")
    # the sound: each stretch from a burst's end to the next burst (or the script's end)
    pl, kl = loudness(pw), loudness(kw)
    for i in range(min(len(pb), len(kb))):
        a = pb[i][-1][2] // FRAME_CYCLES + 1
        b = pb[i + 1][0][2] // FRAME_CYCLES if i + 1 < len(pb) else min(len(pl), (frames or last + 1))
        sh = round(sum(extra[:i + 1]) / FRAME_CYCLES)
        if b - a < 10 or b + sh > len(kl):
            continue
        x, y = pl[a:b], kl[a + sh:b + sh]
        r = correlation(x, y)
        ratio = sum(y) / sum(x) if sum(x) else None
        print(f"sound from frame {a} to {b} (POKEY {sh} frames later): loudness correlation "
              f"{'n/a' if r is None else f'{r:.2f}'}, POKEY's against the patch's "
              f"{'n/a' if ratio is None else f'{ratio:.2f}'}")
    try:
        from PIL import Image, ImageChops
    except ImportError:
        return 0
    names = sorted(os.listdir(os.path.join(out, "patch")))
    identical, counts = 0, []
    for n in names:
        q = os.path.join(out, "pokey", n)
        if not os.path.exists(q):
            continue
        a = Image.open(os.path.join(out, "patch", n)).convert("RGB")
        b = Image.open(q).convert("RGB")
        d = ImageChops.difference(a, b).convert("L")
        k = sum(1 for v in d.getdata() if v)
        identical += k == 0
        counts.append((k, n))
    if counts:
        counts.sort()
        print(f"pictures: {identical} of {len(counts)} identical; differing pixels median "
              f"{counts[len(counts) // 2][0]}, most {counts[-1][0]} ({counts[-1][1]})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

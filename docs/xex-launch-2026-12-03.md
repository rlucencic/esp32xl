# A native XEX launch (2026-12-03)

An Atari DOS binary file (`.XEX`, `.COM`, `.EXE`) started by the firmware
itself, without a DOS disk. This records the reference measured (DOS 2.5's
own loader on the host), how real files use the format, the decisions, and
how the implementation (`components/atari_xl/xex.c`, the Program slot in
`main/main.c`) was checked: at the end.

## The format, and DOS 2.5's loader as the reference

A file is `$FFFF`, then segments: start address, end address (both low byte
first), the bytes. RUNAD ($02E0) and INITAD ($02E2) are ordinary memory
that segments may write. `tools/xexcases.py` makes test files whose INIT
routines (A, B) and RUN routines (C, D) log to page 6 (the routine, the
byte the segments before left at $4000, the stack, the return address,
RUNAD and INITAD as they are), adds them to a copy of DOS 2.5's
single-density master, and runs each through DUP's L (binary load) and as
AUTORUN.SYS on the host (`make`, `dup`, `autorun`). Both paths use the same
loader in DOS.SYS and give the same results; AUTORUN.SYS shows no errors.

| Case | DOS 2.5 |
|---|---|
| `order`: INITAD A after a segment, A again, B, a segment without INITAD, RUNAD C then D | A (with $11), A again ($11), B ($22); nothing after the segment without one; D once, after the whole file ($44) |
| `both`: RUNAD and INITAD in one segment, then data | A right after that segment ($55), C at the end ($66) |
| `headers`: `$FFFF` before every segment | accepted |
| `norun`: neither | loaded, nothing run |
| `nohdr`: no `$FFFF` first | BAD LOAD FILE, nothing loaded |
| `backwards`: end = start - 1 | one byte consumed, nothing stored (CIO's zero-length read), then on |
| `farback`: end well before start | the length wraps: read to the end of the file, ERROR 136, no RUN |
| `truncdata`: the file ends inside a segment's data | the bytes there stored (5 of 16), INITs before it done, ERROR 136, no RUN |
| `trunchdr`, `trailing`, `endffff`: ends inside a header, a byte after the last segment, `$FFFF` at the end | a normal end, RUN |

So, as rules: RUNAD and INITAD start as a sentinel (DOS's own RTS, $1647)
when a load begins, and INITAD becomes the sentinel again before each
segment. After each segment INIT is called through INITAD (the sentinel
just returns), so an INIT runs after every segment that wrote INITAD, the
same address twice included. After the file RUN is called through RUNAD,
whatever wrote it last. The length is `(end - start + 1) & $FFFF`, 0
meaning one byte read and dropped. Running out of file inside a header is
the end; inside data, ERROR 136 with no RUN. INIT and RUN are JSRs: their
RTS returns to the loader (DUP after RUN).

## Real files

`xexcases.py survey <folder>` parses files by those rules. The user's
collection of 2332 XEX, COM and EXE files (not in git):

| What | Files |
|---|---|
| RUN | 2001 |
| INIT segments (two or more: 439) | 1075 |
| no RUN: started by an INIT, or neither (4) | 328 |
| a segment in $A000-$BFFF (BASIC's) | 862 |
| in $0700-$1FFF (where DOS 2.5 sits) | 478 |
| in $0480-$06FF | 369 |
| in $0200-$03FF besides RUNAD/INITAD (OS variables) | 240 |
| in page 1 (the stack): 41 at $0100-$0105 | 204 |
| in page 0 | 156 |
| in $0400-$047F (the cassette buffer) | 109 |
| in I/O ($D000-$D7FF): 55 write PORTB (banks, the ROM off) | 77 |
| RUNAD written twice or more | 34 |
| under the OS ROM ($C000-$CFFF, $D800-$FFFF) | 18 |
| bytes after the last segment | 4 |
| ERROR 136: the file ends inside a segment | 3 |
| refused: no `$FFFF` first | 0 |

Median size 13.7 KB, the largest 736 KB; median 5 segments, the most 604.
What it means: INIT has to run (the VS Code extension's loader writes the
segments and jumps to RUNAD: the 1075 files with INIT segments, 46%, lose
them there);
BASIC has to be off; a fifth of the files load over DOS 2.5's own memory,
so DOS can't be the loader; and every fixed spot a loader might keep a
stub in is somebody's segment.

## Decisions

**Where**: `components/atari_xl/xex.c`, platform independent:
`xl_xex_launch(file, size)` (refused without the `$FFFF` header: DOS's BAD
LOAD FILE), `xl_xex_status()` for the web page, and the host's `XL_XEX=`
and script command `xex <file>`.

**The machine**: a launch is a power cycle (`xl_reset()`: RAM cleared,
the chips reset) with BASIC off whatever the setting (OPTION held, as now
when BASIC is off; released when the loader takes over, so the program
doesn't see it held). The OS runs its whole cold start (hardware, RAM
size, vectors, the screen editor open) up to its disk boot, whose first
command is a STATUS to D1: (frame 86 PAL). The loader takes over there, at
the SIO entry where the patch already stops the CPU; it does the same
with `XL_NOPATCH` (the stop is there either way). The boot's SIO call is
dropped, S goes to $FF, and the OS is left as after a successful boot:
COLDST 0, BOOT? 1, DOSINI at an RTS in the OS ROM (any $60 byte: the
loader finds one), DOSVEC as the OS set it (the Self Test, $F223 on rev.
2), MEMLO $0700 (no DOS). A disk in D1: doesn't boot then; it stays there
for the program's own SIO.

**Loading**: DOS 2.5's rules above, segment by segment, the bytes written
through the CPU's memory map (`xl_cpu_write()`, new): ROM ignores them,
I/O registers get them (PORTB switches the 130XE's banks or the OS ROM
mid-file, as under DOS), RAM under a ROM stays untouched while the ROM is
in. RUNAD and INITAD get the sentinel (that RTS) as DOS sets them.

**INIT and RUN without RAM of the loader's own**: the loader pushes the
SIO entry's address less one and sets PC to INITAD (RUNAD). The routine's
RTS lands on the SIO entry, where the CPU stops anyway; the loader knows
it is the return because S is back to its value before the push. An SIO
call the routine makes itself arrives there deeper (S at least 2 lower,
the return address still pushed) and is served as now. Rejected: a stub
in RAM (the survey's files cover each candidate), a second stop address
in the 6502 core (a compare after every instruction for every 6502
machine in the family), and swapping `stop_pc` to a trap while INIT runs
(INIT's own SIO calls lose the patch, and an INIT that never returns, how
the 324 files without RUN start, keeps it off for good).

**After the file**: RUN if RUNAD was written and the file didn't end in
ERROR 136. If RUN returns (or there's no RUN, or ERROR 136 after the
INITs), JMP (DOSVEC): where DOS would go back to DUP, the OS's own
DOSVEC goes to the Self Test unless the program set it. RESET is then a
warm start (DOSINI, DOSVEC: a program that set them keeps them, as under
DOS); the machine's power cycle (the setup's and web page's Reset)
launches the program again while it is in its slot.

**The firmware**: a "Program" slot after D1: and D2: (esp32emu's disks
`accepts()` per drive, as esp32cbm's): `.xex`, `.com`, `.exe`. Inserting
one launches it; NVS keeps it, so it launches at each start as a disk in
D1: boots, until ejected. The file is read into PSRAM for the load (1 MB at
most) and freed when RUN begins. The web page shows the slot's state
under its drives (the Program drive's detail): the segments, the INITs,
the run address, or DOS's error.

**The debugger**: emudbg's reset stays `xl_reset()`, a plain power cycle
that also cancels a launch, so the VS Code extension's own XEX load
(reset, 150 frames, the segments written, PC at RUNAD; INIT not run, its
notes say so) works as before. The firmware's INIT and RUN run on the CPU
inside the frame loop: breakpoints in them hit; stepping over an INIT's
RTS stops the CPU at the SIO entry, the loader carries on there, and the
step ends on the loader's next call (the next INIT, RUN). (The loader also
looks before running, should the PC be left at the SIO entry.) Handing the extension's XEX to the
firmware's loader, to run INITs from the debugger, would be a protocol
command of its own: later, if wanted.

**What differs from DOS, by design**: no DOS in memory (MEMLO $0700, no D:
handler: a program that opens files through DOS fails, as under any
DOS-less loader); the bytes arrive at once (an INIT that plays a tune
while the rest loads sees no time pass); the sentinel and the return
addresses aren't DOS's. Unchanged without a launch: the boot, the patch
and the POKEY path; the cost is a flag tested at the SIO stops.

## Checks for the implementation

- `xexcases.py native`: every case through `XL_XEX`, against `dup`'s
  results: the same routines in the same order with the same bytes, the
  same partial data, refused, ERROR 136 or a normal end alike (S, return
  addresses and the sentinel excepted).
- The survey's files natively on the host (a picture every 250 frames
  for a few thousand frames, as esp32ami's `smoke.py`): flags for a
  halted CPU, the Self Test reached, still pictures; then the sheets.
- The boot as before: DOS 2.5 and MyDOS, the demo disks, Jumpman through
  both SIO paths (`tools/sioreplay.py`), the pictures pixel for pixel.
- The debugger: the extension's `hello.xex` launch and stop on entry, a
  breakpoint in an INIT under the firmware's loader.
- Both boards: a launch from the setup screen and from the web page, the
  slot kept across a restart, a 130XE file banking through PORTB.

Size: medium (the loader ~300 lines, the slot and status in `main.c`, the
host's options, the checks).

## The implementation, checked (2026-12-03, host)

- **The reference cases**: `xexcases.py check` runs each through DUP's L
  and through `XL_XEX`: 13 of 13 the same (the routines in order with the
  same bytes, `truncdata`'s 5 bytes, refused, ERROR 136 or a normal end),
  two of them INIT routines calling SIO themselves (`JSR SIOV`, and `JMP
  SIOV` as their end: SIO's RTS then is the INIT's return). Through
  `XL_NOPATCH` the same (the boot's command and the INIT's own SIO through
  POKEY's serial port).
- **The 2332 files** (`smoke`, 1800 frames each, the BASIC ROM there and
  off as on the boards): 56 flagged. 43 of them fit beside DOS 2.5 as
  AUTORUN.SYS (11 load over DOS's memory, 2 are too big for its disk):
  DOS jams on the same 8, shows the same black screens, DUP's menu where
  the loader goes to the Self Test (no RUN: utilities started by DUP's M;
  ERROR 136; RUN returning), and the rest alike but for when their
  pictures are caught (an effect drawn every third frame) and Megaforce's
  background colour (a segment sets its shadow, and RUN turns NMIs off
  before a VBI copies it: under DOS the load gave it the time). Juggler
  and Rotator want a 130XE and run on one (75 KB into its banks through
  PORTB segments); FreeMon and Turbo-BASIC's compiler list `D1:*.*`: they
  need DOS. Without the BASIC ROM, 221 BASIC programs packed as XEX
  (their loader turns BASIC on through PORTB) jam at $BC23: the boards
  always have the ROM.
- **The debugger** (the host's port): a breakpoint in an INIT under the
  loader stops there at frame 86 with its segment's byte; `next` and
  `step` work, stepping the RTS ends on the next INIT; RUN's breakpoint
  follows; the debugger's reset is a plain power cycle (nothing launched
  after it). The extension's own launch replayed over the protocol (reset,
  150 frames, the segment written, PC set) runs `hello.xex` as before.
- **The boot**: DOS 2.5, MyDOS and the two demo disks, with and without
  the patch, at frames 100-900, and Jumpman's replay through both SIO
  paths (162 pictures, both recordings): the same as the build before.
- **The firmware**: both boards build; not flashed (no board attached).


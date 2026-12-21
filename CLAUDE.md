# esp32xl: Atari 800XL / 130XE on the Makerfabs MaTouch ESP32-S3 7" and the M5Stack Tab5

An Atari 800XL (64 KB) and 130XE (128 KB), PAL or NTSC, Atari BASIC on or
off: 6502C on the shared 6502 core with ANTIC's DMA cycles taken from it,
ANTIC (all modes, scrolling, DLIs), GTIA (P/M, priority logic, collisions,
GTIA modes 9/10/11), POKEY (sound, timers, keyboard, serial port), the PIA
(XL memory control, 130XE banks). Drives D1: and D2: on the SIO bus (1050
with double density), ATR/XFD images, cartridges (.CAR, raw 8/16 KB), an
LVGL setup screen, a web page for images and live status. ESP-IDF v5.5.6, C.

The board side (tasks, LCD, touch, SD, WiFi, BLE, setup screen, web page,
console) and the 6502 core (`components/m6502`) are the shared library in
`../esp32emu`, also used by `../esp32ste`, `../esp32mac`, `../esp32cpc`,
`../esp32zx`, `../esp32cbm` (which shares the 6502 core), `../esp32msx`
and `../esp32gs`. See its CLAUDE.md for the runtime and the board-level
lessons; changes there need all eight projects built, for both boards.

## Hardware

Makerfabs MaTouch ESP32-S3 Parallel TFT with Touch 7", ESP32-S3-WROOM-1-N16R8
(16 MB flash, 8 MB octal PSRAM), 1024x600 RGB565 panel, GT911 touch, microSD,
MAX98357A amplifier. Pins: `../esp32emu/components/emu/include/emu/board.h`.
The native USB port is the console, `/dev/cu.usbmodem1101` on the user's Mac.
The Tab5 is `/dev/cu.usbmodem3101` (its hardware: `../esp32emu/CLAUDE.md`).

## Build, flash, debug

```sh
bash -c '. $IDF_PATH/export.sh >/dev/null 2>&1; \
  export IDF_PYTHON_ENV_PATH=/Users/robertlucencic/.espressif/tools/python/v5.5.6/venv; \
  export PATH=$IDF_PYTHON_ENV_PATH/bin:$PATH; \
  idf.py build && idf.py -p /dev/cu.usbmodem1101 app-flash'
```

- `app-flash` writes only the app; `idf.py flash` also writes the ROMs in
  `roms/` (not in git) into 16 KB slots of the `xl_roms` partition
  (0x810000, 64 KB): `atarixl.rom` 0, `ataribas.rom` 1 (top
  `CMakeLists.txt`, `main/rom_store.c`). The partition overlaps the other
  machines' ROM partitions: switching the board needs a full `idf.py flash`
  there (and here). NVS (WiFi, BLE pairings) is shared.
- A ROM of the same name in `xl/roms/` on the SD card (any case) overrides
  the flashed one.
- `../esp32emu/tools/emu_console.py PORT log N | screenshot F.png | lcd F.png | send "cmd" ... | info | reset | profile ELF [N]`
  with the IDF venv's Python (`-I`); in zsh call it through a small wrapper
  script (a command in a variable isn't split into words). One touch per
  `send`.
- `curl http://atari-xl.local/api/status`; disks: see
  `../esp32emu/README.md` (drives 1 D1:, 2 D2:).
- The web page's machine card (`status()` in `main/main.c`, the chips'
  registers through `xl_get_chips()`): System, ROM (from the flash or the
  SD card, those banked in), Memory (PORTB, the 130XE's bank), Screen (the
  display list's modes as this frame began, most lines first, with
  GRAPHICS numbers; where it and the screen are), Palette (COLBK, COLPF0-3,
  the players' when they show), Players, Sound (POKEY's channels: pitch,
  noise or tone, volume), Interrupts (NMIEN, IRQEN), Keyboard (console
  keys held), Joystick, Disks. The whole reply must fit esp32emu's 4 KB:
  the rows are at most ~1.75 KB. Both boards are called
  `atari-xl`: one becomes `atari-xl-2` (or `-3`, ...; `/api/info` and the
  page's Board row say which).
- Flashing restarts the board and ends the user's session: say so first.

Console commands: the shared ones (`s` `L` `r` `F` `t` `i` `p`, see
`emu/console.h`; `F 0 NAME` inserts into D1:, `F 0` ejects) and the
Atari's (`main/main.c`): `k <hex>` tap a key (POKEY code: 0C Return, 21
Space, 3F A), `K <hex> 0|1` (40 Shift, 41 Ctrl, 42 Break, 43 Start, 44
Select, 45 Option), `T <text>` type (`\n` is Return; one key every few
frames, each waiting for the OS to take the last: a long text takes ~10 s;
after what's still being typed),
`j <port> <bits>` joystick (1 up 2 down 4 left 8 right 16 fire), `W` the
Reset key, `P <0|1>` the SIO patch, `R <model> [tv]` restart as 0 800XL, 1
130XE; tv 0 PAL, 1 NTSC. Touches: Start `t 850 532` (MaTouch), `t 1065 637`
(Tab5).

## M5Stack Tab5

The same code also builds for the M5Stack Tab5 (ESP32-P4, target esp32p4),
beside the MaTouch build, on `/dev/cu.usbmodem3101`:

```sh
bash -c '. $IDF_PATH/export.sh >/dev/null 2>&1; \
  export IDF_PYTHON_ENV_PATH=/Users/robertlucencic/.espressif/tools/python/v5.5.6/venv; \
  export PATH=$IDF_PYTHON_ENV_PATH/bin:$PATH; \
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig build && \
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig -p /dev/cu.usbmodem3101 flash'
```

- Its settings: this project's `sdkconfig.defaults`, then
  `../esp32emu/boards/m5stack_tab5/sdkconfig.defaults` (`CMakeLists.txt`),
  into `build-tab5/sdkconfig` (delete it and `reconfigure` after changing
  either). Board details and lessons: `../esp32emu/CLAUDE.md`, "The two
  boards".
- The Tab5 is shared by the projects like the MaTouch: after another
  project, a full `flash` (partition table and ROMs). The MaTouch build
  afterwards recompiles everything once (shared `managed_components/`).
- Measured on the Tab5 (2026-10-17): 100% (paced by the speaker), core 1
  36-44% busy (READY to the mode 10 robot demo); the picture 1152x720 (3x).
  Sound on by default (ES8388); the console stays on USB. The clock comes
  from the Tab5's RTC at boot (the Atari has no clock of its own).
- Not checked by eye yet: sound, touch, the Tab5 Keyboard's keys, Bluetooth
  pairing.

## Layout

| Path | What |
|---|---|
| `main/main.c` | The Atari as an `emu_machine_t`: memory, ROMs, start, choices, key map, joystick, drives, the Program slot, status, console |
| `main/rom_store.c` | ROMs from the `xl_roms` slots; one of the same name in the SD card's `xl/roms/` overrides it |
| `main/settings.c` | NVS `atarixl`: `model`, `tv`, `basic`, `joystick` |
| `components/atari_xl/` | The 800XL and 130XE, platform independent (`include/xl.h`) |
| `components/atari_xl/host/` | Host build: `xl_host` (see Testing) |
| `tools/sioreplay.py` | A game's script replayed through both SIO paths: the drive commands, their timing, the pictures, the sound (see Testing) |
| `tools/midline.py` | CHBASE changed in the middle of a scan line, against the manual's rule: a test program, the check of every column (see Testing) |
| `tools/xexcases.py` | Test XEX files (segments, INIT, RUN, malformed ones), DOS 2.5's loader running them (DUP's L, AUTORUN.SYS), a survey of real files by its rules (see Testing) |
| `docs/xex-launch-2026-12-03.md` | XEX files launched without DOS: DOS 2.5's measured rules, the survey, the decisions, the implementation's checks |
| `roms/` | `atarixl.rom` (XL/XE OS rev. 2), `ataribas.rom` (BASIC rev. C); see `roms/README.md`, not in git |
| `partitions.csv` | nvs, phy, factory 8 MB, xl_roms 64K (type 0x40), storage |
| `docs/images/` | README screenshots |

## The core (`components/atari_xl`)

The reference for all of it: the Altirra Hardware Reference Manual (Avery
Lee). Each file's header comment has the details.

- `xl.c`: memory map from PORTB (`update_map()`: OS ROM, BASIC, Self Test
  at $5000, the 130XE's banks at $4000 with separate CPU (bit 4) and ANTIC
  (bit 5) access; `xl.ext` = RAM + 64K), ANTIC's own page table
  (`antic_rd`), the PIA (PORTB, CB2 = the SIO command line: $34 asserted,
  $3C released), the bus, the frame loop. PAL 312 lines at 1,773,447 Hz,
  NTSC 262 at 1,789,773; 114 cycles a line. Per line the CPU runs to its
  end, stopping at cycle 8 of lines with a DLI or the VBI (line 248) for
  the NMI (a handler starts at cycle 10 or later), and at POKEY and SIO
  events; VCOUNT changes at cycle 111. BASIC off holds OPTION for the first
  150 frames, as a user would at power-on.
- **The CPU and ANTIC's DMA**: `begin_line()` gives the 6502 core the line's
  tables (`dma_free`, `dma_busy`, `dma_base`, `dma_len`); the core skips busy
  cycles by itself and calls `stall()` only past the table or at
  `dma_stop`. DMA halts the CPU for writes too (`stall_writes`: HALT);
  WSYNC holds reads only (RDY): a write by cycle 103 waits until 105,
  later ones until the next line's 105 (`xl_wsync()` sets `dma_stop`).
- `antic.c`: DMA after the manual: missiles at cycle 0, the instruction at 1,
  players 2-5, LMS/jump addresses 6-7, character names from 26/18/10
  (narrow/normal/wide) and their data 3 cycles after, bitmap data from
  28/20/12 at one fetch per 2, 4 or 8 cycles, HSCROL/2 cycles later, none
  from cycle 106; refresh from 25 every 4 (9), a blocked one at the next
  free cycle. Each combination (P/M DMA, instruction and address fetches,
  fetch rate, width, scroll, first line) is worked out once into a cache of
  64 patterns with next-busy and next-free tables. The line's data is
  fetched as it begins (`fetch_playfield()`, also an FNV key of everything
  that decides its picture); the per-pixel playfield is built only when
  GTIA draws (`antic_build_pf()`). A CHBASE write in a character mode line
  fetches again the columns whose data comes two cycles after it or later
  (`chbase_changed()`, the manual's 4.4) and builds the line again: the new
  set from that column on. Character rows (`char_row()`): mode 3's
  descenders, rows 8-9, CHACTL inverse/blank/reflection. Display list: LMS,
  jumps, JVB, vertical scroll row counters, DLI on a mode line's last line.
- `gtia.c`: a line is drawn up to the beam before each register write, the
  write taking effect where the chip has it (beam at colour clock 2·cycle −
  2; colours 2c−1, PRIOR 2c, GRAF 2c+1, HPOS/SIZE 2c+3), the rest at the
  line's end. Priority from GTIA's equations into a table of the colours
  selected for each player/playfield combination (`build_priority()`),
  overlaps ORed; the fifth player; multicolour players. Hi-res modes: PF1's
  luminance on PF2, lit pixels collide as PF2. GTIA modes: 9 (16
  luminances), 10 (9 colours: a pixel is an even pair of colour clocks
  shown one colour clock late: `g = ((cc - late) & ~1)`), 11 (16 hues;
  pixel 0 is forced to luminance 0: the black first bar is right). Fast
  paths: pair tables, GTIA modes, blank lines; a line whose key and objects
  are as last frame isn't drawn again (`s_line_key`). A line is drawn into
  `s_line` (internal RAM) and copied into the picture's row only if its
  pixels differ (`put_row()`), compared only when its inputs changed: its
  runs (colour clocks drawn with the same state), each run's first colour
  clock and state (ANTIC's key, the colours, PRIOR, the players and
  missiles with pixels; `draw_state()`). A changed row bumps its key
  (`xl_line_key()`, the presenter's line keys: it looks after every frame
  and draws only those rows) and the screen signature. Palette: NTSC hue angle
  180 − 24·hue degrees, PAL from the manual's angle table, saturation 0.21.
  Vblank lines are black; the picture is colour clocks 32-224 (384 pixels)
  of lines 8-247.
- `pokey.c`: timers (N+4, linked N+7, (N+1)·28 or ·114 cycles), IRQST active
  low (bit 3 shows the output register idle, not latched), the keyboard
  (KBCODE, SKSTAT, typing that waits for CH = $FF), the serial port (SEROUT
  loads into the shift register at the next bit clock; a byte is 20 timer-4
  periods), RANDOM from the 17-bit counter. Sound: register writes queued
  with their times, played on the speaker's task at 31,250 Hz, each
  channel integrated over the sample; polynomial counters 4/5/9/17,
  high-pass filters, volume-only mode, DC removal, the console speaker.
- `sio.c`: the bus as a state machine (command frame, ACK/NAK 1 ms later,
  data, Complete/Error; bytes at 19,040 baud into POKEY's serial input),
  drive commands S, R, W/P, !, " (format single/enhanced), N/O (PERCOM). The
  patch: the emulation stops at the OS's SIO routine (`cpu.stop_pc` = where
  SIOV $E459 jumps, read from the ROM) and serves D1:/D2: from the DCB at
  $0300 at once; other devices time out at once ($8A).
- `disk.c`: ATR (16-byte header) and XFD; 256-byte sector images keep the
  first three sectors at 128 bytes, stored packed (3·128 + n·256), padded
  (each in a 256-byte slot), or packed in the first 768 bytes with the data
  from 768 (`geometry()` decides by the size and the contents:
  `boot_stride`, `data_start`). Writes mark the image dirty; `main.c`
  flushes every 2 s. `xl_disk_create()`: zeroed images (90/130/180 KB) for
  DOS to format.
- `cart.c` (2026-12-21; Codex's slot, MAC/65 and the OSS kinds, then the
  bank-switched ones): the left slot's image in PSRAM, `cart_page()` the
  pages $80-$BF it drives for the CPU and ANTIC (NULL: RAM or BASIC
  stays), `cart_access()` the $D5xx accesses (CCTL) by each kind's rule,
  atari800's (`src/cartridge.c`, the .CAR format's numbering): by the
  address on a read or a write (Williams, Express $D57x, Diamond $D5Dx,
  SpartaDOS X $D5Ex/$D5Fx, Atarimax, Turbosoft, DB, OSS), by the value
  written (XEGS, Switchable XEGS bit 7 off, MegaCart's 16 KB banks,
  Atrax), Phoenix and Blizzard off at any access till a reset; XEGS
  64 KB banks 8-15 leaves $8000-$9FFF open (FFh) for 0-7. TRIG3 (RD5)
  follows whether $A000-$BFFF is the cartridge's. A .CAR's checksum is
  checked; raw images only at 8 and 16 KB (MAC/65's three dumps by their
  signature), bigger raw ones refused (the size doesn't say the banking);
  5200 and right-slot types refused with the reason (`xl_cart_error()`,
  the front end's message); `xl_cart_type()` names the kind (the web
  page's drive row). The Program slot and a cartridge exclude each other.
- `xex.c`: Atari DOS binary files (.XEX .COM .EXE) without DOS
  (`docs/xex-launch-2026-12-03.md`). `xl_xex_launch()` power-cycles with
  BASIC off (OPTION held, released at the take-over); the OS's first D1:
  command stops the CPU at the SIO entry (the patch's stop, with or
  without the patch), where the loader drops the boot's call, sets S $FF,
  COLDST 0, BOOT? 1, DOSINI at an RTS in the OS ROM (the sentinel, also
  RUNAD's and INITAD's), and loads by DOS 2.5's rules, each byte through
  `xl_cpu_write()` (the CPU's map: ROM ignores, I/O gets it, PORTB's banks
  mid-file). INIT and RUN are called with the SIO entry less one pushed:
  their RTS stops the CPU there with S back as before (`xex_sio_stop()`;
  their own SIO calls arrive deeper and are served). RUN returning, no
  RUN or ERROR 136: on at DOSVEC. `xl_reset()` forgets a launch (the
  debugger's reset), the Reset key stops the watching (`XL_XEX_RESET`).

## Persistent state

- NVS `atarixl`: `model` (0 800XL, 1 130XE), `tv` (0 PAL, 1 NTSC), `basic`,
  `joystick` (port 1 or 2). NVS `xldisks`: D1:, D2:, the Program slot's and
  the cartridge's files (a program there launches at each start, as a disk
  in D1: boots).
- SD card: `xl/` (all images; made if missing), `xl/roms/` (overrides of
  the flashed ROMs, and cartridges);
  new blank disks are `BLANKnnnn.atr`. Until 2026-11-17 `atari/` and a
  shared `roms/`: esp32emu's `tools/sd_folders.ps1` moves an old card's
  files.

## Memory budget (measured on the board)

- PSRAM (6.6 MB heap on the MaTouch): RAM 64/128 KB, ROMs, the 384x240
  picture, the disks; 4.9 MB free while running.
- Internal RAM: ~43 KB free while running (min ~26 KB) with the 32 KB
  instruction cache (`sdkconfig.defaults`).
- Core 1 on the MaTouch, PAL: READY 61%, the robot demo (GTIA mode 10) 69%
  (core 0 40% drawing it); NTSC 65% / 74%. Started at 54% speed and fully
  busy; the DMA tables in the core, the pattern cache and the lazy
  playfield with the line keys brought it to 100%.

## Lessons

- **Typing too early loses keys**: the OS isn't reading the keyboard while
  it boots; and after Return keys were lost until typing waited for CH =
  $FF before each key. Host scripts: type from frame ~150.
- **SEROUT loads at the next bit clock**, not at once: loaded at once, the
  output-ready IRQ came too early and the OS lost it (SIO through POKEY
  failed).
- **256-byte sector ATRs come in three layouts** (packed, padded, packed in
  768): MyDOS's needed the third; a wrong guess read sector 4 from the
  wrong place (or counted 721 sectors).
- **GTIA mode 10 groups colour clocks in even pairs, shown one colour clock
  late**: grouping odd pairs (`((cc-1)&~1)+1`) striped the robot demo (the
  user compared it with a video). It looked like a sprite problem; it was
  the playfield.
- **ANTIC's halt stops writes too, WSYNC doesn't**: hence `stall_writes` in
  the core, and WSYNC through `dma_stop`.
- **Find the time with the profiler** (`emu_console.py profile`): a
  `bus.stall()` call per DMA cycle and drawing unchanged lines were what
  cost; both are gone.
- **Colours cycling after ~11 minutes (PAL) without a key** is the OS's
  attract mode (ATRACT, $4D, counts every 256 frames; at 128 colours are
  XORed with RTCLOK+1 and darkened), not a bug: any key resets it, the
  console keys and the joystick don't.
- **A game replayed later is a different game**: RANDOM counts cycles from
  power-on, so the POKEY path's slower loads give other random numbers.
  In Jumpman a bullet hit only in that run, and the picture jumped 2
  lines for two frames as he fell (2820, 2838, 2856, 2902): the game's own
  jolt (its display list's first byte $70 to $50, 6 blank lines instead
  of 8, with a thud on channel 2), not ANTIC. `regs` and `dump` of the
  display list at those frames showed it; compare a replay up to where
  its random events part.
- **mDNS names drift** between the two boards (`atari-xl`, `-2`, `-3`, ...)
  and the Mac's cache keeps old ones: check `board.name` in the status.
  After a restart the second name takes a while to answer: inserts sent
  ~20 s after the Tab5's reset got no reply at all.
- **Scrolling looked jerky without line keys** (2026-12-03): the presenter
  then takes a picture every 40 ms plus its own work, ~22 a second out of
  step with the 50 frames, so a scroll of a pixel a frame showed steps of
  1-3 pixels. With `xl_line_key()` it looks after each frame. Keys made
  from a line's inputs alone changed for rows whose pixels didn't (all
  colours 0 over a changing playfield: Ocean Detox keyed 200 rows a frame
  for 0.3 changed), and a 32-bit hash of the pixels missed a change (Button
  Demo, frame 402: three pixels, the same hash): the rows are compared.
  `XL_KEYCHECK` finds both kinds.
- **The MaTouch's panel shows at most ~19.5 pictures a second**: its RGB
  timing (16 MHz, 1240 x 661 clocks a frame) scans the framebuffer that
  often, so 50 Hz motion moves in steps of 2-3 frames there however often
  the presenter draws; the Tab5's DSI panel runs at 48 or 58 Hz (the BSP's
  two panels).

## Testing

- **Debugger** (esp32emu's `components/emudbg`, the VS Code extension
  `../esp32emu-vscode`): the board serves it on port 6502;
  `XL_DEBUG=<port> build/xl_host ...` serves it from the host build, which
  then runs in real time until killed. The CPUs (6502), `where()`,
  the screen and typing are described in `components/atari_xl/xl.c` (`emudbg_set_machine()`
  at every init).

- **Host build**: `make -C components/atari_xl/host`, then
  `build/xl_host <os.rom> [frames] [out.ppm]`; options in `host_main.c`:
  `XL_BASIC` (with `XL_OPTION`: the ROM there but off, as on the boards
  with BASIC off), `XL_MODEL=130xe`, `XL_NTSC`, `XL_DISK1/2`, `XL_XEX` (a
  program launched without DOS), `XL_NOPATCH` (no SIO
  patch: disks through POKEY; set even when empty, so unset it to get the
  patch back), `XL_SCRIPT` (type, key,
  start/select/option/shift/ctrl/break, joy, shot, text, insert, eject,
  reset, warm, peek, dump, poke (main RAM), regs (ANTIC, GTIA, POKEY, the
  display list), xex (a launch now), flush; lines up to 1024 characters),
  `XL_TEXT`, `XL_WAV`, `XL_TRACE` (with each instruction's cycle in its
  line), `XL_STATUS`, `XL_IOLOG=<hex address>` (each CPU write to that I/O
  register: its frame, line and cycle), `XL_SIOLOG` (each drive
  command, either path, with its frame and cycle; the loader's INITs),
  `XL_KEYCHECK` (after each frame every row's pixels against its line key:
  rows changed without a new key, the totals). A
  jammed CPU is reported at the end.
- **XEX files, DOS 2.5 as the reference** (`tools/xexcases.py`,
  2026-12-03, `docs/xex-launch-2026-12-03.md`): `make <dos25.xfd> <out>`
  writes the cases and a DOS 2.5 disk with them, `dup` and `autorun` run
  each through DUP's L and as AUTORUN.SYS (their INIT and RUN routines log
  to page 6), `survey <folder>` counts what real files do by those rules
  (2332 of the user's: 1075 with INIT segments, 478 over DOS's memory, 862
  in BASIC's). DOS 2.5 is the single-density master (`DOS25.XFD`, the Pi's
  `~/sdlemu/xl`); its DUP menu shows at frame ~200, L at 250, the name at
  330. `native` runs the cases through `XL_XEX`, `check` compares them with
  DUP's: 13 of 13 the same (the routines, their bytes, the partial data,
  refused / ERROR 136 / a normal end; two cases with an INIT calling SIO
  itself, by JSR and as a tail call), also through `XL_NOPATCH`. `smoke
  <xl_host> <os.rom> <folder> <out>` launches every file of a folder (8 at
  once; run with `XL_BASIC=roms/ataribas.rom` as on the boards: without
  the ROM, 221 BASIC programs packed as XEX turn BASIC on through PORTB,
  find RAM there and jam at $BC23, the display list): the 2332 in two
  minutes, flags for refused, ERROR 136, a jam, the Self Test, blank and
  still pictures. Of the 56 flagged, 43 fit beside DOS 2.5 (as AUTORUN.SYS:
  11 load over DOS, 2 are too big for its disk); DOS jams on the same 8,
  shows the same black screens, DUP's
  menu where the loader shows the Self Test (no RUN, ERROR 136, RUN
  returning), and the rest the same but for when their pictures are
  caught (an effect drawn every third frame; Megaforce's background, a
  shadow colour no VBI copied before it turned NMIs off: the bytes
  arrive at once). Juggler and Rotator need a 130XE (they run on one,
  75 KB loaded into its banks through PORTB), FreeMon and Turbo-BASIC's
  compiler need DOS (`D1:*.*`). The debugger, on the host's port: a
  breakpoint in an INIT under the loader stops there (frame 86), stepping
  its RTS lands on the loader's next call, RUN's breakpoint follows, and
  the debugger's reset launches nothing; the extension's own launch
  (reset, 150 frames, segments, PC) replayed over the protocol runs
  `hello.xex` as before. The boot as before (DOS 2.5, MyDOS, the demo
  disks with and without the patch, Jumpman's replay: pictures and sound
  the same as the build before).
- **Both SIO paths, one game** (`tools/sioreplay.py <xl_host> <os.rom>
  <disk.atr> <script> <out>`, 2026-12-03): the script is the patched run's;
  the POKEY run's commands move later by each disk burst's extra time
  (from `XL_SIOLOG`'s cycles, repeated until the shifts settle). Jumpman
  (Epyx, 1983; P/M graphics, the joystick, sound): SELECT 1900, OPTION
  1960, START 2020, `type 1` at 2080 (one player: level 1 loads), then
  the joystick from 2650. Both paths give the same 196 drive commands in
  order: the boot (a status and 179 reads) 0.45 s patched against 13.73 s
  through POKEY, level 1's 16 sectors 0 against 1.12 s; 74.6 ms a sector,
  the serial bus's floor 71.9 ms (both frames at 19,040 baud, ACK and
  Complete), the OS's handling the rest. So the POKEY run is 666 frames
  behind from the title and 726 in play. The same screens in the same
  order (loading, EPYX presents, the title and its attract run, the
  options, level 1); the title's music the same (each frame's loudness
  correlates 0.90, the same level). Pictures: 9 of 81 identical, the
  others mostly a few hundred pixels (RTCLOK, RANDOM, a VBI that ran on
  during the POKEY run's load). In play the runs part: RANDOM (from the
  cycles since power-on) times Jumpman's bullets, and in the POKEY run
  one hits him at ~2840 and he falls (see the lessons). RAM after the
  boot differs only in RTCLOK, the OS's SIO variables ($30-$3B, CDTMA1,
  the command frame at $23A: the patch never sets them), the stack and a
  few of the game's counters; POKEY's AUDF3 keeps $28 from the baud rate
  (AUDC3 0: silent).
- **CHBASE in the middle of a line** (`tools/midline.py check <xl_host>
  <os.rom> <out> [ntsc]`, 2026-12-03): a mode 2 screen solid in set A,
  blank in B; 30 lines switch to B after WSYNC and a delay loop (writes at
  cycles 3-112), back to A at the next WSYNC. Every column of the 192 lines
  is predicted from `XL_IOLOG`'s writes by the manual's rule (4.4: a change
  "will not take effect until two cycles past when the register is
  changed"; 4.11: data three cycles after the names, from cycle 21 at
  normal width, every 2; shown at colour clock $30 + 4k) and read from the
  picture. Before: 169 of 192 lines (B never showed on a line it was
  written in); now 192 of 192, PAL and NTSC. The write cycles follow the
  manual's WSYNC (4.9: the next instruction's first cycle runs, then 105:
  "as if the instruction started on cycle 104"; the trace's cycles show
  it). The controls unchanged: DOS 2.5, MyDOS and the demo disks (with and
  without the patch), their binaries launched (BALLDEMO, the robot's
  ATARIDMO, EARTHCO, SWANDEMO: 20 pictures each), Jumpman's replay
  (pictures and sound). Of the 2332 XEX files 15 show other pixels (7-864,
  a line or two each: DLIs that write CHBASE early in a line without
  WSYNC); Henry's House's stray pixels over its score line are gone, and
  Agent USA's Czech version's marks over a text row's first line (its
  DLI's write at line 184, cycle 8: the line is the ROM set's; the marks,
  over "se", "z" and "do" too, were its tile set's top rows).
- **Line keys, smooth scrolling** (2026-12-03): `XL_KEYCHECK` over the
  2332 XEX files (1800 frames each, `XL_BASIC`, 14 at once, 4 minutes with
  the committed build's pictures): no row missed, keys changed 86,320,022
  times for 86,320,012 changed rows (the rest resets), and every picture
  at 1800 the same as the build before. On the boards (a measurement build
  counting the presenter's pictures, Monochrome Demo's scroller from the
  Program slot): the Tab5 22.2 pictures a second without keys, 50 with
  them (core 0 17-18% → 14%, core 1 38% both), the MaTouch 20.6 → 50 (core
  0 26% → 24%, core 1 69% → 68%). Then the final build on both: the
  midline picture the host's (PAL), Henry's House and Monochrome Demo the
  host's but for their animation's phase.
- **Cartridges** (`make -C components/atari_xl/host test-cart`, made
  images, no ROMs: each 4 KB block holds its number): standard 8/16 KB,
  OSS M091/034M/043M (Codex's), XEGS 32-128 KB and 256 KB, Switchable XEGS
  (bit 7 off, RD5 with it), XEGS banks 8-15 (open bus), MegaCart 128 KB,
  Williams 64 KB (reads and writes, off), Express ($D57x only), SpartaDOS
  X 128 KB, Atarimax 1 MB old (bank 127 at reset), Phoenix (off till a
  reset); refused: a bad checksum, 5200, right slot, an unknown type, a
  raw 32 KB image, the cartridge before kept. sdlxl (2026-12-21,
  headless): a made XEGS 32 KB .CAR from the command line runs (its code
  selects bank 2 and shows its byte as the background: orange), the web
  status names "XEGS", ejecting gives BASIC's READY, a raw 32 KB .rom is
  refused with the reason. MAC/65 v1.00-1.02 assembled a program in sdlxl
  (Codex, 2026-12-21).
- **Regression pictures**: BASIC READY, the Self Test, DOS 2.5 (with and
  without the patch), MyDOS, and demos, compared pixel for pixel after
  changes for speed.
- **The 6502 tests** (`../esp32emu/components/m6502/test`): the functional
  test passes, the opcode cycle table is unchanged with the DMA tables.
- Verified on the host: BASIC (PRINT, FOR loops), the Self Test and its
  memory test, DOS 2.5 booting with and without the patch, its directory,
  formatting a disk and copying to D2: both ways (identical images, 968
  free sectors), MyDOS 4.50 in double density, the 130XE's four banks and
  main memory (each written and read back), SOUND 0,121 at 259 Hz, the
  graphics demos on Xformer's demo disks (P/M graphics, GTIA modes, DLIs).
- On the board: both boards at 100%, BASIC typed through the console,
  GRAPHICS 11, the Self Test and its memory test, a demo disk booting from
  D1:, the setup screen, the web page and its API (status, disks, drives).
  The Program slot (2026-12-03, both boards): `midline.xex` from the web
  API gives the host's picture pixel for pixel in PAL and NTSC (130XE and
  800XL), Monochrome Demo loads as on the host (34 segments, 12 INITs, RUN
  $2E5E), its pictures and Henry's House's the host's but for their
  animation's phase.
- Not verified yet: sound by ear, a BLE keyboard on the Atari, joysticks,
  the Tab5 Keyboard, games played on the board (Jumpman on the host only).
- **Free disk space** (web page, `space.c`): Atari DOS 2.0/2.5 and MyDOS
  VTOCs, SpartaDOS, through `disk_sector()`, counted at insert, eject and
  after a flush. Host: DOS 2.5's FREE SECTORS (628, 968 enhanced); Tab5
  (2026-10-21): a demo disk 896 of 90496 (7 sectors).

## Open items

- No `.CAS`, `.ATX`/`.PRO`; no cassette, printer, 850. Cartridges: not on
  the boards yet; no SIC!, The!Cart, RAM carts, AST, Ultracart, aDawliah,
  Blizzard 4/32, Williams 16 KB, decoded Atrax, the 800's right slot, a
  piggyback under SpartaDOS X; raw images over 16 KB need a .CAR (no
  manual type choice).
  Programs (`.XEX`) load without DOS: those that open files through D:
  need a DOS disk (the file on it, DUP's L).
- ANTIC's other registers are read as a line begins (mid-line HSCROL,
  CHACTL, DMACTL changes show from the next line; CHBASE takes effect
  mid-line, `antic.c`); no NTSC artefact colours.
- Disks have no rotational timing (the drive answers at once).
- Public on GitHub (`github.com/rlucencic/esp32xl`, pushed to `main`).
  Licence: MIT (`LICENSE`).

## Working with the user

- Expects changes built, flashed and checked on the board, then a short
  report of what was verified and what wasn't.
- Keep their private data (WiFi name, IP, SD card contents) out of anything
  meant for publishing. Screenshots: a new file each time, never over an
  existing one.

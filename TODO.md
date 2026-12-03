# esp32xl roadmap

Proposed work in priority order. See [Development](README.md#development) for the current project.

1. **Launch XEX files natively.** As scoped in
   [docs/xex-launch-2026-12-03.md](docs/xex-launch-2026-12-03.md): a power
   cycle with BASIC off, the loader taking over at the OS's first D1:
   command, DOS 2.5's rules for segments, INIT and RUN (measured there),
   bytes through the CPU's memory map, INIT's and RUN's returns caught at
   the SIO entry by the stack pointer, the OS left as after a boot; a
   Program slot in the firmware, `XL_XEX` on the host; the debugger's reset
   and the extension's own loader unchanged. Check with `tools/xexcases.py
   native` against the DOS reference, the survey's files, the boot
   regressions, the debugger and both boards. Medium.

2. **Measure a mid-scanline ANTIC change.** Extend the graphics demo coverage
   with a controlled HSCROL or CHBASE write and compare its location against a
   reference. Include PAL and NTSC captures and use the existing unchanged demo
   images as renderer controls.

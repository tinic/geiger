# geigerchain built with vbcc, profiled in the A1200 emulator

`test/geigerchain.c` compiled with the vbcc that the AmigaPorts toolchain
ships (`vc +aos68k -c99 -O1`), run under Geiger in Amiberry (A1200, 68020,
Kickstart 3.1) with `CALLSCAN=16 N=20000`:

| file | built with | what it tests |
|---|---|---|
| `geigerchain-vbccg` | `-g` | names from the symbol hunk, a six-hunk layout, scanned stacks |
| `geigerchain-vbcc` | default (vlink `-s -Rshort`) | a stripped program: functions from BSR.S/JSR targets, `$3F7` relocations |

vbcc does not use a frame pointer, so these use `CALLSCAN`, and it calls its
neighbours with `BSR.S`.

# Geiger

A sampling profiler for AmigaOS on 68k: it shows where a program spends its time.

Geiger runs a program and samples the program counter a thousand times a second. The program needs no recompiling, no instrumentation and no cooperation. Each sample records which task was running, and optionally the call stack. Afterwards Geiger tells you which functions, libraries and devices took the time. On the Amiga that comes as a table; on your development machine, as an interactive page with a timeline, a flame graph and the source lines.

The name comes from how it keeps time. One audio channel plays two bytes of silence on repeat, and every time the sound hardware reloads it, Geiger takes a sample: a click, like a Geiger counter's.

![Quake on an A1200 with PiStorm, in geiger-report's viewer](doc/viewer.png)

*Quake's timedemo on an A1200 with a PiStorm: 44 % of the time in one span drawer, half of that on a float-to-int conversion in line 80.*

## What it does

- **Profiles any program,** whatever compiled it, without recompiling. Function names come from the program's symbol hunks and, for GCC builds, from a linker map. A stripped program still gets its functions, found from its own call instructions and named `sub_<offset>`. Tested with GCC and vbcc builds, and with stripped system and third-party programs (`lha`, `List`).
- **Sees the whole machine.** It sees time in Kickstart, in libraries and devices, in interrupt handlers and in other tasks, not only in the program. Library functions are named from built-in jump tables for 85 libraries, devices and resources: the whole NDK, plus CyberGraphX, MUI, AHI, ReqTools, XPK and Warp3D (`exec.library/AllocMem`, `timer.device/ReadEClock`, `muimaster.library/MUI_NewObjectA`).
- **Call stacks:**
  - `CALLS=` follows the frame-pointer chain;
  - `CALLSCAN=` finds return addresses on the stack, for code built without frame pointers.
- **Measures what it cannot see.** Time with interrupts masked is reported as a share of the run. A sampling source that falters is detected.
- **Runs on every 68k,** from a 7 MHz 68000 to a 68060, and on PiStorm (Emu68). One binary for all of them. It costs about 4 % of run time at the default rates.
- **Proves itself.** `geigerspin` and `geigerchain` are programs whose time and call chains are known; the report checks the samples against them.

Geiger needs Kickstart 2.0 or later and one free audio channel.

## On the Amiga

Copy `Geiger` to `C:`. Then run the program you want to measure behind it, with its arguments, as you would from the Shell:

    Geiger MyProgram somefile.dat

When the program ends, Geiger prints where the time went: by module (the program, `exec.library`, `timer.device`, ...) and, if the program carries symbols, by function.

    Geiger OUT=RAM:my.prof CALLSCAN=32 MyProgram somefile.dat

writes the profile to a file for the report on your development machine. Some more examples:

    Geiger ATTACH=MyProgram SECONDS=10        a program that is already running
    Geiger SYSTEM SECONDS=5                   everything, for five seconds
    Geiger STACK=200000 OUT=RAM:x.prof MyGame  a program that needs a big stack

### Options

| Option | What it does |
|---|---|
| *program* [*arguments*] | The program to run and profile, found like the Shell finds commands. |
| `ATTACH=`*name* | Profile a program that is already running instead. *name* is a task name, or the command a Shell process is running. |
| `SYSTEM` | Profile the whole machine instead. |
| `SECONDS=`*n* | With `ATTACH` or `SYSTEM`: stop after *n* seconds. Without it, Ctrl-C stops (or the attached task ending). |
| `OUT=`*file* | Write the profile, for `geiger-report`. |
| `CALLS=`*n* | Record up to *n* callers per sample from the frame-pointer chain (code compiled with frame pointers; GCC's default at `-O0`, or `-fno-omit-frame-pointer`). |
| `CALLSCAN=`*n* | Copy the top *n* longwords (up to 64) of the stack per sample; the report picks out the return addresses. For code built without frame pointers. |
| `RATE=`*n* | Samples per second, 100 to 14000. Default 1000, or 250 on a 68000. |
| `SAMPLES=`*n* | Size of the sample buffer. Default: ten minutes at the rate, at most a third of free memory. |
| `STACK=`*n* | Stack for the program. Default 32768. |
| `CHANNEL=`*n* | The audio channel to sample with, 0 to 3. Default: the first free one, from 3 down. |
| `FOLDED=`*file* | Write folded stacks, for flame-graph tools, without a development machine. |
| `TOP=`*n* | Lines in the tables. Default 20. |
| `WATCH=`*lib*/*offset*/*length* | Record the callers of one range of a library's code. See `doc/internals.md`. |
| `QUIET` | Print nothing. |
| `SERIAL` | Copy the output to the serial port too, for a harness that captures it. It costs a millisecond a character at 9600 baud. |

## On your development machine

`host/geiger-report` turns a profile into a report and pages to look at. It needs Python 3 and the m68k-amigaos toolchain's `nm` and `objdump`, nothing else.

    geiger-report my.prof --exe MyProgram --html my.html

then open `my.html` in a browser. Pass the program's linker map and the directory with its object files as well, and the report also names static functions and, with `-g`, source lines:

    geiger-report my.prof --exe MyProgram --map MyProgram.map --objdir build \
        --html my.html --lines

The page:

- **Timeline:** drag across it to look at part of the run. With a function selected, it shows when that function ran.
- **Flame graph:**
  - flame, icicle and inverted views;
  - click a function to inspect it, double-click to zoom;
  - "by module" folds functions into their object files and libraries.
- **Function panel:** total and self time, callers, callees, and the code. Source lines with their samples, the 68k instructions, or both.
- **Table** of all functions.
- **Search,** and filters by task and idle time.

The view is kept in the page's address, so you can bookmark it or send it. `How to read this` on the page explains self and total time, the views, and where a sample lands.

Other outputs:

| Option | Output |
|---|---|
| `--html` *file* | The interactive page, one self-contained file. `--no-source` leaves the source text out. |
| `--svg` *file* | A static flame graph. |
| `--lines` [*n*] | The *n* hottest source lines (objects compiled with `-g`). |
| `--folded` *file* | Folded stacks, for speedscope.app, flamegraph.pl or inferno. |
| `--trace` *file* | Chrome trace JSON, a timeline for ui.perfetto.dev. |
| `--phase` *name* | Only the samples between a mark and the next. |
| `--by-module` | A table by module. |
| `--ndk` *dir* | Take library function names from an NDK's `lvo/` files instead of the built-in table. |

### For agents and scripts

`geiger-report --guide` explains the workflow, the terms, the pitfalls and every JSON field. Start there. Each text report ends with the next commands worth running on that profile.

| Option | Output |
|---|---|
| `--json` *file* | The whole report as one JSON document (`-` for stdout; the text then goes to stderr). Warnings have stable codes; a refusal is still valid JSON, with its reason. |
| `--function` *name* | One function in depth: self and total time in ms, callers, callees, the hottest source lines with their text, the hottest instructions. |
| `--diff` *base.prof* | Compare with an earlier run, per function, in milliseconds. `--base-exe` and `--base-map` when the base run used another build. |
| `--symbol` *name* | The sample count of one symbol, and whether it is in the symbol table at all. |

Exit codes: 0 ok, 1 a self-test failed, 2 refused or nothing matched.

The report refuses a profile and an executable that do not belong together: it checks every hunk's size against the run. Pass `--allow-stale` to read a profile older than its executable.

## Getting the most out of it

- **Keep the symbols.** A stripped program is profiled by function too, but its functions are named `sub_<offset>`, and one only ever reached through a pointer counts under the one before it. GCC: do not link with `-s`.
- **Keep the map and the objects.** With `-Wl,-Map=MyProgram.map` and the object files, the report names file-static functions too. Without them a sample in a static function counts under the global symbol before it.
- **Compile with `-g`** for source lines; it does not change the code. With m68k-amigaos-gcc, link the program without debug information as usual. The report reads the objects.
- **For call stacks,** use `CALLS=` if the program was built with frame pointers, `CALLSCAN=32` (or 64) if not. A scanned stack may not reach `main`; the inverted view is made for that.
- **LTO:** the program profiles fine, but file-static functions live in temporary objects that are gone by the time of the report, so they are shown as `UNRESOLVED`. Build without LTO for a complete function list.

## Proving it

A sampling profiler that reads its interrupt frame wrongly still produces convincing rankings. So check it on your machine before trusting it:

    Geiger OUT=RAM:spin.prof geigerspin RANGES=RAM:spin.ranges
    Geiger CALLS=8 OUT=RAM:chain.prof geigerchain

and on the development machine:

    geiger-report spin.prof --exe build/geigerspin --map build/geigerspin.map \
        --objdir . --contain spin.ranges
    geiger-report chain.prof --exe build/geigerchain --map build/geigerchain.map \
        --objdir . --expect-stack 'chain_leaf<chain_mid<chain_outer_a<main' \
        --expect-stack 'chain_leaf<chain_outer_b<main'

Both must end in `PASS`. `geigerspin` sizes itself to the machine. Both pass on:

| Machine | CPU |
|---|---|
| A500 (Amiberry), Kickstart 3.1 | 68000, 7 MHz, sampling at 250 Hz |
| A1200 (Amiberry, JIT off), Kickstart 3.1 | 68020 |
| A1200 with PiStorm32 | Emu68 |
| A3000 with a TF4060 | 68060, 50 MHz |

`make check` runs the report's side of both, and more, against profiles recorded on the A3000 and in the A1200 emulator; no Amiga needed. It covers a vbcc build with and without symbols, broken and truncated profiles, the JSON and agent options, and, when Node and Chrome are present, the interactive page in a headless browser.

## Limits

- **Time inside `Disable()`** and in level 5 and 6 interrupts is not sampled. It is measured and reported as a share of the run.
- **Audio channels.** Geiger needs one audio channel. A program that wants all four cannot be sampled, and a program that takes Geiger's channel back is detected.
- **Kickstart has no symbols** for its private routines. A sample away from any entry point is named `exec.library/(after X)`, a place, not a function.
- **On PiStorm (Emu68)** the JIT takes interrupts only between translated blocks. A function's samples gather on the first instruction of each block, so read the code view a block at a time.
- **Call stacks:**
  - `CALLSCAN=` can take a stale return address left in an uninitialised local for an extra caller;
  - `CALLS=` cannot invent one, but stops at the first function built without a frame pointer.

## Building

    make                                      build/Geiger, geigerspin, geigerchain
    make CROSS=/opt/amiga/bin/m68k-amigaos-

Any m68k-amigaos toolchain with libnix and the NDK, such as [AmigaPorts'](https://github.com/AmigaPorts/m68k-amigaos-gcc). `host/make-lvo-names` regenerates the library name table from an NDK. How Geiger works, and why, is in [doc/internals.md](doc/internals.md).

## Credits

Lattice C 5.10 (1990) shipped LPROF and LSTAT, a PC-sampling profiler for the Amiga run the same way. Geiger adds call stacks, the whole machine, and a self-test. Geiger started as the profiler of [AmiNetXDuo](https://github.com/tinic/AmiNetXDuo).

MIT licence, see [LICENSE](LICENSE).

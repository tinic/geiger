# Geiger

<img src="doc/geiger-logo.png" alt="Geiger — a cheerful pixel-art Geiger counter with an Amiga-checkered probe" width="600">

A zero-instrumentation sampling profiler for AmigaOS on 68k.

Geiger runs any AmigaOS program (or attaches to a running task, or samples the whole machine) and captures the program counter 1,000 times a second using a silent audio channel as a hardware timer. No recompiling, no hooks, and no cooperation from the target are required. On the Amiga it prints a module/function table; on your development machine (Linux, macOS, or Windows), `host/geiger-report` turns the capture into an interactive flame graph with timeline slicing, callers/callees, annotated C source, and 68k disassembly.

**Requirements:** Kickstart 2.0+, any 68000–68060 or PiStorm (Emu68), and one free audio channel. One binary runs on every CPU (~4% overhead at default rates).

![Quake on an A1200 with PiStorm, in geiger-report's viewer](doc/viewer.png)

*Quake's timedemo on an A1200 with a PiStorm, profiled with `GRAIN=8` so samples land within 8 instructions of the cost: 43% of the time in one span drawer, the largest share of it in the pixel loop (line 123).*

---

## Quick Start

### 1. Build Geiger (once)

Requires any `m68k-amigaos` cross-toolchain with libnix and the NDK (such as [AmigaPorts/m68k-amigaos-gcc](https://github.com/AmigaPorts/m68k-amigaos-gcc)):

```sh
make                                        # uses m68k-amigaos-gcc on PATH
make CROSS=/opt/amiga/bin/m68k-amigaos-     # or point to your toolchain prefix
```

Copy `build/Geiger` to `C:` on your Amiga (or grab the prebuilt binary from the latest GitHub Actions artifact).

### 2. Build your program (optional — stripped binaries work too)

You can profile any existing executable as-is, but for **file-static functions + C source lines + 68k instructions** with GCC, compile with `-g`, keep the `.o` files, emit a linker map, and skip `-s` and `-flto`:

```sh
m68k-amigaos-gcc -O2 -g -c foo.c -o build/foo.o
m68k-amigaos-gcc -Wl,-Map=build/MyProgram.map build/foo.o -o build/MyProgram
```

*(With `vbcc`, build normally with `-g` or even stripped — `geiger-report` reads `HUNK_SYMBOL` directly and discovers functions in stripped binaries automatically.)*

### 3. Capture a profile on the Amiga

For a quick table right in the Shell (no host machine needed):

```sh
Geiger MyProgram somefile.dat
```

For full call stacks, flame graphs, and source/assembly annotation on your dev machine:

```sh
Geiger OUT=RAM:my.prof CALLSCAN=32 MyProgram somefile.dat
```

*(Use `CALLS=8` instead of `CALLSCAN=32` if your program was built with frame pointers, e.g. `-O0` or `-fno-omit-frame-pointer`.)*

### 4. View the report on your dev machine

`host/geiger-report` needs only **Python 3** and your toolchain's `m68k-amigaos-nm` / `m68k-amigaos-objdump` (no pip dependencies; runs natively on Linux, macOS, and Windows).

```sh
# Full detail: globals, file-statics, C source lines, and 68k assembly
host/geiger-report my.prof \
    --exe build/MyProgram --map build/MyProgram.map --objdir build \
    --html my.html

# Minimal (no map/objects, or stripped/vbcc executable)
host/geiger-report my.prof --exe MyProgram --html my.html
```

On Windows (`cmd.exe` / PowerShell):

```bat
python host\geiger-report my.prof --exe build\MyProgram --map build\MyProgram.map --objdir build --nm C:\toolchain\bin\m68k-amigaos-nm.exe --html my.html
```

Open `my.html` in any browser. It is a single self-contained file you can bookmark or share.

---

## Common Workflows

### Compare before and after an optimization

```sh
# Capture base.prof before your change, new.prof after, then diff in milliseconds:
host/geiger-report new.prof --exe build/MyProgram --map build/MyProgram.map --objdir build \
    --diff base.prof --base-exe old/MyProgram --base-map old/MyProgram.map --base-objdir old
```

### Inspect one hot function in the terminal

```sh
# Self/total ms, callers, callees, hottest C lines, and hottest 68k instructions
host/geiger-report my.prof --exe build/MyProgram --map build/MyProgram.map --objdir build \
    --function D_DrawSpans16

# Top 20 hottest source lines across the whole program, or 10 time slices
host/geiger-report my.prof --exe build/MyProgram --map build/MyProgram.map --objdir build \
    --lines 20 --timeline 10
```

### Profile a running task or the whole machine

```sh
# Attach to a task or Shell command for 10 seconds (or omit SECONDS= and press Ctrl-C)
Geiger ATTACH=MyProgram SECONDS=10 OUT=RAM:attach.prof

# Sample every task, library, device, and interrupt on the machine
Geiger SYSTEM SECONDS=5 OUT=RAM:sys.prof

# Listen to the machine work, like a Geiger counter, until Ctrl-C
Geiger CLICK
```

Inspect a `SYSTEM` profile on the host without an executable:

```sh
host/geiger-report sys.prof --by-module --timeline --html sys.html
```

### Profile games, large stacks, or programs that use audio

```sh
# Larger stack + pick a specific audio channel (0–3) the game does not use
Geiger STACK=200000 CHANNEL=2 OUT=RAM:game.prof CALLSCAN=32 MyGame
```

### Profile inside your own shared library

By default, Kickstart and third-party libraries are named from built-in LVO jump tables covering **85 libraries, devices, and resources** (the full NDK plus CyberGraphX, MUI, AHI, ReqTools, XPK, and Warp3D). To resolve internal functions and source lines inside a shared library you control, embed the 5-longword `struct ProfSegTag` from [src/sampler.h](src/sampler.h) in your library base (see [doc/internals.md](doc/internals.md)) and pass `--lib`:

```sh
host/geiger-report my.prof --exe build/MyApp \
    --lib exe=build/my.library,map=build/my.library.map,objdir=build/obj \
    --html my.html
```

### Use with AI agents and scripts

Run `host/geiger-report --guide` first — it documents the workflow, caveats, and complete JSON schema (`geiger-report/1`). Every text report also ends with concrete follow-up commands.

```sh
host/geiger-report my.prof --exe build/MyProgram --map build/MyProgram.map --objdir build \
    --json - --function my_hot_fn --diff base.prof
```

- `--json -` writes structured JSON to `stdout` and sends the human-readable summary to `stderr`.
- Warnings carry stable codes; a refusal (e.g. mismatched build or corrupt input) still emits valid JSON with its reason.
- **Exit codes:** `0` ok, `1` self-test failed, `2` refused or nothing matched.

---

## What You Get by Build Type

| Build / Target | Function names | Source lines | 68k ASM |
|---|---|---|---|
| **GCC** (`-g`, `-Wl,-Map=...`, `.o` files kept, no `-s`/LTO) | Globals + file-statics | Yes | Yes |
| **GCC** (`--exe` only, no `--map`) | Globals *(statics fold under preceding global)* | No | Yes |
| **GCC with LTO**, `-save-temps` on the link | Globals + file-statics *(from the kept `*.ltrans*.o`)* | No | Yes |
| **GCC with LTO**, temps deleted | Globals *(file-statics marked `UNRESOLVED`)* | No | Yes |
| **vbcc** (`-g`) | All symbols from `HUNK_SYMBOL` | No | Yes |
| **Stripped / third-party binary** (`lha`, `List`, games) | Auto-discovered `sub_<offset>` from call instructions | No | Yes |
| **Kickstart / 85 libraries & devices** | LVO entry names (`exec.library/AllocMem`, `muimaster.library/MUI_NewObjectA`) | No | No |

---

## Using the Interactive Viewer (`--html`)

- **Top bar:** Run duration, sample count, CPU model, stack mode, clickable **measurement quality badge** (masked-interrupt `%`, dropped samples, warnings), **Flame / Icicle / Inverted** switcher, and **Auto / Dark / Light** theme toggle.
- **Filter & category bar:** Substring or `/regex/` search, task filter, `Hide idle`, `By module` folding, and **interactive category pills** showing live `%` shares — click any category (`the program`, `libraries and devices`, `Exec, the kernel`) to solo it.
- **Timeline:** Shows when the selected function (or search match) ran, plus `prof_mark()` phase markers and quick phase buttons. Drag to zoom into a time slice; hover for a crosshair readout.
- **Flame / Icicle / Inverted graph:** Click to inspect, double-click (or click **Zoom**) to zoom in, drag the horizontal splitter below to resize, or collapse with `▾`. Use **Inverted** for `CALLSCAN=` captures whose stacks do not always reach `main`.
- **Functions sidebar + Wide Code pane:** Sorted function table on the left with inline heat bars; selected function details, callers/callees, and **Source / Mixed / 68k ASM** code view on the right (with auto-dedented source, 68k syntax tinting, hotspot jumper, and `⤢ Expand` fullscreen mode).
- **Shareable state:** Selection, zoom, search, filters, and time range live in the URL hash.

| Key | Action |
|---|---|
| `/` | Focus search |
| `↑` / `↓` or `j` / `k` | Step through functions in the table |
| `n` / `p` | Jump to next / previous hotspot in Code |
| `i` | Toggle Inverted flame view |
| `m` | Toggle By module grouping |
| `Esc` | Zoom out one level, or clear search / reset |
| `?` | Toggle built-in help |

---

## CLI Reference

### Amiga: `Geiger`

| Option | What it does |
|---|---|
| *program* [*arguments*] | Program to run and profile, searched like the Shell searches commands. |
| `ATTACH=`*name* | Profile a running task or Shell command instead of launching one. |
| `SYSTEM` | Profile the whole machine instead. |
| `SECONDS=`*n* | With `ATTACH` or `SYSTEM`: stop after *n* seconds (default: Ctrl-C or task exit). |
| `OUT=`*file* | Write the binary profile for `host/geiger-report`. |
| `CALLS=`*n* | Walk up to *n* callers via the frame-pointer chain (`a5`). Needs frame pointers. |
| `CALLSCAN=`*n* | Copy top *n* stack longwords (up to 64) per sample; host extracts valid return addresses. |
| `RATE=`*n* | Samples/sec, `100`–`14000`. Default: `1000` (or `250` on a 68000). |
| `SAMPLES=`*n* | Sample buffer capacity. Default: 10 minutes at `RATE`, capped at 1/3 of free RAM. |
| `STACK=`*n* | Stack size in bytes for the launched program. Default: `32768`. |
| `CHANNEL=`*n* | Force a specific audio channel (`0`–`3`). Default: first free from `3` down. |
| `FOLDED=`*file* | Write folded stacks directly on the Amiga (module granularity). |
| `TOP=`*n* | Rows printed in the Amiga summary tables. Default: `20`. |
| `WATCH=`*lib*/*off*/*len* | Capture caller stack snapshots inside a library offset range (see [doc/internals.md](doc/internals.md)). |
| `GRAIN=`*n* | Emu68 (PiStorm) only: at most *n* instructions per JIT block during the run (`1`–`255`; Emu68 defaults to `256`), so samples land within *n* instructions of the cost. The program runs somewhat slower meanwhile. |
| `QUIET` | Suppress console output. |
| `SERIAL` | Mirror output to the serial port (costs ~1 ms/char at 9600 baud). |
| `CLICK` | Click like a Geiger counter while the CPU works: at random, more often the busier it is (about 120 clicks a second at full load), silent when idle. `CLICK` alone listens to the whole machine until Ctrl-C. The samples do not change. Needs Paula's output on your speakers: Geiger plays on its own sampling channel, not through AHI. |

### Host: `host/geiger-report`

| Option | What it does |
|---|---|
| `--exe` *file* | Executable that was profiled (hunk sizes are strictly verified against the capture). |
| `--map` *file*, `--objdir` *dir* | Linker map and object directory to resolve file-static functions and `-g` DWARF source lines. |
| `--html` *file* | Write self-contained interactive viewer (`--no-source` omits source text). |
| `--svg` *file* | Write a static SVG flame graph. |
| `--lines` [*n*] | Rank the *n* hottest source lines (default 20; needs `-g` objects + `--map`/`--objdir`). |
| `--function` *name* | Deep dive on one function: self/total ms, callers, callees, hot source lines, and hot instructions. |
| `--timeline` [*n*] | Split the run into *n* equal time slices (default 10) with the top functions in each. |
| `--diff` *base.prof* | Per-function millisecond diff against an earlier capture (`--base-exe`/`--base-map`/`--base-objdir` if built differently). |
| `--symbol` *name* | Check one symbol's sample count and confirm whether it exists in the symbol table. |
| `--folded` *file* | Export folded stacks (`speedscope.app`, `flamegraph.pl`, `inferno`). |
| `--trace` *file* | Export Chrome Trace JSON (`ui.perfetto.dev`, `speedscope.app`). |
| `--phase` *name* | Restrict analysis to samples between `prof_mark(name)` and the next mark. |
| `--by-module` | Print a module-level breakdown table. |
| `--lib` *spec* | Resolve symbols inside a cooperating library (`exe=...,map=...,objdir=...`, repeatable). |
| `--ndk` *dir* | Load LVO names from an NDK `lvo/` directory instead of the built-in 85-library table. |
| `--nm` *path* | Explicit path to `m68k-amigaos-nm` (derives `objdump` from the same directory). |
| `--json` *file* | Emit full report as JSON (`-` for stdout). |
| `--allow-stale` | Accept a profile older than `--max-age` (default 60 min) or older than `--exe`/`--map`. |
| `--allow-unresolved` | Continue even if some map objects are missing (their statics stay under the preceding global). |
| `--guide` | Print the complete workflow, pitfalls, and JSON schema guide. |

---

## Verifying Your Machine ("Proving it")

A profiler that reads its interrupt frame two bytes off still produces convincing-looking rankings. Geiger ships two ground-truth validation binaries — `build/geigerspin` (known kernel time ratios) and `build/geigerchain` (known call chains) — so you can verify any Amiga or emulator in ~20 seconds:

```sh
# On the Amiga:
Geiger OUT=RAM:spin.prof geigerspin RANGES=RAM:spin.ranges
Geiger CALLS=8 OUT=RAM:chain.prof geigerchain

# On your development machine (both must end in PASS):
host/geiger-report spin.prof --exe build/geigerspin --map build/geigerspin.map \
    --objdir . --contain spin.ranges
host/geiger-report chain.prof --exe build/geigerchain --map build/geigerchain.map \
    --objdir . --expect-stack 'chain_leaf<chain_mid<chain_outer_a<main' \
    --expect-stack 'chain_leaf<chain_outer_b<main'
```

Verified passing on:

| Machine | CPU |
|---|---|
| A500 (Amiberry), Kickstart 3.1 | 68000, 7 MHz (250 Hz) |
| A1200 (Amiberry, JIT off), Kickstart 3.1 | 68020 |
| A1200 with PiStorm32 | Emu68 |
| A3000 with TF4060 | 68060, 50 MHz |

Run the host test suite without an Amiga (Linux, macOS, or Windows):

```sh
make check CROSS=/opt/amiga/bin/m68k-amigaos-
```

This tests against real A3000 and A1200 profiles (GCC, vbcc, stripped, `SYSTEM`/idle, corrupt inputs, JSON/agent outputs, and headless Chrome UI verification when Node and Chrome are installed).

---

## Limits & Things to Know

- **`Disable()` and level 5/6 interrupts** cannot be preempted by Geiger's level-4 interrupt. They are not silently ignored: Geiger timestamps every sample with the video beam and reports the exact unsampled share.
- **Audio channel conflict:** Geiger allocates its channel through `audio.device` at normal priority (`0`). If a program needs all four channels, Geiger refuses; if a program reclaims the channel mid-run, Geiger detects the takeover and flags the profile.
- **Kickstart private routines** have no symbols. Samples far from a jump-table entry are honestly labelled `exec.library/(after X)` — a location, not a function claim.
- **PiStorm (Emu68) and emulator JITs:** Emu68 takes interrupts only between translated blocks, so samples cluster on the first instruction of each block — read the 68k code view one basic block at a time. Under Amiberry/WinUAE, turn JIT off when profiling m68k code.
- **Call stacks:** `CALLSCAN=` works without frame pointers (`-fomit-frame-pointer`) but can occasionally pick up a stale return address from an uninitialized local; `CALLS=` never invents a caller, but stops at the first function compiled without a frame pointer.
- **Build mismatch guard:** `geiger-report` checks every hunk's size and file modification times so you don't accidentally resolve an old capture against a rebuilt binary. Pass `--allow-stale` when intentionally inspecting archived profiles.

---

## More Documentation & Credits

- [doc/internals.md](doc/internals.md) — how autovector sampling, beam timestamps, `ProfSegTag`, and the VBL watchdog work, plus reproducible Amiberry and real-hardware runbooks.
- [doc/Geiger.guide](doc/Geiger.guide) — AmigaGuide documentation for on-Amiga reference.
- `host/make-lvo-names` — regenerates `host/lvo-names.txt` from an NDK.

Lattice C 5.10 (1990) shipped `LPROF` and `LSTAT`, a PC-sampling profiler for the Amiga using the same audio-DMA technique. Geiger adds call stacks, whole-machine attribution, host source/ASM correlation, and an end-to-end self-test. Geiger started as the profiler of [AmiNetXDuo](https://github.com/tinic/AmiNetXDuo).

MIT licence — see [LICENSE](LICENSE).

Geiger internals
================

How Geiger samples, why it works the way it does, and how to prove it on a
machine.  The user documentation is the README in the top directory.  Geiger
started as the profiler of AmiNetXDuo; this is the background from there,
brought up to date.


    Geiger [RATE=n] [SAMPLES=n] [CHANNEL=n] [STACK=n] [OUT=file]
           [FOLDED=file] [TOP=n] [CALLS=n | CALLSCAN=n] [WATCH=lib/off/len]
           [QUIET] [SERIAL] <program> [arguments]
    Geiger ATTACH=<task> [SECONDS=n] ...
    Geiger SYSTEM [SECONDS=n] ...

Geiger loads a program, records where each of its hunks landed, runs it, and
samples the program counter a thousand times a second while it runs.  The
program needs no recompilation, no instrumentation and no cooperation, and it
does not know it is being profiled.  The ranked list of modules (and, when the
program has symbols, of functions) is printed on the machine.  OUT= writes the
raw profile for geiger-report on a development host.


HOW A SAMPLE IS TAKEN
---------------------

One audio channel plays two bytes of silence on repeat at volume zero.  Each
time Paula reloads it, the DMA raises a level-4 interrupt.  Geiger puts its own
code in the level-4 autovector itself (vector.S), not in Exec's server chain,
so the stack pointer is on the CPU's exception frame: the SR and PC are at the
same offsets on every CPU from the 68000 to the 68060, and on the 68010 and up
the frame's format word is recorded too, so a frame that is not format 0 is
caught.  The vector stores the PC, the SR, the format word, the running task
and the beam position, and chains to Kickstart's handler.

Only one sampler may run on a machine at a time: two would both interpose on
the level-4 vector, and the one stopping second would restore the other's
unloaded handler.  A public semaphore ("Geiger sampler") marks a running one,
and a second Geiger refuses.

TIME is the beam position (VPOSR:VHPOSR), read first thing in the vector.  It
wraps once a video frame, so geiger-report rebuilds time by adding one frame at
every wrap.  That needs two things: the frame length, and samples closer
together than a frame.  The frame length is measured from the beam at start
(the highest line it reaches; an NTSC long frame reaches line 262, a PAL one
line 312), because ExecBase's VBlankFrequency describes how the machine booted,
not what the display is doing now.  The second is why RATE= is at least 100.
A vertical-blank server counts real frames independently; the report compares
the two counts, and a disagreement means the time base is wrong.

A profile taken with an older Geiger on an NTSC machine was timed with a PAL
frame, 19% long.  geiger-report corrects it from the samples (none of them past
line 262) and says so.


A REPRODUCIBLE EMULATOR RUN
---------------------------

Do not profile with the emulator's JIT.  JIT changes both the code the host
executes and when emulated interrupts see the guest PC; a profile taken with
it is not an m68k instruction profile.  With Amiberry:

    export AMINETXDUO_AMIBERRY_EXTRA=cachesize=0
    # after the run: the Amiberry log must contain `JIT=0`

Prove the sampler on the exact emulator, ROM and CPU before using it on a
workload:

    make
    test/selftest.sh -r ../AmiNetXDuo/tools/amiberry-run.sh -m A500
    test/selftest.sh -r ../AmiNetXDuo/tools/amiberry-run.sh -m A1200

It runs both self-tests (below) and ends with `selftest: PASS`.  A plausible
ranking without that proof is not evidence; an exception frame read at the
wrong offset still resolves to plausible-looking addresses.


ON REAL HARDWARE
----------------

Copy Geiger, geigerspin and geigerchain to the machine, and prove the sampler
on its CPU first:

    Geiger OUT=RAM:spin.prof geigerspin RANGES=RAM:spin.ranges
    Geiger CALLS=8 OUT=RAM:chain.prof geigerchain

Bring the files back and check them as the README's "Proving it" shows.  Both
must end in PASS.

On a busy machine, background tasks can preempt geigerspin enough to fail its
proportionality check even when every sampled PC is correct.  Run the check
from a shell at priority 5 (C:ChangeTaskPri 5) and close that shell after.
The priority is part of validating the sampler, not of any measurement: do not
raise it for a real workload, which would change the scheduling being
measured.

Then measure a workload twice, without and with Geiger, and keep both: the
plain run is the time, the profiled one supplies the shares and shows what the
profiler cost.  Measured on an A3000 (68060, 50 MHz) at 1000 Hz with
CALLSCAN=32:

    lha a, SYS:Libs and SYS:Devs     14.4 s -> 14.82 s    +3%
    fetch, 32 MB over HTTP           27.3 s -> 27.50 s    +1%
    List SYS: ALL                     8.7 s ->  9.22 s    +6%

On a slow machine that is CPU-bound already (a stock 14 MHz A1200 receiving
from the network, say), start at RATE=200: it still gave 4000 samples over
twenty seconds there, without making the sampler a leading cost.  The right
rate is a measured property of the machine, not its model name.

Size SAMPLES= for the whole command, not just the interesting part: Geiger
starts sampling before the program does and stops after it returns.  Once the
buffer is full, sampling continues only as a dropped-sample count, and the
report says the tail is missing.

LTO: an LTO binary is valid to sample, and its global and assembly symbols
resolve.  Its code, file-static functions included, comes from the link's
partition objects (`Program.ltrans0.ltrans.o` and on), which the map names and
GCC deletes after the link.  Add `-save-temps` to the LINK command and they
stay, next to the output; the binary is byte-identical with and without it,
and the report then names every function and shows its instructions.  The
partition objects carry no line table, so an LTO build has no source view.
Without them the report shows those samples as UNRESOLVED rather than giving
them a plausible wrong name.


THE CLICK
---------

CLICK makes the sampling channel audible.  The channel always plays a
one-word buffer at volume 0; its end is the interrupt.  With CLICK the
handler also chooses which two chip bytes the channel plays next: silence,
or +127, -128, one sharp tick.  AUDxLC is latched when the DMA restarts the
buffer, so the choice applies to the next period, and the length and the
period never change, so neither does the sampling.  test/selftest.sh proves
that: the spin test must pass the same containment check with CLICK on.

A sample is idle when the CPU was stopped in the idle loop: supervisor at
mask 0, at the idle loop's PC.  That PC is learned at start from the rate
probe's own samples, taken while Geiger waits, so it is Exec's on most
machines and the CPU library's on a 68060 (which also runs its FPU emulation
in supervisor mode at mask 0; a test on SR alone would call that idle).
Every other sample is busy and clicks with probability 1/k, from a
xorshift32, where k is the power of two that gives about 120 clicks a second
at full load (8 at 1000 Hz, 2 at 250 Hz).  The intervals are random, as a
counter's are.  At the end Geiger prints the clicks against the busy
samples it recorded, and selftest.sh requires them to agree within a
quarter.  Measured in Amiberry: 765 clicks for 5,822 busy samples on an
A1200 running geigerspin; 23 for 148 on an idle one over 4 s.

EMU68 (PISTORM)
---------------

Emu68 translates 68k code into blocks of AArch64 code, up to 256
instructions each, and takes a 68k interrupt only between blocks.  Every
sample therefore lands on the first instruction of the block that runs next,
up to 256 instructions after the cost.  Geiger finds Emu68 through
devicetree.resource and marks the profile; the report then groups the
instruction view into blocks.  GRAIN=n shortens the blocks for the run
(JITCTRL, control register $0EB, bits 24-31), flushes the translation cache
so the new depth applies, and puts both back at the end.  At GRAIN=8 a
sample is within 8 instructions of its cost; the program runs a little
slower meanwhile.

Exact samples would need Emu68's help.  What it has (commit 61a61f7):

- The translator records each 68k instruction's ARM offset in its block
  (`struct M68KLocalState`, `mls_M68kPtr` and `mls_ARMOffset`), but into one
  scratch buffer that the next block overwrites.  The unit's `mt_LocalState`
  field is declared and never set.
- Core 0 takes ARM interrupts mid-block, and the handler has the exact ARM PC
  (ELR_EL1).  A unit is found from an address inside its code only on a fault
  path that already knows the unit's start.

What it would take: keep a compact copy of that table per unit (68k address
and ARM offset per instruction, about 6 bytes each); a per-core ARM timer on
core 0 whose handler maps ELR_EL1 to a unit and then to the 68k instruction,
or charges the block's last 68k PC when ELR_EL1 is in Emu68's own helpers
(chip RAM access); and a buffer of 68k PCs and SRs that Geiger reads through
a control register.  That is a change to Emu68, for its maintainer to accept;
GRAIN is the part that works today.

WHAT IT CAN PROFILE
-------------------

Anything the CPU executes while the program runs, wherever it is:

  * The program's own code, by hunk, relocated back to link-time addresses,
    whatever compiled it.  A stripped program's functions are found from its
    own call instructions and named sub_<offset>.
  * Kickstart.  Every AmigaOS library is a jump table, so exec.library/Forbid
    is named as exec.library/Forbid rather than as an address in ROM.
  * Shared libraries and devices, including ones loaded from disk while the
    program runs and ones with no symbols at all; those are named by module.
  * Inside a shared library, by function, if the library cooperates.  See
    SEEING INSIDE A SHARED LIBRARY below.
  * Interrupt handlers up to level 3: sampling is at level 4.
  * Any number of tasks and processes at once.  Each sample records which task
    was running; a Shell process is named after its program too
    ("Background CLI [httpd]"), and with ATTACH= or SYSTEM that program's own
    hunks are named after it.
  * Call stacks, with CALLS= (the frame-pointer chain) or CALLSCAN= (a copy of
    the top of the stack, for code without frame pointers).  The host checks
    every return address against the call instruction that must precede it.
  * Idle time.  Exec's idle loop is a STOP #$2000, so a sample there has SR
    $2000 exactly, with the PC in exec.library, or in the CPU support library
    (68040/68060.library), which replaces the idle loop with its own STOP.  On
    an A3000 with 68060.library every idle sample is 68060.library+$804.


WHAT IT CANNOT PROFILE
----------------------

  * Code inside Exec's Disable().  Disable() turns interrupts off, so nothing
    is sampled there and that time is charged to whatever runs next.  This is
    MEASURED rather than assumed: the samples carry the time, so the report
    says how much of the run they do not account for at the programmed rate,
    and where the longest gaps were.  Forbid()/Permit() does not mask
    interrupts and is sampled normally.

  * Code inside a level-5 or level-6 interrupt handler: disk sync, serial
    receive, CIA-B.  A level-4 interrupt cannot preempt those.  It shows up as
    unsampled time.

  * The callers of supervisor code.  Samples in supervisor mode (interrupt
    handlers, Exec, the CPU support library) record no call stack.

  * A program that does not return at all, such as a resident DOS handler.
    It is sampled correctly and forever, and nothing is written because the
    run never ends.  Break it (CTRL-C) and Geiger writes what it has.

  * A program that wants all four audio channels.  See below.


THE AUDIO CHANNEL
-----------------

The channel is allocated through audio.device, channel 3 by preference, then
2, 1, 0; CHANNEL=n demands one.  If every channel is taken, Geiger refuses to
sample rather than fighting for the hardware.

Geiger allocates at precedence 0, the normal application level, so a program
that wants the channel with a higher precedence takes it, which is right: the
program under test matters more than the measurement.  audio.device then
resets the channel and puts its own interrupt vector back.  Geiger notices both
ways: the vertical-blank watchdog sees the sampling rate collapse, and at the
end the audio vector is no longer Geiger's.  The report says the channel was
taken back, and Geiger leaves that channel's hardware and vector to the new
owner instead of resetting them.  A profile of half a program that reads like
a profile of all of it is the failure this tool exists to avoid.

A CIA timer is not an alternative.  Two were tried and both stopped mid-run,
having produced enough correct samples to rank functions convincingly.


THE RATE
--------

1000 Hz on a 68010 and up, 250 Hz on a plain 68000; RATE= sets 100 to 14000.
What that costs, measured with geigerspin timing itself under FS-UAE:

    68EC020, 14 MHz, 1000 Hz    12.52 s -> 13.00 s      3.8%
    68000,    7 MHz,  250 Hz    16.66 s -> 17.30 s      3.8%

which is about 38 us per interrupt on the 020 and 150 us on the 68000, most of
it Exec's own level-4 dispatch rather than the vector.  The cost falls on
whatever is running, so it is spread across the profile roughly in proportion
to the shares being measured and moves the ranking very little.  It does
inflate absolute wall clock, so time a program with the profiler off.

Geiger itself costs about 0.7 s at start (allocating, scanning the libraries,
proving the sampling rate over three short windows) and a moment at the end.
Its output goes to the serial port only with SERIAL: RawPutChar() waits for
every byte, a millisecond a character at 9600 baud.

SAMPLES= caps the buffer.  By default Geiger takes at most a third of free
memory: 16 bytes a sample, plus 4 bytes a stack word with CALLS/CALLSCAN.


THE HOST SIDE
-------------

    geiger-report profile.prof --exe MyProgram --map MyProgram.map \
        --objdir <the directory the link ran in>

Function names need the executable's symbols, which is why this half runs on
the machine that built the program.  It recovers file-static functions too, by
walking the linker map for where each object landed and running nm on that
object; without that, every sample in a static lands on the preceding global.
geiger-report --guide explains everything else: the next-step hints, --json,
--function, --diff, --timeline, and how to read the warnings.

    geiger-report app.prof --exe App \
        --lib exe=<the library file>,map=<its map>,objdir=<its objects>

names functions inside a shared library as well, for a library that
cooperates.  --lib is repeatable and each one is checked the way the
executable is: if the file's hunk sizes are not the ones the run recorded, it
says so and that library stays named by module, rather than resolving every
address in it to a wrong name out of somebody else's build.


SEEING INSIDE A SHARED LIBRARY
------------------------------

A profile of a real application spends much of its time in libraries, and
naming that time needs the same two things the program itself needs: where the
hunks landed, and the symbols.

The symbols are the library's own file, which is what --lib takes.  Where the
hunks landed is the problem.  A library base is a private struct: Exec
publishes struct Library at the front and nothing after it, so the seglist,
which every library has because Expunge must return it, sits at an offset only
that library's own source knows.  Reading it from a hard-coded number would be
this tool asserting a layout it cannot check, and the first field anybody
inserted would move it silently: the walk would still find eight bytes shaped
like a segment header, still produce hunk bases, and still resolve every
address in the library to a wrong and entirely plausible name.

So the library says where it is, in a record that identifies itself.  Five
longwords anywhere in its own positive half, at any word boundary: a magic,
its own size, the base it is embedded in, the seglist, and a sum that makes the
five add to zero.  (Any WORD boundary: a longword on m68k is aligned to two
bytes, so a record of longwords is four-aligned only by luck.)  Geiger scans
for it, refuses one whose base is not the base it was found in (which rejects
a copy that has been moved, such as a cloned library base), and then checks
the seglist against something it already knew: the hull of that library's own
jump-table targets must lie inside the hunks the walk produced.  A seglist that
fails that is discarded.

struct ProfSegTag in src/sampler.h is the whole convention.  A library adopting
it needs no header from here: declare five longwords, fill them in at init,
and if the base is ever cloned fix up the base field and the sum in the clone.

A library that does not carry one is still named, by module, from the hull of
its jump-table targets, which is what every third-party library will be.  The
difference is a bar labelled with the library's name against a list of its
functions.


EXPORTS
-------

    --html out.html      the interactive page: timeline, flame graph, code.
    --folded out.txt     one line per unique stack, "a;b;c <count>", for
                         speedscope.app, flamegraph.pl or inferno.
    --trace out.json     Chrome Trace Event JSON, a real timeline, for
                         ui.perfetto.dev or speedscope.app.

With call stacks (CALLS= or CALLSCAN=) the folded stacks are real call stacks:
task, then the callers outermost first, then the function.  Without them they
are "task;context;module;function", a hierarchy the sample itself carries:
every level is measured, none of it is inferred, and it is not a call stack.

Geiger can write the folded file itself with FOLDED=, so a machine with no
development host attached can still produce something a browser will draw.


PROVING IT
----------

A sampling profiler is the one measurement tool that can be comprehensively
wrong and still look right: read the exception frame two bytes off and every
recorded value is half an SR concatenated with half a PC, a number that lands
somewhere, resolves to some function, and ranks it convincingly.

geigerspin is the answer to that.  It is an ordinary program that links nothing
from the profiler, and it writes the exact byte range of each of its assembly
kernels from the linker's own labels.  geiger-report --contain checks that the
samples landed inside the kernels that were running, and that each kernel's
share of the samples matches its share of the wall clock the program measured
for itself.  A wrong frame offset scores approximately zero rather than a bit
less.

geigerchain does the same for call stacks: its call chains are known, and
--expect-stack checks every sample in its leaf against them.

Run both on your own machine before believing anything this tool tells you
about it.  They take about half a minute and need nothing but the binaries.

make check runs the report's side of these and more against profiles recorded
on real hardware and in emulators, with no Amiga needed.

SPDX-License-Identifier: MIT

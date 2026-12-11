| Geiger, the level-4 autovector interposer.
|
| This runs as the FIRST instruction after the CPU takes the interrupt
| exception, which is the only reason the profile can be trusted.  At entry SP
| is the supervisor stack pointer and points at the frame the CPU has just
| built and nothing else:
|
|       0(SP)   SR                      word
|       2(SP)   PC                      long
|       6(SP)   format/vector word      68010 and up only
|
| Identical on 68000, 68010, 68020, 68030, 68040 and 68060, the later chips
| append a word, they do not move SR or PC.  Nothing here needs to know which
| CPU it is on.  The format word is recorded anyway so prof_write() can assert
| it was $0 for every sample, which is what would catch a 68020 throwaway
| frame (format $1, pushed when SR's M bit is set) rather than silently
| reporting an address two bytes into the wrong place.
|
| An Exec interrupt server cannot do this.  By the time the AddIntServer()
| dispatcher reaches a server it has pushed d0/d1/a0/a1/a5/a6 over the frame
| and the distance back to it is undocumented, and a guessed offset yields a
| valid-looking address, not a crash.
|
| THE TIMESTAMP is one `move.l 0xdff004,d1`: VPOSR in the high word, VHPOSR in
| the low.  The beam position is the only free-running counter a plain OCS
| 68000 machine has that can be read in a single instruction with no latch to
| disturb and no chip to acknowledge.  All the decoding, vpos, hpos,
| unwrapping across frames, is host side, so the cost here is two
| instructions and the handler stays short enough not to distort what it is
| measuring.  ReadEClock() was the alternative and is a library call that
| Disable()s, from a context where Exec does not yet know an interrupt is in
| progress; that is a lot of risk for 1.4 us of resolution over 0.56.
|
| Registers: the interrupted code's registers are all still live here, so
| everything touched is saved and restored.  CCR is not, deliberately: the
| interrupted CCR is inside the saved SR on the stack and comes back with the
| chained handler's RTE.
|
| Chaining: SP is put back on the frame, the saved vector is pushed and RTS'd
| to.  Exec's own dispatch then runs exactly as before, so every other level-4
| source still works.
|
| SPDX-License-Identifier: MIT

        .text
        .even

| ---------------------------------------------------------------------------
| The vector itself.  16 bytes of registers, so the frame is at sp@(16).
| ---------------------------------------------------------------------------
        .globl  _prof_vector
_prof_vector:
        movem.l d0-d1/a0-a1,sp@-        | 16 bytes: the frame is now at sp@(16)
        addq.l  #1,_prof_hits
        move.l  _prof_next,a0
        cmp.l   _prof_limit,a0
        bcc     .Lprof_full
        move.l  0xdff004,d1             | VPOSR:VHPOSR, before anything else
        move.l  _prof_taskptr,a1
        move.l  a1@,d0                  | SysBase->ThisTask
        move.l  sp@(18),a0@+            | ps_PC     = 16 + 2
        move.w  sp@(16),a0@+            | ps_SR     = 16 + 0
        move.w  sp@(22),a0@+            | ps_Format = 16 + 6
        move.l  d0,a0@+                 | ps_Task
        move.l  d1,a0@+                 | ps_Time
        move.l  a0,_prof_next

| ---------------------------------------------------------------------------
| The call stack.  Disarmed unless Geiger was asked for CALLS= or CALLSCAN=,
| and then exactly _prof_stk_depth longwords per sample, zero-padded, so the
| stack buffer stays in step with the sample buffer by index.
|
| Only for a task interrupted in USER mode, whose stack Exec describes: every
| address read is first proven to lie between tc_SPLower and tc_SPUpper,
| because a bad read here is a bus error at level 4.  Supervisor samples (an
| interrupt handler, Exec itself) record no stack.
|
| CALLS= walks the frame-pointer chain.  On AmigaOS the frame pointer is a5,
| still the interrupted value here because nothing above touched it: 0(a5) is
| the caller's a5 and 4(a5) the return address.  The walk stops at the first
| frame that is odd, outside the stack, or not above the one before it, so a
| function built without a frame pointer ends the chain rather than inventing
| one.  The host checks every return address against the call instruction
| that must precede it.
|
| CALLSCAN= copies the top of the stack instead, for code built with
| -fomit-frame-pointer; the host picks the return addresses out of it.
| ---------------------------------------------------------------------------
        move.l  _prof_stk_depth,d0
        beq     .Lprof_nostk
        movem.l d2-d4/a2,sp@-           | 16 more: the frame is now at sp@(32)
        move.l  _prof_stk_next,a0
        move.l  d0,d2                   | d2 = longwords still to write
        move.w  sp@(32),d1              | SR
        btst    #13,d1
        bne     .Lstk_sup               | supervisor: the top of its stack
        move.l  _prof_taskptr,a1
        move.l  a1@,d1                  | SysBase->ThisTask
        beq     .Lstk_fill
        move.l  d1,a1
        move.l  a1@(58),d3              | d3 = tc_SPLower
        move.l  a1@(62),d4              | d4 = tc_SPUpper
        tst.l   _prof_stk_scan
        bne     .Lstk_scan

        move.l  a5,d1                   | the interrupted frame pointer
.Lstk_fp:
        btst    #0,d1
        bne     .Lstk_fill
        cmp.l   d3,d1
        bcs     .Lstk_fill              | below the stack
        move.l  d4,d0
        subq.l  #8,d0
        bcs     .Lstk_fill              | tc_SPUpper below 8: not a stack
        cmp.l   d0,d1
        bhi     .Lstk_fill              | both longwords must lie inside it
        move.l  d1,a2
        move.l  a2@(4),a0@+             | the return address
        subq.l  #1,d2
        beq     .Lstk_done
        move.l  a2@,d0                  | the caller's frame
        cmp.l   d1,d0
        bls     .Lstk_fill              | not above this one: the chain ends
        move.l  d0,d1
        bra     .Lstk_fp

.Lstk_scan:
        move.l  usp,a2
        move.l  a2,d1
        btst    #0,d1
        bne     .Lstk_fill
        cmp.l   d3,d1
        bcs     .Lstk_fill
.Lstk_copy:
        move.l  a2,d1
        addq.l  #4,d1
        cmp.l   d4,d1
        bhi     .Lstk_fill              | the next longword would cross SPUpper
        move.l  a2@+,a0@+
        subq.l  #1,d2
        bne     .Lstk_copy
        bra     .Lstk_done

| A supervisor sample records the top four longwords of the supervisor
| stack instead.  When user code traps -- an FPU instruction the 68040/060
| emulates, a Line-A, a TRAP -- the CPU switches to the supervisor stack,
| which is empty in user mode, so that exception's frame (SR, the PC that
| trapped, the format word) is the top of it, however much the handler has
| pushed since.  The host decodes it and charges the handler's time to the
| program line that trapped.  Always readable: SysStkUpper is the top of
| Exec's supervisor stack, and sixteen bytes below it are inside it.
.Lstk_sup:
        move.l  _prof_ssp_upper,d1
        beq     .Lstk_fill
        cmp.l   #4,d2
        bcs     .Lstk_fill              | depth under four: nothing fits
        move.l  d1,a2
        suba.w  #16,a2
        move.l  a2@+,a0@+
        move.l  a2@+,a0@+
        move.l  a2@+,a0@+
        move.l  a2@+,a0@+
        subq.l  #4,d2
        beq     .Lstk_done
.Lstk_fill:
        clr.l   a0@+
        subq.l  #1,d2
        bne     .Lstk_fill
.Lstk_done:
        move.l  a0,_prof_stk_next
        movem.l sp@+,d2-d4/a2           | the frame is back at sp@(16)
.Lprof_nostk:

| ---------------------------------------------------------------------------
| The caller window.  Disarmed unless Geiger was asked for one, and then it
| is one compare against a PC already in a register.
|
| The stack to copy is the interrupted code's, not ours.  A task calling into
| a shared library runs in USER mode, so the pointer is in USP and not on this
| stack at all; supervisor code interrupted mid-flight left its SP where our
| own registers and the exception frame now sit, which is prof_frameadj away.
| Reading upward from a stack pointer reads the live frame, so 24 bytes is
| always memory that exists.
| ---------------------------------------------------------------------------
        move.l  _prof_watch_lo,d0
        beq     .Lprof_out              | not armed
        move.l  sp@(18),d1              | the PC again
        cmp.l   d0,d1
        bcs     .Lprof_out
        cmp.l   _prof_watch_hi,d1
        bcc     .Lprof_out

        move.l  _prof_call_next,a0
        cmp.l   _prof_call_limit,a0
        bcc     .Lprof_out

        move.l  d1,a0@+                 | pc_PC
        move.w  sp@(16),d1              | SR
        btst    #13,d1                  | S: was it already supervisor?
        bne     .Lprof_sup

| User mode: the stack is the task's, and USP is only a stack pointer if a
| task owns it.  Exec knows the bounds; anything outside them is refused
| rather than read, because a bad read here is a bus error at level 4.
        move.l  usp,a1
        move.l  a1,d1                   | d1 = candidate SP
        btst    #0,d1                   | odd: an Address Error on a 68000/010
        bne     .Lprof_refuse
        move.l  _prof_taskptr,a1
        move.l  a1@,a1                  | SysBase->ThisTask
        move.l  a1,d0
        beq     .Lprof_refuse           | no task: cannot validate it
        cmp.l   a1@(58),d1              | tc_SPLower
        bcs     .Lprof_refuse
        move.l  a1@(62),d0              | tc_SPUpper
        sub.l   #48,d0                  | twelve longwords must fit below it
        bcs     .Lprof_refuse           | tc_SPUpper below 48: not a stack
        cmp.l   d0,d1
        bhi     .Lprof_refuse
        move.l  d1,a1
        bra     .Lprof_grab

.Lprof_refuse:
        addq.l  #1,_prof_call_refused
        bra     .Lprof_out

.Lprof_sup:
| Supervisor: the interrupted SP is behind our own registers and the frame,
| so it is this stack; but twelve longwords above it must still be inside it.
        move.l  sp,a1
        adda.l  _prof_frameadj,a1
        move.l  a1,d1                   | twelve longwords must fit below the
        add.l   #48,d1                  | top of the supervisor stack, or the
        cmp.l   _prof_ssp_upper,d1      | copy reads past it
        bhi     .Lprof_refuse
.Lprof_grab:
        move.l  a1@+,a0@+               | pc_Stack[0..11]
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a1@+,a0@+
        move.l  a0,_prof_call_next
        addq.l  #1,_prof_ncalls

        bra     .Lprof_out
.Lprof_full:
        addq.l  #1,_prof_dropped
.Lprof_out:

| ---------------------------------------------------------------------------
| The click (CLICK).  Disarmed unless asked for, then: was the interrupted
| code idle?  Idle is supervisor at mask 0 AND the idle loop's PC, learned
| at start (any supervisor sample at mask 0 when none was learned).  Busy
| samples click at random, one in prof_click_mask+1, from a xorshift32.  The
| click is which two bytes the channel plays next: AUDxLC is latched when the
| DMA restarts the buffer, so the choice made now is the next period's sound.
| Length and period never change, so neither does the sampling.  Here even
| when the buffer is full: it is a meter as well as a recorder.
| ---------------------------------------------------------------------------
        tst.w   _prof_click_on
        beq     .Lclick_off
        move.w  sp@(16),d0              | SR
        and.w   #0xff00,d0
        cmp.w   #0x2000,d0
        bne     .Lclick_busy            | user, or masked: working
        move.l  _prof_idle_pc,d0
        beq     .Lclick_quiet           | nothing learned: mask 0 is idle
        cmp.l   sp@(18),d0
        beq     .Lclick_quiet           | the idle loop
.Lclick_busy:
        move.l  _prof_click_rng,d0      | x ^= x << 13
        move.l  d0,d1
        lsl.l   #8,d1
        lsl.l   #5,d1
        eor.l   d1,d0
        move.l  d0,d1                   | x ^= x >> 17
        clr.w   d1
        swap    d1
        lsr.l   #1,d1
        eor.l   d1,d0
        move.l  d0,d1                   | x ^= x << 5
        lsl.l   #5,d1
        eor.l   d1,d0
        move.l  d0,_prof_click_rng
        and.w   _prof_click_mask,d0
        bne     .Lclick_quiet
        addq.l  #1,_prof_click_count
        move.l  _prof_click_loud,d1
        bra     .Lclick_set
.Lclick_quiet:
        move.l  _prof_click_quiet,d1
.Lclick_set:
        move.l  _prof_click_reg,a0
        move.l  d1,a0@                  | AUDxLC: the next period's two bytes
.Lclick_off:
        movem.l sp@+,d0-d1/a0-a1        | SP is back on the frame
        move.l  _prof_chain,sp@-
        rts                             | ...and back on it again, in Exec

| ---------------------------------------------------------------------------
| The cia.resource ICR vector, for the fallback sources.  cia.resource's own
| level-N server reads the ICR, which is what acknowledges the chip, and
| then calls this.  All the sampling has already happened above, so there is
| nothing to do but count, which is worth doing: prof_hits counts every
| interrupt on the level and this counts only ours, so the two together say
| how much of the profile came from some other source on the same level.
| ---------------------------------------------------------------------------
| The vertical-blank server.  An interrupt server must return with Z set
| (D0 zero) for Exec to go on down the chain; a C function returning VOID
| leaves D0 to chance, and ours sits at priority -60, so a non-zero D0 would
| skip every server below it.  The C body does the work; this says "go on".
        .globl  _prof_vbl_stub
_prof_vbl_stub:
        jsr     _prof_vbl_server
        moveq   #0,d0
        rts

        .globl  _prof_cia_stub
_prof_cia_stub:
        addq.l  #1,_prof_ownticks
        rts

| ---------------------------------------------------------------------------
| The audio interrupt handler, installed with SetIntVector().
|
| It clears INTREQ itself rather than trusting Exec's dispatcher to have done
| it.  Not defensive programming: leaving it to Exec hung the machine solidly
| every time, the request bit stayed set, the interrupt re-entered as fast
| as the CPU could return from it, and the run timed out with no output at all.
|
| The bit is a variable because the channel is chosen at run time: a program
| under test may want channel 3 for itself, in which case the profiler moves
| rather than fighting it.
| ---------------------------------------------------------------------------
        .globl  _prof_audio_stub
_prof_audio_stub:
        addq.l  #1,_prof_ownticks
        move.w  _prof_intf,0xdff09c     | INTREQ &= ~INTF_AUDx
        rts

| ---------------------------------------------------------------------------
| ULONG prof_read_vbr(VOID), via Supervisor(), so it must end in RTE.
|
| MOVEC VBR,D0 is hand-encoded because this file is also assembled for the
| 68000 profile, where the assembler rejects the mnemonic outright.  It is
| never CALLED there: prof.c tests AttnFlags for AFF_68010 first.
| ---------------------------------------------------------------------------
| Emu68's JIT control register, MOVEC $0EB.  Only ever reached on Emu68
| (prof_emu68() checks): any real 68k traps on this control register.
| Called through Supervisor(), so both end in RTE.
        .globl  _prof_jitctrl_get
_prof_jitctrl_get:
        .short  0x4e7a,0x00eb           | movec jitctrl,d0
        rte

        .globl  _prof_jitctrl_set
_prof_jitctrl_set:
        move.l  _prof_jitctrl_val,d0
        .short  0x4e7b,0x00eb           | movec d0,jitctrl
        rte

        .globl  _prof_read_vbr
_prof_read_vbr:
        .short  0x4e7a,0x0801           | movec vbr,d0
        .short  0x4e73                  | rte

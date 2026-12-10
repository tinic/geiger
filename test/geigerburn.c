/*
 * geigerburn, run Geiger many times and watch what it leaves behind.
 *
 *      geigerburn [RUNS=n] [EVERY=n] COMMAND/F
 *
 * Runs COMMAND (a whole Geiger command line) RUNS times through the Shell
 * (SystemTagList), and every EVERY runs prints the state a profiler touches:
 * free memory, the level-4 autovector, INTENA's audio bits and the number of
 * vertical-blank servers.  The first round is a warm-up, since the first run
 * of anything loads libraries and fills caches; the leak is the change after
 * it.  Ends with key=value lines and returns 5 if anything but memory moved,
 * or if memory fell by more than 64 bytes a run after the warm-up.
 *
 * Run it on a quiet machine: another program allocating at the same time is
 * indistinguishable from a leak.
 *
 * SPDX-License-Identifier: MIT
 */

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/interrupts.h>
#include <hardware/intbits.h>
#include <dos/dos.h>
#include <dos/dostags.h>

#include <proto/exec.h>
#include <proto/dos.h>

static const UWORD read_vbr_code[] = { 0x4e7a, 0x0801, 0x4e73 };   /* movec vbr,d0; rte */

struct State { ULONG vec; UWORD aud; ULONG vbl; ULONG mem; };

static ULONG list_length(struct List *l)
{
struct Node *n;
ULONG        c = 0UL;

    for (n = l->lh_Head; n->ln_Succ != NULL; n = n->ln_Succ)
    {
        c++;
    }
    return(c);
}

static VOID snapshot(struct State *s)
{
struct ExecBase *eb  = (struct ExecBase *)SysBase;
ULONG            vbr = 0UL;

    if ((eb->AttnFlags & AFF_68010) != 0)
    {
        vbr = Supervisor((ULONG (*)(void))read_vbr_code);
    }
    s->vec = *(volatile ULONG *)(vbr + 0x70UL);
    s->aud = (UWORD)(*(volatile UWORD *)0xdff01cUL &
                     (INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3));
    Forbid();
    s->vbl = list_length((struct List *)eb->IntVects[INTB_VERTB].iv_Data);
    Permit();
    s->mem = AvailMem(MEMF_ANY);
}

int main(void)
{
LONG           opt[3] = { 0, 0, 0 };
struct RDArgs *rd = ReadArgs((STRPTR)"RUNS/K/N,EVERY/K/N,COMMAND/A/F", opt, NULL);
struct State   base, warm, now;
LONG           runs = 50L, every = 10L, i, rc, bad_rc = 0L;
BPTR           nil, nilin;
BOOL           moved = FALSE;
LONG           per_run;

    if (rd == NULL)
    {
        PrintFault(IoErr(), (STRPTR)"geigerburn");
        return(RETURN_ERROR);
    }
    if (opt[0] != 0L) { runs  = *(LONG *)opt[0]; }
    if (opt[1] != 0L) { every = *(LONG *)opt[1]; }
    if (runs < 2L || runs > 100000L || every < 1L)
    {
        Printf((STRPTR)"geigerburn: RUNS 2 to 100000, EVERY 1 or more\n");
        FreeArgs(rd);
        return(RETURN_ERROR);
    }

    snapshot(&base);
    warm = base;
    for (i = 1L; i <= runs; i++)
    {
        if ((SetSignal(0UL, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) != 0UL)
        {
            PrintFault(ERROR_BREAK, (STRPTR)"geigerburn");
            runs = i - 1L;
            break;
        }
        nil   = Open((STRPTR)"NIL:", MODE_NEWFILE);
        nilin = Open((STRPTR)"NIL:", MODE_OLDFILE);
        rc = SystemTags((STRPTR)opt[2], SYS_Output, nil, SYS_Input, nilin, TAG_END);
        if (nil != (BPTR)0)   { Close(nil); }
        if (nilin != (BPTR)0) { Close(nilin); }
        if (rc != 0L && bad_rc == 0L)
        {
            bad_rc = rc;
            Printf((STRPTR)"run %ld returned %ld\n", i, rc);
        }
        snapshot(&now);
        if (i == 1L)
        {
            warm = now;                 /* the warm-up run sets the baseline */
        }
        if (now.vec != base.vec || now.aud != base.aud || now.vbl != base.vbl)
        {
            moved = TRUE;
        }
        if (i % every == 0L || i == runs)
        {
            Printf((STRPTR)"run=%ld avail=%lu since_warmup=%ld vector=$%08lx audio=$%lx vblank=%lu\n",
                   i, now.mem, (LONG)(now.mem - warm.mem), now.vec, (ULONG)now.aud, now.vbl);
        }
    }

    per_run = (runs > 1L) ? (LONG)(now.mem - warm.mem) / (runs - 1L) : 0L;
    Printf((STRPTR)"runs=%ld first_rc=%ld state_moved=%s bytes_per_run=%ld\n",
           runs, bad_rc, moved ? "yes" : "no", per_run);
    FreeArgs(rd);
    return((moved || per_run < -64L) ? RETURN_WARN : RETURN_OK);
}

/*
 * Geiger, sample any AmigaOS program.
 *
 *      Geiger [RATE=n] [SAMPLES=n] [CHANNEL=n] [STACK=n] [OUT=file]
 *              [FOLDED=file] [TOP=n] [QUIET] [SERIAL] <program> [arguments]
 *
 *      Geiger ATTACH=<task> [SECONDS=n] ...     a program already running
 *      Geiger SYSTEM [SECONDS=n] ...             everything, until Ctrl-C
 *
 * A program is loaded here, so its hunks are known before it runs, and is run
 * with RunCommand() inside a child process of its own (see run_child()).  A
 * program that calls Exit() then ends that process rather than Geiger, and
 * the profile is still written.
 *
 * SPDX-License-Identifier: MIT
 */

#include "sampler.h"
#include "symbols.h"

#include <exec/execbase.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/rdargs.h>
#include <dos/dostags.h>

#include <proto/exec.h>
#include <proto/dos.h>

#include <stdarg.h>
#include <stdio.h>
#include "compat.h"
#include <stdlib.h>
#include <string.h>

#define TEMPLATE \
    "RATE/K/N,SAMPLES/K/N,CHANNEL/K/N,STACK/K/N,OUT/K,FOLDED/K,TOP/K/N," \
    "WATCH/K,WATCHMAX/K/N,ATTACH/K,SYSTEM/S,SECONDS/K/N,CALLS/K/N," \
    "CALLSCAN/K/N,GRAIN/K/N,QUIET/S,SERIAL/S,CLICK/S,COMMAND/F"

enum { OPT_RATE, OPT_SAMPLES, OPT_CHANNEL, OPT_STACK, OPT_OUT, OPT_FOLDED,
       OPT_TOP, OPT_WATCH, OPT_WATCHMAX, OPT_ATTACH, OPT_SYSTEM, OPT_SECONDS,
       OPT_CALLS, OPT_CALLSCAN, OPT_GRAIN, OPT_QUIET, OPT_SERIAL, OPT_CLICK, OPT_COMMAND, OPT_COUNT };

/*
 * WATCH=<library>/<hex offset>/<hex length>
 *
 * The offset is into the library's first hunk, which is what a link map
 * quotes.  TAKE IT FROM THE MAP OF THE BUILD THAT IS ABOUT TO RUN, not from a
 * number noted earlier: anything above the symbol changing size moves it, and
 * the window then reports whatever now occupies the old address as if it were
 * the thing asked for.  host/watchoff.py does that:
 *
 *   $(python3 host/watchoff.py <map> n68k_copy_bytes)  -> 1e664 f0
 *   WATCH=bsdsocket.library/1e664/f0
 *
 * A PC-only profile names the callee.  When the callee is a leaf that
 * everything calls, a divide helper or a memcpy, that is not the question
 * anyone has; this records the top of the interrupted stack for samples
 * inside the range, and geiger-report turns those into callers.
 */
static BOOL parse_watch(const char *spec, char *lib, ULONG liblen,
                        ULONG *off, ULONG *len)
{
    const char *a = strchr(spec, '/');
    const char *b = (a != NULL) ? strchr(a + 1, '/') : NULL;
    ULONG       n;

    if (a == NULL || b == NULL || a == spec)
    {
        return(FALSE);
    }

    n = (ULONG)(a - spec);
    if (n >= liblen)
    {
        return(FALSE);
    }
    memcpy(lib, spec, n);
    lib[n] = '\0';

    *off = (ULONG)strtoul(a + 1, NULL, 16);
    *len = (ULONG)strtoul(b + 1, NULL, 16);

    return((BOOL)(*len != 0UL));
}

/*
 * 1000 Hz on anything with a 68010 or better, 250 on a plain 68000.
 *
 * Measured, by having geigerspin time itself with the profiler attached and
 * without: 12.52 s against 13.00 s on a 14 MHz 68EC020 at 1000 Hz, and
 * 16.66 s against 17.30 s on a 7 MHz 68000 at 250 Hz.  Both 3.8%, which is
 * roughly 38 us an interrupt on the 020 and 150 us on the 68000, most of it
 * Exec's own level-4 dispatch rather than the eleven instructions in the
 * vector.  The 68000 is about four times slower and samples four times less
 * often, so the two defaults cost the same fraction.
 *
 * 1000 Hz on the 68000 would be 15%, which is no longer measuring the program.
 * RATE= overrides both.
 */
#define RATE_68000      250UL
#define RATE_68010UP    1000UL

#define DEFAULT_STACK   32768UL
#define DEFAULT_TOP     20L

static BOOL quiet;

static VOID say(const char *fmt, ...);


/* -------------------------------------------------------- finding it ------ */

/*
 * LoadSeg() does not search the command path; the Shell does that before it
 * calls LoadSeg().  Doing it here is what makes `Geiger List` work rather
 * than only `Geiger C:List`.
 *
 * As given first, so an absolute or relative path is never second-guessed,
 * then each directory on the Shell's own path, then C:.  A resident command is
 * loaded from disk instead of being taken from the resident list, which is
 * what we want, because a fresh copy is a seglist we know the extent of.
 */
struct PathEntry { BPTR pe_Next; BPTR pe_Lock; };

static BPTR load_command(const char *name, char *found, ULONG foundlen)
{
struct Process              *me;
struct CommandLineInterface *cli;
struct PathEntry            *pe;
BPTR                         seg, olddir;
char                         buf[256];

    seg = LoadSeg((STRPTR)name);
    if (seg != (BPTR)0)
    {
        (VOID)sniprintf(found, (size_t)foundlen, "%s", name);
        return(seg);
    }

    /* A path was given and it did not load; do not go looking elsewhere for
       something with the same last component. */
    if (strchr(name, ':') != NULL || strchr(name, '/') != NULL)
    {
        return((BPTR)0);
    }

    me  = (struct Process *)FindTask(NULL);
    cli = (me != NULL && me->pr_CLI != (BPTR)0)
        ? (struct CommandLineInterface *)BADDR(me->pr_CLI) : NULL;

    if (cli != NULL)
    {
        for (pe = (struct PathEntry *)BADDR(cli->cli_CommandDir);
             pe != NULL;
             pe = (struct PathEntry *)BADDR(pe->pe_Next))
        {
            olddir = CurrentDir(pe->pe_Lock);
            seg    = LoadSeg((STRPTR)name);
            (VOID)CurrentDir(olddir);
            if (seg != (BPTR)0)
            {
                /* AddPart(), not "%s/%s": a directory ending in a colon would
                   gain a slash, and "Work:/x" is the parent of Work:. */
                buf[0] = '\0';
                (VOID)NameFromLock(pe->pe_Lock, (STRPTR)buf, (LONG)sizeof(buf));
                (VOID)AddPart((STRPTR)buf, (STRPTR)name, (ULONG)sizeof(buf));
                (VOID)sniprintf(found, (size_t)foundlen, "%s", buf);
                return(seg);
            }
        }
    }

    (VOID)sniprintf(buf, sizeof(buf), "C:%s", name);
    seg = LoadSeg((STRPTR)buf);
    if (seg != (BPTR)0)
    {
        (VOID)sniprintf(found, (size_t)foundlen, "%s", buf);
    }
    return(seg);
}


/* ----------------------------------------------------- on-Amiga resolving -- */

/*
 * Module attribution, on the machine, with no host tool and no symbols.
 *
 * prof.c records a named range for every hunk of the program, every hunk of
 * Geiger itself, and the code hull of every library, device and resource on
 * the machine.  That is enough to say WHICH module a sample is in without
 * knowing a single function name, which is exactly what somebody standing at a
 * real Amiga wants first: is this program's time its own, or Kickstart's, or
 * a device driver's.  Function names need the executable's symbols and stay
 * with geiger-report on the host.
 *
 * Ranges overlap on purpose, a library's jump table and its code hull are
 * two ranges over the same module, so the narrowest containing range wins.
 */
static const struct ProfRange *ranges;
static ULONG                   nranges;
static UWORD                  *order;         /* indices, sorted by pr_Lo */
static ULONG                   norder;

static VOID sort_ranges(VOID)
{
ULONG i, j;

    ranges = prof_range_table(&nranges);
    /* All of them.  This was capped at 512 while the sampler records up to
       2 x libraries + library hunks + 640, so on a big system the last
       ranges were silently left out and their samples went unattributed. */
    if (order != NULL)
    {
        FreeVec(order);
    }
    norder = 0UL;
    order = (UWORD *)AllocVec((nranges + 1UL) * (ULONG)sizeof(UWORD), MEMF_ANY);
    if (order == NULL)
    {
        return;
    }
    norder = nranges < 65535UL ? nranges : 65535UL;

    for (i = 0UL; i < norder; i++)
    {
        order[i] = (UWORD)i;
    }

    /* Insertion sort: a few hundred entries, once a table. */
    for (i = 1UL; i < norder; i++)
    {
    UWORD v = order[i];

        for (j = i; j > 0UL && ranges[order[j - 1UL]].pr_Lo > ranges[v].pr_Lo; j--)
        {
            order[j] = order[j - 1UL];
        }
        order[j] = v;
    }
}

static const struct ProfRange *find_range(ULONG pc);

/* Exec's idle loop is a STOP #$2000, so an interrupt that arrives while
   nothing is ready saves exactly SR $2000 -- and a PC in exec.library, or in
   the CPU support library, which replaces the idle loop with its own STOP:
   on an A3000 every idle sample is 68060.library+$804.  SR alone would also
   take other supervisor code at IPL 0 with no flags set; geiger-report
   requires both, and so does this. */
static BOOL sample_idle(const struct ProfSample *p)
{
const struct ProfRange *r;

    if (p->ps_SR != 0x2000U)
    {
        return(FALSE);
    }
    r = find_range(p->ps_PC);
    return((BOOL)(r != NULL && (strcmp(r->pr_Name, "exec.library") == 0 ||
                                strcmp(r->pr_Name, "68040.library") == 0 ||
                                strcmp(r->pr_Name, "68060.library") == 0)));
}

static const struct ProfRange *find_range(ULONG pc)
{
LONG                     lo = 0L, hi = (LONG)norder - 1L, mid, k;
const struct ProfRange  *best = NULL;

    while (lo <= hi)
    {
        mid = (lo + hi) / 2L;
        if (ranges[order[mid]].pr_Lo <= pc) { lo = mid + 1L; }
        else                                { hi = mid - 1L; }
    }

    /* lo is one past the last range that starts at or below pc.  Overlapping
       ranges mean the containing one is not always the last, so walk back a
       bounded distance and keep the narrowest. */
    for (k = lo - 1L; k >= 0L && k > lo - 64L; k--)
    {
    const struct ProfRange *r = &ranges[order[k]];

        if (pc < r->pr_Hi)
        {
            if (best == NULL ||
                (r->pr_Hi - r->pr_Lo) < (best->pr_Hi - best->pr_Lo))
            {
                best = r;
            }
        }
    }
    return(best);
}


/* -------------------------------------------------------- naming a sample -- */

/*
 * The program's own symbols, read from its file after the run (symbols.c).
 * TRUE once they matched the hunks that ran.
 */
static BOOL have_syms;

/* A table by task too: for ATTACH= and SYSTEM, where which task is the
   first question. */
static BOOL show_tasks;

/* "module" for anything outside the program; "program:function" inside it
   when the symbols are loaded, else "program:hunk". */
static const char *sample_name(const struct ProfRange *r, ULONG pc, char *buf,
                               ULONG buflen)
{
const char *f;

    if (r == NULL)
    {
        return("(unattributed)");
    }
    if (r->pr_Kind == PRK_TARGET && have_syms &&
        (f = sym_find((ULONG)r->pr_Index, pc - r->pr_Lo)) != NULL)
    {
        (VOID)sniprintf(buf, (size_t)buflen, "%s", f);
        return(buf);
    }
    return(r->pr_Name);
}


/* Code in no module Geiger knows of: name the task it ran in, which is
   usually enough to say whose it is ("? in brcm-emmc unit 1"). */
static const char *unattributed_in(ULONG task)
{
static char             buf[40];
const struct ProfTask  *t;
ULONG                   n, k;

    t = prof_task_table(&n);
    for (k = 0UL; k < n; k++)
    {
        if (t[k].pt_Task == task)
        {
            (VOID)sniprintf(buf, sizeof(buf), "? in %s", t[k].pt_Name);
            return(buf);
        }
    }
    return("(unattributed)");
}


/* -------------------------------------------------------------- the report -- */

#define MAX_BUCKETS 512

static char  bname[MAX_BUCKETS][240];
static ULONG bcount[MAX_BUCKETS];
static ULONG nbuckets;

static LONG bucket_of(const char *name)
{
ULONG i;

    for (i = 0UL; i < nbuckets; i++)
    {
        if (strcmp(bname[i], name) == 0)
        {
            return((LONG)i);
        }
    }
    /* The last slot is kept for "(other)".  This used to call itself for
       "(other)" with every slot taken and "(other)" not among them: endless
       recursion, a stack overflow, with more than 512 distinct names. */
    if (nbuckets >= MAX_BUCKETS - 1UL && strcmp(name, "(other)") != 0)
    {
        return(bucket_of("(other)"));
    }
    (VOID)sniprintf(bname[nbuckets], sizeof(bname[0]), "%s", name);
    bcount[nbuckets] = 0UL;
    return((LONG)nbuckets++);
}

static VOID bump(const char *name, ULONG by)
{
    bcount[bucket_of(name)] += by;
}

/*
 * Which bucket a (PC, task) went to, remembered.  A profile is the same few
 * hundred addresses over and over, and naming one costs a range search, a
 * sniprintf and a strcmp against every bucket: 1.6 s for 3,000 samples on a
 * 50 MHz 68060, so minutes for a ten-minute buffer.  Direct-mapped; a
 * collision only costs a recomputation.  MEMO_NONE: the sample goes nowhere.
 */
#define MEMO_SIZE 4096UL
#define MEMO_NONE (-2L)
static ULONG memo_a[MEMO_SIZE], memo_b[MEMO_SIZE];
static LONG  memo_ix[MEMO_SIZE];

static VOID memo_reset(VOID)
{
ULONG i;

    for (i = 0UL; i < MEMO_SIZE; i++)
    {
        memo_ix[i] = -1L;
    }
}

static ULONG memo_slot(ULONG a, ULONG b)
{
    return(((a >> 1) ^ (a >> 13) ^ (b >> 2) ^ (b >> 11)) & (MEMO_SIZE - 1UL));
}

static VOID report(LONG top)
{
const struct ProfSample *s = prof_buffer();
ULONG stored = prof_stored();
ULONG i, super = 0UL;
ULONG total_cck, sampled_cck, worst_cck, worst_at;
LONG  shown;

    if (stored == 0UL)
    {
        say("no samples, the program did not run long enough to be sampled");
        return;
    }

    sort_ranges();

    memo_reset();
    for (i = 0UL; i < stored; i++)
    {
    ULONG idle = sample_idle(&s[i]) ? 1UL : 0UL;
    ULONG b    = s[i].ps_Task | idle, h = memo_slot(s[i].ps_PC, b);

        if ((s[i].ps_SR & 0x2000U) != 0U)
        {
            super++;
        }
        if (memo_ix[h] < 0L || memo_a[h] != s[i].ps_PC || memo_b[h] != b)
        {
        const struct ProfRange *r = find_range(s[i].ps_PC);

            /* Exec's idle loop is a STOP #$2000, so an interrupt that arrives
               while nothing is ready saves exactly SR $2000. */
            memo_a[h] = s[i].ps_PC; memo_b[h] = b;
            memo_ix[h] = bucket_of(idle ? "(idle)"
                         : r != NULL ? r->pr_Name : unattributed_in(s[i].ps_Task));
        }
        bcount[memo_ix[h]]++;
    }

    say("");
    say("%-32s %8s %7s", "module", "samples", "share");
    say("--------------------------------------------------");

    for (shown = 0L; shown < top; shown++)
    {
    ULONG best = 0UL, bi = 0UL;

        for (i = 0UL; i < nbuckets; i++)
        {
            if (bcount[i] > best) { best = bcount[i]; bi = i; }
        }
        if (best == 0UL)
        {
            break;
        }
        say("%-32s %8ld %6ld%%", bname[bi], (long)best,
            (long)(best * 100UL / stored));
        bcount[bi] = 0UL;
    }

    say("--------------------------------------------------");

    if (have_syms)
    {
    ULONG mine = 0UL;

        nbuckets = 0UL;
        memo_reset();
        for (i = 0UL; i < stored; i++)
        {
        ULONG h = memo_slot(s[i].ps_PC, 0UL);

            if (memo_ix[h] == -1L || memo_a[h] != s[i].ps_PC)
            {
            const struct ProfRange *r = find_range(s[i].ps_PC);
            char fbuf[40];

                memo_a[h]  = s[i].ps_PC;
                memo_ix[h] = (r != NULL && r->pr_Kind == PRK_TARGET)
                    ? bucket_of(sample_name(r, s[i].ps_PC, fbuf, sizeof(fbuf)))
                    : MEMO_NONE;
            }
            if (memo_ix[h] != MEMO_NONE)
            {
                bcount[memo_ix[h]]++;
                mine++;
            }
        }
        if (mine != 0UL)
        {
            say("");
            say("%-32s %8s %7s", "function (nearest symbol)", "samples", "share");
            say("--------------------------------------------------");
            for (shown = 0L; shown < top; shown++)
            {
            ULONG best = 0UL, bi = 0UL;

                for (i = 0UL; i < nbuckets; i++)
                {
                    if (bcount[i] > best) { best = bcount[i]; bi = i; }
                }
                if (best == 0UL)
                {
                    break;
                }
                say("%-32s %8ld %6ld%%", bname[bi], (long)best,
                    (long)(best * 100UL / stored));
                bcount[bi] = 0UL;
            }
            say("--------------------------------------------------");
            say("a static function is counted under the global symbol before"
                " it; geiger-report names it");
        }
    }

    if (show_tasks)
    {
    const struct ProfTask *t;
    ULONG                  nt, k;

        t = prof_task_table(&nt);
        nbuckets = 0UL;
        memo_reset();
        for (i = 0UL; i < stored; i++)
        {
        ULONG b = s[i].ps_Task | (sample_idle(&s[i]) ? 1UL : 0UL);
        ULONG h = memo_slot(b, 0UL);

            if (memo_ix[h] < 0L || memo_a[h] != b)
            {
            const char *tn = "(unknown task)";

                if ((b & 1UL) != 0UL)
                {
                    tn = "(idle)";
                }
                else
                {
                    for (k = 0UL; k < nt; k++)
                    {
                        if (t[k].pt_Task == s[i].ps_Task)
                        {
                            tn = t[k].pt_Name;
                            break;
                        }
                    }
                }
                memo_a[h] = b;
                memo_ix[h] = bucket_of(tn);
            }
            bcount[memo_ix[h]]++;
        }
        say("");
        say("%-32s %8s %7s", "task", "samples", "share");
        say("--------------------------------------------------");
        for (shown = 0L; shown < top; shown++)
        {
        ULONG best = 0UL, bi = 0UL;

            for (i = 0UL; i < nbuckets; i++)
            {
                if (bcount[i] > best) { best = bcount[i]; bi = i; }
            }
            if (best == 0UL)
            {
                break;
            }
            say("%-32s %8ld %6ld%%", bname[bi], (long)best,
                (long)(best * 100UL / stored));
            bcount[bi] = 0UL;
        }
        say("--------------------------------------------------");
    }

    say("%ld samples, %ld%% in task context, %ld%% in supervisor/interrupt",
        (long)stored, (long)((stored - super) * 100UL / stored),
        (long)(super * 100UL / stored));

    /*
     * How much of the run was never seen.
     *
     * Exec's Disable() clears INTENA's master enable, so a Disable()/Enable()
     * pair takes no samples at all and its time lands on whatever runs next.
     * With the sample ordinal as the clock that is invisible.  With ps_Time it
     * is a number: if this is a few percent every share above is fine, and if
     * it is thirty then every share above is a share of the part of the run
     * that happened to be visible, which is a different claim entirely.
     */
    prof_gap_summary(&total_cck, &sampled_cck, &worst_cck, &worst_at);
    if (total_cck != 0UL)
    {
    ULONG missing = total_cck - sampled_cck;
    ULONG pct     = missing / (total_cck / 1000UL ? total_cck / 1000UL : 1UL);
    ULONG cck_ms  = prof_color_clock() / 1000UL;

        say("%ld.%02ld s covered, %ld.%ld%% of it unsampled (interrupts masked)",
            (long)(total_cck / prof_color_clock()),
            (long)((total_cck % prof_color_clock()) / (prof_color_clock() / 100UL)),
            (long)(pct / 10UL), (long)(pct % 10UL));

        if (worst_cck > cck_ms && worst_at > 0UL)
        {
            say("longest gap %ld.%ld ms, between $%08lx and $%08lx",
                (long)(worst_cck / cck_ms),
                (long)((worst_cck % cck_ms) * 10UL / cck_ms),
                (unsigned long)s[worst_at - 1UL].ps_PC,
                (unsigned long)s[worst_at].ps_PC);
        }
    }

    if (prof_drop_count() != 0UL)
    {
        say("!! %ld samples dropped, the buffer filled, the tail is missing",
            (long)prof_drop_count());
    }
    if (prof_odd_formats() != 0UL)
    {
        say("!! %ld exception frames were not format $0, do not trust these PCs",
            (long)prof_odd_formats());
    }
    if (prof_worst_window() < 70UL)
    {
        say("!! one half-second window held only %ld%% of the programmed rate --"
            " something interfered with the sampling source",
            (long)prof_worst_window());
    }
    if (prof_conflict()[0] != '\0')
    {
        say("!! %s", prof_conflict());
        /*
         * Geiger allocates its channel at the normal application precedence,
         * so a program that asks audio.device for the same one with a higher
         * precedence takes it, and that is the right way round.  A profiler
         * that wins the fight has changed the thing it is measuring; one that
         * loses it has only lost the measurement, and can say so.
         */
        say("!! run it again with CHANNEL=n to sample on one the program does"
            " not want");
    }
}


/* --------------------------------------------------- folded stacks, on-Amiga */

/*
 * One line per unique stack, "frame1;frame2;frame3 <count>".  speedscope,
 * flamegraph.pl and inferno all read it directly, so this is three viewers for
 * one trivial emitter, and emitting it here rather than only on the host
 * means somebody at a real Amiga can produce something a browser will draw
 * without a cross-development machine anywhere in the loop.
 *
 * THERE ARE NO CALL STACKS HERE.  A PC sampler records one address, so a
 * literal folded stack would be one frame deep and an icicle graph of it is a
 * bar chart with extra steps.  What is emitted instead is a synthetic
 * hierarchy that the sample already carries: task, then task-versus-interrupt
 * context, then module.  For "how much of this is Exec, and under which task"
 * that is more use than a real call graph would be, and it is honest, every
 * level of it is measured, none of it is inferred.
 *
 * The host tool adds a fourth level, the function, which needs the
 * executable's symbols.
 */
static BOOL write_folded(const char *path)
{
BPTR  fh;
ULONG i, stored = prof_stored(), depth = 0UL;
const struct ProfSample *s = prof_buffer();
const ULONG *stk;

    fh = Open((STRPTR)path, MODE_NEWFILE);
    if (fh == (BPTR)0)
    {
        return(FALSE);
    }

    nbuckets = 0UL;
    for (i = 0UL; i < MAX_BUCKETS; i++)
    {
        bcount[i] = 0UL;
    }

    stk = prof_stack_buffer(&depth);
    if (stk != NULL && prof_stack_scanned())
    {
        stk = NULL;     /* a copied stack needs the host to pick it apart */
    }

    for (i = 0UL; i < stored; i++)
    {
    const struct ProfRange *r = find_range(s[i].ps_PC);
    char line[240], fbuf[40];

        if (stk != NULL && (s[i].ps_SR & 0x2000U) == 0U && stk[i * depth] != 0UL)
        {
        LONG  d, n = 0L;
        int   at;

            /* Outermost caller first, as folded stacks are written.  Each
               return address is looked up two bytes back, inside the call
               instruction, so a call that is a function's last instruction
               is not named after the function that follows it. */
            while (n < (LONG)depth && stk[i * depth + (ULONG)n] != 0UL)
            {
                n++;
            }
            at = sniprintf(line, sizeof(line), "task");
            for (d = n - 1L; d >= 0L && at < (int)sizeof(line) - 1; d--)
            {
            ULONG                   ret = stk[i * depth + (ULONG)d] - 2UL;
            const struct ProfRange *rr  = find_range(ret);

                at += sniprintf(line + at, sizeof(line) - (size_t)at, ";%s",
                                sample_name(rr, ret, fbuf, sizeof(fbuf)));
            }
            if (at < (int)sizeof(line) - 1)
            {
                (VOID)sniprintf(line + at, sizeof(line) - (size_t)at, ";%s",
                                sample_name(r, s[i].ps_PC, fbuf, sizeof(fbuf)));
            }
        }
        else if (r != NULL && r->pr_Kind == PRK_TARGET && have_syms)
        {
            (VOID)sniprintf(line, sizeof(line), "%s;%s;%s",
                            (s[i].ps_SR & 0x2000U) != 0U ? "interrupt" : "task",
                            r->pr_Name, sample_name(r, s[i].ps_PC, fbuf, sizeof(fbuf)));
        }
        else
        {
            (VOID)sniprintf(line, sizeof(line), "%s;%s",
                            (s[i].ps_SR & 0x2000U) != 0U ? "interrupt" : "task",
                            r != NULL ? r->pr_Name : "(unattributed)");
        }
        bump(line, 1UL);
    }

    for (i = 0UL; i < nbuckets; i++)
    {
    char line[264];
    int  n;

        n = (int)sniprintf(line, sizeof(line), "%s %ld\n", bname[i],
                           (long)bcount[i]);
        (VOID)Write(fh, line, (LONG)n);
    }

    Close(fh);
    for (i = 0UL; i < nbuckets; i++)
    {
        if (strcmp(bname[i], "(other)") == 0)
        {
            say("Geiger: %s: more than %ld different stacks; %ld samples are"
                " counted as (other).  OUT= and geiger-report --folded keep"
                " them all", path, (long)(MAX_BUCKETS - 1UL), (long)bcount[i]);
        }
    }
    return(TRUE);
}


/* ------------------------------------------------------------------ main -- */

static VOID say(const char *fmt, ...)
{
char    line[256];
va_list ap;

    if (quiet)
    {
        return;
    }
    va_start(ap, fmt);
    (VOID)vsniprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    prof_log("%s", line);
}



/* ------------------------------------------------------- the child process -- */

/*
 * RunCommand() in Geiger's own process had two faults.  Exit() unwound past
 * Geiger, so nothing was written; and the program saw Geiger's cli_Module and
 * PROGDIR:.  Here a child process with a CLI of its own runs child_entry(),
 * which calls RunCommand() in turn: RunCommand() still sets up the arguments
 * the way a Shell does, so ReadArgs() finds them, and whatever the program
 * does to end itself ends the child.  NP_ExitCode tells Geiger either way.
 */
static BPTR          child_seg;
static ULONG         child_stack;
static const char   *child_args;
static const char   *child_name;
static struct Task  *child_parent;
static BYTE          child_sig = -1;
static volatile LONG child_rc;
static volatile BOOL child_returned;

/* NP_ExitCode: called in the child as it ends, with its return code in d0
   (and NP_ExitData in d1), whether the program returned or called Exit(). */
static VOID child_exit(LONG rc __asm("d0"), LONG data __asm("d1"))
{
struct Process *me = (struct Process *)FindTask(NULL);

    (VOID)data;
    if (!child_returned)
    {
        child_rc = rc;
    }
    /* The seglist is Geiger's to unload, not the CLI teardown's. */
    if (me->pr_CLI != (BPTR)0)
    {
        ((struct CommandLineInterface *)BADDR(me->pr_CLI))->cli_Module = (BPTR)0;
    }
    Signal(child_parent, 1UL << child_sig);
}

static LONG child_entry(VOID)
{
struct Process              *me  = (struct Process *)FindTask(NULL);
struct CommandLineInterface *cli = (me->pr_CLI != (BPTR)0)
    ? (struct CommandLineInterface *)BADDR(me->pr_CLI) : NULL;
LONG rc;

    /* What the program sees as itself: its own module and name. */
    if (cli != NULL)
    {
        cli->cli_Module = child_seg;
    }
    (VOID)SetProgramName((STRPTR)child_name);

    rc = RunCommand(child_seg, child_stack, (STRPTR)child_args,
                    (LONG)strlen(child_args));
    child_rc       = rc;
    child_returned = TRUE;
    return(rc);
}

/* Start the child and wait for it to end.  Ctrl-C to Geiger is passed on to
   the program, which is what the Shell would have done.  FALSE if the child
   could not be started. */
static BOOL run_child(BPTR seg, const char *path, const char *name,
                      const char *args, ULONG stack, LONG *rc, BOOL *exited)
{
struct Process *me = (struct Process *)FindTask(NULL);
struct Process *child;
BPTR            dir, home = (BPTR)0, file;
ULONG           sigs;
BOOL            ended = FALSE;

    child_sig = AllocSignal(-1);
    if (child_sig < 0)
    {
        return(FALSE);
    }
    child_seg      = seg;
    child_stack    = stack;
    child_args     = args;
    child_name     = name;
    child_parent   = (struct Task *)me;
    child_rc       = RETURN_FAIL;
    child_returned = FALSE;

    dir = DupLock(me->pr_CurrentDir);
    /* PROGDIR: is the program's own directory, as it would be from the Shell. */
    if ((file = Lock((STRPTR)path, ACCESS_READ)) != (BPTR)0)
    {
        home = ParentDir(file);
        UnLock(file);
    }

    child = CreateNewProcTags(
        NP_Entry,       (ULONG)child_entry,
        NP_Name,        (ULONG)name,
        NP_StackSize,   8192UL,
        NP_Priority,    (ULONG)(LONG)me->pr_Task.tc_Node.ln_Pri,
        NP_Cli,         TRUE,
        NP_Input,       (ULONG)Input(),
        NP_CloseInput,  FALSE,
        NP_Output,      (ULONG)Output(),
        NP_CloseOutput, FALSE,
        NP_CurrentDir,  (ULONG)dir,
        NP_HomeDir,     (ULONG)home,
        NP_ConsoleTask, (ULONG)me->pr_ConsoleTask,
        NP_WindowPtr,   (ULONG)me->pr_WindowPtr,
        NP_ExitCode,    (ULONG)child_exit,
        TAG_END);

    if (child == NULL)
    {
        UnLock(dir);
        if (home != (BPTR)0)
        {
            UnLock(home);
        }
        FreeSignal(child_sig);
        return(FALSE);
    }

    while (!ended)
    {
        sigs = Wait((1UL << child_sig) | SIGBREAKF_CTRL_C);
        if ((sigs & (1UL << child_sig)) != 0UL)
        {
            ended = TRUE;
        }
        else
        {
            /* Still running, because its exit has not signalled yet. */
            Forbid();
            if ((SetSignal(0UL, 0UL) & (1UL << child_sig)) == 0UL)
            {
                Signal((struct Task *)child, SIGBREAKF_CTRL_C);
            }
            Permit();
        }
    }

    FreeSignal(child_sig);
    child_sig = -1;
    *rc     = child_rc;
    *exited = (BOOL)!child_returned;
    return(TRUE);
}


/* ------------------------------------------------- attaching and waiting -- */

static BOOL task_alive(struct Task *t)
{
struct ExecBase *eb = (struct ExecBase *)SysBase;
struct Node     *n;
BOOL             alive = FALSE;

    /* Disable(), not Forbid(): interrupts Signal() tasks from one list to
       the other, and a walk under Forbid() can follow a node mid-move. */
    Disable();
    if (eb->ThisTask == t)
    {
        alive = TRUE;
    }
    for (n = eb->TaskReady.lh_Head; !alive && n->ln_Succ != NULL; n = n->ln_Succ)
    {
        alive = (BOOL)(n == (struct Node *)t);
    }
    for (n = eb->TaskWait.lh_Head; !alive && n->ln_Succ != NULL; n = n->ln_Succ)
    {
        alive = (BOOL)(n == (struct Node *)t);
    }
    Enable();
    return(alive);
}

/* Until Ctrl-C, `seconds` (0: no limit) or the watched task ending. */
static VOID wait_for(struct Task *watch, ULONG seconds)
{
struct DateStamp start, now;

    /* Elapsed time from the clock, not a count of Delay()s: each Delay(5)
       oversleeps, and SECONDS=10 ran 11.8 s on an A3000.  Relative to the
       start, so days since 1978 times ticks a day cannot overflow. */
    DateStamp(&start);
    for (;;)
    {
        if ((SetSignal(0UL, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) != 0UL)
        {
            say("Geiger: stopped by Ctrl-C");
            return;
        }
        DateStamp(&now);
        if (seconds != 0UL &&
            (now.ds_Days - start.ds_Days) * 4320000L
            + (now.ds_Minute - start.ds_Minute) * 3000L
            + (now.ds_Tick - start.ds_Tick) >= (LONG)seconds * 50L)
        {
            return;
        }
        if (watch != NULL && !task_alive(watch))
        {
            say("Geiger: the task ended");
            return;
        }
        Delay(2L);
    }
}

/* ASCII case-insensitive, as AmigaDOS compares names. */
static BOOL same_name(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
    char x = *a++, y = *b++;

        if (x >= 'a' && x <= 'z') { x = (char)(x - 32); }
        if (y >= 'a' && y <= 'z') { y = (char)(y - 32); }
        if (x != y) { return(FALSE); }
    }
    return((BOOL)(*a == *b));
}

/* A Shell process is named "Shell Process" or "Background CLI"; the program
   it runs is in cli_CommandName.  Called under Disable(). */
static struct Task *find_by_command(const char *want)
{
struct ExecBase *eb = (struct ExecBase *)SysBase;
struct List     *lists[2];
struct Node     *n;
int              l;

    lists[0] = &eb->TaskReady;
    lists[1] = &eb->TaskWait;
    for (l = 0; l < 2; l++)
    {
        for (n = lists[l]->lh_Head; n->ln_Succ != NULL; n = n->ln_Succ)
        {
        struct Process *pr = (struct Process *)n;
        UBYTE          *b;
        char            cmd[108];

            if (n->ln_Type != NT_PROCESS || pr->pr_CLI == (BPTR)0)
            {
                continue;
            }
            b = (UBYTE *)BADDR(((struct CommandLineInterface *)BADDR(pr->pr_CLI))->cli_CommandName);
            if (b == NULL || b[0] == 0 || b[0] >= sizeof(cmd))
            {
                continue;
            }
            CopyMem(&b[1], cmd, (ULONG)b[0]);
            cmd[b[0]] = '\0';
            if (same_name((const char *)FilePart((STRPTR)cmd), want))
            {
                return((struct Task *)n);
            }
        }
    }
    return(NULL);
}

/*
 * A running task's program: its seglist and, for the symbols, its file.  A
 * Shell command has cli_Module and cli_CommandName; a program started from
 * Workbench has its seglist in pr_SegList[3] and its name as the task name,
 * in PROGDIR:.  The file is only a candidate: sym_load() refuses it unless its
 * hunks are the ones that are loaded.
 */
static BOOL find_attached(const char *taskname, struct Task **task, BPTR *seg,
                          char *path, ULONG pathlen)
{
struct Process *pr;
char            cmd[128], dir[200];
BPTR            home = (BPTR)0;

    *seg     = (BPTR)0;
    path[0]  = '\0';
    cmd[0]   = '\0';

    Forbid();
    Disable();                      /* the task lists: see task_alive() */
    *task = FindTask((STRPTR)taskname);
    if (*task == NULL)
    {
        *task = find_by_command(taskname);
    }
    Enable();
    if (*task != NULL && (*task)->tc_Node.ln_Type == NT_PROCESS)
    {
        pr = (struct Process *)*task;
        if (pr->pr_CLI != (BPTR)0)
        {
        struct CommandLineInterface *cli =
            (struct CommandLineInterface *)BADDR(pr->pr_CLI);
        UBYTE *b = (UBYTE *)BADDR(cli->cli_CommandName);

            *seg = cli->cli_Module;
            if (b != NULL && b[0] != 0)
            {
                CopyMem(&b[1], cmd, (ULONG)(b[0] < sizeof(cmd) - 1 ? b[0] : sizeof(cmd) - 1));
                cmd[b[0] < sizeof(cmd) - 1 ? b[0] : sizeof(cmd) - 1] = '\0';
            }
        }
        if (*seg == (BPTR)0 && pr->pr_SegList != (BPTR)0)
        {
        BPTR *a = (BPTR *)BADDR(pr->pr_SegList);

            if ((ULONG)a[0] >= 3UL)
            {
                *seg = a[3];
            }
        }
        if (cmd[0] == '\0')
        {
            (VOID)sniprintf(cmd, sizeof(cmd), "%s", taskname);
        }
        /* DupLock() inside the Forbid(), on purpose.  It sends a packet and
           waits, which lets other tasks run; but the packet reaches the
           filesystem before the attached task can run again, so it is served
           before any UnLock() of that directory the task sends on its way
           out.  Outside the Forbid() the task could exit first and this would
           duplicate a lock that no longer exists. */
        home = DupLock(pr->pr_HomeDir);
    }
    Permit();

    if (*task == NULL)
    {
        if (home != (BPTR)0)
        {
            UnLock(home);
        }
        return(FALSE);
    }

    if (strchr(cmd, ':') != NULL)
    {
        (VOID)sniprintf(path, (size_t)pathlen, "%s", cmd);
    }
    else if (home != (BPTR)0 && NameFromLock(home, (STRPTR)dir, (LONG)sizeof(dir)))
    {
        (VOID)AddPart((STRPTR)dir, FilePart((STRPTR)cmd), (ULONG)sizeof(dir));
        (VOID)sniprintf(path, (size_t)pathlen, "%s", dir);
    }
    if (home != (BPTR)0)
    {
        UnLock(home);
    }
    return(TRUE);
}

/* The program's symbols, checked against the hunks that ran. */
static VOID load_symbols(const char *path)
{
const struct ProfRange *r;
ULONG                   n, i, sizes[256], nh = 0UL, seen = 0UL;

    if (path == NULL || path[0] == '\0')
    {
        return;
    }
    memset(sizes, 0, sizeof(sizes));
    r = prof_range_table(&n);
    for (i = 0UL; i < n; i++)
    {
        if (r[i].pr_Kind == PRK_TARGET && r[i].pr_Index < 256U)
        {
            if (sizes[r[i].pr_Index] == 0UL)
            {
                seen++;
            }
            sizes[r[i].pr_Index] = r[i].pr_Hi - r[i].pr_Lo;
            if ((ULONG)r[i].pr_Index + 1UL > nh)
            {
                nh = (ULONG)r[i].pr_Index + 1UL;
            }
        }
    }
    if (nh == 0UL)
    {
        return;
    }
    /* Every hunk from 0 to the last, or none: a full range table can leave
       one out, and sym_load() checks sizes it is given, so a hole would be
       read as whatever the stack held. */
    if (seen != nh)
    {
        say("Geiger: no function names (only %ld of the program's %ld hunks"
            " were recorded)", (long)seen, (long)nh);
        return;
    }
    have_syms = sym_load(path, sizes, nh);
    if (have_syms)
    {
        say("Geiger: %ld symbols from %s", (long)sym_count(), path);
    }
    else
    {
        say("Geiger: no function names (%s)", sym_error());
    }
}


/* ------------------------------------------------------------------ main -- */

int main(void)
{
struct ExecBase *eb = (struct ExecBase *)SysBase;
struct RDArgs   *rd;
LONG             opt[OPT_COUNT];
BPTR             seg = (BPTR)0;
struct Task     *watch = NULL;
char             name[64], found[300], args[256];
const char      *cmdline, *p;
ULONG            rate, samples, channel, stack, seconds;
LONG             rc = RETURN_FAIL, top;
BOOL             exited = FALSE, system;
int              i;

    memset(opt, 0, sizeof(opt));
    rd = ReadArgs((STRPTR)TEMPLATE, opt, NULL);
    if (rd == NULL)
    {
        PrintFault(IoErr(), (STRPTR)"Geiger");
        return(RETURN_ERROR);
    }

    quiet = (BOOL)(opt[OPT_QUIET] != 0L);
    prof_log_console((BOOL)!quiet);
    prof_log_serial((BOOL)(opt[OPT_SERIAL] != 0L));

    top     = opt[OPT_TOP]     ? *(LONG *)opt[OPT_TOP]     : DEFAULT_TOP;
    stack   = opt[OPT_STACK]   ? (ULONG)*(LONG *)opt[OPT_STACK]   : DEFAULT_STACK;
    samples = opt[OPT_SAMPLES] ? (ULONG)*(LONG *)opt[OPT_SAMPLES] : 0UL;
    seconds = opt[OPT_SECONDS] ? (ULONG)*(LONG *)opt[OPT_SECONDS] : 0UL;
    channel = opt[OPT_CHANNEL] ? (ULONG)*(LONG *)opt[OPT_CHANNEL] : PROF_ANY_CHANNEL;
    rate    = opt[OPT_RATE]    ? (ULONG)*(LONG *)opt[OPT_RATE]
            : (((eb->AttnFlags & AFF_68010) != 0) ? RATE_68010UP : RATE_68000);
    if (opt[OPT_RATE] != 0L &&
        (*(LONG *)opt[OPT_RATE] < (LONG)PROF_MIN_RATE || *(LONG *)opt[OPT_RATE] > 14000L))
    {
        say("Geiger: RATE must be %ld to 14000 samples a second", (long)PROF_MIN_RATE);
        FreeArgs(rd);
        return(RETURN_ERROR);
    }
    system  = (BOOL)(opt[OPT_SYSTEM] != 0L);
    /* CLICK alone is a meter: the whole machine, until Ctrl-C. */
    if (opt[OPT_CLICK] != 0L && opt[OPT_COMMAND] == 0L && opt[OPT_ATTACH] == 0L)
    {
        system = TRUE;
    }
    show_tasks = (BOOL)(opt[OPT_COMMAND] == 0L);

    name[0]  = '\0';
    found[0] = '\0';

    if (((opt[OPT_COMMAND] != 0L) + (opt[OPT_ATTACH] != 0L) + system) != 1)
    {
        say("Geiger: give a program to run, ATTACH=<task> or SYSTEM");
        say("  Geiger MyProgram args               profile a program to its end");
        say("  Geiger OUT=RAM:x.prof CALLSCAN=32 MyProgram   keep it for geiger-report");
        say("  Geiger ATTACH=MyProgram SECONDS=10  a program already running");
        say("  Geiger SYSTEM SECONDS=5             the whole machine");
        say("  Geiger CLICK                        listen to the CPU work, until Ctrl-C");
        say("  Geiger ?   all options;  Geiger.guide and geiger-report --guide explain");
        FreeArgs(rd);
        return(RETURN_ERROR);
    }

    if (opt[OPT_COMMAND] != 0L)
    {
        /* COMMAND/F is the rest of the line: the program, then its arguments
           verbatim, for the program to parse exactly as from the Shell. */
        cmdline = (const char *)opt[OPT_COMMAND];
        while (*cmdline == ' ' || *cmdline == '\t')
        {
            cmdline++;
        }
        for (p = cmdline, i = 0; *p != '\0' && *p != ' ' && *p != '\t' &&
                                 i < (int)sizeof(name) - 1; p++, i++)
        {
            name[i] = *p;
        }
        name[i] = '\0';
        while (*p == ' ' || *p == '\t')
        {
            p++;
        }
        /* RunCommand() wants the arguments newline-terminated, the way a
           Shell hands them over; a command that reads with ReadArgs() needs
           it. */
        (VOID)sniprintf(args, sizeof(args), "%s\n", p);

        if (name[0] == '\0')
        {
            say("Geiger: nothing to run");
            FreeArgs(rd);
            return(RETURN_ERROR);
        }

        seg = load_command(name, found, sizeof(found));
        if (seg == (BPTR)0)
        {
            PrintFault(IoErr(), (STRPTR)name);
            FreeArgs(rd);
            return(RETURN_ERROR);
        }
        say("Geiger: %s", found);
        /* Before prof_start(), so the hunk table describes the program and is
           in the profile before a single instruction of it has run. */
        prof_set_target(seg, (const char *)FilePart((STRPTR)found));
    }
    else if (opt[OPT_ATTACH] != 0L)
    {
    BPTR aseg;

        if (!find_attached((const char *)opt[OPT_ATTACH], &watch, &aseg,
                           found, sizeof(found)))
        {
            say("Geiger: no task called \"%s\"", (const char *)opt[OPT_ATTACH]);
            FreeArgs(rd);
            return(RETURN_ERROR);
        }
        (VOID)sniprintf(name, sizeof(name), "%.63s", (const char *)opt[OPT_ATTACH]);
        if (aseg != (BPTR)0)
        {
            prof_set_target(aseg, name);
            prof_set_target_task(watch);
            say("Geiger: attached to %s%s%s", name, found[0] ? ", " : "", found);
        }
        else
        {
            say("Geiger: %s has no program of its own (a device or library"
                " task); sampling everything, its samples are marked", name);
        }
    }

    {
    struct Process              *me  = (struct Process *)FindTask(NULL);
    struct CommandLineInterface *cli = (me != NULL && me->pr_CLI != (BPTR)0)
        ? (struct CommandLineInterface *)BADDR(me->pr_CLI) : NULL;

        /* Geiger's own hunks, so its overhead is named as Geiger's rather
           than blamed on what is being measured. */
        if (cli != NULL)
        {
            prof_note_profiler_seglist(cli->cli_Module);
        }
    }

    if (opt[OPT_WATCH] != 0L)
    {
        char  wlib[32];
        ULONG woff = 0UL, wlen = 0UL;
        ULONG wmax = (opt[OPT_WATCHMAX] != 0L)
            ? (ULONG)(*(LONG *)opt[OPT_WATCHMAX]) : 1024UL;

        if (!parse_watch((const char *)opt[OPT_WATCH], wlib, (ULONG)sizeof(wlib),
                         &woff, &wlen) ||
            !prof_watch(wlib, woff, wlen, wmax))
        {
            say("Geiger: WATCH wants <library>/<hexoffset>/<hexlength>%s%s",
                prof_error()[0] ? ": " : "", prof_error());
            if (seg != (BPTR)0) { UnLoadSeg(seg); }
            FreeArgs(rd);
            return(RETURN_FAIL);
        }
        say("Geiger: watching %s +$%lx for $%lx, %ld slots",
            wlib, (unsigned long)woff, (unsigned long)wlen, (long)wmax);
    }

    if (opt[OPT_CALLS] != 0L && opt[OPT_CALLSCAN] != 0L)
    {
        say("Geiger: CALLS= or CALLSCAN=, not both");
        if (seg != (BPTR)0) { UnLoadSeg(seg); }
        FreeArgs(rd);
        return(RETURN_ERROR);
    }
    if (opt[OPT_CALLS] != 0L)
    {
        prof_set_stacks((ULONG)*(LONG *)opt[OPT_CALLS], FALSE);
    }
    else if (opt[OPT_CALLSCAN] != 0L)
    {
        prof_set_stacks((ULONG)*(LONG *)opt[OPT_CALLSCAN], TRUE);
    }

    prof_set_click((BOOL)(opt[OPT_CLICK] != 0L));
    if (!prof_start(samples, rate, channel))
    {
        say("Geiger: cannot sample: %s", prof_error());
        if (prof_conflict()[0] != '\0')
        {
            say("Geiger: %s", prof_conflict());
        }
        if (seg != (BPTR)0) { UnLoadSeg(seg); }
        FreeArgs(rd);
        return(RETURN_FAIL);
    }

    /* Emu68: shorter JIT blocks for the run, so samples land near the cost
       rather than on a block's first instruction.  Elsewhere it says so. */
    if (opt[OPT_GRAIN] != 0L)
    {
        LONG g = *(LONG *)opt[OPT_GRAIN];

        if (g < 1L || g > 255L)
        {
            say("Geiger: GRAIN must be 1 to 255 instructions");
        }
        else if (prof_set_grain((ULONG)g))
        {
            say("Geiger: Emu68 JIT blocks of at most %ld instructions for this run", (long)g);
        }
        else
        {
            say("Geiger: GRAIN= applies only on Emu68 (PiStorm); ignored");
        }
    }

    if (prof_watch_base() == 0UL && opt[OPT_WATCH] != 0L)
    {
        say("Geiger: the watched library was not open at start; the window"
            " arms when it registers");
    }

    say("Geiger: %s at %ld Hz, %ld sample slots (%ld KB)",
        prof_source(), (long)prof_actual_rate(), (long)prof_capacity(),
        (long)(prof_capacity() * sizeof(struct ProfSample) / 1024UL));

    if (opt[OPT_CLICK] != 0L)
    {
        if (prof_idle_pc_learned() != 0UL)
        {
            say("Geiger: clicking while the CPU works (idle is $%08lx)",
                (unsigned long)prof_idle_pc_learned());
        }
        else
        {
            say("Geiger: clicking while the CPU works (no idle loop seen at"
                " start: all supervisor time at mask 0 counts as idle)");
        }
    }

    prof_mark("run");
    if (seg != (BPTR)0)
    {
        if (!run_child(seg, found, (const char *)FilePart((STRPTR)found), args,
                       stack, &rc, &exited))
        {
            say("Geiger: could not start a process for %s", name);
            rc = RETURN_FAIL;
        }
    }
    else
    {
        if (seconds == 0UL)
        {
            say("Geiger: sampling until %sCtrl-C", watch != NULL ? "the task ends or " : "");
        }
        wait_for(watch, seconds);
        rc = RETURN_OK;
    }
    prof_mark("end");
    prof_stop();
    prof_restore_grain();

    if (opt[OPT_CLICK] != 0L)
    {
        say("Geiger: %lu clicks for %lu busy samples, one chance in %lu each%s",
            (unsigned long)prof_clicks(), (unsigned long)prof_busy_samples(),
            (unsigned long)prof_click_odds(),
            prof_drop_count() != 0UL ? " (the clicks went on after the buffer"
                                       " filled; the busy count did not)" : "");
    }

    if (seg != (BPTR)0)
    {
        UnLoadSeg(seg);
        /* Exit() inside RunCommand() comes back as a return, so the two are
           one case: the code is what matters. */
        say("Geiger: %s ended with %ld", name, (long)rc);
        (VOID)exited;
    }

    load_symbols(found);
    report(top);

    if (opt[OPT_OUT] != 0L)
    {
        if (prof_write((const char *)opt[OPT_OUT]))
        {
            say("Geiger: wrote %s (%ld samples)", (const char *)opt[OPT_OUT],
                (long)prof_stored());
            /* The next step, for whoever runs this for the first time. */
            say("Geiger: next, on your development machine:");
            if (seg != (BPTR)0)
            {
                say("Geiger:   geiger-report %s --exe %s --map <map> --objdir <build dir>",
                    (const char *)FilePart((STRPTR)opt[OPT_OUT]),
                    (const char *)FilePart((STRPTR)name));
            }
            else
            {
                say("Geiger:   geiger-report %s --by-module --timeline",
                    (const char *)FilePart((STRPTR)opt[OPT_OUT]));
            }
            say("Geiger:   (geiger-report --guide explains the workflow)");
        }
        else
        {
            say("Geiger: could not write %s: %s", (const char *)opt[OPT_OUT],
                prof_error());
        }
    }

    if (opt[OPT_WATCH] != 0L)
    {
        say("Geiger: %ld caller snapshots, %ld refused (no provable stack)",
            (long)prof_call_count(), (long)prof_call_refused_count());
    }

    if (opt[OPT_FOLDED] != 0L)
    {
        if (write_folded((const char *)opt[OPT_FOLDED]))
        {
            say("Geiger: wrote %s", (const char *)opt[OPT_FOLDED]);
        }
        else
        {
            say("Geiger: could not write %s", (const char *)opt[OPT_FOLDED]);
        }
    }

    if (opt[OPT_OUT] == 0L)
    {
        say("Geiger: OUT=file keeps the run for geiger-report (callers,"
            " source lines, a flame graph); CALLSCAN=32 adds call stacks");
    }

    sym_free();
    if (order != NULL)
    {
        FreeVec(order);
        order = NULL;
    }
    prof_free();
    FreeArgs(rd);
    return(seg != (BPTR)0 ? rc : RETURN_OK);
}

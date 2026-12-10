/*
 * geigerexit, a program that ends with dos.library Exit() rather than by
 * returning, for checking that Geiger still writes its profile.
 *
 *      Geiger geigerexit [CODE=n] [MS=n]
 *
 * It spins for MS milliseconds (500 by default), then calls Exit(CODE).
 *
 * SPDX-License-Identifier: MIT
 */

#include <exec/types.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

static volatile ULONG spin_sink;

/* A named function to land samples in, so the report has a name to show. */
VOID geigerexit_spin(ULONG ticks)
{
struct DateStamp a, b;
LONG             elapsed;

    DateStamp(&a);
    do
    {
    ULONG i;

        for (i = 0UL; i < 2000UL; i++)
        {
            spin_sink += i;
        }
        DateStamp(&b);
        elapsed = (b.ds_Minute - a.ds_Minute) * 60L * TICKS_PER_SECOND +
                  (b.ds_Tick - a.ds_Tick);
    } while (elapsed < (LONG)ticks);
}

int main(void)
{
LONG           opt[2] = { 0, 0 };
struct RDArgs *rd = ReadArgs((STRPTR)"CODE/K/N,MS/K/N", opt, NULL);
LONG           code = 7L, ms = 500L;

    if (rd != NULL)
    {
        if (opt[0] != 0L) { code = *(LONG *)opt[0]; }
        if (opt[1] != 0L) { ms   = *(LONG *)opt[1]; }
        FreeArgs(rd);
    }
    geigerexit_spin((ULONG)(ms * TICKS_PER_SECOND / 1000L));
    Printf((STRPTR)"geigerexit: calling Exit(%ld)\n", code);
    Exit(code);
    return(0);                          /* not reached */
}

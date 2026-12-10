/*
 * geigerwide, a program with 640 functions that all take time.
 *
 *      geigerwide [ROUNDS=n]
 *
 * Geiger's tables on the Amiga have 512 rows; the 512th and later names are
 * counted as "(other)".  Before that was fixed, one name too many recursed
 * without end and Geiger crashed.  Run "Geiger TOP=5 geigerwide": the table
 * must end with an (other) row, and Geiger must return.
 *
 * SPDX-License-Identifier: MIT
 */

#include <exec/types.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

static volatile ULONG sink;

#define FN(n) VOID f##n(VOID); __attribute__((noinline)) VOID f##n(VOID) \
    { ULONG i; for (i = 0UL; i < 200UL; i++) { sink += i ^ (n); } }
#define FN10(n) FN(n##0) FN(n##1) FN(n##2) FN(n##3) FN(n##4) \
                FN(n##5) FN(n##6) FN(n##7) FN(n##8) FN(n##9)
#define FN100(n) FN10(n##0) FN10(n##1) FN10(n##2) FN10(n##3) FN10(n##4) \
                 FN10(n##5) FN10(n##6) FN10(n##7) FN10(n##8) FN10(n##9)
FN100(1) FN100(2) FN100(3) FN100(4) FN100(5) FN100(6)
FN10(70) FN10(71) FN10(72) FN10(73)

#define P(n) f##n,
#define P10(n) P(n##0) P(n##1) P(n##2) P(n##3) P(n##4) P(n##5) P(n##6) P(n##7) P(n##8) P(n##9)
#define P100(n) P10(n##0) P10(n##1) P10(n##2) P10(n##3) P10(n##4) \
                P10(n##5) P10(n##6) P10(n##7) P10(n##8) P10(n##9)
static VOID (*const fns[])(VOID) = {
    P100(1) P100(2) P100(3) P100(4) P100(5) P100(6)
    P10(70) P10(71) P10(72) P10(73)
};

int main(void)
{
LONG           opt[1] = { 0 };
struct RDArgs *rd = ReadArgs((STRPTR)"ROUNDS/K/N", opt, NULL);
ULONG          rounds = 400UL, r, k;

    if (rd == NULL)
    {
        PrintFault(IoErr(), (STRPTR)"geigerwide");
        return(RETURN_ERROR);
    }
    if (opt[0] != 0L && *(LONG *)opt[0] > 0L && *(LONG *)opt[0] <= 1000000L)
    {
        rounds = (ULONG)*(LONG *)opt[0];
    }
    for (r = 0UL; r < rounds; r++)
    {
        if ((SetSignal(0UL, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) != 0UL)
        {
            break;
        }
        for (k = 0UL; k < sizeof(fns) / sizeof(fns[0]); k++)
        {
            fns[k]();
        }
    }
    FreeArgs(rd);
    Printf((STRPTR)"geigerwide: %lu functions, %lu rounds\n",
           (ULONG)(sizeof(fns) / sizeof(fns[0])), r);
    return(RETURN_OK);
}

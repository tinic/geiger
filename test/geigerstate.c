/*
 * geigerstate, what Geiger must leave behind as it found it.
 *
 *      geigerstate
 *
 * Prints, as key=value lines, the machine state a profiler touches: the
 * level-4 interrupt vector (through the VBR on a 68010 and up), INTENA's
 * audio bits, which audio channels audio.device can still allocate, the
 * interrupt server chain lengths Geiger adds to, and free memory.  Run it
 * before and after Geiger: every line except the memory must be identical,
 * and the memory must come back.
 *
 * SPDX-License-Identifier: MIT
 */

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/interrupts.h>
#include <devices/audio.h>
#include <hardware/intbits.h>
#include <dos/dos.h>

#include <proto/exec.h>
#include <proto/dos.h>

/* MOVEC VBR,D0 then RTE, hand-encoded so this assembles for the 68000 too;
   only called when AttnFlags says there is a VBR. */
static const UWORD read_vbr_code[] = { 0x4e7a, 0x0801, 0x4e73 };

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

int main(void)
{
struct ExecBase   *eb = (struct ExecBase *)SysBase;
ULONG              vbr = 0UL, vec, mem;
UWORD              intena;
struct MsgPort    *port;
struct IOAudio    *io;
UBYTE              chans[4] = { 1, 2, 4, 8 };
ULONG              i, free_mask = 0UL, vbl;

    if ((eb->AttnFlags & AFF_68010) != 0)
    {
        vbr = Supervisor((ULONG (*)(void))read_vbr_code);
    }
    vec    = *(volatile ULONG *)(vbr + 0x70UL);         /* level 4 autovector */
    intena = *(volatile UWORD *)0xdff01cUL;             /* INTENAR */

    /* Which channels can be had, one at a time, at the lowest precedence:
       a channel Geiger forgot to free would show here as taken. */
    port = CreateMsgPort();
    io = (port != NULL)
        ? (struct IOAudio *)CreateIORequest(port, sizeof(struct IOAudio)) : NULL;
    if (io != NULL)
    {
        for (i = 0UL; i < 4UL; i++)
        {
            io->ioa_Request.io_Message.mn_Node.ln_Pri = -128;
            io->ioa_Data   = &chans[i];
            io->ioa_Length = 1UL;
            io->ioa_AllocKey = 0;
            if (OpenDevice((STRPTR)AUDIONAME, 0UL, (struct IORequest *)io, 0UL) == 0)
            {
                if (io->ioa_Request.io_Unit != NULL)
                {
                    free_mask |= 1UL << i;
                }
                CloseDevice((struct IORequest *)io);
            }
        }
        DeleteIORequest((struct IORequest *)io);
    }
    if (port != NULL)
    {
        DeleteMsgPort(port);
    }

    Forbid();
    vbl = list_length((struct List *)eb->IntVects[INTB_VERTB].iv_Data);
    Permit();

    mem = AvailMem(MEMF_ANY);

    Printf((STRPTR)"level4_vector=$%08lx\n", vec);
    Printf((STRPTR)"intena_audio=$%lx\n", (ULONG)(intena & (INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3)));
    Printf((STRPTR)"audio_free=$%lx\n", free_mask);
    Printf((STRPTR)"vblank_servers=%lu\n", vbl);
    Printf((STRPTR)"avail=%lu\n", mem);
    return(0);
}

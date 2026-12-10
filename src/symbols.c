/*
 * Geiger, function names from an executable's own symbol hunks, on the Amiga.
 *
 * The host report names functions from the link map and the object files,
 * which is the complete answer.  This is the answer available at the machine
 * with nothing else: the names the linker wrote into HUNK_SYMBOL.  GNU ld for
 * AmigaOS writes the global symbols there and drops file-static ones, so a
 * sample in a static function lands on the global before it.  The report says
 * "nearest symbol" for that reason, and geiger-report on the host is the tool
 * when that matters.
 *
 * SPDX-License-Identifier: MIT
 */

#include "symbols.h"

#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/doshunks.h>

#include <proto/exec.h>
#include <proto/dos.h>

#include <string.h>

struct Sym
{
    ULONG       s_Hunk;
    ULONG       s_Off;
    const char *s_Name;
};

static UBYTE      *sym_file;            /* the whole executable, names point in */
static ULONG       sym_filesize;
static struct Sym *sym_tab;
static ULONG       sym_n;
static ULONG       sym_max;
static const char *sym_err = "";

const char *sym_error(VOID) { return(sym_err); }
ULONG       sym_count(VOID) { return(sym_n); }

VOID sym_free(VOID)
{
    if (sym_tab != NULL)
    {
        FreeVec(sym_tab);
        sym_tab = NULL;
    }
    if (sym_file != NULL)
    {
        FreeVec(sym_file);
        sym_file = NULL;
    }
    sym_n = sym_max = sym_filesize = 0UL;
}

/* A bounded reader over the file image.  Every read is checked, so a damaged
   or truncated file ends the parse instead of reading past the buffer. */
static ULONG sym_pos;

static BOOL rd(ULONG *v)
{
    if (sym_pos + 4UL > sym_filesize)
    {
        return(FALSE);
    }
    *v = ((ULONG)sym_file[sym_pos] << 24) | ((ULONG)sym_file[sym_pos + 1] << 16) |
         ((ULONG)sym_file[sym_pos + 2] << 8) | (ULONG)sym_file[sym_pos + 3];
    sym_pos += 4UL;
    return(TRUE);
}

static BOOL skip_longs(ULONG n)
{
    if (n > (sym_filesize - sym_pos) / 4UL)
    {
        return(FALSE);
    }
    sym_pos += n * 4UL;
    return(TRUE);
}

/* HUNK_RELOC32SHORT and HUNK_DREL32: words, a zero count ends, padded to a
   longword at the end. */
static BOOL skip_short_relocs(VOID)
{
    for (;;)
    {
    ULONG n;

        if (sym_pos + 2UL > sym_filesize) { return(FALSE); }
        n = ((ULONG)sym_file[sym_pos] << 8) | (ULONG)sym_file[sym_pos + 1];
        sym_pos += 2UL;
        if (n == 0UL)
        {
            break;
        }
        if ((n + 1UL) * 2UL > sym_filesize - sym_pos) { return(FALSE); }
        sym_pos += (n + 1UL) * 2UL;     /* the hunk number, then the offsets */
    }
    sym_pos = (sym_pos + 3UL) & ~3UL;
    return((BOOL)(sym_pos <= sym_filesize));
}

static BOOL skip_relocs(VOID)
{
    for (;;)
    {
    ULONG n, h;

        if (!rd(&n)) { return(FALSE); }
        if (n == 0UL) { return(TRUE); }
        if (!rd(&h) || !skip_longs(n)) { return(FALSE); }
    }
}

static BOOL add_sym(ULONG hunk, ULONG off, const char *name)
{
    if (sym_n >= sym_max)
    {
    ULONG       nmax = sym_max ? sym_max * 2UL : 256UL;
    struct Sym *t    = (struct Sym *)AllocVec(nmax * (ULONG)sizeof(struct Sym), MEMF_ANY);

        if (t == NULL)
        {
            return(FALSE);
        }
        if (sym_tab != NULL)
        {
            CopyMem(sym_tab, t, sym_n * (ULONG)sizeof(struct Sym));
            FreeVec(sym_tab);
        }
        sym_tab = t;
        sym_max = nmax;
    }
    sym_tab[sym_n].s_Hunk = hunk;
    sym_tab[sym_n].s_Off  = off;
    sym_tab[sym_n].s_Name = name;
    sym_n++;
    return(TRUE);
}

/* HUNK_SYMBOL: { namelongs, name, value } until a zero.  The name is not
   terminated in the file; the last byte of the value of the PREVIOUS entry is
   not ours to overwrite, so each name is terminated by moving it one byte
   down into its own length field's space.  That keeps every name inside the
   buffer with no second allocation per symbol. */
static BOOL read_symbols(ULONG hunk, BOOL code)
{
    for (;;)
    {
    ULONG n, val, at;
    char *name;

        if (!rd(&n)) { return(FALSE); }
        n &= 0x00FFFFFFUL;
        if (n == 0UL) { return(TRUE); }
        at = sym_pos;
        if (!skip_longs(n) || !rd(&val)) { return(FALSE); }

        /* The length field is the four bytes before `at`; the name moves
           into them and the NUL lands where its last characters were. */
        name = (char *)&sym_file[at - 4UL];
        memmove(name, &sym_file[at], n * 4UL);
        name[n * 4UL] = '\0';

        if (code && name[0] != '\0' && !add_sym(hunk, val, name))
        {
            sym_err = "no memory for the symbol table";
            return(FALSE);
        }
    }
}

static int cmp_sym(const struct Sym *a, const struct Sym *b)
{
    if (a->s_Hunk != b->s_Hunk) { return(a->s_Hunk < b->s_Hunk ? -1 : 1); }
    if (a->s_Off  != b->s_Off)  { return(a->s_Off  < b->s_Off  ? -1 : 1); }
    return(0);
}

/* Shell sort: no recursion on a 4 KB Shell stack, and a few thousand symbols
   sort in well under a second on a 68000. */
static VOID sort_syms(VOID)
{
ULONG gap, i, j;

    for (gap = sym_n / 2UL; gap > 0UL; gap /= 2UL)
    {
        for (i = gap; i < sym_n; i++)
        {
        struct Sym t = sym_tab[i];

            for (j = i; j >= gap && cmp_sym(&sym_tab[j - gap], &t) > 0; j -= gap)
            {
                sym_tab[j] = sym_tab[j - gap];
            }
            sym_tab[j] = t;
        }
    }
}

BOOL sym_load(const char *path, const ULONG *sizes, ULONG nhunks)
{
BPTR  fh;
LONG  len;
ULONG v, first, last, nfile, hunk = 0UL, i;
BOOL  code = FALSE;

    sym_free();
    sym_err = "";

    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (fh == (BPTR)0)
    {
        sym_err = "cannot open the program file";
        return(FALSE);
    }
    (VOID)Seek(fh, 0L, OFFSET_END);
    len = Seek(fh, 0L, OFFSET_BEGINNING);
    if (len <= 0L || (sym_file = (UBYTE *)AllocVec((ULONG)len, MEMF_ANY)) == NULL)
    {
        Close(fh);
        sym_err = (len <= 0L) ? "cannot read the program file"
                              : "no memory to read the program file";
        return(FALSE);
    }
    sym_filesize = (ULONG)len;
    if (Read(fh, sym_file, len) != len)
    {
        Close(fh);
        sym_free();
        sym_err = "cannot read the program file";
        return(FALSE);
    }
    Close(fh);
    sym_pos = 0UL;

    /* HUNK_HEADER: no resident library names, then the hunk table. */
    if (!rd(&v) || v != HUNK_HEADER || !rd(&v) || v != 0UL ||
        !rd(&v) || !rd(&first) || !rd(&last) || last < first)
    {
        sym_free();
        sym_err = "not an executable";
        return(FALSE);
    }

    nfile = last - first + 1UL;
    if (nfile != nhunks)
    {
        sym_free();
        sym_err = "the file has a different number of hunks from the program that ran";
        return(FALSE);
    }
    for (i = 0UL; i < nfile; i++)
    {
        if (!rd(&v)) { sym_free(); sym_err = "truncated hunk table"; return(FALSE); }
        if ((v & 0xC0000000UL) == 0xC0000000UL && !rd(&v))
        {
            sym_free();
            sym_err = "truncated hunk table";
            return(FALSE);
        }
        if ((v & 0x3FFFFFFFUL) * 4UL != sizes[i])
        {
            sym_free();
            sym_err = "the file is a different build from the program that ran";
            return(FALSE);
        }
    }

    while (hunk < nfile && rd(&v))
    {
        switch (v & 0x3FFFFFFFUL)
        {
        case HUNK_CODE:
        case HUNK_DATA:
            code = (BOOL)((v & 0x3FFFFFFFUL) == HUNK_CODE);
            if (!rd(&v) || !skip_longs(v & 0x3FFFFFFFUL)) { goto bad; }
            break;
        case HUNK_BSS:
            code = FALSE;
            if (!rd(&v)) { goto bad; }
            break;
        case HUNK_RELOC32:
        case HUNK_RELOC16:
        case HUNK_RELOC8:
            if (!skip_relocs()) { goto bad; }
            break;
        case HUNK_RELOC32SHORT:
        case HUNK_DREL32:
            if (!skip_short_relocs()) { goto bad; }
            break;
        case HUNK_SYMBOL:
            if (!read_symbols(hunk, code)) { goto bad; }
            break;
        case HUNK_DEBUG:
        case HUNK_NAME:
            if (!rd(&v) || !skip_longs(v)) { goto bad; }
            break;
        case HUNK_END:
            hunk++;
            break;
        default:
            /* Anything else in an executable is unusual enough that guessing
               its length would be worse than stopping with what we have. */
            hunk = nfile;
            break;
        }
    }

    if (sym_n == 0UL)
    {
        sym_free();
        sym_err = "the program carries no symbols (stripped)";
        return(FALSE);
    }
    sort_syms();
    return(TRUE);

bad:
    if (sym_err[0] == '\0')
    {
        sym_err = "the hunk structure is damaged";
    }
    if (sym_n == 0UL)
    {
        sym_free();
        return(FALSE);
    }
    sort_syms();
    return(TRUE);
}

const char *sym_find(ULONG hunk, ULONG off)
{
LONG lo = 0L, hi = (LONG)sym_n - 1L, mid;
const struct Sym *best = NULL;

    while (lo <= hi)
    {
        mid = (lo + hi) / 2L;
        if (sym_tab[mid].s_Hunk < hunk ||
            (sym_tab[mid].s_Hunk == hunk && sym_tab[mid].s_Off <= off))
        {
            if (sym_tab[mid].s_Hunk == hunk)
            {
                best = &sym_tab[mid];
            }
            lo = mid + 1L;
        }
        else
        {
            hi = mid - 1L;
        }
    }
    return(best != NULL ? best->s_Name : NULL);
}

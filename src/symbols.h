/*
 * Geiger, function names from an executable's own symbol hunks, on the Amiga.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef GEIGER_SYMBOLS_H
#define GEIGER_SYMBOLS_H

#include <exec/types.h>

/*
 * Read the HUNK_SYMBOL tables of the executable at `path`.  `sizes` holds the
 * byte size of each hunk that was actually loaded, `nhunks` of them: a file
 * whose hunk table disagrees is a different build from the one that ran, and
 * is refused rather than used to name its neighbour's functions.  FALSE when
 * the file cannot be read, is not an executable, does not match, or has no
 * symbols; sym_error() says which.
 */
BOOL        sym_load(const char *path, const ULONG *sizes, ULONG nhunks);

/* The symbol at or below `off` in hunk `hunk`, or NULL. */
const char *sym_find(ULONG hunk, ULONG off);

/* Symbols read, for the report. */
ULONG       sym_count(VOID);

const char *sym_error(VOID);

VOID        sym_free(VOID);

#endif

// gc.h - garbage collection of unreachable objects (mark and sweep).
#ifndef MG_GC_H
#define MG_GC_H

#include "minigit.h"

typedef struct {
    int      kept;
    int      removed;       // (or would be removed, with dry_run)
    uint64_t bytes_freed;
    int      temp_files;    // leftover tmp_obj_* files from crashed writes
} GcReport;

// Mark: find everything reachable from branches, tags, HEAD, an in-progress
// merge and the index. Sweep: delete every other loose object.
// If the mark phase meets any missing or corrupt object it STOPS without
// deleting anything (an incomplete mark would delete live data).
// Caller must hold the repository lock. Returns 0 or -1.
int gc_run(int dry_run, FILE *out, GcReport *rep);

#endif

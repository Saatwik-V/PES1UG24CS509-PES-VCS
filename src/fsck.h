// fsck.h - verify the integrity of the repository.
#ifndef MG_FSCK_H
#define MG_FSCK_H

#include "minigit.h"

typedef struct {
    int objects;     // objects examined
    int errors;      // corrupt / missing / mistyped objects and bad refs
    int dangling;    // unreachable (harmless, collectable by gc)
} FsckReport;

// Checks, in order:
//   1. every object file hashes to its own name and has a valid header;
//   2. every tree/commit parses, and everything it points to exists with the right type;
//   3. every branch, tag and HEAD points at a commit; the index parses;
//   4. which objects nothing points to ("dangling").
// Findings are printed to `out`. Returns 0 if there are no errors, else 1.
int fsck_run(FILE *out, FsckReport *rep);

#endif

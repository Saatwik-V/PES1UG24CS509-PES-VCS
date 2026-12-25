// reach.h - which objects are *reachable* (used by gc and fsck).
//
// An object is reachable if you can get to it by starting at a "root" and
// repeatedly following links: commit -> tree, commit -> parent commits,
// tree -> child trees and blobs. Roots are: every branch, every tag, HEAD,
// MERGE_HEAD (a merge in progress) and every blob named in the index (staged
// but not yet committed). Everything else is garbage.
#ifndef MG_REACH_H
#define MG_REACH_H

#include "minigit.h"
#include "util.h"

// Mark all reachable objects in `set` (value = object type + 1). Problems met
// while walking (missing / corrupt objects) are counted in *problems and
// described on stderr when `verbose` is set. Returns 0, or -1 if the roots themselves cannot be read
// (e.g. malformed HEAD).
int reach_collect(IdMap *set, int *problems, int verbose);

#endif

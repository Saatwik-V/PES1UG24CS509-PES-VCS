// history.h - walking the commit graph (a DAG): log order, ancestry, merge base.
#ifndef MG_HISTORY_H
#define MG_HISTORY_H

#include "commit.h"
#include "util.h"

// Add `tips` and every commit reachable from them to `set` (value = 1).
// Returns 0, or -1 if a commit is missing/corrupt (message printed).
int history_ancestors(const ObjectID *tips, int ntips, IdMap *set);

// Is `maybe_ancestor` reachable from `descendant` (a commit counts as its own
// ancestor)?  1 yes, 0 no, -1 error.
int history_is_ancestor(const ObjectID *maybe_ancestor, const ObjectID *descendant);

// Best common ancestor of two commits: a common ancestor that is not itself an
// ancestor of another common ancestor. Returns 1 and sets *out, 0 if the
// histories are unrelated, -1 on error. (If several "best" ancestors exist - a
// criss-cross merge - the one with the newest timestamp is returned.)
int history_merge_base(const ObjectID *a, const ObjectID *b, ObjectID *out);

typedef struct {
    ObjectID id;
    Commit   commit;
} LogEntry;

// All commits reachable from the tips, ordered newest first but never listing a
// commit before any of its children (topological, ties broken by timestamp).
int history_log_order(const ObjectID *tips, int ntips, LogEntry **out, int *n_out);
void history_log_free(LogEntry *entries, int n);

#endif

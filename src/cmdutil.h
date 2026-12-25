// cmdutil.h - helpers shared by the command implementations (cmd_*.c).
#ifndef MG_CMDUTIL_H
#define MG_CMDUTIL_H

#include "minigit.h"
#include "commit.h"
#include "index.h"
#include "workdir.h"

// Print "usage: minigit <usage>" and return 2.
int usage_error(const char *usage);
// 7-hex-digit abbreviation (out needs 8 bytes).
void short_hex(const ObjectID *id, char out[8]);
// First line of a commit message; caller frees.
char *subject_of(const Commit *c);
// Flattened tree of HEAD (empty when there are no commits). *has_head tells which.
int load_head_snapshot(Index *out, ObjectID *head_id, int *has_head);
int snapshot_of_commit(const ObjectID *commit_id, Index *out);

// State of an unfinished merge (see cmd_merge.c): MERGE_HEAD exists while one
// is in progress; MERGE_CONFLICTS lists paths the user still has to resolve.
int  merge_in_progress(void);
int  read_conflicts(PathList *l);
int  write_conflicts(const PathList *l);
void conflicts_remove(PathList *l, const char *path);
void clear_merge_state(void);

#endif

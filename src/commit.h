// commit.h - commit objects and history helpers.
//
// A commit is a text object:
//
//     tree <64-hex id of the root tree>
//     parent <64-hex id>            (zero, one, or - for merges - two lines)
//     author <Name <email>> <unix-seconds> +0000
//     committer <same>
//     <blank line>
//     <message, ending in a newline>
//
// This is byte-for-byte the shape Git uses, so with identical inputs minigit
// and `git --object-format=sha256` produce the same commit id (tested).
#ifndef MG_COMMIT_H
#define MG_COMMIT_H

#include "minigit.h"
#include "index.h"

#define MAX_PARENTS 8

typedef struct {
    ObjectID tree;
    ObjectID parents[MAX_PARENTS];
    int      nparents;
    char     author[256];     // "Name <email>"
    uint64_t timestamp;       // unix seconds (always written with +0000)
    char    *message;         // heap; ends with '\n'
} Commit;

void commit_free(Commit *c);
// Strict, length-bounded parser (never reads past len; data need not be NUL-terminated).
int  commit_parse(const void *data, size_t len, Commit *out);
// Caller frees *data_out. Fails if author/message contain characters that would
// corrupt the format.
int  commit_serialize(const Commit *c, void **data_out, size_t *len_out);
// Read + verify + parse a commit object. 0 or -1 (no message printed).
int  commit_read(const ObjectID *id, Commit *out);

// Author string from MINIGIT_AUTHOR (or the default); time from MINIGIT_DATE
// (unix seconds) or the clock.
const char *mg_author(void);
uint64_t    mg_now(void);

// Write a commit object for `tree` with the given parents. The message is
// normalised to end with exactly one newline; empty messages are rejected.
int commit_write(const ObjectID *tree, const ObjectID *parents, int nparents,
                 const char *message, ObjectID *id_out);

// Commit the given index on top of HEAD (plus `extra_parent` if non-NULL, for
// merges), then advance the current branch. 0 or -1.
int commit_create(const Index *ix, const char *message, const ObjectID *extra_parent, ObjectID *id_out);

// Strip trailing whitespace and add one newline. Returns a malloc'ed string.
char *commit_normalize_message(const char *msg);

#endif

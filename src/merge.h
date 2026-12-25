// merge.h - three-way merge of text and of whole trees.
#ifndef MG_MERGE_H
#define MG_MERGE_H

#include "minigit.h"
#include "index.h"
#include "util.h"

// Merge two versions of a text file that both descend from `base`.
// Appends the merged text to `out`; conflicting regions are wrapped in
//   <<<<<<< label_ours / ours lines / ======= / theirs lines / >>>>>>> label_theirs
// Returns the number of conflicting regions (0 = clean merge).
int merge3_text(const char *base, size_t blen, const char *ours, size_t olen,
                const char *theirs, size_t tlen,
                const char *label_ours, const char *label_theirs, Buf *out);

typedef struct {
    char    *path;
    char    *kind;      // "content", "binary", "modify/delete", "mode", "symlink"
    char    *data;      // what to leave in the working file
    size_t   len;
    uint32_t mode;      // mode for that working file
} MergeConflict;

typedef struct {
    Index          result;      // entries to stage: clean results, and "ours" for conflicted paths
    MergeConflict *conflicts;
    int            nconflicts;
} MergeResult;

void merge_result_free(MergeResult *r);

// Three-way merge of snapshots. Writes merged blobs to the object store.
// 0 on success (check r->nconflicts), -1 on error.
int merge_trees(const Index *base, const Index *ours, const Index *theirs,
                const char *label_ours, const char *label_theirs, MergeResult *r);

#endif

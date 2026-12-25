// index.h - the staging area ("index").
//
// The index is a plain-text file (.minigit/index), one line per tracked file,
// sorted by path:
//
//   <mode, octal> <sha-256 hex of the blob> <mtime seconds> <size> <path>\n
//
// It is the *proposed next commit*: `add` copies working-tree state into it,
// `commit` turns it into a tree. The same in-memory type is also used as a
// "flat snapshot" of any tree (see tree_flatten), which keeps checkout, diff
// and merge simple: every one of them just compares two sorted lists of paths.
#ifndef MG_INDEX_H
#define MG_INDEX_H

#include "minigit.h"

typedef struct {
    uint32_t mode;        // MODE_FILE, MODE_EXEC or MODE_SYMLINK
    ObjectID hash;        // blob id
    uint64_t mtime_sec;   // working-file mtime when staged (0 for tree snapshots)
    uint64_t size;        // working-file size when staged  (0 for tree snapshots)
    char    *path;        // relative to repo root, '/' separated, heap allocated
} IndexEntry;

typedef struct {
    IndexEntry *entries;  // invariant: sorted by strcmp(path), no duplicates
    int count;
    int cap;
} Index;

void index_init(Index *ix);
void index_free(Index *ix);
void index_copy(Index *dst, const Index *src);

// Parse index text. Strict: any malformed line, bad mode/hash/path, unsorted or
// duplicate path, or a file/directory clash (a and a/b) is an error and *out is
// left empty. On error a message is written into err (if non-NULL).
int index_parse(const char *text, size_t len, Index *out, char *err, size_t errsz);
void index_serialize(const Index *ix, char **text_out, size_t *len_out);

// Load .minigit/index. A missing file is an empty index. 0 or -1 (message printed).
int index_load(Index *ix);
// Atomically save (temp file + fsync + rename). 0 or -1.
int index_save(const Index *ix);

// Lookup (binary search). NULL if absent.
IndexEntry *index_find(const Index *ix, const char *path);
// Insert or replace (copies e->path). Also removes entries that would clash:
// a file replacing a directory of tracked files, or vice versa.
void index_set(Index *ix, const IndexEntry *e);
// Append without searching or clash checks. The caller guarantees that e->path
// sorts after every existing entry; ownership of e->path moves to the index.
void index_append_owned(Index *ix, IndexEntry *e);
// If some tracked path is both a file and a directory (a and a/b), return one
// of the offending paths (the deeper one); otherwise NULL.
const char *index_find_clash(const Index *ix);
// Remove one path. Returns 0, or -1 if it was not there.
int index_remove(Index *ix, const char *path);
// Remove every entry under "dir/" (used for file-replaces-directory).
void index_remove_under(Index *ix, const char *dir);

// Stage one working-tree file or symlink: write its blob and set the entry.
// `path` must already be a normalised repo-relative path. 0 or -1 (message printed).
int index_stage_path(Index *ix, const char *path);

#endif

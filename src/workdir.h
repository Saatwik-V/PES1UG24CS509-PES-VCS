// workdir.h - everything that touches the working tree: scanning it,
// comparing it with the index, and rewriting it for checkout / merge / reset.
#ifndef MG_WORKDIR_H
#define MG_WORKDIR_H

#include "minigit.h"
#include "ignore.h"
#include "index.h"

typedef struct {
    char **paths;
    int count;
    int cap;
} PathList;

void pathlist_free(PathList *l);
void pathlist_add(PathList *l, const char *path);   // copies
void pathlist_sort(PathList *l);

// List every regular file and symlink below the repository root (sorted,
// repo-relative), skipping .minigit and ignored paths. Directories that are
// symlinks are not followed. Returns 0 or -1.
int workdir_scan(const IgnoreList *ign, PathList *out);
// Same but only below `dir` (repo-relative, no trailing slash).
int workdir_scan_dir(const IgnoreList *ign, const char *dir, PathList *out);

typedef enum { WD_CLEAN, WD_MISSING, WD_CHANGED } WdState;
// Compare the working-tree file at e->path with an index entry (content, type
// and executable bit). Uses size/mtime only to *skip* hashing when they differ.
WdState workdir_state(const IndexEntry *e);

// Hash the working file/symlink at `path` as it would be staged. Returns 0 and
// the blob id + mode, or -1 if it cannot be read as a file/symlink.
int workdir_hash(const char *path, ObjectID *id_out, uint32_t *mode_out);

// Write the blob `id` to `path` with the given mode (file, exec or symlink),
// creating parent directories. Replaces an existing file/symlink.
int workdir_write_blob(const char *path, const ObjectID *id, uint32_t mode);

// ── status ──
typedef struct {
    char *path;
    char  code;      // 'A' added, 'M' modified, 'D' deleted
} StatusItem;

typedef struct {
    StatusItem *staged;    int nstaged;     // HEAD vs index
    StatusItem *unstaged;  int nunstaged;   // index vs working tree
    PathList    untracked;                  // working tree files not in index
} Status;

void status_free(Status *s);
// Compute the three-way status. `head` is the flattened HEAD tree (may be empty).
int status_compute(const Index *head, const Index *ix, const IgnoreList *ign, Status *out);

// ── switching the working tree to another snapshot ──
// Move working tree + index from the state described by `from` (normally the
// HEAD tree) to the snapshot `to`.
//   force == 0: refuse (return -1, listing offenders) if any file that the
//               switch would touch has local changes or an untracked file in
//               the way. Nothing is modified in that case.
//   force == 1: overwrite everything tracked so it matches `to` (reset --hard).
// Untracked files are never deleted. The index is updated and saved.
int workdir_switch(const Index *from, const Index *to, int force);

#endif

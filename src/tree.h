// tree.h - tree objects (directory snapshots).
//
// Binary format of one entry (entries are concatenated, no separators):
//     "<mode in octal> <name>\0<32 raw bytes of the child's SHA-256>"
// Sorted in Git's order: by name, comparing a directory as if its name ended
// in '/'. This makes a tree's bytes (and so its hash) independent of the order
// in which entries were added.
#ifndef MG_TREE_H
#define MG_TREE_H

#include "minigit.h"
#include "index.h"

typedef struct {
    uint32_t mode;     // MODE_FILE, MODE_EXEC, MODE_SYMLINK or MODE_DIR
    ObjectID hash;     // blob or subtree id
    char    *name;     // single path component, heap allocated
} TreeEntry;

typedef struct {
    TreeEntry *entries;
    int count;
    int cap;
} Tree;

void tree_init(Tree *t);
void tree_free(Tree *t);
// Append an entry (copies name). Caller keeps responsibility for validity;
// tree_serialize re-checks.
void tree_add(Tree *t, uint32_t mode, const ObjectID *hash, const char *name);

// Strict parser: rejects bad modes, empty/invalid names (containing '/', "." or
// "..", ".minigit"), truncated hashes, unsorted or duplicate names. 0 or -1.
int tree_parse(const void *data, size_t len, Tree *out);
// Sorts a copy into Git order and emits bytes. Caller frees *data_out. 0 or -1
// (-1 on an invalid name or mode).
int tree_serialize(const Tree *t, void **data_out, size_t *len_out);

// Compare two names in tree order (directories compare as if followed by '/').
int tree_name_cmp(const char *a, int a_is_dir, const char *b, int b_is_dir);

// Build (and store) the tree hierarchy for an index; returns the root tree id.
// Subdirectories become their own tree objects.
int tree_from_index(const Index *ix, ObjectID *root_out);

// Expand a tree recursively into a flat, sorted list of files (blobs and
// symlinks) with full paths. Returns 0 or -1.
int tree_flatten(const ObjectID *root, Index *out);

#endif

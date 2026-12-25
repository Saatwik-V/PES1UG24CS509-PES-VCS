// refs.h - references: HEAD, branches, tags, and revision names.
//
// A *ref* is a tiny file holding a commit id (64 hex chars + newline):
//     .minigit/refs/heads/<branch>      a branch
//     .minigit/refs/tags/<tag>          a (lightweight) tag
// .minigit/HEAD is either "ref: refs/heads/<branch>" (HEAD follows a branch,
// the normal state) or a bare commit id ("detached HEAD").
#ifndef MG_REFS_H
#define MG_REFS_H

#include "minigit.h"

typedef struct {
    char    *name;     // short name, e.g. "main" or "feature/x"
    ObjectID id;
} RefItem;

typedef struct {
    RefItem *items;    // sorted by name
    int count;
} RefList;

// Is `name` acceptable as a branch/tag name? (rules follow git check-ref-format)
int ref_name_valid(const char *name);

// refpath is relative to .minigit, e.g. "refs/heads/main".
// ref_read: 0 ok, -1 does not exist, -2 exists but malformed.
int ref_read(const char *refpath, ObjectID *id);
int ref_write(const char *refpath, const ObjectID *id);
int ref_delete(const char *refpath);

// kind_dir is REFS_DIR or TAGS_DIR. Returns 0 or -1.
int ref_list(const char *kind_dir, RefList *out);
void ref_list_free(RefList *l);

// ── HEAD ──
// If HEAD follows a branch, *branch_out is that branch name (malloc'ed);
// when detached it is set to NULL. Returns 0 or -1 (unreadable/malformed HEAD).
int head_branch(char **branch_out);
// Commit HEAD resolves to. -1 if the branch has no commits yet (or on error).
int head_read(ObjectID *id_out);
// Move the current branch (or a detached HEAD) to `id`. 0 or -1.
int head_update(const ObjectID *id);
int head_set_branch(const char *name);       // HEAD -> branch (must be valid)
int head_set_detached(const ObjectID *id);

// ── revisions ──
// Resolve a user-supplied name to an object id:
//   HEAD | <branch> | <tag> | <full 64-hex id> | <unique hex prefix, >= 4 chars>
// optionally followed by any number of  ~N  ~  ^  ^1  ^2  suffixes.
// rev_parse_commit additionally requires the result to be a commit.
// Return 0, or -1 with an error message printed.
int rev_parse(const char *spec, ObjectID *out);
int rev_parse_commit(const char *spec, ObjectID *out);

#endif

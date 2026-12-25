// diff.h - line-based diff (Myers' O(ND) algorithm) and unified-diff output.
#ifndef MG_DIFF_H
#define MG_DIFF_H

#include "minigit.h"
#include "index.h"
#include "util.h"

// A line is a slice of the original buffer INCLUDING its trailing '\n' (the
// last line of a file may lack one; "foo" and "foo\n" are different lines).
typedef struct {
    const char *p;
    size_t      len;
} Line;

typedef struct {
    Line *v;
    int   n;
} Lines;

void lines_split(const char *data, size_t len, Lines *out);
void lines_free(Lines *l);
int  line_eq(const Line *a, const Line *b);

typedef enum { OP_EQ, OP_DEL, OP_INS } OpKind;
typedef struct {
    OpKind kind;
    int a;       // index into the old lines (valid for EQ and DEL)
    int b;       // index into the new lines (valid for EQ and INS)
} DiffOp;

// Compute a minimal edit script turning `a` into `b`. *ops is malloc'ed.
// For pathological inputs (edit distance above an internal cap, to bound
// memory) the middle section falls back to "delete everything, insert
// everything", which is still a correct, if not minimal, script.
void diff_lines(const Lines *a, const Lines *b, DiffOp **ops, int *nops);

// A contiguous change: old lines [a_start, a_start+a_len) become new lines
// [b_start, b_start+b_len).  Used by the three-way merge.
typedef struct {
    int a_start, a_len;
    int b_start, b_len;
} DiffHunk;
void diff_hunks(const Lines *a, const Lines *b, DiffHunk **hunks, int *nhunks);

// Does the buffer look binary (NUL byte in the first 8000 bytes)?
int diff_is_binary(const char *data, size_t len);

// Append the hunks (starting at the first "@@") for old -> new text with
// `context` lines of context. Returns the number of hunks (0 = identical).
int diff_unified_hunks(const char *a, size_t alen, const char *b, size_t blen, int context, Buf *out);

// Where does a diff side get its file content from?
typedef enum { SIDE_OBJECTS, SIDE_WORKTREE } SideSource;

// Print a Git-style patch for every path that differs between two snapshots,
// in path order. Each snapshot is an Index; its content is read from the blob
// store or from the working tree (SideSource). Returns the number of files that
// differ, or -1 on error.
int diff_snapshots(const Index *old_snap, SideSource old_src,
                   const Index *new_snap, SideSource new_src, Buf *out);

#endif

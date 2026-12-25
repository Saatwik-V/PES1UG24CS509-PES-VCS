// cmd_diff.c - diff.
#include "commands.h"
#include "cmdutil.h"
#include "commit.h"
#include "diff.h"
#include "history.h"
#include "ignore.h"
#include "index.h"
#include "object.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"
#include "workdir.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ─── diff ────────────────────────────────────────────────────────────────────

// Snapshot of the working tree restricted to the paths the index tracks.
static void worktree_snapshot(const Index *ix, Index *out) {
    index_init(out);
    for (int i = 0; i < ix->count; i++) {
        IndexEntry e = ix->entries[i];
        uint32_t mode;
        if (workdir_hash(e.path, &e.hash, &mode) != 0) continue;     // missing: absent on that side
        e.mode = mode;
        e.path = xstrdup(ix->entries[i].path);
        index_append_owned(out, &e);
    }
}

int cmd_diff(int argc, char **argv) {
    const char *u = "diff [--cached] | diff <rev> <rev>";
    int cached = 0, nrev = 0;
    const char *revs[2];
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--cached") == 0 || strcmp(argv[i], "--staged") == 0) cached = 1;
        else if (argv[i][0] != '-' && nrev < 2) revs[nrev++] = argv[i];
        else return usage_error(u);
    }
    if ((nrev != 0 && nrev != 2) || (nrev == 2 && cached)) return usage_error(u);

    Buf out;
    buf_init(&out);
    int rc = 0;
    if (nrev == 2) {
        ObjectID a, b;
        Index sa, sb;
        if (rev_parse_commit(revs[0], &a) != 0 || rev_parse_commit(revs[1], &b) != 0) return 1;
        if (snapshot_of_commit(&a, &sa) != 0) return 1;
        if (snapshot_of_commit(&b, &sb) != 0) { index_free(&sa); return 1; }
        if (diff_snapshots(&sa, SIDE_OBJECTS, &sb, SIDE_OBJECTS, &out) < 0) rc = 1;
        index_free(&sa);
        index_free(&sb);
    } else {
        Index ix;
        if (index_load(&ix) != 0) return 1;
        if (cached) {
            Index head;
            int has_head;
            if (load_head_snapshot(&head, NULL, &has_head) != 0) { index_free(&ix); return 1; }
            if (diff_snapshots(&head, SIDE_OBJECTS, &ix, SIDE_OBJECTS, &out) < 0) rc = 1;
            index_free(&head);
        } else {
            Index wt;
            worktree_snapshot(&ix, &wt);
            if (diff_snapshots(&ix, SIDE_OBJECTS, &wt, SIDE_WORKTREE, &out) < 0) rc = 1;
            index_free(&wt);
        }
        index_free(&ix);
    }
    if (out.len) fwrite(out.data, 1, out.len, stdout);
    buf_free(&out);
    return rc;
}


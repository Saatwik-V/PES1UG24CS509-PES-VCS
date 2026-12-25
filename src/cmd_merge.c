// cmd_merge.c - merge.
#include "commands.h"
#include "cmdutil.h"
#include "commit.h"
#include "history.h"
#include "ignore.h"
#include "index.h"
#include "merge.h"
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

// ─── merge ───────────────────────────────────────────────────────────────────

static int merge_abort(void) {
    if (repo_lock() != 0) return 1;
    if (!merge_in_progress()) return mg_err("no merge in progress");
    Index head;
    int has_head;
    if (load_head_snapshot(&head, NULL, &has_head) != 0) return 1;
    int rc = workdir_switch(&head, &head, 1);              // force: tracked files back to HEAD
    PathList conflicts;
    read_conflicts(&conflicts);
    for (int i = 0; i < conflicts.count; i++)               // files that only existed on their side
        if (!index_find(&head, conflicts.paths[i])) { unlink(conflicts.paths[i]); rmdir_empty_parents(conflicts.paths[i]); }
    pathlist_free(&conflicts);
    index_free(&head);
    if (rc != 0) return 1;
    clear_merge_state();
    printf("Merge aborted; working tree restored to HEAD.\n");
    return 0;
}

int cmd_merge(int argc, char **argv) {
    const char *u = "merge <rev> | merge --abort";
    if (argc == 1 && strcmp(argv[0], "--abort") == 0) return merge_abort();
    if (argc != 1 || argv[0][0] == '-') return usage_error(u);
    const char *spec = argv[0];
    if (repo_lock() != 0) return 1;
    if (merge_in_progress()) return mg_err("a merge is already in progress: finish it with 'minigit commit' or 'minigit merge --abort'");

    ObjectID theirs_id;
    if (rev_parse_commit(spec, &theirs_id) != 0) return 1;

    Index ours;
    ObjectID ours_id;
    int has_head;
    if (load_head_snapshot(&ours, &ours_id, &has_head) != 0) return 1;
    int rc = 1;
    Index theirs, base, cur;
    index_init(&theirs); index_init(&base); index_init(&cur);
    char sh_t[8], sh_o[8];
    short_hex(&theirs_id, sh_t);

    // The working tree must be clean: merge rewrites files and we never want to lose edits.
    if (index_load(&cur) != 0) goto out;
    {
        IgnoreList ign;
        ignore_load(&ign);
        Status st;
        if (status_compute(&ours, &cur, &ign, &st) != 0) { ignore_free(&ign); goto out; }
        int dirty = st.nstaged || st.nunstaged;
        status_free(&st);
        ignore_free(&ign);
        if (dirty) { mg_err("you have uncommitted changes; commit or discard them before merging"); goto out; }
    }
    if (snapshot_of_commit(&theirs_id, &theirs) != 0) goto out;

    if (!has_head) {                                          // unborn branch: adopt their history
        if (workdir_switch(&ours, &theirs, 0) != 0 || head_update(&theirs_id) != 0) goto out;
        printf("Fast-forward to %s\n", sh_t);
        rc = 0;
        goto out;
    }
    short_hex(&ours_id, sh_o);
    if (history_is_ancestor(&theirs_id, &ours_id) == 1) { printf("Already up to date.\n"); rc = 0; goto out; }

    if (history_is_ancestor(&ours_id, &theirs_id) == 1) {     // fast-forward: just move the branch
        if (workdir_switch(&ours, &theirs, 0) != 0) goto out;
        if (head_update(&theirs_id) != 0) goto out;
        printf("Updating %s..%s\nFast-forward\n", sh_o, sh_t);
        rc = 0;
        goto out;
    }

    // real three-way merge
    ObjectID base_id;
    int hb = history_merge_base(&ours_id, &theirs_id, &base_id);
    if (hb < 0) goto out;
    if (hb == 0) { mg_err("refusing to merge unrelated histories (no common ancestor)"); goto out; }
    if (snapshot_of_commit(&base_id, &base) != 0) goto out;

    MergeResult mr;
    if (merge_trees(&base, &ours, &theirs, "HEAD", spec, &mr) != 0) goto out;

    if (workdir_switch(&ours, &mr.result, 0) != 0) { merge_result_free(&mr); goto out; }
    // For conflicted paths, leave the conflict text in the working file.
    PathList conflict_paths = {0};
    for (int i = 0; i < mr.nconflicts; i++) {
        const MergeConflict *c = &mr.conflicts[i];
        if (mkdir_parents(c->path) != 0 ||
            write_file_atomic(c->path, c->data, c->len, c->mode == MODE_EXEC ? 0755 : 0644) != 0) {
            merge_result_free(&mr);
            pathlist_free(&conflict_paths);
            goto out;
        }
        pathlist_add(&conflict_paths, c->path);
        printf("CONFLICT (%s): Merge conflict in %s\n", c->kind, c->path);
    }

    char *is_branch_msg;
    {
        char refpath[512];
        ObjectID tmp;
        snprintf(refpath, sizeof refpath, "refs/heads/%s", spec);
        int is_branch = ref_name_valid(spec) && ref_read(refpath, &tmp) == 0;
        Buf m;
        buf_init(&m);
        buf_printf(&m, is_branch ? "Merge branch '%s'" : "Merge commit '%s'", spec);
        is_branch_msg = buf_detach(&m);
    }

    if (mr.nconflicts == 0) {
        Index now;
        ObjectID merged;
        if (index_load(&now) != 0 || commit_create(&now, is_branch_msg, &theirs_id, &merged) != 0) {
            index_free(&now);
            free(is_branch_msg);
            merge_result_free(&mr);
            pathlist_free(&conflict_paths);
            goto out;
        }
        index_free(&now);
        char sm[8];
        short_hex(&merged, sm);
        printf("Merge made by the three-way strategy: [%s] %s\n", sm, is_branch_msg);
        rc = 0;
    } else {
        // record the merge in progress; `commit` will finish it once every conflict is resolved
        if (ref_write("MERGE_HEAD", &theirs_id) == 0 && write_conflicts(&conflict_paths) == 0) {
            Buf m;
            buf_init(&m);
            buf_printf(&m, "%s\n", is_branch_msg);
            write_file_atomic(MERGE_MSG_FILE, m.data, m.len, 0644);
            buf_free(&m);
            printf("Automatic merge failed; fix the conflicts, 'minigit add' each file, then 'minigit commit'.\n"
                   "(Or give up with 'minigit merge --abort'.)\n");
        }
        rc = 1;
    }
    free(is_branch_msg);
    merge_result_free(&mr);
    pathlist_free(&conflict_paths);
out:
    index_free(&ours); index_free(&theirs); index_free(&base); index_free(&cur);
    return rc;
}


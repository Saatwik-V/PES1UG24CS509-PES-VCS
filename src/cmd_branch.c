// cmd_branch.c - branch, tag, checkout.
#include "commands.h"
#include "cmdutil.h"
#include "commit.h"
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

// ─── branch ──────────────────────────────────────────────────────────────────

int cmd_branch(int argc, char **argv) {
    const char *u = "branch [-v] | branch <name> [<rev>] | branch -d|-D <name>";
    if (argc == 0 || (argc == 1 && strcmp(argv[0], "-v") == 0)) {
        int verbose = argc == 1;
        RefList l;
        if (ref_list(REFS_DIR, &l) != 0) return 1;
        char *cur = NULL;
        if (head_branch(&cur) != 0) { ref_list_free(&l); return 1; }
        if (!cur) {
            ObjectID h;
            char sh[8] = "?";
            if (head_read(&h) == 0) short_hex(&h, sh);
            printf("* (HEAD detached at %s)\n", sh);
        }
        int unborn_listed = 0;
        for (int i = 0; i < l.count; i++) {
            int is_cur = cur && strcmp(cur, l.items[i].name) == 0;
            printf("%c %s", is_cur ? '*' : ' ', l.items[i].name);
            if (verbose) {
                Commit c;
                char sh[8];
                short_hex(&l.items[i].id, sh);
                if (commit_read(&l.items[i].id, &c) == 0) {
                    char *s = subject_of(&c);
                    printf(" %s %s", sh, s);
                    free(s);
                    commit_free(&c);
                }
            }
            putchar('\n');
            if (is_cur) unborn_listed = 1;
        }
        if (cur && !unborn_listed) printf("* %s\n", cur);     // current branch has no commits yet
        free(cur);
        ref_list_free(&l);
        return 0;
    }
    if (strcmp(argv[0], "-d") == 0 || strcmp(argv[0], "-D") == 0) {
        if (argc != 2) return usage_error(u);
        int force = argv[0][1] == 'D';
        const char *name = argv[1];
        if (repo_lock() != 0) return 1;
        char refpath[512];
        if (!ref_name_valid(name)) return mg_err("'%s' is not a valid branch name", name);
        snprintf(refpath, sizeof refpath, "refs/heads/%s", name);
        ObjectID tip;
        if (ref_read(refpath, &tip) != 0) return mg_err("branch '%s' not found", name);
        char *cur = NULL;
        head_branch(&cur);
        if (cur && strcmp(cur, name) == 0) { free(cur); return mg_err("cannot delete branch '%s': it is checked out", name); }
        free(cur);
        if (!force) {
            ObjectID head;
            int merged = (head_read(&head) == 0) && history_is_ancestor(&tip, &head) == 1;
            if (!merged) return mg_err("branch '%s' is not fully merged into HEAD (use -D to delete anyway)", name);
        }
        if (ref_delete(refpath) != 0) return 1;
        char sh[8];
        short_hex(&tip, sh);
        printf("Deleted branch %s (was %s).\n", name, sh);
        return 0;
    }
    if (argv[0][0] == '-') return usage_error(u);
    if (argc > 2) return usage_error(u);
    const char *name = argv[0];
    if (repo_lock() != 0) return 1;
    if (!ref_name_valid(name)) return mg_err("'%s' is not a valid branch name", name);
    char refpath[512];
    snprintf(refpath, sizeof refpath, "refs/heads/%s", name);
    ObjectID tmp;
    if (ref_read(refpath, &tmp) != -1) return mg_err("branch '%s' already exists", name);
    ObjectID start;
    if (rev_parse_commit(argc == 2 ? argv[1] : "HEAD", &start) != 0) return 1;
    return ref_write(refpath, &start) == 0 ? 0 : 1;
}

// ─── tag ─────────────────────────────────────────────────────────────────────

int cmd_tag(int argc, char **argv) {
    const char *u = "tag | tag <name> [<rev>] | tag -d <name>";
    if (argc == 0) {
        RefList l;
        if (ref_list(TAGS_DIR, &l) != 0) return 1;
        for (int i = 0; i < l.count; i++) printf("%s\n", l.items[i].name);
        ref_list_free(&l);
        return 0;
    }
    if (strcmp(argv[0], "-d") == 0) {
        if (argc != 2) return usage_error(u);
        if (repo_lock() != 0) return 1;
        char refpath[512];
        if (!ref_name_valid(argv[1])) return mg_err("'%s' is not a valid tag name", argv[1]);
        snprintf(refpath, sizeof refpath, "refs/tags/%s", argv[1]);
        ObjectID id;
        if (ref_read(refpath, &id) != 0) return mg_err("tag '%s' not found", argv[1]);
        if (ref_delete(refpath) != 0) return 1;
        char sh[8];
        short_hex(&id, sh);
        printf("Deleted tag '%s' (was %s)\n", argv[1], sh);
        return 0;
    }
    if (argv[0][0] == '-' || argc > 2) return usage_error(u);
    if (repo_lock() != 0) return 1;
    if (!ref_name_valid(argv[0])) return mg_err("'%s' is not a valid tag name", argv[0]);
    char refpath[512];
    snprintf(refpath, sizeof refpath, "refs/tags/%s", argv[0]);
    ObjectID tmp, target;
    if (ref_read(refpath, &tmp) != -1) return mg_err("tag '%s' already exists", argv[0]);
    if (rev_parse_commit(argc == 2 ? argv[1] : "HEAD", &target) != 0) return 1;
    return ref_write(refpath, &target) == 0 ? 0 : 1;
}

// ─── checkout ────────────────────────────────────────────────────────────────

int cmd_checkout(int argc, char **argv) {
    const char *u = "checkout [-b <new>] <branch|rev>";
    const char *newbranch = NULL, *target = NULL;
    if (argc >= 2 && strcmp(argv[0], "-b") == 0) {
        newbranch = argv[1];
        if (argc == 3) target = argv[2]; else if (argc != 2) return usage_error(u);
    } else if (argc == 1 && argv[0][0] != '-') {
        target = argv[0];
    } else {
        return usage_error(u);
    }
    if (repo_lock() != 0) return 1;
    if (merge_in_progress()) return mg_err("a merge is in progress: finish it with 'minigit commit' or cancel with 'minigit merge --abort'");

    Index from;
    ObjectID head_id;
    int has_head;
    if (load_head_snapshot(&from, &head_id, &has_head) != 0) return 1;
    char *cur = NULL;
    if (head_branch(&cur) != 0) { index_free(&from); return 1; }

    int rc = 1;
    ObjectID dest;
    int to_branch = 0;
    char refpath[512];
    Index to;
    index_init(&to);

    if (newbranch) {
        if (!ref_name_valid(newbranch)) { mg_err("'%s' is not a valid branch name", newbranch); goto out; }
        snprintf(refpath, sizeof refpath, "refs/heads/%s", newbranch);
        ObjectID tmp;
        if (ref_read(refpath, &tmp) != -1) { mg_err("branch '%s' already exists", newbranch); goto out; }
        if (!target && !has_head) {                      // brand-new repository: just name the branch
            if (head_set_branch(newbranch) != 0) goto out;
            printf("Switched to a new branch '%s'\n", newbranch);
            rc = 0;
            goto out;
        }
        if (rev_parse_commit(target ? target : "HEAD", &dest) != 0) goto out;
    } else {
        snprintf(refpath, sizeof refpath, "refs/heads/%s", target);
        if (ref_name_valid(target) && ref_read(refpath, &dest) == 0) {
            to_branch = 1;
            if (cur && strcmp(cur, target) == 0) { printf("Already on '%s'\n", target); rc = 0; goto out; }
        } else if (rev_parse_commit(target, &dest) != 0) {
            goto out;
        }
    }
    if (snapshot_of_commit(&dest, &to) != 0) goto out;
    if (workdir_switch(&from, &to, 0) != 0) goto out;

    if (newbranch) {
        if (ref_write(refpath, &dest) != 0 || head_set_branch(newbranch) != 0) goto out;
        printf("Switched to a new branch '%s'\n", newbranch);
    } else if (to_branch) {
        if (head_set_branch(target) != 0) goto out;
        printf("Switched to branch '%s'\n", target);
    } else {
        if (head_set_detached(&dest) != 0) goto out;
        Commit c;
        char sh[8];
        short_hex(&dest, sh);
        char *subj = xstrdup("");
        if (commit_read(&dest, &c) == 0) { free(subj); subj = subject_of(&c); commit_free(&c); }
        printf("Note: HEAD is now detached. Commits made here belong to no branch;\n"
               "      run 'minigit checkout -b <name>' to keep them.\n");
        printf("HEAD is now at %s %s\n", sh, subj);
        free(subj);
    }
    rc = 0;
out:
    free(cur);
    index_free(&from);
    index_free(&to);
    return rc;
}


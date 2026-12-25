// cmd_core.c - init, add, status, commit, log, cat-file, rev-parse, ls-files.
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

// ─── init ────────────────────────────────────────────────────────────────────

int cmd_init(int argc, char **argv) {
    (void)argv;
    if (argc != 0) return usage_error("init");
    int existed = path_is_dir(MG_DIR);
    if (repo_create() != 0) return 1;
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, ".");
    printf("%s empty minigit repository in %s/%s/\n", existed ? "Reinitialized existing" : "Initialized", cwd, MG_DIR);
    return 0;
}

// ─── add ─────────────────────────────────────────────────────────────────────

int cmd_add(int argc, char **argv) {
    if (argc < 1) return usage_error("add <path>...");
    if (repo_lock() != 0) return 1;
    Index ix;
    if (index_load(&ix) != 0) return 1;
    IgnoreList ign;
    ignore_load(&ign);
    PathList conflicts;
    read_conflicts(&conflicts);

    PathList stage = {0}, drop = {0};
    int rc = 0;
    // Phase 1: decide what every argument means; nothing is modified yet, so a
    // typo in the last argument cannot leave a half-applied `add`.
    for (int a = 0; a < argc && rc == 0; a++) {
        char rel[4096];
        if (repo_user_path(argv[a], rel, sizeof rel, 1) != 0) { rc = 1; break; }
        size_t rl = strlen(rel);
        struct stat st;
        int on_disk = rl == 0 ? 1 : (lstat(rel, &st) == 0);
        int is_dir = rl == 0 || (on_disk && S_ISDIR(st.st_mode));
        if (is_dir) {
            for (int i = 0; i < ix.count; i++) {                       // tracked files below the directory
                const char *p = ix.entries[i].path;
                if (rl && !(strncmp(p, rel, rl) == 0 && p[rl] == '/')) continue;
                struct stat pst;
                // a tracked file that was replaced by a directory counts as deleted
                if (lstat(p, &pst) == 0 && !S_ISDIR(pst.st_mode)) pathlist_add(&stage, p); else pathlist_add(&drop, p);
            }
            PathList found;
            if (workdir_scan_dir(&ign, rel, &found) != 0) { rc = 1; break; }
            for (int i = 0; i < found.count; i++)
                if (!index_find(&ix, found.paths[i])) pathlist_add(&stage, found.paths[i]);
            pathlist_free(&found);
        } else if (on_disk) {
            if (!index_find(&ix, rel) && ignore_match(&ign, rel, 0)) {
                fprintf(stderr, "error: '%s' is ignored by %s\n", argv[a], IGNORE_FILE);
                rc = 1;
            } else {
                pathlist_add(&stage, rel);
            }
        } else if (index_find(&ix, rel)) {
            pathlist_add(&drop, rel);                                  // deleted from disk: stage the deletion
        } else {
            int in_conflict = 0;
            for (int i = 0; i < conflicts.count; i++) if (strcmp(conflicts.paths[i], rel) == 0) in_conflict = 1;
            if (in_conflict) pathlist_add(&drop, rel);                 // resolving "deleted by us"
            else { fprintf(stderr, "error: pathspec '%s' did not match any files\n", argv[a]); rc = 1; }
        }
    }
    // Phase 2: apply.
    for (int i = 0; i < stage.count && rc == 0; i++) {
        if (index_stage_path(&ix, stage.paths[i]) != 0) rc = 1;
        conflicts_remove(&conflicts, stage.paths[i]);
    }
    for (int i = 0; i < drop.count && rc == 0; i++) {
        index_remove(&ix, drop.paths[i]);
        conflicts_remove(&conflicts, drop.paths[i]);
    }
    if (rc == 0 && (index_save(&ix) != 0 || (merge_in_progress() && write_conflicts(&conflicts) != 0))) rc = 1;

    pathlist_free(&stage);
    pathlist_free(&drop);
    pathlist_free(&conflicts);
    ignore_free(&ign);
    index_free(&ix);
    return rc;
}

// ─── status ──────────────────────────────────────────────────────────────────

typedef struct {
    const char *path;
    char x, y;       // staged / unstaged code, ' ' if none
    int untracked;
} ShortLine;

static int cmp_short(const void *a, const void *b) {
    return strcmp(((const ShortLine *)a)->path, ((const ShortLine *)b)->path);
}

static const char *long_word(char code) {
    return code == 'A' ? "new file:" : code == 'D' ? "deleted:" : "modified:";
}

int cmd_status(int argc, char **argv) {
    int brief = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--short") == 0) brief = 1;
        else return usage_error("status [-s]");
    }
    Index head, ix;
    int has_head;
    if (load_head_snapshot(&head, NULL, &has_head) != 0) return 1;
    if (index_load(&ix) != 0) { index_free(&head); return 1; }
    IgnoreList ign;
    ignore_load(&ign);
    Status st;
    if (status_compute(&head, &ix, &ign, &st) != 0) return 1;
    PathList conflicts;
    read_conflicts(&conflicts);

    if (brief) {
        int cap = st.nstaged + st.nunstaged + st.untracked.count + 1;
        ShortLine *lines = xmalloc((size_t)cap * sizeof *lines);
        int n = 0;
        for (int i = 0; i < st.nstaged; i++) { lines[n].path = st.staged[i].path; lines[n].x = st.staged[i].code; lines[n].y = ' '; lines[n].untracked = 0; n++; }
        for (int i = 0; i < st.nunstaged; i++) {
            int found = 0;
            for (int k = 0; k < n; k++)
                if (!lines[k].untracked && strcmp(lines[k].path, st.unstaged[i].path) == 0) { lines[k].y = st.unstaged[i].code; found = 1; }
            if (!found) { lines[n].path = st.unstaged[i].path; lines[n].x = ' '; lines[n].y = st.unstaged[i].code; lines[n].untracked = 0; n++; }
        }
        for (int i = 0; i < st.untracked.count; i++) { lines[n].path = st.untracked.paths[i]; lines[n].x = '?'; lines[n].y = '?'; lines[n].untracked = 1; n++; }
        qsort(lines, (size_t)n, sizeof *lines, cmp_short);
        for (int i = 0; i < n; i++) {
            char x = lines[i].x == 'A' && lines[i].y == ' ' ? 'A' : lines[i].x;
            printf("%c%c %s\n", x, lines[i].y, lines[i].path);
        }
        free(lines);
        goto done;
    }

    char *branch = NULL;
    if (head_branch(&branch) != 0) return 1;
    if (branch) {
        printf("On branch %s\n", branch);
    } else {
        ObjectID h;
        char sh[8] = "?";
        if (head_read(&h) == 0) short_hex(&h, sh);
        printf("HEAD detached at %s\n", sh);
    }
    free(branch);
    if (!has_head) printf("\nNo commits yet\n");
    if (merge_in_progress()) {
        printf("\nYou are in the middle of a merge");
        if (conflicts.count) printf(" (%d unresolved conflict%s: fix the files, then 'minigit add' them)", conflicts.count, conflicts.count == 1 ? "" : "s");
        else printf(" (all conflicts resolved: run 'minigit commit')");
        printf(".\n");
    }
    if (st.nstaged) {
        printf("\nChanges staged for commit:\n");
        for (int i = 0; i < st.nstaged; i++) printf("        %-10s %s\n", long_word(st.staged[i].code), st.staged[i].path);
    }
    if (st.nunstaged) {
        printf("\nChanges not staged for commit:\n");
        for (int i = 0; i < st.nunstaged; i++) printf("        %-10s %s\n", long_word(st.unstaged[i].code), st.unstaged[i].path);
    }
    if (st.untracked.count) {
        printf("\nUntracked files:\n");
        for (int i = 0; i < st.untracked.count; i++) printf("        %s\n", st.untracked.paths[i]);
    }
    if (!st.nstaged && !st.nunstaged && !st.untracked.count) {
        if (!has_head && ix.count == 0) printf("\nnothing to commit (create/copy files and use \"minigit add\" to track)\n");
        else printf("\nnothing to commit, working tree clean\n");
    } else if (!st.nstaged) {
        if (st.nunstaged) printf("\nno changes added to commit (use \"minigit add\")\n");
        else printf("\nnothing added to commit but untracked files present (use \"minigit add\" to track)\n");
    }
done:
    pathlist_free(&conflicts);
    status_free(&st);
    ignore_free(&ign);
    index_free(&head);
    index_free(&ix);
    return 0;
}

// ─── commit ──────────────────────────────────────────────────────────────────

int cmd_commit(int argc, char **argv) {
    Buf msg;
    buf_init(&msg);
    int have_msg = 0, allow_empty = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            if (have_msg) buf_puts(&msg, "\n\n");                    // several -m = several paragraphs
            buf_puts(&msg, argv[++i]);
            have_msg = 1;
        } else if (strcmp(argv[i], "--allow-empty") == 0) {
            allow_empty = 1;
        } else {
            buf_free(&msg);
            return usage_error("commit -m <msg> [--allow-empty]");
        }
    }
    if (repo_lock() != 0) { buf_free(&msg); return 1; }
    int merging = merge_in_progress();
    if (!have_msg && merging) {
        void *d; size_t l;
        if (read_file(MERGE_MSG_FILE, &d, &l) == 0) { buf_puts(&msg, d); free(d); have_msg = 1; }
    }
    if (!have_msg) { buf_free(&msg); return usage_error("commit -m <msg> [--allow-empty]"); }

    PathList conflicts;
    read_conflicts(&conflicts);
    if (conflicts.count) {
        fprintf(stderr, "error: you have unresolved merge conflicts:\n");
        for (int i = 0; i < conflicts.count; i++) fprintf(stderr, "    %s\n", conflicts.paths[i]);
        fprintf(stderr, "Fix them, run 'minigit add <file>' for each, then commit again.\n");
        pathlist_free(&conflicts);
        buf_free(&msg);
        return 1;
    }
    pathlist_free(&conflicts);

    Index ix;
    if (index_load(&ix) != 0) { buf_free(&msg); return 1; }
    ObjectID tree;
    if (tree_from_index(&ix, &tree) != 0) { index_free(&ix); buf_free(&msg); return 1; }

    ObjectID head_id;
    int has_head = (head_read(&head_id) == 0);
    if (!allow_empty && !merging) {
        int same = 0;
        if (has_head) {
            Commit hc;
            if (commit_read(&head_id, &hc) == 0) { same = id_equal(&hc.tree, &tree); commit_free(&hc); }
        } else {
            same = (ix.count == 0);
        }
        if (same) {
            fprintf(stderr, "nothing to commit (nothing is staged; use 'minigit add')\n");
            index_free(&ix); buf_free(&msg);
            return 1;
        }
    }
    ObjectID merge_head, id;
    int rc;
    if (merging) {
        if (ref_read("MERGE_HEAD", &merge_head) != 0) { mg_err("MERGE_HEAD is malformed"); index_free(&ix); buf_free(&msg); return 1; }
        rc = commit_create(&ix, msg.data, &merge_head, &id);
    } else {
        rc = commit_create(&ix, msg.data, NULL, &id);
    }
    index_free(&ix);
    if (rc != 0) { buf_free(&msg); return 1; }
    if (merging) clear_merge_state();

    char *branch = NULL;
    head_branch(&branch);
    char sh[8];
    short_hex(&id, sh);
    char *subject = commit_normalize_message(msg.data);
    char *nl = strchr(subject, '\n');
    if (nl) *nl = '\0';
    printf("[%s%s %s] %s\n", branch ? branch : "detached HEAD", has_head ? "" : " (root-commit)", sh, subject);
    free(subject);
    free(branch);
    buf_free(&msg);
    return 0;
}

// ─── log ─────────────────────────────────────────────────────────────────────

typedef struct {
    ObjectID id;
    char *label;     // "HEAD -> main", "feature", "tag: v1"
} Deco;

static void format_date(uint64_t ts, char *out, size_t sz) {
    static const char *wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *mo[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    time_t t = (time_t)ts;
    struct tm tmv;
    if (!gmtime_r(&t, &tmv)) { snprintf(out, sz, "%llu", (unsigned long long)ts); return; }
    snprintf(out, sz, "%s %s %d %02d:%02d:%02d %d +0000", wd[tmv.tm_wday], mo[tmv.tm_mon], tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec, tmv.tm_year + 1900);
}

static void print_decorations(const Deco *d, int nd, const ObjectID *id) {
    int first = 1;
    for (int i = 0; i < nd; i++) {
        if (!id_equal(&d[i].id, id)) continue;
        printf("%s%s", first ? " (" : ", ", d[i].label);
        first = 0;
    }
    if (!first) putchar(')');
}

static int deco_collect(Deco **out, int *n, int *cap) {
    char *cur = NULL;
    if (head_branch(&cur) != 0) return -1;
    ObjectID head;
    int has_head = head_read(&head) == 0;
    RefList heads, tags;
    if (ref_list(REFS_DIR, &heads) != 0) { free(cur); return -1; }
    if (ref_list(TAGS_DIR, &tags) != 0) { free(cur); ref_list_free(&heads); return -1; }
    if (has_head && !cur) {
        MG_GROW(*out, *n, *cap);
        (*out)[*n].id = head; (*out)[*n].label = xstrdup("HEAD"); (*n)++;
    }
    for (int i = 0; i < heads.count; i++) {
        MG_GROW(*out, *n, *cap);
        (*out)[*n].id = heads.items[i].id;
        Buf b; buf_init(&b);
        if (cur && strcmp(cur, heads.items[i].name) == 0) buf_puts(&b, "HEAD -> ");
        buf_puts(&b, heads.items[i].name);
        (*out)[*n].label = buf_detach(&b);
        (*n)++;
    }
    for (int i = 0; i < tags.count; i++) {
        MG_GROW(*out, *n, *cap);
        (*out)[*n].id = tags.items[i].id;
        Buf b; buf_init(&b);
        buf_printf(&b, "tag: %s", tags.items[i].name);
        (*out)[*n].label = buf_detach(&b);
        (*n)++;
    }
    // "HEAD -> x" first, like Git
    for (int i = 1; i < *n; i++)
        if (strncmp((*out)[i].label, "HEAD", 4) == 0) {
            Deco t = (*out)[i];
            memmove(&(*out)[1], &(*out)[0], (size_t)i * sizeof **out);
            (*out)[0] = t;
            break;
        }
    free(cur);
    ref_list_free(&heads);
    ref_list_free(&tags);
    return 0;
}

int cmd_log(int argc, char **argv) {
    int oneline = 0, parents = 0, all = 0, decorate = 1;
    long limit = -1;
    const char *revs[16];
    int nrevs = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--oneline") == 0) oneline = 1;
        else if (strcmp(a, "--parents") == 0) parents = 1;
        else if (strcmp(a, "--all") == 0) all = 1;
        else if (strcmp(a, "--no-decorate") == 0) decorate = 0;
        else if (strcmp(a, "--decorate") == 0) decorate = 1;
        else if ((strcmp(a, "-n") == 0 && i + 1 < argc) || (a[0] == '-' && a[1] >= '0' && a[1] <= '9') ||
                 (strncmp(a, "-n", 2) == 0 && a[2] >= '0' && a[2] <= '9')) {
            // -n N, -nN and -N all mean "at most N commits"
            const char *num = strcmp(a, "-n") == 0 ? argv[++i] : (a[1] == 'n' ? a + 2 : a + 1);
            char *end;
            limit = strtol(num, &end, 10);
            if (*end || limit < 0) return usage_error("log [--oneline] [--parents] [--all] [-n N] [<rev>]");
        } else if (a[0] == '-') return usage_error("log [--oneline] [--parents] [--all] [-n N] [<rev>]");
        else if (nrevs < 16) revs[nrevs++] = a;
    }
    ObjectID tips[64];
    int nt = 0;
    if (all) {
        RefList heads;
        if (ref_list(REFS_DIR, &heads) != 0) return 1;
        for (int i = 0; i < heads.count && nt < 63; i++) tips[nt++] = heads.items[i].id;
        ref_list_free(&heads);
        ObjectID h;
        if (head_read(&h) == 0) tips[nt++] = h;
    }
    for (int i = 0; i < nrevs; i++)
        if (rev_parse_commit(revs[i], &tips[nt++]) != 0) return 1;
    if (nt == 0) {
        if (head_read(&tips[0]) != 0) { fprintf(stderr, "error: no commits yet\n"); return 1; }
        nt = 1;
    }
    if (nt == 0) { fprintf(stderr, "error: no commits yet\n"); return 1; }

    Deco *deco = NULL;
    int nd = 0, dcap = 0;
    if (decorate && deco_collect(&deco, &nd, &dcap) != 0) return 1;

    LogEntry *entries;
    int n;
    if (history_log_order(tips, nt, &entries, &n) != 0) return 1;
    for (int i = 0; i < n && (limit < 0 || i < limit); i++) {
        const LogEntry *e = &entries[i];
        char hex[HASH_HEX_SIZE + 1], sh[8];
        hash_to_hex(&e->id, hex);
        short_hex(&e->id, sh);
        if (oneline) {
            printf("%s", sh);
            if (parents) for (int k = 0; k < e->commit.nparents; k++) { char ps[8]; short_hex(&e->commit.parents[k], ps); printf(" %s", ps); }
            print_decorations(deco, nd, &e->id);
            char *s = subject_of(&e->commit);
            printf(" %s\n", s);
            free(s);
            continue;
        }
        printf("commit %s", hex);
        if (parents) for (int k = 0; k < e->commit.nparents; k++) { char ph[HASH_HEX_SIZE + 1]; hash_to_hex(&e->commit.parents[k], ph); printf(" %s", ph); }
        print_decorations(deco, nd, &e->id);
        putchar('\n');
        if (e->commit.nparents > 1) {
            printf("Merge:");
            for (int k = 0; k < e->commit.nparents; k++) { char ps[8]; short_hex(&e->commit.parents[k], ps); printf(" %s", ps); }
            putchar('\n');
        }
        char date[64];
        format_date(e->commit.timestamp, date, sizeof date);
        printf("Author: %s\nDate:   %s\n\n", e->commit.author, date);
        // indent every message line by four spaces
        const char *m = e->commit.message;
        size_t ml = strlen(m);
        while (ml > 0 && m[ml - 1] == '\n') ml--;
        size_t pos = 0;
        while (pos <= ml) {
            const char *nl = memchr(m + pos, '\n', ml - pos);
            size_t ln = nl ? (size_t)(nl - (m + pos)) : ml - pos;
            if (ln) printf("    %.*s\n", (int)ln, m + pos); else printf("\n");
            if (!nl) break;
            pos += ln + 1;
        }
        putchar('\n');
    }
    history_log_free(entries, n);
    for (int i = 0; i < nd; i++) free(deco[i].label);
    free(deco);
    return 0;
}

// ─── cat-file / rev-parse / ls-files ─────────────────────────────────────────

int cmd_cat_file(int argc, char **argv) {
    if (argc != 2 || (strcmp(argv[0], "-t") && strcmp(argv[0], "-s") && strcmp(argv[0], "-p")))
        return usage_error("cat-file -t|-s|-p <object>");
    ObjectID id;
    if (rev_parse(argv[1], &id) != 0) return 1;
    ObjectType type;
    void *data;
    size_t len;
    if (object_read(&id, &type, &data, &len) != 0) return mg_err("object '%s' is missing or corrupt", argv[1]);
    int rc = 0;
    if (strcmp(argv[0], "-t") == 0) {
        printf("%s\n", object_type_name(type));
    } else if (strcmp(argv[0], "-s") == 0) {
        printf("%zu\n", len);
    } else if (type == OBJ_TREE) {
        Tree t;
        if (tree_parse(data, len, &t) != 0) { rc = mg_err("malformed tree object"); }
        else {
            for (int i = 0; i < t.count; i++) {
                char hex[HASH_HEX_SIZE + 1];
                hash_to_hex(&t.entries[i].hash, hex);
                printf("%06o %s %s\t%s\n", (unsigned)t.entries[i].mode, t.entries[i].mode == MODE_DIR ? "tree" : "blob", hex, t.entries[i].name);
            }
            tree_free(&t);
        }
    } else {
        fwrite(data, 1, len, stdout);
    }
    free(data);
    return rc ? 1 : 0;
}

int cmd_rev_parse(int argc, char **argv) {
    if (argc != 1) return usage_error("rev-parse <rev>");
    ObjectID id;
    if (rev_parse(argv[0], &id) != 0) return 1;
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(&id, hex);
    printf("%s\n", hex);
    return 0;
}

int cmd_ls_files(int argc, char **argv) {
    int stage = (argc == 1 && strcmp(argv[0], "-s") == 0);
    if (argc != 0 && !stage) return usage_error("ls-files [-s]");
    Index ix;
    if (index_load(&ix) != 0) return 1;
    for (int i = 0; i < ix.count; i++) {
        if (stage) {
            char hex[HASH_HEX_SIZE + 1];
            hash_to_hex(&ix.entries[i].hash, hex);
            printf("%06o %s %s\n", (unsigned)ix.entries[i].mode, hex, ix.entries[i].path);
        } else {
            printf("%s\n", ix.entries[i].path);
        }
    }
    index_free(&ix);
    return 0;
}


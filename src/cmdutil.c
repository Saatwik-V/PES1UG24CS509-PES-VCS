// cmdutil.c - helpers shared by the command implementations.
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

// ─── shared helpers ──────────────────────────────────────────────────────────

int usage_error(const char *usage) {
    fprintf(stderr, "usage: minigit %s\n", usage);
    return 2;
}

void short_hex(const ObjectID *id, char out[8]) {
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    memcpy(out, hex, 7);
    out[7] = '\0';
}

// First line of a commit message (without the newline).
char *subject_of(const Commit *c) {
    const char *nl = strchr(c->message, '\n');
    return xstrndup(c->message, nl ? (size_t)(nl - c->message) : strlen(c->message));
}

// Snapshot of HEAD's tree. *has_head says whether HEAD points at a commit yet.
int load_head_snapshot(Index *out, ObjectID *head_id, int *has_head) {
    index_init(out);
    ObjectID id;
    if (head_read(&id) != 0) { *has_head = 0; return 0; }
    Commit c;
    if (commit_read(&id, &c) != 0) return mg_err("HEAD commit is missing or corrupt (run 'minigit fsck')");
    int rc = tree_flatten(&c.tree, out);
    commit_free(&c);
    if (rc != 0) return -1;
    *has_head = 1;
    if (head_id) *head_id = id;
    return 0;
}

int snapshot_of_commit(const ObjectID *commit_id, Index *out) {
    Commit c;
    if (commit_read(commit_id, &c) != 0) return mg_err("commit is missing or corrupt");
    int rc = tree_flatten(&c.tree, out);
    commit_free(&c);
    return rc;
}

int merge_in_progress(void) { return access(MERGE_HEAD_FILE, F_OK) == 0; }

int read_conflicts(PathList *l) {
    memset(l, 0, sizeof *l);
    void *data;
    size_t len;
    if (read_file(MERGE_CONFLICTS_FILE, &data, &len) != 0) return 0;
    char *p = data;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n) { char *s = xstrndup(p, n); pathlist_add(l, s); free(s); }
        p += n + (nl ? 1 : 0);
    }
    free(data);
    return 0;
}

int write_conflicts(const PathList *l) {
    if (l->count == 0) { unlink(MERGE_CONFLICTS_FILE); return 0; }
    Buf b;
    buf_init(&b);
    for (int i = 0; i < l->count; i++) { buf_puts(&b, l->paths[i]); buf_putc(&b, '\n'); }
    int rc = write_file_atomic(MERGE_CONFLICTS_FILE, b.data, b.len, 0644);
    buf_free(&b);
    return rc;
}

void conflicts_remove(PathList *l, const char *path) {
    for (int i = 0; i < l->count; i++)
        if (strcmp(l->paths[i], path) == 0) {
            free(l->paths[i]);
            memmove(&l->paths[i], &l->paths[i + 1], (size_t)(l->count - i - 1) * sizeof *l->paths);
            l->count--;
            return;
        }
}

void clear_merge_state(void) {
    unlink(MERGE_HEAD_FILE);
    unlink(MERGE_MSG_FILE);
    unlink(MERGE_CONFLICTS_FILE);
}


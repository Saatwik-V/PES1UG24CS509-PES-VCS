// switch.c - rewriting the working tree: checkout, fast-forward, merge and reset
// all go through workdir_switch().
#include "workdir.h"
#include "object.h"
#include "util.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int workdir_write_blob(const char *path, const ObjectID *id, uint32_t mode) {
    void *data;
    size_t len;
    if (object_read_typed(id, OBJ_BLOB, &data, &len) != 0) {
        char hex[HASH_HEX_SIZE + 1];
        hash_to_hex(id, hex);
        return mg_err("blob %s for '%s' is missing or corrupt", hex, path);
    }
    int rc = -1;
    if (mkdir_parents(path) != 0) goto out;
    if (mode == MODE_SYMLINK) {
        char *target = xstrndup(data, len);
        if (path_exists_nofollow(path) && unlink(path) != 0) {
            mg_err("cannot replace '%s': %s", path, strerror(errno));
        } else if (symlink(target, path) != 0) {
            mg_err("cannot create symlink '%s': %s", path, strerror(errno));
        } else {
            rc = 0;
        }
        free(target);
    } else {
        rc = write_file_atomic(path, data, len, mode == MODE_EXEC ? 0755 : 0644);
    }
out:
    free(data);
    return rc;
}

static int same_entry(const IndexEntry *a, const IndexEntry *b) {
    if (!a || !b) return a == b;
    return a->mode == b->mode && id_equal(&a->hash, &b->hash);
}

// ─── switching snapshots ─────────────────────────────────────────────────────

static void remember_stat(IndexEntry *e) {
    struct stat st;
    if (lstat(e->path, &st) == 0) {
        e->mtime_sec = (uint64_t)st.st_mtime;
        e->size = (uint64_t)st.st_size;
    }
}

int workdir_switch(const Index *from, const Index *to, int force) {
    Index cur;
    if (index_load(&cur) != 0) return -1;

    // Union of all paths involved, visited in sorted order.
    PathList paths = {0};
    const Index *srcs[3] = { from, to, &cur };
    for (int s = 0; s < 3; s++)
        for (int k = 0; k < srcs[s]->count; k++) pathlist_add(&paths, srcs[s]->entries[k].path);
    pathlist_sort(&paths);

    int nconflicts = 0, rc = -1;
    char *prev = NULL;
    // 'action' per unique path: 0 skip, 1 write target, 2 delete
    unsigned char *action = xcalloc((size_t)(paths.count ? paths.count : 1), 1);
    for (int k = 0; k < paths.count; k++) {
        const char *p = paths.paths[k];
        if (prev && strcmp(prev, p) == 0) continue;               // duplicate path from another source
        prev = paths.paths[k];
        const IndexEntry *f = index_find(from, p), *t = index_find(to, p), *c = index_find(&cur, p);
        if (force) {
            if (!t) action[k] = c ? 2 : 0;                        // never delete untracked files
            else action[k] = (same_entry(c, t) && workdir_state(t) == WD_CLEAN) ? 0 : 1;
            continue;
        }
        if (same_entry(f, t)) continue;                           // this path is not changed by the switch
        action[k] = t ? 1 : 2;
        // Is the switch allowed to touch this path?
        if (c) {
            if (!same_entry(c, f) && !same_entry(c, t)) {
                fprintf(stderr, "error: '%s' has staged changes that would be lost\n", p);
                nconflicts++;
            } else if (workdir_state(c) != WD_CLEAN && !(t && same_entry(c, t) && workdir_state(t) == WD_CLEAN)) {
                fprintf(stderr, "error: '%s' has local modifications that would be overwritten\n", p);
                nconflicts++;
            }
        } else if (f && t) {
            fprintf(stderr, "error: '%s' was removed from the index (staged deletion) and would be restored\n", p);
            nconflicts++;
        } else if (t && path_exists_nofollow(p) && !path_is_dir(p)) {
            fprintf(stderr, "error: untracked file '%s' would be overwritten\n", p);
            nconflicts++;
        }
        // all target blobs must exist before we start changing anything
        if (t && !nconflicts && !object_exists(&t->hash)) {
            fprintf(stderr, "error: object for '%s' is missing from the store\n", p);
            nconflicts++;
        }
    }
    if (nconflicts) {
        fprintf(stderr, "Commit, stash or discard your changes first. Nothing was changed.\n");
        goto done;
    }

    // Pass 1: deletions (so a directory can turn into a file and vice versa).
    prev = NULL;
    for (int k = 0; k < paths.count; k++) {
        if (action[k] != 2) continue;
        if (prev && strcmp(prev, paths.paths[k]) == 0) continue;
        prev = paths.paths[k];
        const char *p = paths.paths[k];
        if (path_exists_nofollow(p) && unlink(p) != 0 && errno != ENOENT) {
            mg_err("cannot remove '%s': %s", p, strerror(errno));
            goto save;
        }
        rmdir_empty_parents(p);
        index_remove(&cur, p);
    }
    // Pass 2: writes.
    prev = NULL;
    for (int k = 0; k < paths.count; k++) {
        if (action[k] != 1) continue;
        if (prev && strcmp(prev, paths.paths[k]) == 0) continue;
        prev = paths.paths[k];
        const IndexEntry *t = index_find(to, paths.paths[k]);
        if (workdir_write_blob(t->path, &t->hash, t->mode) != 0) goto save;
        IndexEntry ne = *t;
        remember_stat(&ne);
        index_set(&cur, &ne);
    }
    rc = 0;
save:
    // Always persist what we managed to do so the index never lies about the tree.
    if (index_save(&cur) != 0) rc = -1;
done:
    free(action);
    pathlist_free(&paths);
    index_free(&cur);
    return rc;
}

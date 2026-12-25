// workdir.c - see workdir.h
#include "workdir.h"
#include "object.h"
#include "util.h"
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ─── PathList ────────────────────────────────────────────────────────────────

void pathlist_free(PathList *l) {
    for (int i = 0; i < l->count; i++) free(l->paths[i]);
    free(l->paths);
    l->paths = NULL;
    l->count = l->cap = 0;
}

void pathlist_add(PathList *l, const char *path) {
    MG_GROW(l->paths, l->count, l->cap);
    l->paths[l->count++] = xstrdup(path);
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void pathlist_sort(PathList *l) { if (l->count > 1) qsort(l->paths, (size_t)l->count, sizeof *l->paths, cmp_str); }

// ─── scanning ────────────────────────────────────────────────────────────────

static int scan_rec(const IgnoreList *ign, const char *dir, PathList *out) {
    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) return mg_err("cannot read directory '%s': %s", dir[0] ? dir : ".", strerror(errno));
    struct dirent *e;
    int rc = 0;
    while (rc == 0 && (e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (dir[0] == '\0' && strcmp(name, MG_DIR) == 0) continue;
        size_t dl = strlen(dir);
        char *path = xmalloc(dl + strlen(name) + 2);
        sprintf(path, "%s%s%s", dir, dl ? "/" : "", name);
        struct stat st;
        if (lstat(path, &st) != 0) { free(path); continue; }        // vanished: ignore
        if (S_ISDIR(st.st_mode)) {
            if (!ignore_match(ign, path, 1)) rc = scan_rec(ign, path, out);
        } else if ((S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) && !ignore_match(ign, path, 0)) {
            if (path_is_trackable(path)) pathlist_add(out, path);
        }
        free(path);
    }
    closedir(d);
    return rc;
}

int workdir_scan_dir(const IgnoreList *ign, const char *dir, PathList *out) {
    out->paths = NULL;
    out->count = out->cap = 0;
    if (scan_rec(ign, dir, out) != 0) { pathlist_free(out); return -1; }
    pathlist_sort(out);
    return 0;
}

int workdir_scan(const IgnoreList *ign, PathList *out) { return workdir_scan_dir(ign, "", out); }

// ─── comparing a working file with an index entry ────────────────────────────

int workdir_hash(const char *path, ObjectID *id_out, uint32_t *mode_out) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    void *data = NULL;
    size_t len = 0;
    uint32_t mode;
    if (S_ISLNK(st.st_mode)) {
        char *t = xmalloc((size_t)st.st_size + 1);
        ssize_t n = readlink(path, t, (size_t)st.st_size + 1);
        if (n < 0) { free(t); return -1; }
        data = t; len = (size_t)n; mode = MODE_SYMLINK;
    } else if (S_ISREG(st.st_mode)) {
        if (read_file(path, &data, &len) != 0) return -1;
        mode = (st.st_mode & S_IXUSR) ? MODE_EXEC : MODE_FILE;
    } else {
        return -1;
    }
    object_compute_id(OBJ_BLOB, data, len, id_out);
    free(data);
    if (mode_out) *mode_out = mode;
    return 0;
}

WdState workdir_state(const IndexEntry *e) {
    struct stat st;
    if (lstat(e->path, &st) != 0 || S_ISDIR(st.st_mode)) return WD_MISSING;   // replaced by a directory = the file is gone
    int is_link = S_ISLNK(st.st_mode);
    if (!is_link && !S_ISREG(st.st_mode)) return WD_CHANGED;
    if ((e->mode == MODE_SYMLINK) != is_link) return WD_CHANGED;
    // Fast reject: staged entries remember the size; a different size can't match.
    // (Never used to declare "unchanged": equal size+mtime can hide an edit made
    // within the same second, so we always re-hash in that case.)
    if (!is_link && e->mtime_sec != 0 && (uint64_t)st.st_size != e->size) return WD_CHANGED;
    ObjectID id;
    uint32_t mode;
    if (workdir_hash(e->path, &id, &mode) != 0) return WD_CHANGED;
    return (id_equal(&id, &e->hash) && mode == e->mode) ? WD_CLEAN : WD_CHANGED;
}

// ─── status ──────────────────────────────────────────────────────────────────

static void add_item(StatusItem **arr, int *n, int *cap, const char *path, char code) {
    MG_GROW(*arr, *n, *cap);
    (*arr)[*n].path = xstrdup(path);
    (*arr)[*n].code = code;
    (*n)++;
}

void status_free(Status *s) {
    for (int i = 0; i < s->nstaged; i++) free(s->staged[i].path);
    for (int i = 0; i < s->nunstaged; i++) free(s->unstaged[i].path);
    free(s->staged);
    free(s->unstaged);
    pathlist_free(&s->untracked);
    memset(s, 0, sizeof *s);
}

static int same_entry(const IndexEntry *a, const IndexEntry *b) {
    if (!a || !b) return a == b;
    return a->mode == b->mode && id_equal(&a->hash, &b->hash);
}

int status_compute(const Index *head, const Index *ix, const IgnoreList *ign, Status *out) {
    memset(out, 0, sizeof *out);
    int cap1 = 0, cap2 = 0;
    // staged = HEAD vs index (merge two sorted lists)
    int i = 0, j = 0;
    while (i < head->count || j < ix->count) {
        int c;
        if (i >= head->count) c = 1;
        else if (j >= ix->count) c = -1;
        else c = strcmp(head->entries[i].path, ix->entries[j].path);
        if (c < 0) { add_item(&out->staged, &out->nstaged, &cap1, head->entries[i].path, 'D'); i++; }
        else if (c > 0) { add_item(&out->staged, &out->nstaged, &cap1, ix->entries[j].path, 'A'); j++; }
        else {
            if (!same_entry(&head->entries[i], &ix->entries[j]))
                add_item(&out->staged, &out->nstaged, &cap1, ix->entries[j].path, 'M');
            i++; j++;
        }
    }
    // unstaged = index vs working tree
    for (int k = 0; k < ix->count; k++) {
        WdState s = workdir_state(&ix->entries[k]);
        if (s == WD_MISSING) add_item(&out->unstaged, &out->nunstaged, &cap2, ix->entries[k].path, 'D');
        else if (s == WD_CHANGED) add_item(&out->unstaged, &out->nunstaged, &cap2, ix->entries[k].path, 'M');
    }
    // untracked = scanned files not in index
    PathList all;
    if (workdir_scan(ign, &all) != 0) { status_free(out); return -1; }
    for (int k = 0; k < all.count; k++)
        if (!index_find(ix, all.paths[k])) pathlist_add(&out->untracked, all.paths[k]);
    pathlist_free(&all);
    return 0;
}

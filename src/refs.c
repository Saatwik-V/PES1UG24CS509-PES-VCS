// refs.c - see refs.h
#include "refs.h"
#include "commit.h"
#include "object.h"
#include "util.h"
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ─── names ───────────────────────────────────────────────────────────────────

int ref_name_valid(const char *name) {
    size_t n = strlen(name);
    if (n == 0 || n > 200 || name[0] == '/' || name[0] == '-' || name[n - 1] == '/' || name[n - 1] == '.')
        return 0;
    if (strcmp(name, "HEAD") == 0 || strstr(name, "..") || strstr(name, "@{") || strstr(name, "//"))
        return 0;
    for (const char *c = name; *c; c++) {
        unsigned char u = (unsigned char)*c;
        if (u < 0x20 || u == 0x7f || strchr(" ~^:?*[\\", *c)) return 0;
    }
    // no component may start with '.' or end with ".lock"
    const char *s = name;
    while (1) {
        const char *e = strchr(s, '/');
        size_t clen = e ? (size_t)(e - s) : strlen(s);
        if (clen == 0 || s[0] == '.') return 0;
        if (clen >= 5 && strncmp(s + clen - 5, ".lock", 5) == 0) return 0;
        if (!e) break;
        s = e + 1;
    }
    return 1;
}

// ─── single refs ─────────────────────────────────────────────────────────────

static void full_path(const char *refpath, char *out, size_t sz) {
    int n = snprintf(out, sz, "%s/%s", MG_DIR, refpath);
    if (n < 0 || (size_t)n >= sz) out[0] = '\0';     // too long: an empty path simply fails to open
}

int ref_read(const char *refpath, ObjectID *id) {
    char path[512];
    full_path(refpath, path, sizeof path);
    void *data;
    size_t len;
    if (read_file(path, &data, &len) != 0) return (errno == ENOENT || errno == ENOTDIR) ? -1 : -2;
    char *s = data;
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) s[--len] = '\0';
    int rc = (hex_to_hash(s, id) == 0) ? 0 : -2;
    free(data);
    return rc;
}

int ref_write(const char *refpath, const ObjectID *id) {
    char path[512];
    full_path(refpath, path, sizeof path);
    if (mkdir_parents(path) != 0) return -1;
    char line[HASH_HEX_SIZE + 2];
    hash_to_hex(id, line);
    line[HASH_HEX_SIZE] = '\n';
    return write_file_atomic(path, line, HASH_HEX_SIZE + 1, 0644);
}

int ref_delete(const char *refpath) {
    char path[512];
    full_path(refpath, path, sizeof path);
    if (unlink(path) != 0) return mg_err("cannot delete %s: %s", refpath, strerror(errno));
    // tidy up now-empty directories like refs/heads/feature/, but never the
    // base directories refs/heads and refs/tags themselves
    char *copy = xstrdup(refpath);
    char *slash;
    while ((slash = strrchr(copy, '/')) != NULL) {
        *slash = '\0';
        if (strcmp(copy, "refs/heads") == 0 || strcmp(copy, "refs/tags") == 0 || strcmp(copy, "refs") == 0) break;
        char dir[512];
        full_path(copy, dir, sizeof dir);
        if (rmdir(dir) != 0) break;
    }
    free(copy);
    return 0;
}

// ─── listing ─────────────────────────────────────────────────────────────────

static int cmp_items(const void *a, const void *b) {
    return strcmp(((const RefItem *)a)->name, ((const RefItem *)b)->name);
}

static int list_rec(const char *base, const char *rel, RefList *out, int *cap) {
    char dirpath[1024];
    snprintf(dirpath, sizeof dirpath, "%s/%s%s%s", MG_DIR, base, rel[0] ? "/" : "", rel);
    DIR *d = opendir(dirpath);
    if (!d) return (errno == ENOENT) ? 0 : -1;
    struct dirent *e;
    int rc = 0;
    while (rc == 0 && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;                  // ., .., and .tmp-* files
        char name[512];
        snprintf(name, sizeof name, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name);
        char refpath[1024], fullp[1100];
        snprintf(refpath, sizeof refpath, "%s/%s", base, name);
        snprintf(fullp, sizeof fullp, "%s/%s", MG_DIR, refpath);
        if (path_is_dir(fullp)) { rc = list_rec(base, name, out, cap); continue; }
        ObjectID id;
        if (ref_read(refpath, &id) != 0) { rc = mg_err("ref %s is malformed", refpath); continue; }
        MG_GROW(out->items, out->count, *cap);
        out->items[out->count].name = xstrdup(name);
        out->items[out->count].id = id;
        out->count++;
    }
    closedir(d);
    return rc;
}

int ref_list(const char *kind_dir, RefList *out) {
    out->items = NULL;
    out->count = 0;
    int cap = 0;
    // kind_dir looks like ".minigit/refs/heads"; list_rec wants it relative to .minigit
    const char *base = kind_dir + strlen(MG_DIR) + 1;
    if (list_rec(base, "", out, &cap) != 0) { ref_list_free(out); return -1; }
    if (out->count > 1) qsort(out->items, (size_t)out->count, sizeof *out->items, cmp_items);
    return 0;
}

void ref_list_free(RefList *l) {
    for (int i = 0; i < l->count; i++) free(l->items[i].name);
    free(l->items);
    l->items = NULL;
    l->count = 0;
}

// ─── HEAD ────────────────────────────────────────────────────────────────────

// Read .minigit/HEAD: sets *branch (malloc'ed, or NULL if detached) and, when
// detached, *id. Returns 0 or -1.
static int head_parse(char **branch, ObjectID *id) {
    void *data;
    size_t len;
    if (read_file(HEAD_FILE, &data, &len) != 0) return mg_err("cannot read %s: %s", HEAD_FILE, strerror(errno));
    char *s = data;
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) s[--len] = '\0';
    int rc = -1;
    *branch = NULL;
    if (strncmp(s, "ref: refs/heads/", 16) == 0 && ref_name_valid(s + 16)) {
        *branch = xstrdup(s + 16);
        rc = 0;
    } else if (hex_to_hash(s, id) == 0) {
        rc = 0;
    } else {
        mg_err("%s is malformed", HEAD_FILE);
    }
    free(data);
    return rc;
}

int head_branch(char **branch_out) {
    ObjectID id;
    return head_parse(branch_out, &id);
}

int head_read(ObjectID *id_out) {
    char *branch;
    if (head_parse(&branch, id_out) != 0) return -1;
    if (!branch) return 0;                      // detached: head_parse filled id_out
    char refpath[512];
    snprintf(refpath, sizeof refpath, "refs/heads/%s", branch);
    free(branch);
    return ref_read(refpath, id_out) == 0 ? 0 : -1;
}

int head_update(const ObjectID *id) {
    char *branch;
    ObjectID dummy;
    if (head_parse(&branch, &dummy) != 0) return -1;
    if (!branch) return head_set_detached(id);
    char refpath[512];
    snprintf(refpath, sizeof refpath, "refs/heads/%s", branch);
    free(branch);
    return ref_write(refpath, id);
}

int head_set_branch(const char *name) {
    if (!ref_name_valid(name)) return mg_err("'%s' is not a valid branch name", name);
    char line[512];
    int n = snprintf(line, sizeof line, "ref: refs/heads/%s\n", name);
    return write_file_atomic(HEAD_FILE, line, (size_t)n, 0644);
}

int head_set_detached(const ObjectID *id) {
    char line[HASH_HEX_SIZE + 2];
    hash_to_hex(id, line);
    line[HASH_HEX_SIZE] = '\n';
    return write_file_atomic(HEAD_FILE, line, HASH_HEX_SIZE + 1, 0644);
}

// ─── revisions ───────────────────────────────────────────────────────────────

static int resolve_base(const char *name, ObjectID *out) {
    if (strcmp(name, "HEAD") == 0) {
        if (head_read(out) != 0) return mg_err("HEAD does not point to a commit yet (no commits)");
        return 0;
    }
    char refpath[512];
    if (ref_name_valid(name)) {
        snprintf(refpath, sizeof refpath, "refs/heads/%s", name);
        if (ref_read(refpath, out) == 0) return 0;
        snprintf(refpath, sizeof refpath, "refs/tags/%s", name);
        if (ref_read(refpath, out) == 0) return 0;
    }
    if (strlen(name) == HASH_HEX_SIZE && hex_to_hash(name, out) == 0) {
        if (object_exists(out)) return 0;
        return mg_err("no such object: %s", name);
    }
    int rc = object_resolve_prefix(name, out);
    if (rc == 0) return 0;
    if (rc == -2) return mg_err("'%s' is ambiguous (matches several objects)", name);
    return mg_err("unknown revision '%s'", name);
}

int rev_parse(const char *spec, ObjectID *out) {
    size_t n = strcspn(spec, "~^");
    if (n == 0) return mg_err("unknown revision '%s'", spec);
    char *base = xstrndup(spec, n);
    int rc = resolve_base(base, out);
    free(base);
    if (rc != 0) return -1;

    // Suffixes, applied left to right:  ~N = N-th first-parent ancestor,
    // ^N = N-th parent of a merge commit (^ means ^1, ^0 means "itself").
    const char *p = spec + n;
    while (*p) {
        char op = *p++;
        long num = -1;
        if (*p >= '0' && *p <= '9') {
            num = 0;
            while (*p >= '0' && *p <= '9') {
                num = num * 10 + (*p++ - '0');
                if (num > 100000) return mg_err("bad revision suffix in '%s'", spec);
            }
        }
        Commit c;
        if (op == '^') {
            long which = (num < 0) ? 1 : num;
            if (which == 0) continue;
            if (commit_read(out, &c) != 0) return mg_err("'%s': '^' needs a commit", spec);
            if (which > c.nparents) { commit_free(&c); return mg_err("'%s': commit has no parent number %ld", spec, which); }
            *out = c.parents[which - 1];
            commit_free(&c);
        } else if (op == '~') {
            long steps = (num < 0) ? 1 : num;
            for (long i = 0; i < steps; i++) {
                if (commit_read(out, &c) != 0) return mg_err("'%s': '~' needs a commit", spec);
                if (c.nparents == 0) { commit_free(&c); return mg_err("'%s': history is not that long", spec); }
                *out = c.parents[0];
                commit_free(&c);
            }
        } else {
            return mg_err("bad revision '%s'", spec);
        }
    }
    return 0;
}

int rev_parse_commit(const char *spec, ObjectID *out) {
    if (rev_parse(spec, out) != 0) return -1;
    ObjectType t;
    void *d;
    size_t l;
    if (object_read(out, &t, &d, &l) != 0) return mg_err("'%s' is missing or corrupt", spec);
    free(d);
    if (t != OBJ_COMMIT) return mg_err("'%s' is not a commit", spec);
    return 0;
}

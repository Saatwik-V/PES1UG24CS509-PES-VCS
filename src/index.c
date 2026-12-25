// index.c - staging area implementation (see index.h).
#include "index.h"
#include "object.h"
#include "util.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void index_init(Index *ix) { ix->entries = NULL; ix->count = ix->cap = 0; }

void index_free(Index *ix) {
    for (int i = 0; i < ix->count; i++) free(ix->entries[i].path);
    free(ix->entries);
    index_init(ix);
}

void index_copy(Index *dst, const Index *src) {
    index_init(dst);
    dst->entries = xmalloc((size_t)(src->count ? src->count : 1) * sizeof *dst->entries);
    dst->cap = src->count ? src->count : 1;
    for (int i = 0; i < src->count; i++) {
        dst->entries[i] = src->entries[i];
        dst->entries[i].path = xstrdup(src->entries[i].path);
    }
    dst->count = src->count;
}

// First position whose path is >= `path` (binary search); *found says equality.
static int lower_bound(const Index *ix, const char *path, int *found) {
    int lo = 0, hi = ix->count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(ix->entries[mid].path, path);
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    *found = (lo < ix->count && strcmp(ix->entries[lo].path, path) == 0);
    return lo;
}

IndexEntry *index_find(const Index *ix, const char *path) {
    int found;
    int pos = lower_bound(ix, path, &found);
    return found ? &ix->entries[pos] : NULL;
}

int index_remove(Index *ix, const char *path) {
    int found;
    int pos = lower_bound(ix, path, &found);
    if (!found) return -1;
    free(ix->entries[pos].path);
    memmove(&ix->entries[pos], &ix->entries[pos + 1], (size_t)(ix->count - pos - 1) * sizeof *ix->entries);
    ix->count--;
    return 0;
}

void index_remove_under(Index *ix, const char *dir) {
    size_t n = strlen(dir);
    int w = 0;
    for (int i = 0; i < ix->count; i++) {
        if (strncmp(ix->entries[i].path, dir, n) == 0 && ix->entries[i].path[n] == '/') {
            free(ix->entries[i].path);
            continue;
        }
        ix->entries[w++] = ix->entries[i];
    }
    ix->count = w;
}

void index_set(Index *ix, const IndexEntry *e) {
    // Directory/file clashes: adding "a/b" must evict a tracked file "a";
    // adding file "a" must evict everything under "a/".
    char *p = xstrdup(e->path);
    for (char *s = strchr(p, '/'); s; s = strchr(s + 1, '/')) {
        *s = '\0';
        index_remove(ix, p);
        *s = '/';
    }
    free(p);
    index_remove_under(ix, e->path);

    int found;
    int pos = lower_bound(ix, e->path, &found);
    if (found) {                                    // same path: keep our allocation
        char *keep = ix->entries[pos].path;
        ix->entries[pos] = *e;
        ix->entries[pos].path = keep;
        return;
    }
    MG_GROW(ix->entries, ix->count, ix->cap);
    memmove(&ix->entries[pos + 1], &ix->entries[pos], (size_t)(ix->count - pos) * sizeof *ix->entries);
    ix->entries[pos] = *e;
    ix->entries[pos].path = xstrdup(e->path);
    ix->count++;
}

void index_append_owned(Index *ix, IndexEntry *e) {
    MG_GROW(ix->entries, ix->count, ix->cap);
    ix->entries[ix->count++] = *e;
}

// ─── parse / serialize ───────────────────────────────────────────────────────

static void set_err(char *err, size_t errsz, int line, const char *msg) {
    if (err && errsz) snprintf(err, errsz, "line %d: %s", line, msg);
}

static int parse_u64(const char *s, size_t n, uint64_t *out) {
    if (n == 0 || n > 20) return -1;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        uint64_t d = (uint64_t)(s[i] - '0');
        if (v > (UINT64_MAX - d) / 10) return -1;
        v = v * 10 + d;
    }
    *out = v;
    return 0;
}

const char *index_find_clash(const Index *ix) {
    for (int i = 0; i < ix->count; i++) {
        char *s = xstrdup(ix->entries[i].path);
        for (char *sl = strchr(s, '/'); sl; sl = strchr(sl + 1, '/')) {
            *sl = '\0';
            if (index_find(ix, s)) {
                free(s);
                return ix->entries[i].path;      // some file "a" exists above this entry
            }
            *sl = '/';
        }
        free(s);
    }
    return NULL;
}

int index_parse(const char *text, size_t len, Index *out, char *err, size_t errsz) {
    index_init(out);
    const char *p = text, *end = text + len;
    int line = 0;
    while (p < end) {
        line++;
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) { set_err(err, errsz, line, "missing newline at end of line (truncated file?)"); goto bad; }
        // Split on the first four spaces; the path is everything after, spaces included.
        const char *f[5];
        size_t fl[5];
        const char *q = p;
        for (int i = 0; i < 4; i++) {
            const char *sp = memchr(q, ' ', (size_t)(nl - q));
            if (!sp) { set_err(err, errsz, line, "expected 5 fields"); goto bad; }
            f[i] = q; fl[i] = (size_t)(sp - q);
            q = sp + 1;
        }
        f[4] = q; fl[4] = (size_t)(nl - q);

        IndexEntry e;
        memset(&e, 0, sizeof e);
        // mode: octal digits, one of the three file modes
        uint32_t mode = 0;
        if (fl[0] == 0 || fl[0] > 6) { set_err(err, errsz, line, "bad mode"); goto bad; }
        for (size_t i = 0; i < fl[0]; i++) {
            if (f[0][i] < '0' || f[0][i] > '7') { set_err(err, errsz, line, "bad mode"); goto bad; }
            mode = mode * 8 + (uint32_t)(f[0][i] - '0');
        }
        if (mode != MODE_FILE && mode != MODE_EXEC && mode != MODE_SYMLINK) {
            set_err(err, errsz, line, "unsupported file mode"); goto bad;
        }
        e.mode = mode;
        char hex[HASH_HEX_SIZE + 1];
        if (fl[1] != HASH_HEX_SIZE) { set_err(err, errsz, line, "bad hash length"); goto bad; }
        memcpy(hex, f[1], HASH_HEX_SIZE); hex[HASH_HEX_SIZE] = '\0';
        if (hex_to_hash(hex, &e.hash) != 0) { set_err(err, errsz, line, "bad hash"); goto bad; }
        if (parse_u64(f[2], fl[2], &e.mtime_sec) != 0) { set_err(err, errsz, line, "bad mtime"); goto bad; }
        if (parse_u64(f[3], fl[3], &e.size) != 0) { set_err(err, errsz, line, "bad size"); goto bad; }
        if (memchr(f[4], '\0', fl[4])) { set_err(err, errsz, line, "NUL byte in path"); goto bad; }
        char *path = xstrndup(f[4], fl[4]);
        if (!path_is_trackable(path)) { free(path); set_err(err, errsz, line, "invalid path"); goto bad; }
        // must be strictly increasing => sorted and unique
        if (out->count > 0 && strcmp(out->entries[out->count - 1].path, path) >= 0) {
            free(path); set_err(err, errsz, line, "paths not sorted or duplicated"); goto bad;
        }
        MG_GROW(out->entries, out->count, out->cap);
        e.path = path;
        out->entries[out->count++] = e;
        p = nl + 1;
    }
    {
        const char *clash = index_find_clash(out);
        if (clash) {
            set_err(err, errsz, 0, "a path is tracked both as a file and as a directory");
            goto bad;
        }
    }
    return 0;
bad:
    index_free(out);
    return -1;
}

void index_serialize(const Index *ix, char **text_out, size_t *len_out) {
    Buf b;
    buf_init(&b);
    for (int i = 0; i < ix->count; i++) {
        const IndexEntry *e = &ix->entries[i];
        char hex[HASH_HEX_SIZE + 1];
        hash_to_hex(&e->hash, hex);
        buf_printf(&b, "%o %s %llu %llu %s\n", (unsigned)e->mode, hex,
                   (unsigned long long)e->mtime_sec, (unsigned long long)e->size, e->path);
    }
    *len_out = b.len;
    *text_out = buf_detach(&b);
}

int index_load(Index *ix) {
    index_init(ix);
    void *data;
    size_t len;
    if (read_file(INDEX_FILE, &data, &len) != 0) {
        if (errno == ENOENT) return 0;                 // nothing staged yet
        return mg_err("cannot read %s: %s", INDEX_FILE, strerror(errno));
    }
    char err[128];
    int rc = index_parse(data, len, ix, err, sizeof err);
    free(data);
    if (rc != 0) return mg_err("%s is corrupt (%s)", INDEX_FILE, err);
    return 0;
}

int index_save(const Index *ix) {
    char *text;
    size_t len;
    index_serialize(ix, &text, &len);
    int rc = write_file_atomic(INDEX_FILE, text, len, 0644);
    free(text);
    return rc;
}

// ─── staging a working-tree path ─────────────────────────────────────────────

int index_stage_path(Index *ix, const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return mg_err("cannot stat '%s': %s", path, strerror(errno));

    void *data = NULL;
    size_t len = 0;
    IndexEntry e;
    memset(&e, 0, sizeof e);
    if (S_ISLNK(st.st_mode)) {
        // A symlink is stored as a blob containing its target path (like Git).
        char *target = xmalloc((size_t)st.st_size + 1);
        ssize_t n = readlink(path, target, (size_t)st.st_size + 1);
        if (n < 0) { free(target); return mg_err("cannot read link '%s': %s", path, strerror(errno)); }
        data = target;
        len = (size_t)n;
        e.mode = MODE_SYMLINK;
    } else if (S_ISREG(st.st_mode)) {
        if (read_file(path, &data, &len) != 0) return mg_err("cannot read '%s': %s", path, strerror(errno));
        e.mode = (st.st_mode & S_IXUSR) ? MODE_EXEC : MODE_FILE;
    } else {
        return mg_err("'%s' is not a regular file or symlink", path);
    }
    int rc = object_write(OBJ_BLOB, data, len, &e.hash);
    free(data);
    if (rc != 0) return -1;
    e.mtime_sec = (uint64_t)st.st_mtime;
    e.size = (uint64_t)len;
    e.path = (char *)path;          // index_set copies it
    index_set(ix, &e);
    return 0;
}

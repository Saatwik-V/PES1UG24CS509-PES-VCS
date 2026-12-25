// util.c - see util.h
#include "util.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int mg_err(const char *fmt, ...) {
    va_list ap;
    fputs("error: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return -1;
}

static void oom(void) {
    fputs("fatal: out of memory\n", stderr);
    exit(1);
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) oom();
    return p;
}

void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) oom();
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) oom();
    return q;
}

char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }

char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

// ─── Buf ─────────────────────────────────────────────────────────────────────

void buf_init(Buf *b) { b->data = NULL; b->len = b->cap = 0; }

void buf_free(Buf *b) { free(b->data); buf_init(b); }

static void buf_reserve(Buf *b, size_t extra) {
    size_t need = b->len + extra + 1;           // +1 for the terminating NUL
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need) cap *= 2;
    b->data = xrealloc(b->data, cap);
    b->cap = cap;
}

void buf_append(Buf *b, const void *data, size_t len) {
    buf_reserve(b, len);
    if (len) memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

void buf_puts(Buf *b, const char *s) { buf_append(b, s, strlen(s)); }

void buf_putc(Buf *b, char c) { buf_append(b, &c, 1); }

void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) { va_end(ap2); return; }
    buf_reserve(b, (size_t)n);
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
}

char *buf_detach(Buf *b) {
    if (!b->data) buf_reserve(b, 0), b->data[0] = '\0';
    char *p = b->data;
    buf_init(b);
    return p;
}

// ─── Files ───────────────────────────────────────────────────────────────────

int read_file(const char *path, void **data, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0) { int e = errno; close(fd); errno = e; return -1; }
    if (!S_ISREG(st.st_mode)) { close(fd); errno = EISDIR; return -1; }
    size_t size = (size_t)st.st_size, got = 0;
    char *p = xmalloc(size + 1);
    while (got < size) {
        ssize_t r = read(fd, p + got, size - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            int e = errno; free(p); close(fd); errno = e;
            return -1;
        }
        if (r == 0) break;                  // file shrank while reading
        got += (size_t)r;
    }
    close(fd);
    p[got] = '\0';
    *data = p;
    *len = got;
    return 0;
}

static void fsync_dir_of(const char *path) {
    char dir[4096];
    const char *slash = strrchr(path, '/');
    if (!slash) snprintf(dir, sizeof dir, ".");
    else if (slash == path) snprintf(dir, sizeof dir, "/");
    else snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path);
    int fd = open(dir, O_RDONLY);
    if (fd >= 0) {
        (void)fsync(fd);                    // best effort: some filesystems refuse
        close(fd);
    }
}

int write_file_atomic(const char *path, const void *data, size_t len, unsigned mode) {
    char tmp[4096 + 32];
    const char *slash = strrchr(path, '/');
    if (slash) snprintf(tmp, sizeof tmp, "%.*s/.tmp-XXXXXX", (int)(slash - path), path);
    else snprintf(tmp, sizeof tmp, ".tmp-XXXXXX");
    int fd = mkstemp(tmp);
    if (fd < 0) return mg_err("cannot create temporary file for %s: %s", path, strerror(errno));
    const char *p = data;
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, p + done, len - done);
        if (w < 0) {
            if (errno == EINTR) continue;
            int e = errno; close(fd); unlink(tmp);
            return mg_err("write failed for %s: %s", path, strerror(e));
        }
        done += (size_t)w;
    }
    if (fchmod(fd, (mode_t)mode) != 0 || fsync(fd) != 0) {
        int e = errno; close(fd); unlink(tmp);
        return mg_err("cannot sync %s: %s", path, strerror(e));
    }
    if (close(fd) != 0) { int e = errno; unlink(tmp); return mg_err("close failed for %s: %s", path, strerror(e)); }
    if (rename(tmp, path) != 0) {
        int e = errno; unlink(tmp);
        return mg_err("cannot rename temporary file to %s: %s", path, strerror(e));
    }
    fsync_dir_of(path);
    return 0;
}

int mkdir_parents(const char *path) {
    char *copy = xstrdup(path);
    int rc = 0;
    for (char *p = copy + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
            rc = mg_err("cannot create directory %s: %s", copy, strerror(errno));
            break;
        }
        if (!path_is_dir(copy)) { rc = mg_err("%s exists and is not a directory", copy); break; }
        *p = '/';
    }
    free(copy);
    return rc;
}

int path_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int path_exists_nofollow(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

void rmdir_empty_parents(const char *path) {
    char *copy = xstrdup(path);
    for (char *slash = strrchr(copy, '/'); slash; slash = strrchr(copy, '/')) {
        *slash = '\0';
        if (rmdir(copy) != 0) break;        // not empty (or not removable): stop
    }
    free(copy);
}

// ─── Paths ───────────────────────────────────────────────────────────────────

int path_normalize(const char *in, char *out, size_t outsz, int allow_empty) {
    if (!in || in[0] == '/') return -1;
    size_t n = 0;
    out[0] = '\0';
    const char *p = in;
    while (*p) {
        while (*p == '/') p++;
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t clen = (size_t)(p - start);
        if (clen == 0 || (clen == 1 && start[0] == '.')) continue;
        if (clen == 2 && start[0] == '.' && start[1] == '.') {
            if (n == 0) return -1;                     // would escape the root
            while (n > 0 && out[n - 1] != '/') n--;     // drop last component
            if (n > 0) n--;                             // and its slash
            out[n] = '\0';
            continue;
        }
        if (n + clen + 2 > outsz) return -1;
        if (n > 0) out[n++] = '/';
        memcpy(out + n, start, clen);
        n += clen;
        out[n] = '\0';
    }
    if (n == 0 && !allow_empty) return -1;
    return 0;
}

int path_is_trackable(const char *p) {
    if (!p || !*p || strlen(p) >= 4096) return 0;
    char norm[4096];
    if (path_normalize(p, norm, sizeof norm, 0) != 0) return 0;
    if (strcmp(norm, p) != 0) return 0;               // must already be normal
    for (const char *c = p; *c; c++)
        if ((unsigned char)*c < 0x20 || *c == 0x7f) return 0;   // no newlines/control chars
    const char *s = p;
    while (*s) {
        const char *e = strchr(s, '/');
        size_t clen = e ? (size_t)(e - s) : strlen(s);
        if (clen == strlen(MG_DIR) && strncmp(s, MG_DIR, clen) == 0) return 0;
        if (!e) break;
        s = e + 1;
    }
    return 1;
}

// ─── IdMap ───────────────────────────────────────────────────────────────────

void idmap_init(IdMap *m) { memset(m, 0, sizeof *m); }

void idmap_free(IdMap *m) {
    free(m->keys); free(m->vals); free(m->used);
    idmap_init(m);
}

static size_t id_slot(const ObjectID *id, size_t cap) {
    uint64_t h = 0;
    memcpy(&h, id->hash, sizeof h);     // SHA-256 output is already uniformly random
    return (size_t)(h & (cap - 1));
}

static void idmap_grow(IdMap *m) {
    IdMap n;
    n.cap = m->cap ? m->cap * 2 : 64;
    n.keys = xmalloc(n.cap * sizeof *n.keys);
    n.vals = xmalloc(n.cap * sizeof *n.vals);
    n.used = xcalloc(n.cap, 1);
    n.count = 0;
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->used[i]) continue;
        size_t s = id_slot(&m->keys[i], n.cap);
        while (n.used[s]) s = (s + 1) & (n.cap - 1);
        n.keys[s] = m->keys[i]; n.vals[s] = m->vals[i]; n.used[s] = 1; n.count++;
    }
    idmap_free(m);
    *m = n;
}

int idmap_put(IdMap *m, const ObjectID *id, int val) {
    if ((m->count + 1) * 2 > m->cap) idmap_grow(m);
    size_t s = id_slot(id, m->cap);
    while (m->used[s]) {
        if (memcmp(m->keys[s].hash, id->hash, HASH_SIZE) == 0) { m->vals[s] = val; return 0; }
        s = (s + 1) & (m->cap - 1);
    }
    m->keys[s] = *id; m->vals[s] = val; m->used[s] = 1; m->count++;
    return 1;
}

int idmap_get(const IdMap *m, const ObjectID *id, int *val) {
    if (m->cap == 0) return 0;
    size_t s = id_slot(id, m->cap);
    while (m->used[s]) {
        if (memcmp(m->keys[s].hash, id->hash, HASH_SIZE) == 0) {
            if (val) *val = m->vals[s];
            return 1;
        }
        s = (s + 1) & (m->cap - 1);
    }
    return 0;
}

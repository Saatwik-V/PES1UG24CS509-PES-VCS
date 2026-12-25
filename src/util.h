// util.h - small helpers used everywhere: error reporting, checked
// allocation, a growable buffer, file helpers and path handling.
#ifndef MG_UTIL_H
#define MG_UTIL_H

#include "minigit.h"
#include <stdarg.h>

#if defined(__GNUC__) || defined(__clang__)
#define MG_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define MG_PRINTF(a, b)
#endif

// Print "error: <message>" to stderr and return -1, so callers can write
//   return mg_err("cannot open %s", path);
int mg_err(const char *fmt, ...) MG_PRINTF(1, 2);

// Checked allocation: print a message and exit(1) when out of memory.
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);

// Grow a heap array so it can hold at least `need` elements (doubling).
// Usage: MG_GROW(arr, count, cap) before arr[count++] = ...
#define MG_GROW(arr, count, cap)                                      \
    do {                                                              \
        if ((size_t)(count) >= (size_t)(cap)) {                       \
            (cap) = (cap) ? (cap) * 2 : 16;                           \
            (arr) = xrealloc((arr), (size_t)(cap) * sizeof(*(arr)));  \
        }                                                             \
    } while (0)

// ─── Growable byte buffer ────────────────────────────────────────────────────
typedef struct {
    char  *data;   // always NUL-terminated once anything was appended
    size_t len;
    size_t cap;
} Buf;

void buf_init(Buf *b);
void buf_free(Buf *b);
void buf_append(Buf *b, const void *data, size_t len);
void buf_puts(Buf *b, const char *s);
void buf_putc(Buf *b, char c);
void buf_printf(Buf *b, const char *fmt, ...) MG_PRINTF(2, 3);
char *buf_detach(Buf *b);   // caller frees; buffer is reset

// ─── Files ───────────────────────────────────────────────────────────────────
// Read a whole file. *data is malloc'ed with one extra NUL byte (not counted
// in *len). Returns 0, or -1 with errno set (no message printed).
int read_file(const char *path, void **data, size_t *len);
// Atomically replace `path`: write a temp file in the same directory, fsync it,
// rename() over the target, fsync the directory. Prints an error on failure.
int write_file_atomic(const char *path, const void *data, size_t len, unsigned mode);
// mkdir -p for the *parent directories* of `path`.
int mkdir_parents(const char *path);
int path_is_dir(const char *path);      // follows symlinks
int path_exists_nofollow(const char *path);
// Remove empty parent directories of `path` (stops at the first non-empty one).
void rmdir_empty_parents(const char *path);

// ─── Paths ───────────────────────────────────────────────────────────────────
// Collapse "." and ".." and duplicate slashes in a *relative* path.
// Returns 0 and writes the result to out, or -1 if the path is empty, absolute,
// or escapes upwards via "..". "" and "." normalise to "" only when
// allow_empty is nonzero.
int path_normalize(const char *in, char *out, size_t outsz, int allow_empty);
// A path that may be stored in the index: normalised, relative, no component
// that is "", ".", "..", or ".minigit", no control characters.
int path_is_trackable(const char *p);

// ─── Id set / map (open addressing, keyed by ObjectID) ───────────────────────
typedef struct {
    ObjectID *keys;
    int      *vals;
    uint8_t  *used;
    size_t    cap;    // power of two
    size_t    count;
} IdMap;

void idmap_init(IdMap *m);
void idmap_free(IdMap *m);
// Insert or overwrite. Returns 1 when the key was new, 0 if it already existed.
int  idmap_put(IdMap *m, const ObjectID *id, int val);
// Returns 1 and stores the value if present.
int  idmap_get(const IdMap *m, const ObjectID *id, int *val);
static inline int idmap_has(const IdMap *m, const ObjectID *id) { return idmap_get(m, id, NULL); }

#endif

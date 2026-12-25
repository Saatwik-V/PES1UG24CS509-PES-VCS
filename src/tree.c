// tree.c - tree objects: parse, serialize, build from index, flatten.
#include "tree.h"
#include "object.h"
#include "util.h"
#include <string.h>

#define MAX_TREE_DEPTH 256

void tree_init(Tree *t) { t->entries = NULL; t->count = t->cap = 0; }

void tree_free(Tree *t) {
    for (int i = 0; i < t->count; i++) free(t->entries[i].name);
    free(t->entries);
    tree_init(t);
}

void tree_add(Tree *t, uint32_t mode, const ObjectID *hash, const char *name) {
    MG_GROW(t->entries, t->count, t->cap);
    TreeEntry *e = &t->entries[t->count++];
    e->mode = mode;
    e->hash = *hash;
    e->name = xstrdup(name);
}

static int valid_mode(uint32_t m) {
    return m == MODE_FILE || m == MODE_EXEC || m == MODE_SYMLINK || m == MODE_DIR;
}

static int valid_name(const char *n) {
    if (!*n || strchr(n, '/')) return 0;
    if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0 || strcmp(n, MG_DIR) == 0) return 0;
    return 1;
}

int tree_name_cmp(const char *a, int a_is_dir, const char *b, int b_is_dir) {
    size_t la = strlen(a), lb = strlen(b), n = la < lb ? la : lb;
    int c = memcmp(a, b, n);
    if (c) return c;
    // one is a prefix of the other: compare the next char, imagining '/' after dirs
    unsigned char ca = la > n ? (unsigned char)a[n] : (a_is_dir ? '/' : 0);
    unsigned char cb = lb > n ? (unsigned char)b[n] : (b_is_dir ? '/' : 0);
    return (int)ca - (int)cb;
}

static int entry_cmp(const void *x, const void *y) {
    const TreeEntry *a = x, *b = y;
    return tree_name_cmp(a->name, a->mode == MODE_DIR, b->name, b->mode == MODE_DIR);
}

static int name_cmp_only(const void *x, const void *y) {
    return strcmp(*(char *const *)x, *(char *const *)y);
}

// A file "a" and a directory "a" sort apart (a, a.b, a/) so entry_cmp alone
// cannot see the duplicate; compare plain names.
static int has_duplicate_names(const TreeEntry *e, int n) {
    if (n < 2) return 0;
    const char **names = xmalloc((size_t)n * sizeof *names);
    for (int i = 0; i < n; i++) names[i] = e[i].name;
    qsort(names, (size_t)n, sizeof *names, name_cmp_only);
    int dup = 0;
    for (int i = 1; i < n && !dup; i++) dup = strcmp(names[i - 1], names[i]) == 0;
    free(names);
    return dup;
}

int tree_parse(const void *data, size_t len, Tree *out) {
    tree_init(out);
    const uint8_t *p = data, *end = p + len;
    while (p < end) {
        const uint8_t *sp = memchr(p, ' ', (size_t)(end - p));
        if (!sp || sp == p || sp - p > 6 || *p == '0') goto bad;      // no leading zeros: one tree, one byte string, one hash
        uint32_t mode = 0;
        for (const uint8_t *d = p; d < sp; d++) {
            if (*d < '0' || *d > '7') goto bad;
            mode = mode * 8 + (uint32_t)(*d - '0');
        }
        if (!valid_mode(mode)) goto bad;
        const uint8_t *nul = memchr(sp + 1, '\0', (size_t)(end - sp - 1));
        if (!nul) goto bad;
        char *name = xstrndup((const char *)sp + 1, (size_t)(nul - sp - 1));
        if (!valid_name(name) || end - (nul + 1) < HASH_SIZE) { free(name); goto bad; }
        MG_GROW(out->entries, out->count, out->cap);
        TreeEntry *e = &out->entries[out->count++];
        e->mode = mode;
        e->name = name;
        memcpy(e->hash.hash, nul + 1, HASH_SIZE);
        p = nul + 1 + HASH_SIZE;
        if (out->count > 1) {                       // must be strictly ascending
            const TreeEntry *prev = &out->entries[out->count - 2];
            if (entry_cmp(prev, e) >= 0) goto bad;
        }
    }
    if (has_duplicate_names(out->entries, out->count)) goto bad;
    return 0;
bad:
    tree_free(out);
    return -1;
}

int tree_serialize(const Tree *t, void **data_out, size_t *len_out) {
    Buf b;
    buf_init(&b);
    TreeEntry *sorted = xmalloc((size_t)(t->count ? t->count : 1) * sizeof *sorted);
    if (t->count) memcpy(sorted, t->entries, (size_t)t->count * sizeof *sorted);
    qsort(sorted, (size_t)t->count, sizeof *sorted, entry_cmp);
    if (has_duplicate_names(sorted, t->count)) { free(sorted); return -1; }
    for (int i = 0; i < t->count; i++) {
        if (!valid_mode(sorted[i].mode) || !valid_name(sorted[i].name) ||
            (i > 0 && entry_cmp(&sorted[i - 1], &sorted[i]) == 0)) {
            free(sorted);
            buf_free(&b);
            return -1;
        }
        buf_printf(&b, "%o %s", (unsigned)sorted[i].mode, sorted[i].name);
        buf_putc(&b, '\0');
        buf_append(&b, sorted[i].hash.hash, HASH_SIZE);
    }
    free(sorted);
    *len_out = b.len;
    *data_out = buf_detach(&b);
    return 0;
}

// ─── build from index ────────────────────────────────────────────────────────

// Build the tree for ix->entries[lo..hi), all of which live under the same
// directory whose path is `plen` bytes long (including its trailing '/').
// Because the index is sorted by path, all entries of one subdirectory are
// contiguous, so a single left-to-right scan is enough.
static int build_tree(const Index *ix, int lo, int hi, size_t plen, ObjectID *out) {
    Tree t;
    tree_init(&t);
    int i = lo, rc = -1;
    while (i < hi) {
        const IndexEntry *e = &ix->entries[i];
        const char *rest = e->path + plen;
        const char *slash = strchr(rest, '/');
        if (!slash) {
            tree_add(&t, e->mode, &e->hash, rest);
            i++;
            continue;
        }
        size_t dlen = (size_t)(slash - rest);
        int j = i;                                  // find the end of this subdirectory's run
        while (j < hi && strncmp(ix->entries[j].path + plen, rest, dlen) == 0 &&
               ix->entries[j].path[plen + dlen] == '/')
            j++;
        ObjectID sub;
        if (build_tree(ix, i, j, plen + dlen + 1, &sub) != 0) goto done;
        char *name = xstrndup(rest, dlen);
        tree_add(&t, MODE_DIR, &sub, name);
        free(name);
        i = j;
    }
    void *data;
    size_t len;
    if (tree_serialize(&t, &data, &len) != 0) { mg_err("cannot build tree: invalid entry"); goto done; }
    rc = object_write(OBJ_TREE, data, len, out);
    free(data);
done:
    tree_free(&t);
    return rc;
}

int tree_from_index(const Index *ix, ObjectID *root_out) {
    return build_tree(ix, 0, ix->count, 0, root_out);
}

// ─── flatten ─────────────────────────────────────────────────────────────────

static int flatten_rec(const ObjectID *id, const char *prefix, int depth, Index *out) {
    if (depth > MAX_TREE_DEPTH) return mg_err("tree nesting too deep");
    void *data;
    size_t len;
    if (object_read_typed(id, OBJ_TREE, &data, &len) != 0) {
        char hex[HASH_HEX_SIZE + 1];
        hash_to_hex(id, hex);
        return mg_err("cannot read tree %s (missing or corrupt)", hex);
    }
    Tree t;
    int rc = tree_parse(data, len, &t);
    free(data);
    if (rc != 0) return mg_err("malformed tree object");
    for (int i = 0; i < t.count && rc == 0; i++) {
        const TreeEntry *e = &t.entries[i];
        size_t plen = strlen(prefix);
        char *path = xmalloc(plen + strlen(e->name) + 2);
        sprintf(path, "%s%s", prefix, e->name);
        if (strlen(path) >= 4096) {
            rc = mg_err("path too long in tree");
        } else if (e->mode == MODE_DIR) {
            strcat(path, "/");
            rc = flatten_rec(&e->hash, path, depth + 1, out);
        } else {
            // DFS over Git-ordered trees yields strcmp-sorted paths, so appending is enough.
            IndexEntry ie;
            memset(&ie, 0, sizeof ie);
            ie.mode = e->mode;
            ie.hash = e->hash;
            ie.path = path;                 // ownership moves to the index
            index_append_owned(out, &ie);
            path = NULL;
        }
        free(path);
    }
    tree_free(&t);
    return rc;
}

int tree_flatten(const ObjectID *root, Index *out) {
    index_init(out);
    if (flatten_rec(root, "", 0, out) != 0) {
        index_free(out);
        return -1;
    }
    return 0;
}

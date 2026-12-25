// object.c - content-addressable object store (see object.h).
//
// Layout and the "<type> <size>\0<payload>" format follow Git's loose-object
// format, but with SHA-256 and WITHOUT zlib compression (so you can inspect an
// object with `xxd`, which the course report does).

#include "object.h"
#include "sha256.h"
#include "util.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ─── hex helpers ─────────────────────────────────────────────────────────────

void hash_to_hex(const ObjectID *id, char *hex_out) {
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < HASH_SIZE; i++) {
        hex_out[i * 2]     = digits[id->hash[i] >> 4];
        hex_out[i * 2 + 1] = digits[id->hash[i] & 15];
    }
    hex_out[HASH_HEX_SIZE] = '\0';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int hex_to_hash(const char *hex, ObjectID *id_out) {
    if (!hex || strlen(hex) != HASH_HEX_SIZE) return -1;
    ObjectID tmp;
    for (int i = 0; i < HASH_SIZE; i++) {
        int hi = hex_val(hex[i * 2]), lo = hex_val(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        tmp.hash[i] = (uint8_t)(hi << 4 | lo);
    }
    *id_out = tmp;
    return 0;
}

int id_equal(const ObjectID *a, const ObjectID *b) {
    return memcmp(a->hash, b->hash, HASH_SIZE) == 0;
}

int id_is_zero(const ObjectID *a) {
    for (int i = 0; i < HASH_SIZE; i++)
        if (a->hash[i]) return 0;
    return 1;
}

const char *object_type_name(ObjectType t) {
    switch (t) {
        case OBJ_BLOB:   return "blob";
        case OBJ_TREE:   return "tree";
        case OBJ_COMMIT: return "commit";
    }
    return "?";
}

int object_type_parse(const char *s, size_t len, ObjectType *t) {
    if (len == 4 && memcmp(s, "blob", 4) == 0) { *t = OBJ_BLOB; return 0; }
    if (len == 4 && memcmp(s, "tree", 4) == 0) { *t = OBJ_TREE; return 0; }
    if (len == 6 && memcmp(s, "commit", 6) == 0) { *t = OBJ_COMMIT; return 0; }
    return -1;
}

// ─── paths ───────────────────────────────────────────────────────────────────

// .minigit/objects/XX/YYYY...  (first 2 hex chars shard the directory so no
// single directory ends up with millions of files)
void object_path(const ObjectID *id, char *path_out, size_t path_size) {
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    snprintf(path_out, path_size, "%s/%.2s/%s", OBJECTS_DIR, hex, hex + 2);
}

int object_exists(const ObjectID *id) {
    char path[256];
    object_path(id, path, sizeof path);
    return access(path, F_OK) == 0;
}

int object_delete(const ObjectID *id) {
    char path[256];
    object_path(id, path, sizeof path);
    return unlink(path);
}

// ─── hashing ─────────────────────────────────────────────────────────────────

// Build the "<type> <size>\0" header; returns its length (including the NUL).
static size_t make_header(ObjectType type, size_t len, char *hdr, size_t hdrsz) {
    int n = snprintf(hdr, hdrsz, "%s %zu", object_type_name(type), len);
    return (size_t)n + 1;
}

void object_compute_id(ObjectType type, const void *data, size_t len, ObjectID *id_out) {
    char hdr[48];
    size_t hlen = make_header(type, len, hdr, sizeof hdr);
    Sha256 c;
    sha256_init(&c);
    sha256_update(&c, hdr, hlen);
    sha256_update(&c, data, len);
    sha256_final(&c, id_out->hash);
}

// ─── write ───────────────────────────────────────────────────────────────────

int object_write(ObjectType type, const void *data, size_t len, ObjectID *id_out) {
    if (!id_out || (!data && len)) return -1;
    ObjectID id;
    object_compute_id(type, data, len, &id);
    *id_out = id;
    if (object_exists(&id)) return 0;               // deduplication

    char hdr[48];
    size_t hlen = make_header(type, len, hdr, sizeof hdr);

    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(&id, hex);
    char shard[128], final_path[256], tmp[160];
    snprintf(shard, sizeof shard, "%s/%.2s", OBJECTS_DIR, hex);
    object_path(&id, final_path, sizeof final_path);
    if (mkdir(shard, 0755) != 0 && errno != EEXIST)
        return mg_err("cannot create %s: %s", shard, strerror(errno));

    // Write to a temp file in the SAME directory, fsync, then rename(): readers
    // never see a half-written object (rename is atomic on POSIX).
    snprintf(tmp, sizeof tmp, "%s/tmp_obj_XXXXXX", shard);
    int fd = mkstemp(tmp);
    if (fd < 0) return mg_err("cannot create temporary object file in %s: %s", shard, strerror(errno));

    struct { const void *p; size_t n; } parts[2] = { { hdr, hlen }, { data, len } };
    for (int i = 0; i < 2; i++) {
        size_t done = 0;
        while (done < parts[i].n) {
            ssize_t w = write(fd, (const char *)parts[i].p + done, parts[i].n - done);
            if (w < 0) {
                if (errno == EINTR) continue;
                int e = errno; close(fd); unlink(tmp);
                return mg_err("write to object file failed: %s", strerror(e));
            }
            done += (size_t)w;
        }
    }
    if (fchmod(fd, 0444) != 0 || fsync(fd) != 0) {   // objects are immutable: read-only
        int e = errno; close(fd); unlink(tmp);
        return mg_err("cannot sync object file: %s", strerror(e));
    }
    if (close(fd) != 0) { int e = errno; unlink(tmp); return mg_err("close failed: %s", strerror(e)); }
    if (rename(tmp, final_path) != 0) {
        int e = errno; unlink(tmp);
        return mg_err("cannot store object %s: %s", hex, strerror(e));
    }
    int dfd = open(shard, O_RDONLY);                 // make the rename itself durable
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
    return 0;
}

// ─── read ────────────────────────────────────────────────────────────────────

int object_read(const ObjectID *id, ObjectType *type_out, void **data_out, size_t *len_out) {
    if (!id || !type_out || !data_out || !len_out) return -1;
    char path[256];
    object_path(id, path, sizeof path);

    unsigned char *file;
    size_t flen;
    if (read_file(path, (void **)&file, &flen) != 0) return -1;

    // 1. integrity: the file's bytes must hash to the name it is stored under.
    ObjectID actual;
    sha256_hash(file, flen, actual.hash);
    if (!id_equal(&actual, id)) { free(file); return -1; }

    // 2. header "<type> <decimal size>\0"
    unsigned char *nul = memchr(file, '\0', flen);
    unsigned char *sp = nul ? memchr(file, ' ', (size_t)(nul - file)) : NULL;
    ObjectType type;
    if (!nul || !sp || object_type_parse((char *)file, (size_t)(sp - file), &type) != 0) {
        free(file);
        return -1;
    }
    size_t declared = 0;
    if (sp + 1 == nul) { free(file); return -1; }        // empty size field
    for (const unsigned char *d = sp + 1; d < nul; d++) {
        if (*d < '0' || *d > '9' || declared > (SIZE_MAX - 9) / 10) { free(file); return -1; }
        declared = declared * 10 + (size_t)(*d - '0');
    }
    size_t hlen = (size_t)(nul - file) + 1;
    if (declared != flen - hlen) { free(file); return -1; }

    // 3. hand the payload to the caller (keep the trailing NUL that read_file added)
    memmove(file, file + hlen, declared + 1);
    *type_out = type;
    *data_out = file;
    *len_out = declared;
    return 0;
}

int object_read_typed(const ObjectID *id, ObjectType want, void **data_out, size_t *len_out) {
    ObjectType t;
    void *d;
    size_t n;
    if (object_read(id, &t, &d, &n) != 0) return -1;
    if (t != want) { free(d); return -1; }
    *data_out = d;
    *len_out = n;
    return 0;
}

// ─── enumeration ─────────────────────────────────────────────────────────────

static int is_hex_name(const char *s, size_t n) {
    if (strlen(s) != n) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return 1;
}

int object_foreach(object_iter_fn fn, void *ctx) {
    DIR *top = opendir(OBJECTS_DIR);
    if (!top) return -1;
    // Collect shard names first so fn may delete objects while we iterate.
    char (*shards)[3] = NULL;
    size_t nshards = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(top)) != NULL) {
        if (!is_hex_name(e->d_name, 2)) continue;
        MG_GROW(shards, nshards, cap);
        memcpy(shards[nshards++], e->d_name, 3);
    }
    closedir(top);

    int rc = 0;
    for (size_t i = 0; i < nshards && rc == 0; i++) {
        char dirpath[128];
        snprintf(dirpath, sizeof dirpath, "%s/%s", OBJECTS_DIR, shards[i]);
        DIR *d = opendir(dirpath);
        if (!d) continue;
        char (*names)[63] = NULL;
        size_t nn = 0, ncap = 0;
        while ((e = readdir(d)) != NULL) {
            if (!is_hex_name(e->d_name, HASH_HEX_SIZE - 2)) continue;   // skips tmp_obj_*
            MG_GROW(names, nn, ncap);
            memcpy(names[nn++], e->d_name, 63);
        }
        closedir(d);
        for (size_t j = 0; j < nn && rc == 0; j++) {
            char hex[HASH_HEX_SIZE + 1];
            snprintf(hex, sizeof hex, "%s%s", shards[i], names[j]);
            ObjectID id;
            if (hex_to_hash(hex, &id) == 0) rc = fn(&id, ctx);
        }
        free(names);
    }
    free(shards);
    return rc;
}

typedef struct {
    const char *prefix;
    size_t plen;
    int matches;
    ObjectID found;
} PrefixCtx;

static int prefix_cb(const ObjectID *id, void *vctx) {
    PrefixCtx *c = vctx;
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    if (strncmp(hex, c->prefix, c->plen) == 0) {
        c->matches++;
        c->found = *id;
    }
    return 0;
}

int object_resolve_prefix(const char *hex, ObjectID *out) {
    size_t n = strlen(hex);
    if (n < 4 || n > HASH_HEX_SIZE) return -1;
    char lower[HASH_HEX_SIZE + 1];
    for (size_t i = 0; i < n; i++) {
        if (hex_val(hex[i]) < 0) return -1;
        lower[i] = (hex[i] >= 'A' && hex[i] <= 'F') ? (char)(hex[i] + 32) : hex[i];
    }
    lower[n] = '\0';
    PrefixCtx c = { lower, n, 0, {{0}} };
    if (object_foreach(prefix_cb, &c) < 0) return -1;
    if (c.matches == 0) return -1;
    if (c.matches > 1) return -2;
    *out = c.found;
    return 0;
}

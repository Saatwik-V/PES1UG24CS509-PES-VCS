// commit.c - commit objects (see commit.h).
#include "commit.h"
#include "object.h"
#include "refs.h"
#include "tree.h"
#include "util.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <string.h>
#include <time.h>

void commit_free(Commit *c) {
    free(c->message);
    c->message = NULL;
}

// ─── parsing ─────────────────────────────────────────────────────────────────

// Parse "<ident> <seconds> <+-hhmm>" into the author buffer + timestamp.
static int parse_ident(const char *s, size_t n, char *author, size_t asz, uint64_t *ts) {
    // walk back over the two trailing space-separated fields
    size_t end = n;
    size_t tz_start = end;
    while (tz_start > 0 && s[tz_start - 1] != ' ') tz_start--;
    if (tz_start == 0 || end - tz_start != 5 || (s[tz_start] != '+' && s[tz_start] != '-')) return -1;
    for (size_t i = tz_start + 1; i < end; i++) if (!isdigit((unsigned char)s[i])) return -1;
    size_t ts_end = tz_start - 1;                 // the space before the tz
    size_t ts_start = ts_end;
    while (ts_start > 0 && s[ts_start - 1] != ' ') ts_start--;
    if (ts_start == 0 || ts_end == ts_start || ts_end - ts_start > 19) return -1;
    uint64_t v = 0;
    for (size_t i = ts_start; i < ts_end; i++) {
        if (!isdigit((unsigned char)s[i])) return -1;
        v = v * 10 + (uint64_t)(s[i] - '0');
    }
    size_t ident_len = ts_start - 1;
    if (ident_len == 0 || ident_len >= asz) return -1;
    memcpy(author, s, ident_len);
    author[ident_len] = '\0';
    *ts = v;
    return 0;
}

static int parse_hex_line(const char *s, size_t n, const char *key, ObjectID *id) {
    size_t kl = strlen(key);
    if (n != kl + 1 + HASH_HEX_SIZE || strncmp(s, key, kl) != 0 || s[kl] != ' ') return -1;
    char hex[HASH_HEX_SIZE + 1];
    memcpy(hex, s + kl + 1, HASH_HEX_SIZE);
    hex[HASH_HEX_SIZE] = '\0';
    return hex_to_hash(hex, id);
}

int commit_parse(const void *data, size_t len, Commit *out) {
    memset(out, 0, sizeof *out);
    const char *p = data, *end = p + len;
    // helper: next header line (without '\n'); returns 0 and advances, or -1 when no more lines
#define NEXT_LINE(lp, ln)                                              \
    do {                                                               \
        const char *nl_ = memchr(p, '\n', (size_t)(end - p));            \
        if (!nl_) goto bad;                                            \
        (lp) = p; (ln) = (size_t)(nl_ - p); p = nl_ + 1;               \
    } while (0)

    const char *line;
    size_t ln;
    NEXT_LINE(line, ln);
    if (parse_hex_line(line, ln, "tree", &out->tree) != 0) goto bad;

    for (;;) {
        NEXT_LINE(line, ln);
        if (ln >= 7 && strncmp(line, "parent ", 7) == 0) {
            if (out->nparents >= MAX_PARENTS) goto bad;
            if (parse_hex_line(line, ln, "parent", &out->parents[out->nparents]) != 0) goto bad;
            out->nparents++;
            continue;
        }
        break;
    }
    uint64_t ts2;
    char who2[256];
    if (ln < 7 || strncmp(line, "author ", 7) != 0 ||
        parse_ident(line + 7, ln - 7, out->author, sizeof out->author, &out->timestamp) != 0) goto bad;
    NEXT_LINE(line, ln);
    if (ln < 10 || strncmp(line, "committer ", 10) != 0 ||
        parse_ident(line + 10, ln - 10, who2, sizeof who2, &ts2) != 0) goto bad;
    NEXT_LINE(line, ln);
    if (ln != 0) goto bad;                        // blank line separates headers from message
    size_t mlen = (size_t)(end - p);
    if (memchr(p, '\0', mlen)) goto bad;
    out->message = xstrndup(p, mlen);
    return 0;
bad:
#undef NEXT_LINE
    commit_free(out);
    memset(out, 0, sizeof *out);
    return -1;
}

int commit_read(const ObjectID *id, Commit *out) {
    void *data;
    size_t len;
    if (object_read_typed(id, OBJ_COMMIT, &data, &len) != 0) return -1;
    int rc = commit_parse(data, len, out);
    free(data);
    return rc;
}

// ─── serializing ─────────────────────────────────────────────────────────────

int commit_serialize(const Commit *c, void **data_out, size_t *len_out) {
    if (!c->message || c->nparents < 0 || c->nparents > MAX_PARENTS) return -1;
    if (!c->author[0] || strchr(c->author, '\n')) return -1;
    Buf b;
    buf_init(&b);
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(&c->tree, hex);
    buf_printf(&b, "tree %s\n", hex);
    for (int i = 0; i < c->nparents; i++) {
        hash_to_hex(&c->parents[i], hex);
        buf_printf(&b, "parent %s\n", hex);
    }
    buf_printf(&b, "author %s %" PRIu64 " +0000\n", c->author, c->timestamp);
    buf_printf(&b, "committer %s %" PRIu64 " +0000\n\n", c->author, c->timestamp);
    buf_puts(&b, c->message);
    *len_out = b.len;
    *data_out = buf_detach(&b);
    return 0;
}

// ─── environment ─────────────────────────────────────────────────────────────

const char *mg_author(void) {
    const char *env = getenv("MINIGIT_AUTHOR");
    return (env && env[0]) ? env : MG_DEFAULT_AUTHOR;
}

uint64_t mg_now(void) {
    const char *env = getenv("MINIGIT_DATE");
    if (env && env[0]) {
        char *endp;
        errno = 0;
        unsigned long long v = strtoull(env, &endp, 10);
        if (errno == 0 && *endp == '\0') return (uint64_t)v;
        fprintf(stderr, "warning: ignoring invalid MINIGIT_DATE '%s'\n", env);
    }
    return (uint64_t)time(NULL);
}

// ─── creating ────────────────────────────────────────────────────────────────

char *commit_normalize_message(const char *msg) {
    size_t n = strlen(msg);
    while (n > 0 && isspace((unsigned char)msg[n - 1])) n--;
    char *out = xmalloc(n + 2);
    memcpy(out, msg, n);
    if (n == 0) { out[0] = '\0'; return out; }
    out[n] = '\n';
    out[n + 1] = '\0';
    return out;
}

int commit_write(const ObjectID *tree, const ObjectID *parents, int nparents,
                 const char *message, ObjectID *id_out) {
    Commit c;
    memset(&c, 0, sizeof c);
    c.tree = *tree;
    if (nparents > MAX_PARENTS) return mg_err("too many parents");
    for (int i = 0; i < nparents; i++) c.parents[i] = parents[i];
    c.nparents = nparents;
    const char *author = mg_author();
    if (strlen(author) >= sizeof c.author || strchr(author, '\n') || !*author)
        return mg_err("MINIGIT_AUTHOR must be a single line shorter than %zu characters", sizeof c.author);
    snprintf(c.author, sizeof c.author, "%s", author);
    c.timestamp = mg_now();
    c.message = commit_normalize_message(message);
    if (c.message[0] == '\0') { commit_free(&c); return mg_err("empty commit message"); }

    void *data;
    size_t len;
    if (commit_serialize(&c, &data, &len) != 0) { commit_free(&c); return mg_err("cannot serialize commit"); }
    commit_free(&c);
    int rc = object_write(OBJ_COMMIT, data, len, id_out);
    free(data);
    return rc;
}

int commit_create(const Index *ix, const char *message, const ObjectID *extra_parent, ObjectID *id_out) {
    ObjectID tree;
    if (tree_from_index(ix, &tree) != 0) return -1;

    ObjectID parents[2];
    int np = 0;
    if (head_read(&parents[np]) == 0) np++;
    if (extra_parent) parents[np++] = *extra_parent;

    ObjectID id;
    if (commit_write(&tree, parents, np, message, &id) != 0) return -1;
    if (head_update(&id) != 0) return mg_err("commit object was written but HEAD/branch could not be updated");
    *id_out = id;
    return 0;
}

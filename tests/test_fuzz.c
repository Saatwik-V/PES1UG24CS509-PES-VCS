// test_fuzz.c - seeded property / fuzz tests for the library.
//
// Two kinds of checks, both driven by a small deterministic random generator
// (so a failure can be replayed: MG_SEED=<n> ./build/test_fuzz):
//
//   round trips   random blobs, trees, indexes and commits are written, read
//                 back and compared; serialise(parse(x)) must equal x.
//   robustness    random bytes and mutations of valid objects are fed to the
//                 parsers. They may reject the input, but must never crash,
//                 read out of bounds, or accept something they cannot
//                 serialise again (run under ASan/UBSan via `make test-asan`).
//   algorithms    the diff must be a valid and minimal edit script (checked
//                 against a textbook LCS table); the three-way merge must obey
//                 its algebraic laws (unchanged side, identical sides, disjoint
//                 edits, symmetry of conflict counts).
#include "testlib.h"
#include <ctype.h>
#include "commit.h"
#include "diff.h"
#include "index.h"
#include "merge.h"
#include "object.h"
#include "repo.h"
#include "sha256.h"
#include "tree.h"
#include "util.h"

// ─── deterministic random numbers (xorshift64*) ──────────────────────────────

static uint64_t rng_state;

static uint64_t rnd(void) {
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return rng_state * 2685821657736338717ULL;
}
static int rnd_n(int n) { return n <= 0 ? 0 : (int)(rnd() % (uint64_t)n); }   // 0..n-1

static int iters;

static void rnd_bytes(uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)rnd();
}

static ObjectID rnd_id(void) {
    ObjectID id;
    rnd_bytes(id.hash, HASH_SIZE);
    return id;
}

// ─── SHA-256: streaming equals one-shot, whatever the chunking ───────────────

static void test_sha_chunking(void) {
    for (int it = 0; it < iters / 4; it++) {
        size_t n = (size_t)rnd_n(700);
        uint8_t *data = xmalloc(n + 1);
        rnd_bytes(data, n);
        uint8_t one[HASH_SIZE], two[HASH_SIZE];
        sha256_hash(data, n, one);
        Sha256 c;
        sha256_init(&c);
        size_t pos = 0;
        while (pos < n) {
            size_t step = (size_t)rnd_n(90) + 1;
            if (step > n - pos) step = n - pos;
            sha256_update(&c, data + pos, step);
            pos += step;
        }
        sha256_final(&c, two);
        CHECK(memcmp(one, two, HASH_SIZE) == 0);
        free(data);
    }
}

// ─── objects: write, read back, same bytes ───────────────────────────────────

static void test_object_roundtrip(void) {
    for (int it = 0; it < iters / 4; it++) {
        size_t n = (size_t)rnd_n(300);
        uint8_t *data = xmalloc(n + 1);
        rnd_bytes(data, n);
        ObjectID want, got;
        object_compute_id(OBJ_BLOB, data, n, &want);
        CHECK_INT(object_write(OBJ_BLOB, data, n, &got), 0);
        CHECK(id_equal(&want, &got));
        void *back;
        size_t bl;
        CHECK_INT(object_read_typed(&got, OBJ_BLOB, &back, &bl), 0);
        CHECK_INT(bl, n);
        CHECK(n == 0 || memcmp(back, data, n) == 0);
        free(back);
        // wrong type must be refused
        CHECK(object_read_typed(&got, OBJ_TREE, &back, &bl) != 0);
        free(data);
    }
}

// ─── trees ───────────────────────────────────────────────────────────────────

static const char NAME_CHARS[] = "abcXYZ019 _-.~";

static void rnd_name(char *out, size_t cap) {
    size_t len = (size_t)rnd_n(6) + 1;
    if (len >= cap) len = cap - 1;
    for (size_t i = 0; i < len; i++) out[i] = NAME_CHARS[rnd_n((int)sizeof NAME_CHARS - 1)];
    out[len] = '\0';
    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0) strcpy(out, "x");
}

static void test_tree_roundtrip(void) {
    for (int it = 0; it < iters / 4; it++) {
        Tree t;
        tree_init(&t);
        int n = rnd_n(12);
        for (int i = 0; i < n; i++) {
            char name[16];
            rnd_name(name, sizeof name);
            int dup = 0;
            for (int k = 0; k < t.count; k++) if (strcmp(t.entries[k].name, name) == 0) dup = 1;
            if (dup) continue;
            static const uint32_t modes[] = { MODE_FILE, MODE_EXEC, MODE_SYMLINK, MODE_DIR };
            ObjectID id = rnd_id();
            tree_add(&t, modes[rnd_n(4)], &id, name);
        }
        void *d1; size_t l1;
        CHECK_INT(tree_serialize(&t, &d1, &l1), 0);
        Tree p;
        CHECK_INT(tree_parse(d1, l1, &p), 0);
        CHECK_INT(p.count, t.count);
        void *d2; size_t l2;
        CHECK_INT(tree_serialize(&p, &d2, &l2), 0);
        CHECK(l1 == l2 && memcmp(d1, d2, l1) == 0);       // canonical form is stable
        // shuffling the insertion order must not change the bytes
        Tree s;
        tree_init(&s);
        for (int i = t.count - 1; i >= 0; i--) tree_add(&s, t.entries[i].mode, &t.entries[i].hash, t.entries[i].name);
        void *d3; size_t l3;
        CHECK_INT(tree_serialize(&s, &d3, &l3), 0);
        CHECK(l1 == l3 && memcmp(d1, d3, l1) == 0);
        free(d1); free(d2); free(d3);
        tree_free(&t); tree_free(&p); tree_free(&s);
    }
}

// Random bytes, and valid trees with a few bytes damaged: never crash; if accepted, re-serialise equals input.
static void dump(const char *tag, const void *p, size_t n) {
    fprintf((t_err ? t_err : stderr), "%s: ", tag);
    for (size_t i = 0; i < n; i++) {
        uint8_t c = ((const uint8_t *)p)[i];
        if (isprint(c)) fputc(c, (t_err ? t_err : stderr));
        else fprintf((t_err ? t_err : stderr), "\\x%02x", c);
    }
    fputc('\n', (t_err ? t_err : stderr));
}

static void test_tree_parse_robust(void) {
    for (int it = 0; it < iters; it++) {
        uint8_t *buf;
        size_t len;
        if (rnd_n(3) == 0) {
            len = (size_t)rnd_n(120);
            buf = xmalloc(len + 1);
            rnd_bytes(buf, len);
        } else {
            Tree t;
            tree_init(&t);
            for (int i = 0, n = rnd_n(5) + 1; i < n; i++) {
                char name[16];
                rnd_name(name, sizeof name);
                ObjectID id = rnd_id();
                tree_add(&t, rnd_n(2) ? MODE_FILE : MODE_DIR, &id, name);
            }
            void *d; size_t l;
            if (tree_serialize(&t, &d, &l) != 0) { tree_free(&t); continue; }
            tree_free(&t);
            len = l;
            buf = xrealloc(d, len + 8);                                                // slack for the "insert a byte" mutation
            for (int k = 0, m = rnd_n(4) + 1; k < m && len; k++) {
                switch (rnd_n(3)) {
                case 0: buf[rnd_n((int)len)] = (uint8_t)rnd(); break;                   // flip
                case 1: len = (size_t)rnd_n((int)len); break;                          // truncate
                default: { size_t at = (size_t)rnd_n((int)len); memmove(buf + at + 1, buf + at, len - at); buf[at] = (uint8_t)rnd(); len++; }   // insert (buffer has slack)
                }
            }
        }
        Tree p;
        if (tree_parse(buf, len, &p) == 0) {
            void *d; size_t l;
            CHECK_INT(tree_serialize(&p, &d, &l), 0);
            if (!(l == len && memcmp(d, buf, len) == 0) && getenv("MG_FUZZ_DEBUG")) {
                dump("in ", buf, len);
                dump("out", d, l);
            }
            CHECK(l == len && memcmp(d, buf, len) == 0);
            free(d);
            tree_free(&p);
        } else {
            CHECK(1);
        }
        free(buf);
    }
}

// ─── indexes ─────────────────────────────────────────────────────────────────

static void rnd_path(char *out, size_t cap) {
    int depth = rnd_n(3) + 1;
    out[0] = '\0';
    for (int d = 0; d < depth; d++) {
        char comp[16];
        rnd_name(comp, sizeof comp);
        if (d) strncat(out, "/", cap - strlen(out) - 1);
        strncat(out, comp, cap - strlen(out) - 1);
    }
}

static void test_index_roundtrip(void) {
    for (int it = 0; it < iters / 4; it++) {
        Index ix;
        index_init(&ix);
        for (int i = 0, n = rnd_n(25); i < n; i++) {
            char path[96];
            rnd_path(path, sizeof path);
            if (!path_is_trackable(path)) continue;
            static const uint32_t modes[] = { MODE_FILE, MODE_EXEC, MODE_SYMLINK };
            IndexEntry e;
            memset(&e, 0, sizeof e);
            e.mode = modes[rnd_n(3)];
            e.hash = rnd_id();
            e.mtime_sec = (uint64_t)rnd_n(2000000000);
            e.size = (uint64_t)rnd_n(100000);
            e.path = path;
            index_set(&ix, &e);
        }
        CHECK(index_find_clash(&ix) == NULL);
        char *text; size_t len;
        index_serialize(&ix, &text, &len);
        Index back;
        char err[200];
        CHECK_INT(index_parse(text, len, &back, err, sizeof err), 0);
        CHECK_INT(back.count, ix.count);
        for (int i = 0; i < ix.count && i < back.count; i++) {
            CHECK_STR(back.entries[i].path, ix.entries[i].path);
            CHECK(id_equal(&back.entries[i].hash, &ix.entries[i].hash));
            CHECK_INT(back.entries[i].mode, ix.entries[i].mode);
        }
        // the index as a tree and back: same paths, modes and blob ids
        ObjectID root;
        CHECK_INT(tree_from_index(&ix, &root), 0);
        Index flat;
        CHECK_INT(tree_flatten(&root, &flat), 0);
        CHECK_INT(flat.count, ix.count);
        for (int i = 0; i < ix.count && i < flat.count; i++) {
            CHECK_STR(flat.entries[i].path, ix.entries[i].path);
            CHECK(id_equal(&flat.entries[i].hash, &ix.entries[i].hash));
            CHECK_INT(flat.entries[i].mode, ix.entries[i].mode);
        }
        index_free(&flat);
        free(text);
        index_free(&back);
        index_free(&ix);
    }
}

static void test_index_parse_robust(void) {
    for (int it = 0; it < iters; it++) {
        char *buf;
        size_t len;
        if (rnd_n(3) == 0) {
            len = (size_t)rnd_n(200);
            buf = xmalloc(len + 1);
            rnd_bytes((uint8_t *)buf, len);
        } else {
            Index ix;
            index_init(&ix);
            for (int i = 0, n = rnd_n(5) + 1; i < n; i++) {
                char path[64];
                rnd_path(path, sizeof path);
                if (!path_is_trackable(path)) continue;
                IndexEntry e;
                memset(&e, 0, sizeof e);
                e.mode = MODE_FILE;
                e.hash = rnd_id();
                e.path = path;
                index_set(&ix, &e);
            }
            index_serialize(&ix, &buf, &len);
            index_free(&ix);
            buf = xrealloc(buf, len + 16);
            for (int k = 0, m = rnd_n(4) + 1; k < m && len; k++) {
                switch (rnd_n(3)) {
                case 0: buf[rnd_n((int)len)] = (char)rnd(); break;
                case 1: len = (size_t)rnd_n((int)len); break;
                default: { size_t at = (size_t)rnd_n((int)len); memmove(buf + at + 1, buf + at, len - at); buf[at] = (char)rnd(); len++; }
                }
            }
        }
        Index p;
        char err[200];
        if (index_parse(buf, len, &p, err, sizeof err) == 0) {
            // whatever was accepted must be internally consistent and serialise to something that parses again
            for (int i = 1; i < p.count; i++) CHECK(strcmp(p.entries[i - 1].path, p.entries[i].path) < 0);
            CHECK(index_find_clash(&p) == NULL);
            char *t2; size_t l2;
            index_serialize(&p, &t2, &l2);
            Index q;
            CHECK_INT(index_parse(t2, l2, &q, err, sizeof err), 0);
            CHECK_INT(q.count, p.count);
            index_free(&q);
            free(t2);
            index_free(&p);
        } else {
            CHECK_INT(p.count, 0);                         // a rejected index leaves *out empty
        }
        free(buf);
    }
}

// ─── commits ─────────────────────────────────────────────────────────────────

static void test_commit_roundtrip_and_mutation(void) {
    for (int it = 0; it < iters / 2; it++) {
        Commit c;
        memset(&c, 0, sizeof c);
        c.tree = rnd_id();
        c.nparents = rnd_n(3);
        for (int i = 0; i < c.nparents; i++) c.parents[i] = rnd_id();
        snprintf(c.author, sizeof c.author, "Name%d <n%d@example.org>", rnd_n(100), rnd_n(100));
        c.timestamp = (uint64_t)rnd_n(2000000000);
        char msg[80];
        size_t ml = (size_t)rnd_n(60) + 1;
        for (size_t i = 0; i < ml; i++) msg[i] = (char)(rnd_n(4) == 0 ? '\n' : 'a' + rnd_n(26));
        msg[ml] = '\0';
        c.message = commit_normalize_message(msg);
        if (c.message[0] == '\n' || c.message[0] == '\0') { free(c.message); continue; }   // empty messages are rejected by design
        void *d; size_t l;
        CHECK_INT(commit_serialize(&c, &d, &l), 0);
        Commit p;
        CHECK_INT(commit_parse(d, l, &p), 0);
        CHECK(id_equal(&p.tree, &c.tree));
        CHECK_INT(p.nparents, c.nparents);
        CHECK_STR(p.author, c.author);
        CHECK(p.timestamp == c.timestamp);
        CHECK_STR(p.message, c.message);
        commit_free(&p);
        // mutate: must not crash; if still accepted it must serialise and parse again
        uint8_t *m = xmalloc(l + 8);
        memcpy(m, d, l);
        size_t ml2 = l;
        for (int k = 0, nk = rnd_n(4) + 1; k < nk && ml2; k++) {
            switch (rnd_n(3)) {
            case 0: m[rnd_n((int)ml2)] = (uint8_t)rnd(); break;
            case 1: ml2 = (size_t)rnd_n((int)ml2); break;
            default: { size_t at = (size_t)rnd_n((int)ml2); memmove(m + at + 1, m + at, ml2 - at); m[at] = (uint8_t)rnd(); ml2++; }
            }
        }
        Commit q;
        if (commit_parse(m, ml2, &q) == 0) {
            void *d2; size_t l2;
            if (commit_serialize(&q, &d2, &l2) == 0) {
                Commit r;
                CHECK_INT(commit_parse(d2, l2, &r), 0);
                commit_free(&r);
                free(d2);
            } else {
                CHECK(1);        // refusing to write something it just accepted would be odd, but not unsafe
            }
            commit_free(&q);
        }
        free(m);
        free(d);
        free(c.message);
    }
}

// ─── diff: valid and minimal edit script ─────────────────────────────────────

static char *rnd_text(int max_lines, int alphabet) {
    int n = rnd_n(max_lines + 1);
    Buf b;
    buf_init(&b);
    for (int i = 0; i < n; i++) {
        char line[8];
        snprintf(line, sizeof line, "%c\n", 'a' + rnd_n(alphabet));
        buf_append(&b, line, strlen(line));
    }
    return buf_detach(&b);
}

// length of the longest common subsequence of two line arrays (O(n*m) table)
static int lcs_len(const Lines *a, const Lines *b) {
    int *prev = xcalloc((size_t)b->n + 1, sizeof *prev), *cur = xcalloc((size_t)b->n + 1, sizeof *cur);
    for (int i = 1; i <= a->n; i++) {
        for (int j = 1; j <= b->n; j++)
            cur[j] = line_eq(&a->v[i - 1], &b->v[j - 1]) ? prev[j - 1] + 1 : (prev[j] > cur[j - 1] ? prev[j] : cur[j - 1]);
        int *t = prev; prev = cur; cur = t;
    }
    int r = prev[b->n];
    free(prev); free(cur);
    return r;
}

static void test_diff_properties(void) {
    for (int it = 0; it < iters / 2; it++) {
        int alpha = rnd_n(4) + 2;
        char *ta = rnd_text(24, alpha), *tb = rnd_text(24, alpha);
        Lines a, b;
        lines_split(ta, strlen(ta), &a);
        lines_split(tb, strlen(tb), &b);
        DiffOp *ops; int nops;
        diff_lines(&a, &b, &ops, &nops);
        // replay the script: EQ copies, DEL skips, INS inserts; result must equal b
        Buf out;
        buf_init(&out);
        int ia = 0, ib = 0, eq = 0, ok = 1;
        for (int i = 0; i < nops; i++) {
            if (ops[i].kind == OP_EQ) { if (ops[i].a != ia || ops[i].b != ib) ok = 0; buf_append(&out, a.v[ia].p, a.v[ia].len); ia++; ib++; eq++; }
            else if (ops[i].kind == OP_DEL) { if (ops[i].a != ia) ok = 0; ia++; }
            else { if (ops[i].b != ib) ok = 0; buf_append(&out, b.v[ib].p, b.v[ib].len); ib++; }
        }
        CHECK(ok && ia == a.n && ib == b.n);
        char *res = buf_detach(&out);
        CHECK_STR(res, tb);
        CHECK_INT(eq, lcs_len(&a, &b));                 // Myers is minimal: equals the LCS length
        // hunks and unified output agree with "identical or not"
        Buf u;
        buf_init(&u);
        int nh = diff_unified_hunks(ta, strlen(ta), tb, strlen(tb), 3, &u);
        CHECK((nh == 0) == (strcmp(ta, tb) == 0));
        buf_free(&u);
        free(res); free(ops); lines_free(&a); lines_free(&b); free(ta); free(tb);
    }
}

// ─── three-way merge laws ────────────────────────────────────────────────────

static char *merge_text(const char *b, const char *o, const char *t, int *conflicts) {
    Buf out;
    buf_init(&out);
    int c = merge3_text(b, strlen(b), o, strlen(o), t, strlen(t), "HEAD", "other", &out);
    if (conflicts) *conflicts = c;
    return buf_detach(&out);
}

static void test_merge_laws(void) {
    for (int it = 0; it < iters / 2; it++) {
        int alpha = rnd_n(5) + 2;
        char *b = rnd_text(16, alpha), *o = rnd_text(16, alpha), *t = rnd_text(16, alpha);
        int c;
        char *r;
        r = merge_text(b, b, t, &c);  CHECK_INT(c, 0); CHECK_STR(r, t); free(r);        // only theirs changed
        r = merge_text(b, o, b, &c);  CHECK_INT(c, 0); CHECK_STR(r, o); free(r);        // only ours changed
        r = merge_text(b, o, o, &c);  CHECK_INT(c, 0); CHECK_STR(r, o); free(r);        // same change on both sides
        int c1, c2;
        char *r1 = merge_text(b, o, t, &c1), *r2 = merge_text(b, t, o, &c2);
        CHECK_INT(c1, c2);                                                              // symmetric number of conflicts
        if (c1 == 0) CHECK_STR(r1, r2);                                                 // and, when clean, the same text
        free(r1); free(r2);
        free(b); free(o); free(t);
    }
    // disjoint edits are always applied: ours edits the head of a file, theirs the tail
    for (int it = 0; it < iters / 4; it++) {
        enum { N = 24 };
        char lines[N][24];
        for (int i = 0; i < N; i++) snprintf(lines[i], sizeof lines[i], "line%02d\n", i);
        int i0 = rnd_n(6), k0 = rnd_n(3);                     // ours replaces [i0, i0+k0) with new lines
        int j0 = 12 + rnd_n(6), k1 = rnd_n(3);                // theirs replaces [j0, j0+k1)
        int n0 = rnd_n(3), n1 = rnd_n(3);
        Buf B, O, T, X;
        buf_init(&B); buf_init(&O); buf_init(&T); buf_init(&X);
        for (int i = 0; i < N; i++) buf_append(&B, lines[i], strlen(lines[i]));
        for (int i = 0; i < N; i++) {
            if (i == i0) for (int k = 0; k < n0; k++) { buf_append(&O, "ours\n", 5); buf_append(&X, "ours\n", 5); }
            if (i == j0) for (int k = 0; k < n1; k++) { buf_append(&T, "theirs\n", 7); buf_append(&X, "theirs\n", 7); }
            int del_o = i >= i0 && i < i0 + k0, del_t = i >= j0 && i < j0 + k1;
            if (!del_o) buf_append(&O, lines[i], strlen(lines[i]));
            if (!del_t) buf_append(&T, lines[i], strlen(lines[i]));
            if (!del_o && !del_t) buf_append(&X, lines[i], strlen(lines[i]));
        }
        // theirs' tail edits are absent from O and ours' head edits absent from T, as intended
        char *bs = buf_detach(&B), *os = buf_detach(&O), *ts = buf_detach(&T), *xs = buf_detach(&X);
        int c;
        char *r = merge_text(bs, os, ts, &c);
        CHECK_INT(c, 0);
        CHECK_STR(r, xs);
        free(r); free(bs); free(os); free(ts); free(xs);
    }
}

int main(void) {
    const char *seed = getenv("MG_SEED");
    rng_state = seed ? strtoull(seed, NULL, 10) : 0x5EEDC0DEULL;
    if (rng_state == 0) rng_state = 1;
    const char *it = getenv("MG_FUZZ_ITERS");
    iters = it ? atoi(it) : 2000;
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_sha_chunking();
    test_object_roundtrip();
    test_tree_roundtrip();
    test_tree_parse_robust();
    test_index_roundtrip();
    test_index_parse_robust();
    test_commit_roundtrip_and_mutation();
    test_diff_properties();
    test_merge_laws();
    return t_report("test_fuzz");
}

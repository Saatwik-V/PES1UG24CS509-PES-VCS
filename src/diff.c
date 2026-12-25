// diff.c - Myers diff and unified output. See docs/01-overview-and-architecture.md
// ("How diff works") for the algorithm explained step by step.
#include "diff.h"
#include "object.h"
#include "util.h"
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ─── lines ───────────────────────────────────────────────────────────────────

void lines_split(const char *data, size_t len, Lines *out) {
    out->v = NULL;
    out->n = 0;
    int cap = 0;
    size_t i = 0;
    while (i < len) {
        const char *nl = memchr(data + i, '\n', len - i);
        size_t end = nl ? (size_t)(nl - data) + 1 : len;
        MG_GROW(out->v, out->n, cap);
        out->v[out->n].p = data + i;
        out->v[out->n].len = end - i;
        out->n++;
        i = end;
    }
}

void lines_free(Lines *l) { free(l->v); l->v = NULL; l->n = 0; }

int line_eq(const Line *a, const Line *b) {
    return a->len == b->len && memcmp(a->p, b->p, a->len) == 0;
}

// ─── Myers ───────────────────────────────────────────────────────────────────
//
// Think of an (N+1) x (M+1) grid. Moving right = delete a line of A, moving
// down = insert a line of B, moving diagonally (free) = lines are equal.
// Myers finds the path from (0,0) to (N,M) with the fewest right/down moves
// by trying d = 0, 1, 2... edits and, for every diagonal k = x - y, remembering
// the furthest x reachable with d edits.

#define MYERS_MAX_D 3000     // cap trace memory at about D^2 * 4 bytes = 36 MB

typedef struct {
    DiffOp *ops;
    int n, cap;
} OpList;

static void op_push(OpList *l, OpKind k, int a, int b) {
    MG_GROW(l->ops, l->n, l->cap);
    l->ops[l->n].kind = k;
    l->ops[l->n].a = a;
    l->ops[l->n].b = b;
    l->n++;
}

// Edit script for A[0..N) -> B[0..M), indices offset by (ao, bo). Appends in
// REVERSE order to `rev`. Returns 0, or -1 if the edit distance is too large.
static int myers_reverse(const Line *A, int N, const Line *B, int M, int ao, int bo, OpList *rev) {
    int max = N + M;
    if (max == 0) return 0;
    int limit = max < MYERS_MAX_D ? max : MYERS_MAX_D;
    int off = limit + 1;                              // V index = k + off
    int *V = xcalloc((size_t)(2 * off + 2), sizeof *V);
    int **trace = xcalloc((size_t)limit + 2, sizeof *trace);
    int found_d = -1;

    for (int d = 0; d <= limit && found_d < 0; d++) {
        // snapshot V (range -d..d) BEFORE this round: used while walking back
        trace[d] = xmalloc((size_t)(2 * d + 1) * sizeof(int));
        memcpy(trace[d], V + off - d, (size_t)(2 * d + 1) * sizeof(int));
        for (int k = -d; k <= d; k += 2) {
            int x;
            if (k == -d || (k != d && V[off + k - 1] < V[off + k + 1])) x = V[off + k + 1];   // down: insert
            else x = V[off + k - 1] + 1;                                                          // right: delete
            int y = x - k;
            while (x < N && y < M && line_eq(&A[x], &B[y])) { x++; y++; }                   // free diagonal
            V[off + k] = x;
            if (x >= N && y >= M) { found_d = d; break; }
        }
    }
    int rc = 0;
    if (found_d < 0) {
        rc = -1;
    } else {
        int x = N, y = M;
        for (int d = found_d; d > 0; d--) {
            const int *v = trace[d] + d;               // v[k] valid for -d..d
            int k = x - y;
            int prev_k = (k == -d || (k != d && v[k - 1] < v[k + 1])) ? k + 1 : k - 1;
            int px = v[prev_k], py = px - prev_k;
            while (x > px && y > py) {                    // walk back along the free diagonal
                op_push(rev, OP_EQ, ao + x - 1, bo + y - 1);
                x--; y--;
            }
            if (prev_k == k + 1) op_push(rev, OP_INS, -1, bo + y - 1);   // moved down
            else op_push(rev, OP_DEL, ao + x - 1, -1);                   // moved right
            x = px; y = py;
        }
        while (x > 0 && y > 0) { op_push(rev, OP_EQ, ao + x - 1, bo + y - 1); x--; y--; }
    }
    for (int d = 0; d <= limit; d++) free(trace[d]);
    free(trace);
    free(V);
    return rc;
}

void diff_lines(const Lines *a, const Lines *b, DiffOp **ops_out, int *nops_out) {
    // 1. strip common prefix and suffix (cheap and very effective)
    int pre = 0;
    while (pre < a->n && pre < b->n && line_eq(&a->v[pre], &b->v[pre])) pre++;
    int suf = 0;
    while (suf < a->n - pre && suf < b->n - pre &&
           line_eq(&a->v[a->n - 1 - suf], &b->v[b->n - 1 - suf])) suf++;
    int N = a->n - pre - suf, M = b->n - pre - suf;

    OpList out = {0};
    for (int i = 0; i < pre; i++) op_push(&out, OP_EQ, i, i);

    OpList rev = {0};
    // (an empty file has a NULL line array; NULL + 0 is undefined behaviour in C, which clang's
    // UBSan reports, so only offset a pointer that exists)
    const Line *amid = a->v ? a->v + pre : NULL, *bmid = b->v ? b->v + pre : NULL;
    int rc = myers_reverse(amid, N, bmid, M, pre, pre, &rev);
    if (rc == 0) {
        for (int i = rev.n - 1; i >= 0; i--) op_push(&out, rev.ops[i].kind, rev.ops[i].a, rev.ops[i].b);
    } else {
        // too different: delete the whole middle of A, then insert the middle of B
        for (int i = 0; i < N; i++) op_push(&out, OP_DEL, pre + i, -1);
        for (int j = 0; j < M; j++) op_push(&out, OP_INS, -1, pre + j);
    }
    free(rev.ops);

    for (int i = 0; i < suf; i++) op_push(&out, OP_EQ, a->n - suf + i, b->n - suf + i);
    *ops_out = out.ops;
    *nops_out = out.n;
}

void diff_hunks(const Lines *a, const Lines *b, DiffHunk **hunks, int *nhunks) {
    DiffOp *ops;
    int nops;
    diff_lines(a, b, &ops, &nops);
    DiffHunk *h = NULL;
    int n = 0, cap = 0;
    int ai = 0, bi = 0;                               // next unconsumed line in a / b
    for (int i = 0; i < nops;) {
        if (ops[i].kind == OP_EQ) { ai++; bi++; i++; continue; }
        DiffHunk cur = { ai, 0, bi, 0 };
        while (i < nops && ops[i].kind != OP_EQ) {
            if (ops[i].kind == OP_DEL) { cur.a_len++; ai++; } else { cur.b_len++; bi++; }
            i++;
        }
        MG_GROW(h, n, cap);
        h[n++] = cur;
    }
    free(ops);
    *hunks = h;
    *nhunks = n;
}

// ─── unified output ──────────────────────────────────────────────────────────

int diff_is_binary(const char *data, size_t len) {
    return memchr(data, '\0', len < 8000 ? len : 8000) != NULL;
}

static void put_range(Buf *out, char sign, int start0, int count) {
    // Git: "-3,4"; count 1 prints just "-3"; count 0 prints the line BEFORE the gap
    if (count == 0) buf_printf(out, "%c%d,0", sign, start0);
    else if (count == 1) buf_printf(out, "%c%d", sign, start0 + 1);
    else buf_printf(out, "%c%d,%d", sign, start0 + 1, count);
}

static void put_line(Buf *out, char prefix, const Line *l) {
    buf_putc(out, prefix);
    buf_append(out, l->p, l->len);
    if (l->len == 0 || l->p[l->len - 1] != '\n') buf_puts(out, "\n\\ No newline at end of file\n");
}

int diff_unified_hunks(const char *a, size_t alen, const char *b, size_t blen, int context, Buf *out) {
    Lines la, lb;
    lines_split(a, alen, &la);
    lines_split(b, blen, &lb);
    DiffOp *ops;
    int nops;
    diff_lines(&la, &lb, &ops, &nops);

    int nhunks = 0;
    int i = 0;
    while (i < nops) {
        while (i < nops && ops[i].kind == OP_EQ) i++;         // skip to next change
        if (i >= nops) break;
        // hunk starts `context` equal lines before the first change
        int start = i;
        for (int c = 0; c < context && start > 0 && ops[start - 1].kind == OP_EQ; c++) start--;
        // extend: a change followed by <= 2*context equal lines and another change joins the hunk
        int end = i;                                          // exclusive end of the hunk
        for (;;) {
            while (end < nops && ops[end].kind != OP_EQ) end++;
            int eq = 0;
            while (end + eq < nops && ops[end + eq].kind == OP_EQ) eq++;
            if (end + eq < nops && eq <= 2 * context) { end += eq; continue; }   // more changes close by
            end += (eq < context ? eq : context);
            break;
        }
        // header
        int a_count = 0, b_count = 0;
        int a_first = -1, b_first = -1;
        for (int k = start; k < end; k++) {
            if (ops[k].kind != OP_INS) { if (a_first < 0) a_first = ops[k].a; a_count++; }
            if (ops[k].kind != OP_DEL) { if (b_first < 0) b_first = ops[k].b; b_count++; }
        }
        // For a side with no lines in the hunk, its position is "where it would be":
        // count lines of that side consumed before `start`.
        if (a_first < 0 || b_first < 0) {
            int ca = 0, cb = 0;
            for (int k = 0; k < start; k++) {
                if (ops[k].kind != OP_INS) ca++;
                if (ops[k].kind != OP_DEL) cb++;
            }
            if (a_first < 0) a_first = ca;
            if (b_first < 0) b_first = cb;
        }
        buf_puts(out, "@@ ");
        put_range(out, '-', a_first, a_count);
        buf_putc(out, ' ');
        put_range(out, '+', b_first, b_count);
        buf_puts(out, " @@\n");
        for (int k = start; k < end; k++) {
            if (ops[k].kind == OP_EQ) put_line(out, ' ', &la.v[ops[k].a]);
            else if (ops[k].kind == OP_DEL) put_line(out, '-', &la.v[ops[k].a]);
            else put_line(out, '+', &lb.v[ops[k].b]);
        }
        nhunks++;
        i = end;
    }
    free(ops);
    lines_free(&la);
    lines_free(&lb);
    return nhunks;
}

// ─── snapshots ───────────────────────────────────────────────────────────────

static int load_side(const IndexEntry *e, SideSource src, void **data, size_t *len) {
    if (!e) { *data = xstrdup(""); *len = 0; return 0; }
    if (src == SIDE_OBJECTS) {
        if (object_read_typed(&e->hash, OBJ_BLOB, data, len) != 0) {
            char hex[HASH_HEX_SIZE + 1];
            hash_to_hex(&e->hash, hex);
            return mg_err("blob %s for '%s' is missing or corrupt", hex, e->path);
        }
        return 0;
    }
    struct stat st;
    if (lstat(e->path, &st) != 0) { *data = xstrdup(""); *len = 0; return 0; }
    if (S_ISLNK(st.st_mode)) {
        char *t = xmalloc((size_t)st.st_size + 1);
        ssize_t n = readlink(e->path, t, (size_t)st.st_size);
        if (n < 0) { free(t); return mg_err("cannot read link '%s'", e->path); }
        t[n] = '\0';
        *data = t; *len = (size_t)n;
        return 0;
    }
    if (read_file(e->path, data, len) != 0) return mg_err("cannot read '%s'", e->path);
    return 0;
}

static void abbrev(const IndexEntry *e, char *out) {
    if (!e) { strcpy(out, "0000000"); return; }
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(&e->hash, hex);
    memcpy(out, hex, 7);
    out[7] = '\0';
}

// One file's patch. `o`/`n` are NULL when the file does not exist on that side.
static int diff_one(const IndexEntry *o, SideSource osrc, const IndexEntry *n, SideSource nsrc,
                    const char *path, Buf *out) {
    void *od, *nd;
    size_t ol, nl;
    if (load_side(o, osrc, &od, &ol) != 0) return -1;
    if (load_side(n, nsrc, &nd, &nl) != 0) { free(od); return -1; }

    int same_content = (ol == nl && memcmp(od, nd, ol) == 0);
    int rc = 0;
    if (o && n && same_content && o->mode == n->mode) goto done;       // identical: nothing to show

    char ha[8], hb[8];
    abbrev(o, ha);
    abbrev(n, hb);
    buf_printf(out, "diff --git a/%s b/%s\n", path, path);
    if (!o) buf_printf(out, "new file mode %o\n", (unsigned)n->mode);
    else if (!n) buf_printf(out, "deleted file mode %o\n", (unsigned)o->mode);
    else if (o->mode != n->mode) buf_printf(out, "old mode %o\nnew mode %o\n", (unsigned)o->mode, (unsigned)n->mode);

    if (same_content && o && n) goto done;                              // mode-only change
    buf_printf(out, "index %s..%s", ha, hb);
    if (o && n && o->mode == n->mode) buf_printf(out, " %o", (unsigned)n->mode);
    buf_putc(out, '\n');
    if (diff_is_binary(od, ol) || diff_is_binary(nd, nl)) {
        buf_printf(out, "Binary files %s%s and %s%s differ\n", o ? "a/" : "", o ? path : "/dev/null",
                   n ? "b/" : "", n ? path : "/dev/null");
        goto done;
    }
    if (o) buf_printf(out, "--- a/%s\n", path); else buf_puts(out, "--- /dev/null\n");
    if (n) buf_printf(out, "+++ b/%s\n", path); else buf_puts(out, "+++ /dev/null\n");
    diff_unified_hunks(od, ol, nd, nl, 3, out);
done:
    free(od);
    free(nd);
    return rc;
}

int diff_snapshots(const Index *os, SideSource osrc, const Index *ns, SideSource nsrc, Buf *out) {
    int i = 0, j = 0, files = 0;
    while (i < os->count || j < ns->count) {
        int c;
        if (i >= os->count) c = 1;
        else if (j >= ns->count) c = -1;
        else c = strcmp(os->entries[i].path, ns->entries[j].path);
        const IndexEntry *o = (c <= 0) ? &os->entries[i] : NULL;
        const IndexEntry *n = (c >= 0) ? &ns->entries[j] : NULL;
        const char *path = o ? o->path : n->path;
        size_t before = out->len;
        if (diff_one(o, osrc, n, nsrc, path, out) != 0) return -1;
        if (out->len != before) files++;
        if (o) i++;
        if (n) j++;
    }
    return files;
}

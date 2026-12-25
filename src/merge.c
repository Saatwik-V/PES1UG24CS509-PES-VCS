// merge.c - three-way merge. See docs/01-overview-and-architecture.md
// ("How merge works") for the walk-through.
#include "merge.h"
#include "diff.h"
#include "object.h"
#include <string.h>

// ─── text merge (diff3) ──────────────────────────────────────────────────────
//
// Diff base->ours and base->theirs into lists of change hunks (each says "base
// lines [s, s+len) became ..."). Walk the base from top to bottom:
//   * a hunk that touches no hunk of the other side is simply applied;
//   * hunks of the two sides that overlap or touch form a *region*; if both
//     sides turned that region into identical text there is nothing to decide,
//     otherwise it is a conflict.

static void put_lines(Buf *out, const Lines *l, int from, int to) {
    for (int i = from; i < to; i++) buf_append(out, l->v[i].p, l->v[i].len);
}

static void put_nl_terminated(Buf *out, const Lines *l, int from, int to) {
    put_lines(out, l, from, to);
    if (to > from) {
        const Line *last = &l->v[to - 1];
        if (last->p[last->len - 1] != '\n') buf_putc(out, '\n');
    }
}

static int same_range(const Lines *a, int af, int at, const Lines *b, int bf, int bt) {
    if (at - af != bt - bf) return 0;
    for (int i = 0; i < at - af; i++)
        if (!line_eq(&a->v[af + i], &b->v[bf + i])) return 0;
    return 1;
}

int merge3_text(const char *base, size_t blen, const char *ours, size_t olen,
                const char *theirs, size_t tlen,
                const char *label_ours, const char *label_theirs, Buf *out) {
    Lines B, O, T;
    lines_split(base, blen, &B);
    lines_split(ours, olen, &O);
    lines_split(theirs, tlen, &T);
    DiffHunk *h1, *h2;
    int n1, n2;
    diff_hunks(&B, &O, &h1, &n1);
    diff_hunks(&B, &T, &h2, &n2);

    int i = 0, j = 0, pos = 0, conflicts = 0;
    while (i < n1 || j < n2) {
        // region starts at the earlier hunk
        int s;
        if (j >= n2 || (i < n1 && h1[i].a_start <= h2[j].a_start)) s = h1[i].a_start;
        else s = h2[j].a_start;
        int e = s;
        int i0 = i, j0 = j;
        // grow the region while the next hunk of either side touches/overlaps it
        for (;;) {
            int grew = 0;
            if (i < n1 && h1[i].a_start <= e) { int he = h1[i].a_start + h1[i].a_len; if (he > e) e = he; i++; grew = 1; }
            if (j < n2 && h2[j].a_start <= e) { int he = h2[j].a_start + h2[j].a_len; if (he > e) e = he; j++; grew = 1; }
            if (!grew) break;
        }
        put_lines(out, &B, pos, s);                       // untouched base lines before the region
        int has1 = i > i0, has2 = j > j0;
        // Map the base range [s,e) into each side's own line numbers.
        int os = 0, oe = 0, ts = 0, te = 0;
        if (has1) {
            os = h1[i0].b_start - (h1[i0].a_start - s);
            oe = h1[i - 1].b_start + h1[i - 1].b_len + (e - (h1[i - 1].a_start + h1[i - 1].a_len));
        }
        if (has2) {
            ts = h2[j0].b_start - (h2[j0].a_start - s);
            te = h2[j - 1].b_start + h2[j - 1].b_len + (e - (h2[j - 1].a_start + h2[j - 1].a_len));
        }
        if (has1 && !has2) put_lines(out, &O, os, oe);
        else if (has2 && !has1) put_lines(out, &T, ts, te);
        else if (same_range(&O, os, oe, &T, ts, te)) put_lines(out, &O, os, oe);   // both made the same change
        else {
            conflicts++;
            buf_printf(out, "<<<<<<< %s\n", label_ours);
            put_nl_terminated(out, &O, os, oe);
            buf_puts(out, "=======\n");
            put_nl_terminated(out, &T, ts, te);
            buf_printf(out, ">>>>>>> %s\n", label_theirs);
        }
        pos = e;
    }
    put_lines(out, &B, pos, B.n);
    free(h1);
    free(h2);
    lines_free(&B);
    lines_free(&O);
    lines_free(&T);
    return conflicts;
}

// ─── tree merge ──────────────────────────────────────────────────────────────

void merge_result_free(MergeResult *r) {
    index_free(&r->result);
    for (int i = 0; i < r->nconflicts; i++) {
        free(r->conflicts[i].path);
        free(r->conflicts[i].kind);
        free(r->conflicts[i].data);
    }
    free(r->conflicts);
    r->conflicts = NULL;
    r->nconflicts = 0;
}

static int same_entry(const IndexEntry *a, const IndexEntry *b) {
    if (!a || !b) return a == b;
    return a->mode == b->mode && id_equal(&a->hash, &b->hash);
}

static void add_conflict(MergeResult *r, int *cap, const char *path, const char *kind,
                         const void *data, size_t len, uint32_t mode) {
    MG_GROW(r->conflicts, r->nconflicts, *cap);
    MergeConflict *c = &r->conflicts[r->nconflicts++];
    c->path = xstrdup(path);
    c->kind = xstrdup(kind);
    c->data = xmalloc(len + 1);
    if (len) memcpy(c->data, data, len);
    c->data[len] = '\0';
    c->len = len;
    c->mode = mode;
}

static void put_result(MergeResult *r, const IndexEntry *src) {
    IndexEntry e = *src;
    e.mtime_sec = 0;
    e.size = 0;
    e.path = xstrdup(src->path);
    index_append_owned(&r->result, &e);     // callers visit paths in sorted order
}

int merge_trees(const Index *base, const Index *ours, const Index *theirs,
                const char *label_ours, const char *label_theirs, MergeResult *r) {
    memset(r, 0, sizeof *r);
    index_init(&r->result);
    int ccap = 0;
    int ib = 0, io = 0, it = 0;
    int rc = -1;
    for (;;) {
        // next path in sorted order across the three lists
        const char *p = NULL;
        if (ib < base->count) p = base->entries[ib].path;
        if (io < ours->count && (!p || strcmp(ours->entries[io].path, p) < 0)) p = ours->entries[io].path;
        if (it < theirs->count && (!p || strcmp(theirs->entries[it].path, p) < 0)) p = theirs->entries[it].path;
        if (!p) break;
        const IndexEntry *b = (ib < base->count && strcmp(base->entries[ib].path, p) == 0) ? &base->entries[ib++] : NULL;
        const IndexEntry *o = (io < ours->count && strcmp(ours->entries[io].path, p) == 0) ? &ours->entries[io++] : NULL;
        const IndexEntry *t = (it < theirs->count && strcmp(theirs->entries[it].path, p) == 0) ? &theirs->entries[it++] : NULL;

        if (same_entry(o, t)) { if (o) put_result(r, o); continue; }       // identical on both sides
        if (same_entry(b, o)) { if (t) put_result(r, t); continue; }       // only theirs changed
        if (same_entry(b, t)) { if (o) put_result(r, o); continue; }       // only ours changed

        // both sides changed this path, differently
        if (o && t) {
            int o_file = (o->mode == MODE_FILE || o->mode == MODE_EXEC);
            int t_file = (t->mode == MODE_FILE || t->mode == MODE_EXEC);
            if (!o_file || !t_file) {
                void *od; size_t ol;
                if (object_read_typed(&o->hash, OBJ_BLOB, &od, &ol) != 0) { mg_err("missing blob for '%s'", p); goto fail; }
                add_conflict(r, &ccap, p, "symlink", od, ol, o->mode);
                free(od);
                put_result(r, o);
                continue;
            }
            void *bd = NULL, *od = NULL, *td = NULL;
            size_t bl = 0, ol, tl;
            if (b) {
                if (object_read_typed(&b->hash, OBJ_BLOB, &bd, &bl) != 0) { mg_err("missing blob for '%s'", p); goto fail; }
            } else {
                bd = xstrdup("");                          // no common version: diff against empty
            }
            if (object_read_typed(&o->hash, OBJ_BLOB, &od, &ol) != 0 ||
                object_read_typed(&t->hash, OBJ_BLOB, &td, &tl) != 0) {
                mg_err("missing blob for '%s'", p);
                free(bd); free(od); free(td);
                goto fail;
            }
            // mode: take whichever side changed it; if both changed it differently keep ours
            uint32_t mode = o->mode;
            int mode_conflict = 0;
            if (o->mode != t->mode) {
                if (b && b->mode == o->mode) mode = t->mode;
                else if (b && b->mode == t->mode) mode = o->mode;
                else mode_conflict = 1;
            }
            if (diff_is_binary(od, ol) || diff_is_binary(td, tl) || diff_is_binary(bd, bl)) {
                add_conflict(r, &ccap, p, "binary", od, ol, o->mode);
                put_result(r, o);
            } else {
                Buf merged;
                buf_init(&merged);
                int nc = merge3_text(bd, bl, od, ol, td, tl, label_ours, label_theirs, &merged);
                if (nc > 0 || mode_conflict) {
                    add_conflict(r, &ccap, p, nc > 0 ? "content" : "mode", merged.data ? merged.data : "", merged.len, mode);
                    put_result(r, o);                         // index keeps "ours" until resolved
                } else {
                    IndexEntry e = *o;
                    e.mode = mode;
                    if (object_write(OBJ_BLOB, merged.data ? merged.data : "", merged.len, &e.hash) != 0) {
                        buf_free(&merged); free(bd); free(od); free(td);
                        goto fail;
                    }
                    put_result(r, &e);
                }
                buf_free(&merged);
            }
            free(bd); free(od); free(td);
            continue;
        }
        // one side deleted the file, the other changed it: keep the changed one, flag it
        const IndexEntry *keep = o ? o : t;
        void *kd; size_t kl;
        if (object_read_typed(&keep->hash, OBJ_BLOB, &kd, &kl) != 0) { mg_err("missing blob for '%s'", p); goto fail; }
        add_conflict(r, &ccap, p, "modify/delete", kd, kl, keep->mode);
        free(kd);
        if (o) put_result(r, o);                              // deleted by them: index keeps ours
        // deleted by us: index stays without the path until the user resolves it
    }
    {
        const char *clash = index_find_clash(&r->result);
        if (clash) { mg_err("directory/file conflict at '%s' (one side has a file where the other has a directory)", clash); goto fail; }
    }
    return 0;
fail:
    merge_result_free(r);
    (void)rc;
    return -1;
}

// test_merge.c - three-way text merge and three-way tree merge.
#include "testlib.h"
#include "merge.h"
#include "object.h"
#include "repo.h"
#include "util.h"

static char *m3(const char *base, const char *ours, const char *theirs, int *conflicts) {
    Buf out;
    buf_init(&out);
    int c = merge3_text(base, strlen(base), ours, strlen(ours), theirs, strlen(theirs), "HEAD", "other", &out);
    if (conflicts) *conflicts = c;
    return buf_detach(&out);
}

#define MERGE_IS(base, ours, theirs, want_text, want_conflicts)         \
    do {                                                                \
        int c_;                                                         \
        char *r_ = m3(base, ours, theirs, &c_);                         \
        CHECK_STR(r_, want_text);                                       \
        CHECK_INT(c_, want_conflicts);                                  \
        free(r_);                                                       \
    } while (0)

static void test_text_basic(void) {
    const char *b = "1\n2\n3\n4\n5\n6\n7\n8\n9\n";
    MERGE_IS(b, b, b, b, 0);                                                    // nothing changed
    MERGE_IS(b, "1\nX\n3\n4\n5\n6\n7\n8\n9\n", b, "1\nX\n3\n4\n5\n6\n7\n8\n9\n", 0);    // only ours
    MERGE_IS(b, b, "1\n2\n3\n4\n5\n6\n7\n8\nY\n", "1\n2\n3\n4\n5\n6\n7\n8\nY\n", 0);    // only theirs
    // both change, in different places (separated by unchanged lines): both applied
    MERGE_IS(b, "1\nX\n3\n4\n5\n6\n7\n8\n9\n", "1\n2\n3\n4\n5\n6\n7\n8\nY\n",
             "1\nX\n3\n4\n5\n6\n7\n8\nY\n", 0);
    // same change on both sides: not a conflict
    MERGE_IS(b, "1\nS\n3\n4\n5\n6\n7\n8\n9\n", "1\nS\n3\n4\n5\n6\n7\n8\n9\n", "1\nS\n3\n4\n5\n6\n7\n8\n9\n", 0);
    // different changes to the same line: conflict, with markers
    MERGE_IS("a\nb\nc\n", "a\nOURS\nc\n", "a\nTHEIRS\nc\n",
             "a\n<<<<<<< HEAD\nOURS\n=======\nTHEIRS\n>>>>>>> other\nc\n", 1);
    // insert vs insert at the same place
    MERGE_IS("a\nb\n", "a\nX\nb\n", "a\nY\nb\n", "a\n<<<<<<< HEAD\nX\n=======\nY\n>>>>>>> other\nb\n", 1);
    MERGE_IS("a\nb\n", "a\nX\nb\n", "a\nX\nb\n", "a\nX\nb\n", 0);               // identical insertion
    // delete on one side, unrelated edit on the other
    MERGE_IS(b, "1\n2\n3\n4\n5\n6\n7\n8\n", "X\n2\n3\n4\n5\n6\n7\n8\n9\n", "X\n2\n3\n4\n5\n6\n7\n8\n", 0);
    // delete vs modify of the same line: conflict (an empty side is shown)
    MERGE_IS("a\nb\nc\n", "a\nc\n", "a\nB2\nc\n", "a\n<<<<<<< HEAD\n=======\nB2\n>>>>>>> other\nc\n", 1);
    // both delete the same line
    MERGE_IS("a\nb\nc\n", "a\nc\n", "a\nc\n", "a\nc\n", 0);
    // touching edits (adjacent lines) are treated as conflicting, like git
    MERGE_IS("a\nb\nc\nd\n", "a\nB\nc\nd\n", "a\nb\nC\nd\n", "a\n<<<<<<< HEAD\nB\nc\n=======\nb\nC\n>>>>>>> other\nd\n", 1);
    // several conflicts counted separately
    int c;
    char *r = m3("1\n2\n3\n4\n5\n6\n7\n", "1\nA\n3\n4\n5\nA\n7\n", "1\nB\n3\n4\n5\nB\n7\n", &c);
    CHECK_INT(c, 2);
    free(r);
    // missing trailing newline: the conflict block still ends cleanly
    MERGE_IS("a\nb", "a\nX", "a\nY", "a\n<<<<<<< HEAD\nX\n=======\nY\n>>>>>>> other\n", 1);
    // empty base (add/add)
    MERGE_IS("", "ours\n", "theirs\n", "<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> other\n", 1);
    MERGE_IS("", "same\n", "same\n", "same\n", 0);
    MERGE_IS("", "", "new\n", "new\n", 0);
}

static unsigned long long st = 0x9E3779B97F4A7C15ULL;
static unsigned rnd(unsigned n) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (unsigned)(st % n); }

static void test_text_properties(void) {
    int ok_identity = 1, ok_disjoint = 1;
    for (int iter = 0; iter < 300; iter++) {
        // identities on arbitrary texts: merge(base, x, base) == x, merge(base, base, y) == y, merge(base, x, x) == x
        Buf base, x, y;
        buf_init(&base); buf_init(&x); buf_init(&y);
        int nb = (int)rnd(30), nx = (int)rnd(30), ny = (int)rnd(30);
        for (int i = 0; i < nb; i++) buf_printf(&base, "%u\n", rnd(6));
        for (int i = 0; i < nx; i++) buf_printf(&x, "%u\n", rnd(6));
        for (int i = 0; i < ny; i++) buf_printf(&y, "%u\n", rnd(6));
        const char *B = base.data ? base.data : "", *X = x.data ? x.data : "", *Y = y.data ? y.data : "";
        int c;
        char *r = m3(B, X, B, &c); if (c != 0 || strcmp(r, X) != 0) ok_identity = 0; free(r);
        r = m3(B, B, Y, &c);       if (c != 0 || strcmp(r, Y) != 0) ok_identity = 0; free(r);
        r = m3(B, X, X, &c);       if (c != 0 || strcmp(r, X) != 0) ok_identity = 0; free(r);
        buf_free(&base); buf_free(&x); buf_free(&y);

        // disjoint edits: ours edits lines 0,6,12,..., theirs edits lines 3,9,15,...; always clean and = both edits
        Buf b2, o2, t2, want;
        buf_init(&b2); buf_init(&o2); buf_init(&t2); buf_init(&want);
        for (int i = 0; i < 40; i++) {
            int mine = (i % 6 == 0) && rnd(2), theirs = (i % 6 == 3) && rnd(2);
            buf_printf(&b2, "base %d\n", i);
            buf_printf(&o2, mine ? "ours %d\n" : "base %d\n", i);
            buf_printf(&t2, theirs ? "theirs %d\n" : "base %d\n", i);
            buf_printf(&want, mine ? "ours %d\n" : theirs ? "theirs %d\n" : "base %d\n", i);
        }
        r = m3(b2.data, o2.data, t2.data, &c);
        if (c != 0 || strcmp(r, want.data) != 0) ok_disjoint = 0;
        free(r);
        buf_free(&b2); buf_free(&o2); buf_free(&t2); buf_free(&want);
    }
    CHECK(ok_identity);
    CHECK(ok_disjoint);
}

// ── tree merge ──────────────────────────────────────────────────────────────

static void put_n(Index *ix, const char *path, uint32_t mode, const char *content, size_t n) {
    IndexEntry e;
    memset(&e, 0, sizeof e);
    e.mode = mode;
    object_write(OBJ_BLOB, content, n, &e.hash);
    e.path = (char *)path;
    index_set(ix, &e);
}
static void put(Index *ix, const char *path, uint32_t mode, const char *content) {
    put_n(ix, path, mode, content, strlen(content));
}

static char *blob_of(const Index *ix, const char *path) {
    IndexEntry *e = index_find(ix, path);
    if (!e) return NULL;
    void *d; size_t l;
    if (object_read_typed(&e->hash, OBJ_BLOB, &d, &l) != 0) return NULL;
    return d;
}

static void test_tree_merge(void) {
    Index base, ours, theirs;
    index_init(&base); index_init(&ours); index_init(&theirs);
    put(&base, "same.txt", MODE_FILE, "s\n");
    put(&base, "ours-edit.txt", MODE_FILE, "1\n2\n3\n4\n5\n6\n7\n");
    put(&base, "theirs-edit.txt", MODE_FILE, "x\n");
    put(&base, "both-edit.txt", MODE_FILE, "1\n2\n3\n4\n5\n6\n7\n8\n9\n");
    put(&base, "conflict.txt", MODE_FILE, "a\nb\nc\n");
    put(&base, "theirs-deletes.txt", MODE_FILE, "d\n");
    put(&base, "ours-deletes.txt", MODE_FILE, "d\n");
    put(&base, "both-delete.txt", MODE_FILE, "d\n");
    put(&base, "mod-del.txt", MODE_FILE, "orig\n");
    put(&base, "del-mod.txt", MODE_FILE, "orig\n");
    put(&base, "script.sh", MODE_FILE, "#!/bin/sh\n");

    put(&ours, "same.txt", MODE_FILE, "s\n");
    put(&ours, "ours-edit.txt", MODE_FILE, "1\n2\n3\n4\n5\n6\nSEVEN\n");
    put(&ours, "theirs-edit.txt", MODE_FILE, "x\n");
    put(&ours, "both-edit.txt", MODE_FILE, "ONE\n2\n3\n4\n5\n6\n7\n8\n9\n");
    put(&ours, "conflict.txt", MODE_FILE, "a\nOURS\nc\n");
    put(&ours, "theirs-deletes.txt", MODE_FILE, "d\n");
    // ours-deletes: absent
    put(&ours, "mod-del.txt", MODE_FILE, "ours changed\n");     // theirs deletes it
    // del-mod: ours deletes it
    put(&ours, "script.sh", MODE_EXEC, "#!/bin/sh\n");          // ours makes it executable
    put(&ours, "added-ours.txt", MODE_FILE, "new on ours\n");
    put(&ours, "added-both.txt", MODE_FILE, "identical\n");
    put(&ours, "addadd.txt", MODE_FILE, "ours version\n");

    put(&theirs, "same.txt", MODE_FILE, "s\n");
    put(&theirs, "ours-edit.txt", MODE_FILE, "1\n2\n3\n4\n5\n6\n7\n");
    put(&theirs, "theirs-edit.txt", MODE_FILE, "y\n");
    put(&theirs, "both-edit.txt", MODE_FILE, "1\n2\n3\n4\n5\n6\n7\n8\nNINE\n");
    put(&theirs, "conflict.txt", MODE_FILE, "a\nTHEIRS\nc\n");
    // theirs-deletes: absent
    put(&theirs, "ours-deletes.txt", MODE_FILE, "d\n");
    // mod-del: absent
    put(&theirs, "del-mod.txt", MODE_FILE, "theirs changed\n");
    put(&theirs, "script.sh", MODE_FILE, "#!/bin/sh\n# comment\n");   // theirs edits content
    put(&theirs, "added-theirs.txt", MODE_FILE, "new on theirs\n");
    put(&theirs, "added-both.txt", MODE_FILE, "identical\n");
    put(&theirs, "addadd.txt", MODE_FILE, "theirs version\n");

    MergeResult r;
    CHECK_INT(merge_trees(&base, &ours, &theirs, "HEAD", "topic", &r), 0);
    char *c;
    c = blob_of(&r.result, "ours-edit.txt");     CHECK_STR(c, "1\n2\n3\n4\n5\n6\nSEVEN\n"); free(c);
    c = blob_of(&r.result, "theirs-edit.txt");   CHECK_STR(c, "y\n"); free(c);
    c = blob_of(&r.result, "both-edit.txt");     CHECK_STR(c, "ONE\n2\n3\n4\n5\n6\n7\n8\nNINE\n"); free(c);
    CHECK(index_find(&r.result, "theirs-deletes.txt") == NULL);        // theirs deleted, ours untouched: deleted
    CHECK(index_find(&r.result, "ours-deletes.txt") == NULL);
    CHECK(index_find(&r.result, "both-delete.txt") == NULL);
    c = blob_of(&r.result, "added-ours.txt");    CHECK_STR(c, "new on ours\n"); free(c);
    c = blob_of(&r.result, "added-theirs.txt");  CHECK_STR(c, "new on theirs\n"); free(c);
    c = blob_of(&r.result, "added-both.txt");    CHECK_STR(c, "identical\n"); free(c);
    // mode from one side + content from the other
    CHECK_INT(index_find(&r.result, "script.sh")->mode, MODE_EXEC);
    c = blob_of(&r.result, "script.sh");         CHECK_STR(c, "#!/bin/sh\n# comment\n"); free(c);

    // conflicts: conflict.txt, mod-del.txt, del-mod.txt, addadd.txt
    CHECK_INT(r.nconflicts, 4);
    int seen_content = 0, seen_moddel = 0, seen_delmod = 0, seen_addadd = 0;
    for (int i = 0; i < r.nconflicts; i++) {
        const MergeConflict *m = &r.conflicts[i];
        if (strcmp(m->path, "conflict.txt") == 0) {
            seen_content = strcmp(m->kind, "content") == 0 &&
                strcmp(m->data, "a\n<<<<<<< HEAD\nOURS\n=======\nTHEIRS\n>>>>>>> topic\nc\n") == 0;
        } else if (strcmp(m->path, "mod-del.txt") == 0) {
            seen_moddel = strcmp(m->kind, "modify/delete") == 0 && strcmp(m->data, "ours changed\n") == 0;
        } else if (strcmp(m->path, "del-mod.txt") == 0) {
            seen_delmod = strcmp(m->kind, "modify/delete") == 0 && strcmp(m->data, "theirs changed\n") == 0;
        } else if (strcmp(m->path, "addadd.txt") == 0) {
            seen_addadd = strcmp(m->kind, "content") == 0 && strstr(m->data, "<<<<<<< HEAD\nours version\n=======\ntheirs version\n>>>>>>> topic") != NULL;
        }
    }
    CHECK(seen_content); CHECK(seen_moddel); CHECK(seen_delmod); CHECK(seen_addadd);
    // the index keeps "ours" for conflicted paths
    c = blob_of(&r.result, "conflict.txt");      CHECK_STR(c, "a\nOURS\nc\n"); free(c);
    CHECK(index_find(&r.result, "del-mod.txt") == NULL);               // we deleted it: stays out until resolved
    c = blob_of(&r.result, "mod-del.txt");       CHECK_STR(c, "ours changed\n"); free(c);
    merge_result_free(&r);
    index_free(&base); index_free(&ours); index_free(&theirs);
}

static void test_tree_merge_special(void) {
    Index base, ours, theirs;
    index_init(&base); index_init(&ours); index_init(&theirs);
    put_n(&base, "bin.dat", MODE_FILE, "A\0B", 3);
    put(&base, "link", MODE_SYMLINK, "target0");
    put_n(&ours, "bin.dat", MODE_FILE, "ours\0bin", 8);
    put(&ours, "link", MODE_SYMLINK, "target-ours");
    put_n(&theirs, "bin.dat", MODE_FILE, "theirs\0bin", 10);
    put(&theirs, "link", MODE_SYMLINK, "target-theirs");
    MergeResult r;
    CHECK_INT(merge_trees(&base, &ours, &theirs, "HEAD", "t", &r), 0);
    CHECK_INT(r.nconflicts, 2);
    int bin = 0, sym = 0;
    for (int i = 0; i < r.nconflicts; i++) {
        if (strcmp(r.conflicts[i].kind, "binary") == 0) bin = 1;
        if (strcmp(r.conflicts[i].kind, "symlink") == 0) sym = 1;
    }
    CHECK(bin); CHECK(sym);
    merge_result_free(&r);
    index_free(&base); index_free(&ours); index_free(&theirs);

    // directory/file clash: ours adds file "x", theirs adds "x/y"
    index_init(&base); index_init(&ours); index_init(&theirs);
    put(&ours, "x", MODE_FILE, "file");
    put(&theirs, "x/y", MODE_FILE, "in dir");
    CHECK_INT(merge_trees(&base, &ours, &theirs, "HEAD", "t", &r), -1);
    index_free(&base); index_free(&ours); index_free(&theirs);
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_text_basic();
    test_text_properties();
    test_tree_merge();
    test_tree_merge_special();
    return t_report("test_merge");
}

// test_diff.c - Myers diff: edit scripts, minimality, unified output.
#include "testlib.h"
#include "diff.h"
#include "util.h"

// Apply the edit script to `a` and rebuild `b` (correctness property).
static int script_reproduces(const char *a, const char *b, int *dist_out) {
    Lines la, lb;
    lines_split(a, strlen(a), &la);
    lines_split(b, strlen(b), &lb);
    DiffOp *ops;
    int n;
    diff_lines(&la, &lb, &ops, &n);
    Buf rebuilt, back;
    buf_init(&rebuilt);
    buf_init(&back);
    int dist = 0, ok = 1, ai = 0, bi = 0;
    for (int i = 0; i < n; i++) {
        if (ops[i].kind == OP_EQ) {
            if (ops[i].a != ai || ops[i].b != bi || !line_eq(&la.v[ai], &lb.v[bi])) ok = 0;
            buf_append(&rebuilt, lb.v[ops[i].b].p, lb.v[ops[i].b].len);
            ai++; bi++;
        } else if (ops[i].kind == OP_DEL) {
            if (ops[i].a != ai) ok = 0;
            ai++; dist++;
        } else {
            if (ops[i].b != bi) ok = 0;
            buf_append(&rebuilt, lb.v[ops[i].b].p, lb.v[ops[i].b].len);
            bi++; dist++;
        }
    }
    if (ai != la.n || bi != lb.n) ok = 0;
    if (strcmp(rebuilt.data ? rebuilt.data : "", b) != 0) ok = 0;
    buf_free(&rebuilt);
    buf_free(&back);
    free(ops);
    lines_free(&la);
    lines_free(&lb);
    if (dist_out) *dist_out = dist;
    return ok;
}

static char *unified(const char *a, const char *b, int ctx, int *hunks) {
    Buf out;
    buf_init(&out);
    int h = diff_unified_hunks(a, strlen(a), b, strlen(b), ctx, &out);
    if (hunks) *hunks = h;
    return buf_detach(&out);
}

static void test_edit_distance(void) {
    int d;
    CHECK(script_reproduces("", "", &d));                       CHECK_INT(d, 0);
    CHECK(script_reproduces("a\n", "a\n", &d));                 CHECK_INT(d, 0);
    CHECK(script_reproduces("", "a\nb\n", &d));                 CHECK_INT(d, 2);
    CHECK(script_reproduces("a\nb\n", "", &d));                 CHECK_INT(d, 2);
    CHECK(script_reproduces("a\nb\nc\n", "a\nX\nc\n", &d));     CHECK_INT(d, 2);   // replace = delete + insert
    // the classic example from Myers' paper: ABCABBA -> CBABAC has edit distance 5
    CHECK(script_reproduces("A\nB\nC\nA\nB\nB\nA\n", "C\nB\nA\nB\nA\nC\n", &d));
    CHECK_INT(d, 5);
    CHECK(script_reproduces("a\nb\nc\nd\ne\n", "b\nc\nd\n", &d));    CHECK_INT(d, 2);
    CHECK(script_reproduces("x\n", "y\n", &d));                CHECK_INT(d, 2);
    CHECK(script_reproduces("a\na\na\n", "a\na\n", &d));        CHECK_INT(d, 1);   // repeated lines
    // a missing final newline makes the last line different
    CHECK(script_reproduces("a\nb", "a\nb\n", &d));            CHECK_INT(d, 2);
    CHECK(script_reproduces("a\nb\n", "a\nb", &d));            CHECK_INT(d, 2);
    CHECK(script_reproduces("a\r\nb\r\n", "a\nb\n", &d));      CHECK_INT(d, 4);   // CRLF is part of the line
}

static void test_unified_format(void) {
    int h;
    char *u = unified("one\ntwo\nthree\n", "one\nTWO\nthree\n", 3, &h);
    CHECK_STR(u, "@@ -1,3 +1,3 @@\n one\n-two\n+TWO\n three\n");
    CHECK_INT(h, 1);
    free(u);
    u = unified("a\nb\nc\n", "a\nb\nc\n", 3, &h);
    CHECK_STR(u, "");
    CHECK_INT(h, 0);
    free(u);
    // new file / deleted file: "-0,0" and "+0,0"
    u = unified("", "x\ny\n", 3, &h);
    CHECK_STR(u, "@@ -0,0 +1,2 @@\n+x\n+y\n");
    free(u);
    u = unified("x\ny\n", "", 3, &h);
    CHECK_STR(u, "@@ -1,2 +0,0 @@\n-x\n-y\n");
    free(u);
    // a single-line range omits the ",1"
    u = unified("only\n", "ONLY\n", 3, &h);
    CHECK_STR(u, "@@ -1 +1 @@\n-only\n+ONLY\n");
    free(u);
    // insertion in the middle with context 1
    u = unified("a\nb\nc\nd\n", "a\nb\nNEW\nc\nd\n", 1, &h);
    CHECK_STR(u, "@@ -2,2 +2,3 @@\n b\n+NEW\n c\n");
    free(u);
    // missing newline at end of file is announced
    u = unified("a\nb", "a\nB", 3, &h);
    CHECK_STR(u, "@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+B\n\\ No newline at end of file\n");
    free(u);
    u = unified("a\n", "a", 3, &h);
    CHECK_STR(u, "@@ -1 +1 @@\n-a\n+a\n\\ No newline at end of file\n");
    free(u);
}

static void test_hunk_grouping(void) {
    // 20 lines; change line 2 and line 19: far apart -> two hunks (3 lines of context)
    Buf a, b;
    buf_init(&a); buf_init(&b);
    for (int i = 1; i <= 20; i++) {
        buf_printf(&a, "line %d\n", i);
        buf_printf(&b, i == 2 ? "CHANGED 2\n" : i == 19 ? "CHANGED 19\n" : "line %d\n", i);
    }
    int h;
    char *u = unified(a.data, b.data, 3, &h);
    CHECK_INT(h, 2);
    CHECK(strstr(u, "@@ -1,5 +1,5 @@") != NULL);
    CHECK(strstr(u, "@@ -16,5 +16,5 @@") != NULL);
    free(u);
    // changes 6 apart with context 3: the contexts touch, so one merged hunk
    buf_free(&a); buf_free(&b);
    buf_init(&a); buf_init(&b);
    for (int i = 1; i <= 20; i++) {
        buf_printf(&a, "line %d\n", i);
        buf_printf(&b, (i == 5 || i == 11) ? "CHANGED %d\n" : "line %d\n", i);
    }
    u = unified(a.data, b.data, 3, &h);
    CHECK_INT(h, 1);
    CHECK(strstr(u, "@@ -2,13 +2,13 @@") != NULL);
    free(u);
    // exactly 2*context (=6) unchanged lines between the changes still merge (same rule as git) ...
    buf_free(&a); buf_free(&b);
    buf_init(&a); buf_init(&b);
    for (int i = 1; i <= 20; i++) {
        buf_printf(&a, "line %d\n", i);
        buf_printf(&b, (i == 5 || i == 12) ? "CHANGED %d\n" : "line %d\n", i);
    }
    u = unified(a.data, b.data, 3, &h);
    CHECK_INT(h, 1);
    free(u);
    // ... one more unchanged line and they split into two hunks
    buf_free(&a); buf_free(&b);
    buf_init(&a); buf_init(&b);
    for (int i = 1; i <= 20; i++) {
        buf_printf(&a, "line %d\n", i);
        buf_printf(&b, (i == 5 || i == 13) ? "CHANGED %d\n" : "line %d\n", i);
    }
    u = unified(a.data, b.data, 3, &h);
    CHECK_INT(h, 2);
    free(u);
    buf_free(&a); buf_free(&b);
}

static void test_hunks_for_merge(void) {
    Lines a, b;
    const char *sa = "1\n2\n3\n4\n5\n", *sb = "1\nX\n3\n4\nY\nZ\n5\n";
    lines_split(sa, strlen(sa), &a);
    lines_split(sb, strlen(sb), &b);
    DiffHunk *h;
    int n;
    diff_hunks(&a, &b, &h, &n);
    CHECK_INT(n, 2);
    CHECK_INT(h[0].a_start, 1); CHECK_INT(h[0].a_len, 1); CHECK_INT(h[0].b_start, 1); CHECK_INT(h[0].b_len, 1);
    CHECK_INT(h[1].a_start, 4); CHECK_INT(h[1].a_len, 0); CHECK_INT(h[1].b_start, 4); CHECK_INT(h[1].b_len, 2);
    free(h);
    lines_free(&a); lines_free(&b);
}

static unsigned long long rng_state = 88172645463325252ULL;
static unsigned rnd(unsigned n) {
    rng_state ^= rng_state << 13; rng_state ^= rng_state >> 7; rng_state ^= rng_state << 17;
    return (unsigned)(rng_state % n);
}

static void test_random_scripts(void) {
    // seeded random pairs of texts: the script must always rebuild the new text
    int all_ok = 1, minimal_ok = 1;
    for (int iter = 0; iter < 300; iter++) {
        Buf a, b;
        buf_init(&a); buf_init(&b);
        int na = (int)rnd(40), nb = (int)rnd(40);
        unsigned alphabet = 2 + rnd(8);
        for (int i = 0; i < na; i++) buf_printf(&a, "%u\n", rnd(alphabet));
        for (int i = 0; i < nb; i++) buf_printf(&b, "%u\n", rnd(alphabet));
        if (rnd(4) == 0 && a.len) a.len--, a.data[a.len] = '\0';   // sometimes drop the final newline
        int d;
        const char *as = a.data ? a.data : "", *bs = b.data ? b.data : "";
        if (!script_reproduces(as, bs, &d)) all_ok = 0;
        // minimality: d == na + nb - 2*LCS (checked with the textbook DP)
        Lines la, lb;
        lines_split(as, strlen(as), &la);
        lines_split(bs, strlen(bs), &lb);
        int *dp = calloc((size_t)(la.n + 1) * (size_t)(lb.n + 1), sizeof *dp);
        for (int i = 1; i <= la.n; i++)
            for (int j = 1; j <= lb.n; j++) {
                int best = dp[(i - 1) * (lb.n + 1) + j];
                if (dp[i * (lb.n + 1) + j - 1] > best) best = dp[i * (lb.n + 1) + j - 1];
                if (line_eq(&la.v[i - 1], &lb.v[j - 1]) && dp[(i - 1) * (lb.n + 1) + j - 1] + 1 > best) best = dp[(i - 1) * (lb.n + 1) + j - 1] + 1;
                dp[i * (lb.n + 1) + j] = best;
            }
        int lcs = dp[la.n * (lb.n + 1) + lb.n];
        if (d != la.n + lb.n - 2 * lcs) minimal_ok = 0;
        free(dp);
        lines_free(&la); lines_free(&lb);
        buf_free(&a); buf_free(&b);
    }
    CHECK(all_ok);
    CHECK(minimal_ok);
}

static void test_fallback_for_huge_distance(void) {
    // Completely different 2500-line files have edit distance 5000, above the
    // internal cap, so the diff degrades to "delete all, insert all". It must
    // still be a correct script (and finish quickly).
    Buf a, b;
    buf_init(&a); buf_init(&b);
    for (int i = 0; i < 2500; i++) { buf_printf(&a, "a%d\n", i); buf_printf(&b, "b%d\n", i); }
    int d;
    CHECK(script_reproduces(a.data, b.data, &d));
    CHECK_INT(d, 5000);
    buf_free(&a); buf_free(&b);
    // large file, tiny change: prefix/suffix trimming keeps this instant
    buf_init(&a); buf_init(&b);
    for (int i = 0; i < 100000; i++) {
        buf_printf(&a, "row %d\n", i);
        buf_printf(&b, i == 50000 ? "changed row\n" : "row %d\n", i);
    }
    CHECK(script_reproduces(a.data, b.data, &d));
    CHECK_INT(d, 2);
    buf_free(&a); buf_free(&b);
}

int main(void) {
    t_sandbox();
    test_edit_distance();
    test_unified_format();
    test_hunk_grouping();
    test_hunks_for_merge();
    test_random_scripts();
    test_fallback_for_huge_distance();
    return t_report("test_diff");
}

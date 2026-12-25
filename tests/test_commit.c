// test_commit.c - commit objects: format, strict parsing, creation.
#include "testlib.h"
#include "commit.h"
#include "history.h"
#include "object.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"

static ObjectID fake(uint8_t b) { ObjectID id; memset(id.hash, b, HASH_SIZE); return id; }

static void test_serialize_parse(void) {
    Commit c;
    memset(&c, 0, sizeof c);
    c.tree = fake(0x11);
    c.parents[0] = fake(0x22);
    c.parents[1] = fake(0x33);
    c.nparents = 2;
    snprintf(c.author, sizeof c.author, "Ada Lovelace <ada@example.org>");
    c.timestamp = 1700000000;
    c.message = xstrdup("Merge things\n\nwith a body\n");
    void *data;
    size_t len;
    CHECK_INT(commit_serialize(&c, &data, &len), 0);
    const char *expect_tail =
        "author Ada Lovelace <ada@example.org> 1700000000 +0000\n"
        "committer Ada Lovelace <ada@example.org> 1700000000 +0000\n"
        "\n"
        "Merge things\n\nwith a body\n";
    CHECK(len > strlen(expect_tail) && memcmp((char *)data + len - strlen(expect_tail), expect_tail, strlen(expect_tail)) == 0);
    CHECK(memcmp(data, "tree 1111", 9) == 0);
    Commit p;
    CHECK_INT(commit_parse(data, len, &p), 0);
    CHECK_INT(p.nparents, 2);
    CHECK(id_equal(&p.parents[1], &c.parents[1]));
    CHECK(id_equal(&p.tree, &c.tree));
    CHECK_STR(p.author, "Ada Lovelace <ada@example.org>");
    CHECK_INT(p.timestamp, 1700000000);
    CHECK_STR(p.message, "Merge things\n\nwith a body\n");
    commit_free(&p);

    // The old parser read past the end of the buffer when the data was not
    // NUL-terminated. Parse from an exactly-sized heap block (ASan catches overruns).
    char *exact = malloc(len);
    memcpy(exact, data, len);
    CHECK_INT(commit_parse(exact, len, &p), 0);
    commit_free(&p);

    // every strict prefix that cuts into the headers must be rejected cleanly
    size_t header_end = len - strlen("Merge things\n\nwith a body\n");
    for (size_t cut = 0; cut < header_end; cut++) {
        memcpy(exact, data, len);
        Commit q;
        t_checks++;
        if (commit_parse(exact, cut, &q) == 0) {
            t_failed++;
            fprintf(t_err ? t_err : stderr, "  FAIL %s:%d: truncated commit (%zu bytes) accepted\n", __FILE__, __LINE__, cut);
            commit_free(&q);
        }
    }
    free(exact);
    free(data);
    commit_free(&c);
}

static int parse_text(const char *s) {
    Commit c;
    int rc = commit_parse(s, strlen(s), &c);
    if (rc == 0) commit_free(&c);
    return rc;
}

#define T64 "1111111111111111111111111111111111111111111111111111111111111111"
#define P64 "2222222222222222222222222222222222222222222222222222222222222222"

static void test_rejects(void) {
    const char *ok = "tree " T64 "\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\nmsg\n";
    CHECK_INT(parse_text(ok), 0);
    CHECK_INT(parse_text("tree " T64 "\nparent " P64 "\nauthor A <a@b> 5 +0100\ncommitter A <a@b> 5 +0100\n\nmsg\n"), 0);
    CHECK_INT(parse_text("tree " T64 "\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\n"), 0);   // empty message
    CHECK_INT(parse_text(""), -1);
    CHECK_INT(parse_text("tree"), -1);
    CHECK_INT(parse_text("tree " T64), -1);                                                  // no newline
    CHECK_INT(parse_text("tree zz" T64 "\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\nm\n"), -1);
    CHECK_INT(parse_text("tree " T64 "\n\nmsg\n"), -1);                                       // no author
    CHECK_INT(parse_text("tree " T64 "\nauthor A <a@b> x +0000\ncommitter A <a@b> 5 +0000\n\nm\n"), -1);   // bad timestamp
    CHECK_INT(parse_text("tree " T64 "\nauthor A <a@b> 5 0000\ncommitter A <a@b> 5 +0000\n\nm\n"), -1);    // bad tz
    CHECK_INT(parse_text("tree " T64 "\nauthor A <a@b> 5 +0000\n\nm\n"), -1);                // no committer
    CHECK_INT(parse_text("tree " T64 "\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\nmsg\n"), -1);   // no blank line
    CHECK_INT(parse_text("tree " T64 "\nparent short\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\nm\n"), -1);
    CHECK_INT(parse_text("parent " P64 "\ntree " T64 "\nauthor A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\nm\n"), -1);   // tree must be first
    // too many parents
    Buf b;
    buf_init(&b);
    buf_puts(&b, "tree " T64 "\n");
    for (int i = 0; i < MAX_PARENTS + 1; i++) buf_puts(&b, "parent " P64 "\n");
    buf_puts(&b, "author A <a@b> 5 +0000\ncommitter A <a@b> 5 +0000\n\nm\n");
    CHECK_INT(parse_text(b.data), -1);
    buf_free(&b);
}

static void test_message_normalisation(void) {
    char *m = commit_normalize_message("hello");
    CHECK_STR(m, "hello\n"); free(m);
    m = commit_normalize_message("hello  \n\n\n");
    CHECK_STR(m, "hello\n"); free(m);
    m = commit_normalize_message("a\n\nb\n");
    CHECK_STR(m, "a\n\nb\n"); free(m);
    m = commit_normalize_message("   \n");
    CHECK_STR(m, ""); free(m);
}

static void test_create_and_history(void) {
    setenv("MINIGIT_AUTHOR", "Tess Ter <tess@example.org>", 1);
    setenv("MINIGIT_DATE", "1700000000", 1);
    CHECK_STR(mg_author(), "Tess Ter <tess@example.org>");
    CHECK_INT(mg_now(), 1700000000);

    Index ix;
    index_init(&ix);
    t_write("f.txt", "one\n");
    CHECK_INT(index_stage_path(&ix, "f.txt"), 0);
    ObjectID c1, c2, c3;
    CHECK_INT(commit_create(&ix, "first", NULL, &c1), 0);
    ObjectID head;
    CHECK_INT(head_read(&head), 0);
    CHECK(id_equal(&head, &c1));                                   // branch advanced

    setenv("MINIGIT_DATE", "1700000100", 1);
    t_write("f.txt", "two\n");
    CHECK_INT(index_stage_path(&ix, "f.txt"), 0);
    CHECK_INT(commit_create(&ix, "second\n", NULL, &c2), 0);
    Commit c;
    CHECK_INT(commit_read(&c2, &c), 0);
    CHECK_INT(c.nparents, 1);
    CHECK(id_equal(&c.parents[0], &c1));
    CHECK_STR(c.message, "second\n");
    CHECK_INT(c.timestamp, 1700000100);
    commit_free(&c);

    // a side commit and a merge commit with two parents
    CHECK_INT(commit_create(&ix, "third", &c1, &c3), 0);
    CHECK_INT(commit_read(&c3, &c), 0);
    CHECK_INT(c.nparents, 2);
    CHECK(id_equal(&c.parents[0], &c2));
    CHECK(id_equal(&c.parents[1], &c1));
    commit_free(&c);

    // empty message is refused and nothing moves
    ObjectID bad;
    CHECK_INT(commit_create(&ix, "  \n", NULL, &bad), -1);
    CHECK_INT(head_read(&head), 0);
    CHECK(id_equal(&head, &c3));

    // history helpers
    CHECK_INT(history_is_ancestor(&c1, &c3), 1);
    CHECK_INT(history_is_ancestor(&c3, &c1), 0);
    CHECK_INT(history_is_ancestor(&c2, &c2), 1);
    ObjectID mb;
    CHECK_INT(history_merge_base(&c2, &c1, &mb), 1);
    CHECK(id_equal(&mb, &c1));                                     // c1 is an ancestor of c2
    LogEntry *e;
    int n;
    CHECK_INT(history_log_order(&c3, 1, &e, &n), 0);
    CHECK_INT(n, 3);
    CHECK(id_equal(&e[0].id, &c3));                                // children before parents
    CHECK(id_equal(&e[2].id, &c1));
    history_log_free(e, n);
    index_free(&ix);
    unsetenv("MINIGIT_DATE");
    unsetenv("MINIGIT_AUTHOR");
}

static void test_merge_base_shapes(void) {
    // history:   r - a - b
    //                  `- c - d     (c branches off a)
    setenv("MINIGIT_AUTHOR", "T <t@x>", 1);
    ObjectID tree;
    Tree t;
    tree_init(&t);
    void *d; size_t l;
    tree_serialize(&t, &d, &l);
    object_write(OBJ_TREE, d, l, &tree);
    free(d);
    ObjectID r, a, b, c, dd;
    setenv("MINIGIT_DATE", "100", 1);  CHECK_INT(commit_write(&tree, NULL, 0, "r", &r), 0);
    setenv("MINIGIT_DATE", "200", 1);  CHECK_INT(commit_write(&tree, &r, 1, "a", &a), 0);
    setenv("MINIGIT_DATE", "300", 1);  CHECK_INT(commit_write(&tree, &a, 1, "b", &b), 0);
    setenv("MINIGIT_DATE", "310", 1);  CHECK_INT(commit_write(&tree, &a, 1, "c", &c), 0);
    setenv("MINIGIT_DATE", "320", 1);  CHECK_INT(commit_write(&tree, &c, 1, "d", &dd), 0);
    ObjectID mb;
    CHECK_INT(history_merge_base(&b, &dd, &mb), 1);
    CHECK(id_equal(&mb, &a));
    // unrelated roots have no merge base
    ObjectID other;
    setenv("MINIGIT_DATE", "400", 1);  CHECK_INT(commit_write(&tree, NULL, 0, "other root", &other), 0);
    CHECK_INT(history_merge_base(&b, &other, &mb), 0);
    // criss-cross: m1 = merge(b, d) and m2 = merge(d, b); x and y build on them
    ObjectID two[2] = { b, dd }, two2[2] = { dd, b }, m1, m2;
    setenv("MINIGIT_DATE", "500", 1);  CHECK_INT(commit_write(&tree, two, 2, "m1", &m1), 0);
    setenv("MINIGIT_DATE", "510", 1);  CHECK_INT(commit_write(&tree, two2, 2, "m2", &m2), 0);
    ObjectID x, y;
    setenv("MINIGIT_DATE", "600", 1);  CHECK_INT(commit_write(&tree, &m1, 1, "x", &x), 0);
    setenv("MINIGIT_DATE", "610", 1);  CHECK_INT(commit_write(&tree, &m2, 1, "y", &y), 0);
    CHECK_INT(history_merge_base(&x, &y, &mb), 1);
    // x and y share b and d as "best" common ancestors (neither is an ancestor
    // of the other); a and r are worse. The documented tie-break is the newest: d.
    CHECK(id_equal(&mb, &dd));
    unsetenv("MINIGIT_DATE");
    unsetenv("MINIGIT_AUTHOR");
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_serialize_parse();
    test_rejects();
    test_message_normalisation();
    test_create_and_history();
    test_merge_base_shapes();
    return t_report("test_commit");
}

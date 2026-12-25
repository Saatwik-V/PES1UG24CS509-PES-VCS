// test_refs.c - branch/tag names, ref files, HEAD, and revision parsing.
#include "testlib.h"
#include "commit.h"
#include "object.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"

static ObjectID make_commit(const ObjectID *parent, const char *msg, const char *date) {
    static ObjectID tree;
    static int have_tree;
    if (!have_tree) {
        void *d; size_t l; Tree t;
        tree_init(&t);
        tree_serialize(&t, &d, &l);
        object_write(OBJ_TREE, d, l, &tree);
        free(d);
        have_tree = 1;
    }
    setenv("MINIGIT_DATE", date, 1);
    ObjectID id;
    commit_write(&tree, parent, parent ? 1 : 0, msg, &id);
    return id;
}

static void test_names(void) {
    const char *good[] = { "main", "feature/x", "v1.0", "a-b_c", "fix/issue-12", "UPPER", "é", "a.b" };
    const char *bad[] = { "", "/lead", "trail/", "a//b", "a..b", ".hidden", "a/.hidden", "x.lock", "a/x.lock", "-flag",
                          "has space", "tilde~1", "caret^", "colon:", "star*", "q?", "br[", "back\\slash", "ctl\x01x",
                          "end.", "at@{x", "HEAD" };
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
        t_checks++;
        if (!ref_name_valid(good[i])) { t_failed++; fprintf(t_err ? t_err : stderr, "  FAIL: '%s' should be valid\n", good[i]); }
    }
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        t_checks++;
        if (ref_name_valid(bad[i])) { t_failed++; fprintf(t_err ? t_err : stderr, "  FAIL: '%s' should be invalid\n", bad[i]); }
    }
}

static void test_refs_and_head(void) {
    ObjectID a = make_commit(NULL, "a", "100");
    ObjectID b = make_commit(&a, "b", "200");
    ObjectID back;
    // unborn branch
    CHECK_INT(head_read(&back), -1);
    char *branch = NULL;
    CHECK_INT(head_branch(&branch), 0);
    CHECK_STR(branch, "main");
    free(branch);
    CHECK_INT(head_update(&a), 0);                             // creates refs/heads/main
    CHECK_INT(head_read(&back), 0);
    CHECK(id_equal(&back, &a));
    CHECK_INT(ref_read("refs/heads/main", &back), 0);

    // nested branch names create directories and clean them up again
    CHECK_INT(ref_write("refs/heads/feature/x", &b), 0);
    CHECK_INT(ref_write("refs/heads/feature/y", &a), 0);
    CHECK_INT(ref_write("refs/tags/v1", &a), 0);
    RefList l;
    CHECK_INT(ref_list(REFS_DIR, &l), 0);
    CHECK_INT(l.count, 3);
    CHECK_STR(l.items[0].name, "feature/x");
    CHECK_STR(l.items[1].name, "feature/y");
    CHECK_STR(l.items[2].name, "main");
    ref_list_free(&l);
    CHECK_INT(ref_delete("refs/heads/feature/x"), 0);
    CHECK_INT(ref_delete("refs/heads/feature/y"), 0);
    CHECK_INT(path_is_dir(".minigit/refs/heads/feature"), 0);   // empty dir removed
    CHECK_INT(path_is_dir(REFS_DIR), 1);                        // but never the base directory
    CHECK_INT(ref_read("refs/heads/feature/x", &back), -1);

    // malformed ref file
    t_write(".minigit/refs/heads/broken", "not a hash\n");
    CHECK_INT(ref_read("refs/heads/broken", &back), -2);
    unlink(".minigit/refs/heads/broken");

    // switching HEAD
    CHECK_INT(head_set_detached(&b), 0);
    CHECK_INT(head_branch(&branch), 0);
    CHECK(branch == NULL);
    CHECK_INT(head_read(&back), 0);
    CHECK(id_equal(&back, &b));
    CHECK_INT(head_update(&a), 0);                              // detached: HEAD itself moves
    CHECK_INT(head_read(&back), 0);
    CHECK(id_equal(&back, &a));
    CHECK_INT(ref_read("refs/heads/main", &back), 0);
    CHECK(id_equal(&back, &a));                                 // the branch was not touched
    CHECK_INT(head_set_branch("bad name"), -1);
    CHECK_INT(head_set_branch("main"), 0);
    CHECK_INT(head_branch(&branch), 0);
    CHECK_STR(branch, "main");
    free(branch);
    // malformed HEAD is an error, not a silent default
    t_write(HEAD_FILE, "garbage\n");
    CHECK_INT(head_branch(&branch), -1);
    CHECK_INT(head_set_branch("main"), 0);
}

static void test_rev_parse(void) {
    ObjectID a = make_commit(NULL, "a", "100");
    ObjectID b = make_commit(&a, "b", "200");
    ObjectID c = make_commit(&b, "c", "300");
    ObjectID side = make_commit(&a, "side", "310");
    ObjectID mergers[2] = { c, side }, m;
    setenv("MINIGIT_DATE", "400", 1);
    // build a merge commit manually
    {
        Commit cm;
        commit_read(&c, &cm);
        commit_write(&cm.tree, mergers, 2, "merge", &m);
        commit_free(&cm);
    }
    CHECK_INT(head_set_branch("main"), 0);
    CHECK_INT(head_update(&m), 0);
    CHECK_INT(ref_write("refs/heads/topic", &side), 0);
    CHECK_INT(ref_write("refs/tags/rel", &b), 0);
    ObjectID r;
    CHECK_INT(rev_parse("HEAD", &r), 0);          CHECK(id_equal(&r, &m));
    CHECK_INT(rev_parse("main", &r), 0);          CHECK(id_equal(&r, &m));
    CHECK_INT(rev_parse("topic", &r), 0);         CHECK(id_equal(&r, &side));
    CHECK_INT(rev_parse("rel", &r), 0);           CHECK(id_equal(&r, &b));
    CHECK_INT(rev_parse("HEAD^", &r), 0);         CHECK(id_equal(&r, &c));
    CHECK_INT(rev_parse("HEAD^1", &r), 0);        CHECK(id_equal(&r, &c));
    CHECK_INT(rev_parse("HEAD^2", &r), 0);        CHECK(id_equal(&r, &side));
    CHECK_INT(rev_parse("HEAD^0", &r), 0);        CHECK(id_equal(&r, &m));
    CHECK_INT(rev_parse("HEAD~1", &r), 0);        CHECK(id_equal(&r, &c));
    CHECK_INT(rev_parse("HEAD~2", &r), 0);        CHECK(id_equal(&r, &b));
    CHECK_INT(rev_parse("HEAD~3", &r), 0);        CHECK(id_equal(&r, &a));
    CHECK_INT(rev_parse("main~1^2", &r), -1);     // c is not a merge
    CHECK_INT(rev_parse("topic~1", &r), 0);       CHECK(id_equal(&r, &a));
    CHECK_INT(rev_parse("HEAD~9", &r), -1);       // not that long
    CHECK_INT(rev_parse("HEAD^3", &r), -1);       // only two parents
    CHECK_INT(rev_parse("nosuch", &r), -1);
    CHECK_INT(rev_parse("", &r), -1);
    CHECK_INT(rev_parse("~1", &r), -1);
    CHECK_INT(rev_parse("HEAD~x", &r), -1);
    char hex[65];
    hash_to_hex(&b, hex);
    CHECK_INT(rev_parse(hex, &r), 0);             CHECK(id_equal(&r, &b));
    hex[12] = '\0';
    CHECK_INT(rev_parse(hex, &r), 0);             CHECK(id_equal(&r, &b));     // unique prefix
    CHECK_INT(rev_parse_commit(hex, &r), 0);
    // tree id resolves with rev_parse but not as a commit
    Commit cm;
    commit_read(&b, &cm);
    hash_to_hex(&cm.tree, hex);
    CHECK_INT(rev_parse(hex, &r), 0);
    CHECK_INT(rev_parse_commit(hex, &r), -1);
    commit_free(&cm);
    unsetenv("MINIGIT_DATE");
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    setenv("MINIGIT_AUTHOR", "T <t@x>", 1);
    test_names();
    test_refs_and_head();
    test_rev_parse();
    return t_report("test_refs");
}

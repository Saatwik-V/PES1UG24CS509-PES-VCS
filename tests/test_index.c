// test_index.c - the staging area: text format, strict parsing, path rules.
#include "testlib.h"
#include "index.h"
#include "object.h"
#include "repo.h"
#include "util.h"

#define H1 "0000000000000000000000000000000000000000000000000000000000000001"
#define H2 "0000000000000000000000000000000000000000000000000000000000000002"

static int parses(const char *text) {
    Index ix;
    char err[128];
    int rc = index_parse(text, strlen(text), &ix, err, sizeof err);
    if (rc == 0) index_free(&ix);
    return rc == 0;
}

static void test_path_rules(void) {
    char out[256];
    CHECK_INT(path_normalize("a/./b//c", out, sizeof out, 0), 0);  CHECK_STR(out, "a/b/c");
    CHECK_INT(path_normalize("a/b/../c", out, sizeof out, 0), 0);  CHECK_STR(out, "a/c");
    CHECK_INT(path_normalize("a/..", out, sizeof out, 1), 0);      CHECK_STR(out, "");
    CHECK_INT(path_normalize("a/..", out, sizeof out, 0), -1);     // empty not allowed
    CHECK_INT(path_normalize("../x", out, sizeof out, 0), -1);     // escapes the root
    CHECK_INT(path_normalize("a/../../x", out, sizeof out, 0), -1);
    CHECK_INT(path_normalize("/etc/passwd", out, sizeof out, 0), -1);
    CHECK_INT(path_normalize("a/b", out, 3, 0), -1);               // does not fit

    CHECK(path_is_trackable("a/b.txt"));
    CHECK(path_is_trackable("dir with space/file name.txt"));
    CHECK(path_is_trackable("unicode-\xc3\xa9.txt"));
    CHECK(path_is_trackable(".gitignore"));
    CHECK(!path_is_trackable(""));
    CHECK(!path_is_trackable("/abs"));
    CHECK(!path_is_trackable("../up"));
    CHECK(!path_is_trackable("a/../b"));       // not in normal form
    CHECK(!path_is_trackable("a//b"));
    CHECK(!path_is_trackable("./a"));
    CHECK(!path_is_trackable("a/"));
    CHECK(!path_is_trackable(".minigit"));
    CHECK(!path_is_trackable(".minigit/HEAD"));
    CHECK(!path_is_trackable("sub/.minigit/x"));
    CHECK(path_is_trackable(".minigitignore"));    // a different name: allowed
    CHECK(!path_is_trackable("new\nline"));
    CHECK(!path_is_trackable("tab\there"));
}

static void test_parse_serialize(void) {
    const char *text =
        "100644 " H1 " 1700000000 42 README.md\n"
        "100755 " H2 " 1700000001 7 bin/run.sh\n"
        "120000 " H1 " 1700000002 9 link\n"
        "100644 " H2 " 0 0 dir with  spaces/f \xc3\xa9.txt\n";
    Index ix;
    char err[128];
    CHECK_INT(index_parse(text, strlen(text), &ix, err, sizeof err), -1);   // unsorted: the "dir..." line must come before "link"
    // sorted by byte order: "README.md" < "bin/run.sh" < "dir with..." < "link"
    const char *sorted =
        "100644 " H1 " 1700000000 42 README.md\n"
        "100755 " H2 " 1700000001 7 bin/run.sh\n"
        "100644 " H2 " 0 0 dir with  spaces/f \xc3\xa9.txt\n"
        "120000 " H1 " 1700000002 9 link\n";
    CHECK_INT(index_parse(sorted, strlen(sorted), &ix, err, sizeof err), 0);
    CHECK_INT(ix.count, 4);
    CHECK_STR(ix.entries[2].path, "dir with  spaces/f \xc3\xa9.txt");    // spaces survive (old parser cut at the first one)
    CHECK_INT(ix.entries[1].mode, MODE_EXEC);
    CHECK_INT(ix.entries[0].size, 42);
    CHECK_INT(ix.entries[0].mtime_sec, 1700000000);
    CHECK(index_find(&ix, "bin/run.sh") != NULL);
    CHECK(index_find(&ix, "bin") == NULL);
    char *out;
    size_t len;
    index_serialize(&ix, &out, &len);
    CHECK_INT(len, strlen(sorted));
    CHECK(memcmp(out, sorted, len) == 0);
    free(out);
    index_free(&ix);
}

static void test_rejects(void) {
    CHECK(parses(""));                                                       // empty index is fine
    CHECK(parses("100644 " H1 " 1 2 a\n"));
    CHECK(!parses("100644 " H1 " 1 2 a"));                                   // no trailing newline (truncated)
    CHECK(!parses("100644 " H1 " 1 2\n"));                                   // missing path
    CHECK(!parses("100644 " H1 " 1 a\n"));                                   // missing field
    CHECK(!parses("100666 " H1 " 1 2 a\n"));                                 // bad mode
    CHECK(!parses("100644x " H1 " 1 2 a\n"));
    CHECK(!parses("1006449 " H1 " 1 2 a\n"));
    CHECK(!parses("100644 " H1 "0 1 2 a\n"));                                // hash too long
    CHECK(!parses("100644 0000 1 2 a\n"));                                   // hash too short
    CHECK(!parses("100644 " "zz00000000000000000000000000000000000000000000000000000000000001" " 1 2 a\n"));
    CHECK(!parses("100644 " H1 " -1 2 a\n"));                                // negative mtime
    CHECK(!parses("100644 " H1 " 1 2.5 a\n"));
    CHECK(!parses("100644 " H1 " 99999999999999999999999 2 a\n"));           // overflow
    CHECK(!parses("100644 " H1 " 1 2 ../escape\n"));                         // path traversal
    CHECK(!parses("100644 " H1 " 1 2 /abs\n"));
    CHECK(!parses("100644 " H1 " 1 2 .minigit/HEAD\n"));
    CHECK(!parses("100644 " H1 " 1 2 a//b\n"));
    CHECK(!parses("100644 " H1 " 1 2 b\n100644 " H1 " 1 2 a\n"));            // unsorted
    CHECK(!parses("100644 " H1 " 1 2 a\n100644 " H1 " 1 2 a\n"));            // duplicate
    CHECK(!parses("100644 " H1 " 1 2 a\n100644 " H1 " 1 2 a/b\n"));          // a is file AND directory
    CHECK(!parses("100644 " H1 " 1 2 a\n100644 " H1 " 1 2 a-b\n100644 " H1 " 1 2 a/b\n"));   // non-adjacent clash
    CHECK(parses("100644 " H1 " 1 2 a\n100644 " H1 " 1 2 a-b\n100644 " H1 " 1 2 a.b\n"));    // look-alike names are fine
    // NUL byte inside the path
    Index ix;
    char err[64];
    char with_nul[128];
    int n = snprintf(with_nul, sizeof with_nul, "100644 " H1 " 1 2 a_b\n");
    with_nul[n - 2] = '\0';                         // "a\0b\n"
    CHECK_INT(index_parse(with_nul, (size_t)n, &ix, err, sizeof err), -1);
}

static void test_set_remove_clash(void) {
    Index ix;
    index_init(&ix);
    IndexEntry e;
    memset(&e, 0, sizeof e);
    e.mode = MODE_FILE;
    e.path = "a/b";
    index_set(&ix, &e);
    e.path = "a/c";
    index_set(&ix, &e);
    e.path = "z";
    index_set(&ix, &e);
    CHECK_INT(ix.count, 3);
    // adding file "a" evicts the directory's files
    e.path = "a";
    index_set(&ix, &e);
    CHECK_INT(ix.count, 2);
    CHECK(index_find(&ix, "a/b") == NULL);
    // adding "a/x" evicts the file "a"
    e.path = "a/x";
    index_set(&ix, &e);
    CHECK(index_find(&ix, "a") == NULL);
    CHECK(index_find(&ix, "a/x") != NULL);
    CHECK(index_find_clash(&ix) == NULL);
    // replace keeps one entry
    e.path = "z";
    e.mode = MODE_EXEC;
    index_set(&ix, &e);
    CHECK_INT(ix.count, 2);
    CHECK_INT(index_find(&ix, "z")->mode, MODE_EXEC);
    CHECK_INT(index_remove(&ix, "z"), 0);
    CHECK_INT(index_remove(&ix, "z"), -1);
    // stays sorted
    for (int i = 0; i + 1 < ix.count; i++) CHECK(strcmp(ix.entries[i].path, ix.entries[i + 1].path) < 0);
    index_free(&ix);
}

static void test_load_save_and_stage(void) {
    Index ix;
    CHECK_INT(index_load(&ix), 0);          // no file yet: empty
    CHECK_INT(ix.count, 0);
    t_write("hello.txt", "hello\n");
    t_write("sp ace.txt", "with space\n");
    mkdir("sub", 0755);
    t_write("sub/x.sh", "#!/bin/sh\n");
    chmod("sub/x.sh", 0755);
    CHECK_INT(symlink("hello.txt", "ln"), 0);
    CHECK_INT(index_stage_path(&ix, "hello.txt"), 0);
    CHECK_INT(index_stage_path(&ix, "sp ace.txt"), 0);
    CHECK_INT(index_stage_path(&ix, "sub/x.sh"), 0);
    CHECK_INT(index_stage_path(&ix, "ln"), 0);
    CHECK_INT(ix.count, 4);
    CHECK_INT(index_find(&ix, "sub/x.sh")->mode, MODE_EXEC);
    CHECK_INT(index_find(&ix, "ln")->mode, MODE_SYMLINK);       // the link itself, not its target
    CHECK_INT(index_find(&ix, "hello.txt")->size, 6);
    char hex[65];
    hash_to_hex(&index_find(&ix, "hello.txt")->hash, hex);
    CHECK_STR(hex, "2cf8d83d9ee29543b34a87727421fdecb7e3f3a183d337639025de576db9ebb4");
    CHECK_INT(index_stage_path(&ix, "nope.txt"), -1);
    CHECK_INT(index_stage_path(&ix, "sub"), -1);                 // directories are handled by the caller
    CHECK_INT(index_save(&ix), 0);
    Index back;
    CHECK_INT(index_load(&back), 0);
    CHECK_INT(back.count, 4);
    CHECK_STR(back.entries[1].path, "ln");
    CHECK(id_equal(&back.entries[0].hash, &ix.entries[0].hash));
    index_free(&back);
    index_free(&ix);
    // a corrupt index file is reported, not silently truncated
    t_write(INDEX_FILE, "this is not an index\n");
    CHECK_INT(index_load(&ix), -1);
    CHECK_INT(ix.count, 0);
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_path_rules();
    test_parse_serialize();
    test_rejects();
    test_set_remove_clash();
    test_load_save_and_stage();
    return t_report("test_index");
}

// test_switch.c - workdir_switch(): the engine behind checkout, fast-forward merge and reset.
#include "testlib.h"
#include "commit.h"
#include "index.h"
#include "object.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"
#include "workdir.h"

static char *slurp(const char *path) {
    void *d; size_t l;
    if (read_file(path, &d, &l) != 0) return NULL;
    return d;
}
static int has_content(const char *path, const char *want) {
    char *c = slurp(path);
    int ok = c && strcmp(c, want) == 0;
    free(c);
    return ok;
}
static int exists(const char *p) { return path_exists_nofollow(p); }

// Stage the given paths (relative), commit, return the flat snapshot of the new commit.
static void commit_paths(const char **paths, int n, const char *msg, Index *snapshot) {
    Index ix;
    index_load(&ix);
    for (int i = 0; i < n; i++) {
        if (exists(paths[i])) index_stage_path(&ix, paths[i]); else index_remove(&ix, paths[i]);
    }
    index_save(&ix);
    ObjectID c;
    commit_create(&ix, msg, NULL, &c);
    Commit cm;
    commit_read(&c, &cm);
    tree_flatten(&cm.tree, snapshot);
    commit_free(&cm);
    index_free(&ix);
}

static void quiet_reset(void) {
    if (system("rm -rf * .minigit .tmp* 2>/dev/null") != 0) { /* ignore */ }
    repo_create();
}

static void test_basic_switch(void) {
    quiet_reset();
    t_write("a.txt", "A1\n");
    t_write("b.txt", "B1\n");
    Index s1, s2;
    const char *p1[] = { "a.txt", "b.txt" };
    commit_paths(p1, 2, "one", &s1);
    t_write("a.txt", "A2\n");
    mkdir("sub", 0755);
    t_write("sub/new.txt", "N\n");
    unlink("b.txt");
    const char *p2[] = { "a.txt", "sub/new.txt", "b.txt" };
    commit_paths(p2, 3, "two", &s2);

    // go back to snapshot 1
    CHECK_INT(workdir_switch(&s2, &s1, 0), 0);
    CHECK(has_content("a.txt", "A1\n"));
    CHECK(has_content("b.txt", "B1\n"));
    CHECK(!exists("sub/new.txt"));
    CHECK(!exists("sub"));                           // emptied directory removed
    Index ix;
    index_load(&ix);
    CHECK_INT(ix.count, 2);
    CHECK(index_find(&ix, "b.txt") != NULL);
    CHECK(index_find(&ix, "sub/new.txt") == NULL);
    // the refreshed index matches the files on disk
    CHECK_INT(workdir_state(index_find(&ix, "a.txt")), WD_CLEAN);
    index_free(&ix);
    // and forward again
    CHECK_INT(workdir_switch(&s1, &s2, 0), 0);
    CHECK(has_content("a.txt", "A2\n"));
    CHECK(!exists("b.txt"));
    CHECK(has_content("sub/new.txt", "N\n"));
    index_free(&s1); index_free(&s2);
}

static void test_refusals(void) {
    quiet_reset();
    t_write("a.txt", "A1\n");
    t_write("keep.txt", "K\n");
    Index s1, s2;
    const char *p1[] = { "a.txt", "keep.txt" };
    commit_paths(p1, 2, "one", &s1);
    t_write("a.txt", "A2\n");
    const char *p2[] = { "a.txt" };
    commit_paths(p2, 1, "two", &s2);

    // 1. local modification of a file the switch would change -> refuse, change nothing
    t_write("a.txt", "MY EDIT\n");
    t_write("keep.txt", "my other edit\n");          // unaffected file with local edits: must survive
    CHECK_INT(workdir_switch(&s2, &s1, 0), -1);
    CHECK(has_content("a.txt", "MY EDIT\n"));
    CHECK(has_content("keep.txt", "my other edit\n"));
    // 2. force overwrites
    CHECK_INT(workdir_switch(&s2, &s1, 1), 0);
    CHECK(has_content("a.txt", "A1\n"));
    // go forward again, then check an unaffected dirty file is carried along
    CHECK_INT(workdir_switch(&s1, &s2, 0), 0);
    t_write("keep.txt", "edited\n");
    t_write("a.txt", "A2\n");
    CHECK_INT(workdir_switch(&s2, &s1, 0), 0);        // a.txt differs but is clean w.r.t. index; keep.txt unaffected
    CHECK(has_content("a.txt", "A1\n"));
    CHECK(has_content("keep.txt", "edited\n"));
    t_write("keep.txt", "K\n");

    // 3. a staged-but-uncommitted change to an affected path
    Index ix;
    index_load(&ix);
    CHECK_INT(workdir_switch(&s1, &s2, 0), 0);
    t_write("a.txt", "STAGED EDIT\n");
    index_free(&ix); index_load(&ix);
    index_stage_path(&ix, "a.txt");
    index_save(&ix);
    CHECK_INT(workdir_switch(&s2, &s1, 0), -1);
    CHECK(has_content("a.txt", "STAGED EDIT\n"));
    index_free(&ix);
    // restore
    CHECK_INT(workdir_switch(&s2, &s2, 1), 0);
    CHECK(has_content("a.txt", "A2\n"));

    // 4. an untracked file where the target wants to create one
    Index s3;
    t_write("fresh.txt", "from commit three\n");
    const char *p3[] = { "fresh.txt" };
    commit_paths(p3, 1, "three", &s3);
    CHECK_INT(workdir_switch(&s3, &s2, 0), 0);        // fresh.txt removed
    CHECK(!exists("fresh.txt"));
    t_write("fresh.txt", "untracked precious data\n");
    CHECK_INT(workdir_switch(&s2, &s3, 0), -1);
    CHECK(has_content("fresh.txt", "untracked precious data\n"));
    unlink("fresh.txt");
    CHECK_INT(workdir_switch(&s2, &s3, 0), 0);
    CHECK(has_content("fresh.txt", "from commit three\n"));
    index_free(&s1); index_free(&s2); index_free(&s3);
}

static void test_modes_links_and_dirs(void) {
    quiet_reset();
    // snapshot 1: "x" is a directory with a file; snapshot 2: "x" is a file
    mkdir("x", 0755);
    t_write("x/inner.txt", "inner\n");
    t_write("run.sh", "#!/bin/sh\n");
    chmod("run.sh", 0755);
    t_symlink("run.sh", "ln");
    Index s1, s2;
    const char *p1[] = { "x/inner.txt", "run.sh", "ln" };
    commit_paths(p1, 3, "dir", &s1);
    unlink("x/inner.txt");
    rmdir("x");
    t_write("x", "now a file\n");
    chmod("run.sh", 0644);
    unlink("ln");
    const char *p2[] = { "x", "x/inner.txt", "run.sh", "ln" };
    commit_paths(p2, 4, "file", &s2);

    CHECK_INT(workdir_switch(&s2, &s1, 0), 0);        // file -> directory
    CHECK(has_content("x/inner.txt", "inner\n"));
    struct stat st;
    CHECK_INT(lstat("run.sh", &st), 0);
    CHECK(st.st_mode & 0100);                          // exec bit restored
    CHECK_INT(lstat("ln", &st), 0);
    CHECK(S_ISLNK(st.st_mode));                        // symlink restored as a link
    char buf[64];
    ssize_t n = readlink("ln", buf, sizeof buf - 1);
    CHECK(n == 6 && memcmp(buf, "run.sh", 6) == 0);
    CHECK_INT(workdir_switch(&s1, &s2, 0), 0);        // directory -> file
    CHECK(has_content("x", "now a file\n"));
    CHECK(!exists("ln"));
    CHECK_INT(lstat("run.sh", &st), 0);
    CHECK(!(st.st_mode & 0100));
    index_free(&s1); index_free(&s2);
}

static void test_untracked_survive_directory_removal(void) {
    quiet_reset();
    mkdir("d", 0755);
    t_write("d/tracked.txt", "t\n");
    Index s1, s2, empty;
    const char *p1[] = { "d/tracked.txt" };
    commit_paths(p1, 1, "one", &s1);
    unlink("d/tracked.txt");
    const char *p2[] = { "d/tracked.txt" };
    commit_paths(p2, 1, "two", &s2);
    t_write("d/untracked.txt", "u\n");
    index_init(&empty);
    CHECK_INT(workdir_switch(&s1, &s2, 0), 0);
    CHECK(has_content("d/untracked.txt", "u\n"));      // never deleted
    index_free(&s1); index_free(&s2); index_free(&empty);
}

int main(void) {
    t_sandbox();
    setenv("MINIGIT_AUTHOR", "T <t@x>", 1);
    test_basic_switch();
    test_refusals();
    test_modes_links_and_dirs();
    test_untracked_survive_directory_removal();
    return t_report("test_switch");
}

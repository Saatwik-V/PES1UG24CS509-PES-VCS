// test_workdir.c - scanning the working tree, comparing it with the index, status.
#include "testlib.h"
#include "commit.h"
#include "ignore.h"
#include "index.h"
#include "object.h"
#include "repo.h"
#include "tree.h"
#include "util.h"
#include "workdir.h"
#include <utime.h>

static int has(const PathList *l, const char *p) {
    for (int i = 0; i < l->count; i++) if (strcmp(l->paths[i], p) == 0) return 1;
    return 0;
}

static void test_scan(void) {
    mkdir("src", 0755);
    mkdir("src/deep", 0755);
    mkdir("build", 0755);
    mkdir("empty", 0755);
    t_write("a.txt", "a");
    t_write("src/b.c", "b");
    t_write("src/deep/c.c", "c");
    t_write("build/out.o", "o");
    t_write("notes.org", "n");              // the old status hid every name containing ".o"
    t_write("pic.of", "p");
    t_symlink("src", "linkdir");              // a symlink to a directory must NOT be followed
    t_symlink("a.txt", "linkfile");
    t_write(IGNORE_FILE, "build/\n*.tmp\n");
    t_write("junk.tmp", "j");

    IgnoreList ign;
    ignore_load(&ign);
    PathList l;
    CHECK_INT(workdir_scan(&ign, &l), 0);
    CHECK(has(&l, "a.txt"));
    CHECK(has(&l, "src/b.c"));
    CHECK(has(&l, "src/deep/c.c"));
    CHECK(has(&l, "notes.org"));            // regression: the old substring filter dropped these
    CHECK(has(&l, "pic.of"));
    CHECK(has(&l, "linkfile"));             // symlinks are listed as files...
    CHECK(has(&l, "linkdir"));              // ... including links to directories, which are not descended into
    CHECK(!has(&l, "linkdir/b.c"));
    CHECK(!has(&l, "build/out.o"));         // ignored directory
    CHECK(!has(&l, "junk.tmp"));            // ignored pattern
    CHECK(!has(&l, ".minigit/HEAD"));       // the repository itself is never listed
    CHECK(has(&l, IGNORE_FILE));
    for (int i = 0; i + 1 < l.count; i++) CHECK(strcmp(l.paths[i], l.paths[i + 1]) < 0);   // sorted
    pathlist_free(&l);

    PathList sub;
    CHECK_INT(workdir_scan_dir(&ign, "src", &sub), 0);
    CHECK_INT(sub.count, 2);
    pathlist_free(&sub);
    ignore_free(&ign);
}

static void test_state(void) {
    Index ix;
    index_init(&ix);
    t_write("f.txt", "12345");
    CHECK_INT(index_stage_path(&ix, "f.txt"), 0);
    IndexEntry *e = index_find(&ix, "f.txt");
    CHECK_INT(workdir_state(e), WD_CLEAN);

    // same size, same mtime, different content: must still be detected
    struct stat st;
    stat("f.txt", &st);
    t_write("f.txt", "54321");
    struct utimbuf ut = { st.st_atime, st.st_mtime };
    utime("f.txt", &ut);
    CHECK_INT(workdir_state(e), WD_CHANGED);

    t_write("f.txt", "12345");
    utime("f.txt", &ut);
    CHECK_INT(workdir_state(e), WD_CLEAN);
    t_write("f.txt", "123456");              // different size
    CHECK_INT(workdir_state(e), WD_CHANGED);
    t_write("f.txt", "12345");
    chmod("f.txt", 0755);                    // only the executable bit changed
    CHECK_INT(workdir_state(e), WD_CHANGED);
    chmod("f.txt", 0644);
    CHECK_INT(workdir_state(e), WD_CLEAN);
    unlink("f.txt");
    CHECK_INT(workdir_state(e), WD_MISSING);
    mkdir("f.txt", 0755);                    // a directory where a file was tracked: the file is gone
    CHECK_INT(workdir_state(e), WD_MISSING);
    rmdir("f.txt");
    t_symlink("elsewhere", "f.txt");           // a symlink where a file was tracked
    CHECK_INT(workdir_state(e), WD_CHANGED);
    unlink("f.txt");
    index_free(&ix);
}

static void test_status(void) {
    // HEAD has: keep, change, gone.  Then: stage new, modify change in the index, delete gone from disk,
    // and leave an untracked file.
    Index ix;
    index_init(&ix);
    t_write("keep", "k"); t_write("change", "c1"); t_write("gone", "g");
    index_stage_path(&ix, "keep"); index_stage_path(&ix, "change"); index_stage_path(&ix, "gone");
    ObjectID tree;
    tree_from_index(&ix, &tree);
    Index head;
    tree_flatten(&tree, &head);

    t_write("change", "c2");                 // modified, staged
    index_stage_path(&ix, "change");
    t_write("fresh", "f");                   // new, staged
    index_stage_path(&ix, "fresh");
    unlink("gone");                          // deleted on disk, still in index
    t_write("change", "c3");                 // modified again after staging
    t_write("stranger", "s");                // untracked
    chmod("stranger", 0644);

    IgnoreList ign;
    ignore_init(&ign);
    Status st;
    CHECK_INT(status_compute(&head, &ix, &ign, &st), 0);
    // staged: HEAD vs index  -> A fresh, M change
    CHECK_INT(st.nstaged, 2);
    CHECK_STR(st.staged[0].path, "change");   CHECK_INT(st.staged[0].code, 'M');
    CHECK_STR(st.staged[1].path, "fresh");    CHECK_INT(st.staged[1].code, 'A');
    // unstaged: index vs disk -> M change (again), D gone
    CHECK_INT(st.nunstaged, 2);
    CHECK_STR(st.unstaged[0].path, "change"); CHECK_INT(st.unstaged[0].code, 'M');
    CHECK_STR(st.unstaged[1].path, "gone");   CHECK_INT(st.unstaged[1].code, 'D');
    // untracked
    CHECK(has(&st.untracked, "stranger"));
    CHECK(!has(&st.untracked, "keep"));
    status_free(&st);

    // a deletion that is staged shows up as 'D' in the staged section
    index_remove(&ix, "gone");
    CHECK_INT(status_compute(&head, &ix, &ign, &st), 0);
    int saw_staged_delete = 0;
    for (int i = 0; i < st.nstaged; i++) if (strcmp(st.staged[i].path, "gone") == 0 && st.staged[i].code == 'D') saw_staged_delete = 1;
    CHECK(saw_staged_delete);
    status_free(&st);
    ignore_free(&ign);
    index_free(&ix);
    index_free(&head);
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_scan();
    test_state();
    test_status();
    return t_report("test_workdir");
}

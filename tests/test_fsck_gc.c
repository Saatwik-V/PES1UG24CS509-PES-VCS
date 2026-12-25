// test_fsck_gc.c - fsck (integrity) and gc (mark and sweep), at library level.
#include "testlib.h"
#include "commit.h"
#include "fsck.h"
#include "gc.h"
#include "index.h"
#include "object.h"
#include "reach.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"

static void reset_repo(void) {
    if (system("rm -rf * .minigit") != 0) { /* ignore */ }
    repo_create();
}

static ObjectID commit_file(const char *path, const char *content, const char *msg) {
    t_write(path, content);
    Index ix;
    index_load(&ix);
    index_stage_path(&ix, path);
    index_save(&ix);
    ObjectID id;
    commit_create(&ix, msg, NULL, &id);
    index_free(&ix);
    return id;
}

static int fsck_quiet(FsckReport *rep) {
    FILE *null = fopen("/dev/null", "w");
    int rc = fsck_run(null, rep);
    fclose(null);
    return rc;
}

static int count_cb(const ObjectID *id, void *ctx) { (void)id; (*(int *)ctx)++; return 0; }
static int count_objects(void) { int n = 0; object_foreach(count_cb, &n); return n; }

static void flip_byte(const ObjectID *id) {
    char path[256];
    object_path(id, path, sizeof path);
    chmod(path, 0644);
    FILE *f = fopen(path, "r+b");
    fseek(f, -1, SEEK_END);
    int c = fgetc(f);
    fseek(f, -1, SEEK_END);
    fputc(c ^ 1, f);
    fclose(f);
}

static void test_fsck(void) {
    reset_repo();
    FsckReport rep;
    CHECK_INT(fsck_quiet(&rep), 0);                    // empty repository is healthy
    commit_file("a.txt", "A\n", "one");
    ObjectID c2 = commit_file("b.txt", "B\n", "two");
    CHECK_INT(fsck_quiet(&rep), 0);
    CHECK_INT(rep.errors, 0);
    CHECK_INT(rep.dangling, 0);
    CHECK_INT(rep.objects, count_objects());
    CHECK(rep.objects >= 6);

    // dangling: an unreferenced blob is reported, but is not an error
    ObjectID loose;
    object_write(OBJ_BLOB, "nobody points here\n", 19, &loose);
    CHECK_INT(fsck_quiet(&rep), 0);
    CHECK_INT(rep.dangling, 1);

    // corrupt a blob that the HEAD tree refers to
    Commit c;
    commit_read(&c2, &c);
    Index flat;
    tree_flatten(&c.tree, &flat);
    ObjectID blob_b = index_find(&flat, "b.txt")->hash;
    ObjectID blob_a = index_find(&flat, "a.txt")->hash;
    flip_byte(&blob_b);
    CHECK_INT(fsck_quiet(&rep), 1);
    CHECK(rep.errors >= 1);
    // restore it, then remove one entirely: "missing" is also an error
    char path[256];
    object_path(&blob_b, path, sizeof path);
    chmod(path, 0644);
    unlink(path);
    object_write(OBJ_BLOB, "B\n", 2, &blob_b);
    CHECK_INT(fsck_quiet(&rep), 0);
    object_delete(&blob_a);
    CHECK_INT(fsck_quiet(&rep), 1);
    object_write(OBJ_BLOB, "A\n", 2, &blob_a);
    CHECK_INT(fsck_quiet(&rep), 0);

    // a ref pointing at a blob instead of a commit
    ref_write("refs/heads/bad", &blob_a);
    CHECK_INT(fsck_quiet(&rep), 1);
    ref_delete("refs/heads/bad");
    // a ref pointing at an object that does not exist
    ObjectID ghost;
    memset(ghost.hash, 0x77, HASH_SIZE);
    ref_write("refs/tags/ghost", &ghost);
    CHECK_INT(fsck_quiet(&rep), 1);
    ref_delete("refs/tags/ghost");
    CHECK_INT(fsck_quiet(&rep), 0);
    // a tree entry whose mode says "tree" but which points at a blob
    Tree t;
    tree_init(&t);
    tree_add(&t, MODE_DIR, &blob_a, "liar");
    void *d; size_t l;
    tree_serialize(&t, &d, &l);
    ObjectID badtree;
    object_write(OBJ_TREE, d, l, &badtree);
    free(d);
    tree_free(&t);
    CHECK_INT(fsck_quiet(&rep), 1);                    // fsck checks every object, reachable or not: "tree entry says tree, object is a blob"
    ref_write("refs/tags/badtree", &badtree);          // and now a ref points at a non-commit as well
    CHECK_INT(fsck_quiet(&rep), 1);
    CHECK(rep.errors >= 2);
    ref_delete("refs/tags/badtree");
    object_delete(&badtree);
    CHECK_INT(fsck_quiet(&rep), 0);
    index_free(&flat);
    commit_free(&c);
}

static void test_gc(void) {
    reset_repo();
    ObjectID c1 = commit_file("a.txt", "A\n", "one");
    commit_file("b.txt", "B\n", "two");
    // garbage: loose blob, plus a whole abandoned commit chain on a deleted branch
    ObjectID junk1, junk2;
    object_write(OBJ_BLOB, "junk one\n", 9, &junk1);
    object_write(OBJ_BLOB, "junk two\n", 9, &junk2);
    ref_write("refs/heads/doomed", &c1);
    head_set_branch("doomed");
    ObjectID d1 = commit_file("doomed.txt", "only on doomed\n", "doomed work");
    head_set_branch("main");
    // restore the working tree state the index would have on main (index holds doomed.txt): reset index
    Index ix;
    index_init(&ix);
    Commit mc;
    ObjectID mainid;
    ref_read("refs/heads/main", &mainid);
    commit_read(&mainid, &mc);
    Index flat;
    tree_flatten(&mc.tree, &flat);
    index_save(&flat);
    index_free(&flat);
    commit_free(&mc);
    index_free(&ix);
    ref_delete("refs/heads/doomed");

    int before = count_objects();
    GcReport rep;
    FILE *null = fopen("/dev/null", "w");
    // dry run: reports but deletes nothing
    CHECK_INT(gc_run(1, null, &rep), 0);
    CHECK_INT(count_objects(), before);
    int would = rep.removed;
    CHECK(would >= 4);                                 // junk1, junk2, the doomed commit, its tree and blob
    CHECK(object_exists(&junk1));
    // real run
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK_INT(rep.removed, would);
    CHECK_INT(count_objects(), before - would);
    CHECK(!object_exists(&junk1));
    CHECK(!object_exists(&junk2));
    CHECK(!object_exists(&d1));
    CHECK(object_exists(&c1));                         // reachable from main
    FsckReport fr;
    CHECK_INT(fsck_quiet(&fr), 0);                     // repository still healthy
    CHECK_INT(fr.dangling, 0);
    // idempotent
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK_INT(rep.removed, 0);

    // objects named only by the index (staged, not committed) are kept
    t_write("staged.txt", "staged only\n");
    index_load(&ix);
    index_stage_path(&ix, "staged.txt");
    index_save(&ix);
    ObjectID staged = index_find(&ix, "staged.txt")->hash;
    index_free(&ix);
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK(object_exists(&staged));

    // tags and detached HEAD are roots
    ObjectID tagged = commit_file("t.txt", "tagged\n", "tagged commit");
    ref_write("refs/tags/keep", &tagged);
    ObjectID mainold;
    ref_read("refs/heads/main", &mainold);
    ref_write("refs/heads/main", &c1);                 // move main back: `tagged` and its parent only reachable via the tag
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK(object_exists(&tagged));
    ref_delete("refs/tags/keep");
    head_set_detached(&tagged);                        // ... or via a detached HEAD
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK(object_exists(&tagged));
    head_set_branch("main");
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK(!object_exists(&tagged));                    // finally unreachable

    // leftover temp files from a crashed writer are cleaned up
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s/ab", OBJECTS_DIR);
    mkdir(tmp, 0755);
    snprintf(tmp, sizeof tmp, "%s/ab/tmp_obj_XXXXXX", OBJECTS_DIR);
    t_write(tmp, "partial");
    CHECK_INT(gc_run(0, null, &rep), 0);
    CHECK_INT(rep.temp_files, 1);
    CHECK(!path_exists_nofollow(tmp));
    (void)mainold;

    // SAFETY: if the mark phase cannot read a reachable object, gc must delete NOTHING
    object_write(OBJ_BLOB, "innocent garbage\n", 17, &junk1);
    Commit hc;
    ObjectID head;
    head_read(&head);
    commit_read(&head, &hc);
    object_delete(&hc.tree);                           // break the repository: HEAD's tree is gone
    commit_free(&hc);
    int objs = count_objects();
    CHECK_INT(gc_run(0, null, &rep), -1);
    CHECK_INT(count_objects(), objs);                  // nothing was deleted
    CHECK(object_exists(&junk1));
    fclose(null);
}

int main(void) {
    t_sandbox();
    setenv("MINIGIT_AUTHOR", "T <t@x>", 1);
    setenv("MINIGIT_DATE", "1700000000", 1);
    test_fsck();
    test_gc();
    return t_report("test_fsck_gc");
}

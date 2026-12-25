// test_tree.c - tree objects: format, Git ordering, strict parsing, building from an index.
#include "testlib.h"
#include "object.h"
#include "repo.h"
#include "tree.h"
#include "util.h"

static ObjectID fake(uint8_t b) {
    ObjectID id;
    memset(id.hash, b, HASH_SIZE);
    return id;
}

static void test_roundtrip_and_order(void) {
    Tree t;
    tree_init(&t);
    ObjectID a = fake(0xAA), b = fake(0xBB), c = fake(0xCC);
    tree_add(&t, MODE_FILE, &a, "README.md");
    tree_add(&t, MODE_DIR, &b, "src");
    tree_add(&t, MODE_EXEC, &c, "build.sh");
    void *data;
    size_t len;
    CHECK_INT(tree_serialize(&t, &data, &len), 0);
    // "100644 README.md\0" (17) + 32, "100755 build.sh\0" (16) + 32, "40000 src\0" (10) + 32
    CHECK_INT(len, 17 + 32 + 16 + 32 + 10 + 32);
    CHECK(memcmp(data, "100644 README.md", 16) == 0);       // uppercase sorts before lowercase
    Tree p;
    CHECK_INT(tree_parse(data, len, &p), 0);
    CHECK_INT(p.count, 3);
    CHECK_STR(p.entries[0].name, "README.md");
    CHECK_STR(p.entries[1].name, "build.sh");
    CHECK_STR(p.entries[2].name, "src");
    CHECK_INT(p.entries[0].mode, MODE_FILE);
    CHECK_INT(p.entries[1].mode, MODE_EXEC);
    CHECK_INT(p.entries[2].mode, MODE_DIR);
    CHECK(memcmp(p.entries[2].hash.hash, b.hash, HASH_SIZE) == 0);
    tree_free(&p);
    // directories are written as "40000", exactly like Git
    CHECK(memcmp((char *)data + 17 + 32 + 16 + 32, "40000 src", 9) == 0);
    free(data);
    tree_free(&t);
}

static void test_determinism_and_git_order(void) {
    // Git compares a directory name as if it ended in '/'. So the file "a.txt"
    // sorts BEFORE the directory "a" ('.' < '/'), but "a0" sorts after it.
    const char *names[] = { "a0", "a", "a.txt", "a-b", "b" };
    uint32_t modes[]    = { MODE_FILE, MODE_DIR, MODE_FILE, MODE_FILE, MODE_FILE };
    Tree t1, t2;
    tree_init(&t1); tree_init(&t2);
    for (int i = 0; i < 5; i++) tree_add(&t1, modes[i], &(ObjectID){{(uint8_t)i}}, names[i]);
    for (int i = 4; i >= 0; i--) tree_add(&t2, modes[i], &(ObjectID){{(uint8_t)i}}, names[i]);
    void *d1, *d2;
    size_t l1, l2;
    CHECK_INT(tree_serialize(&t1, &d1, &l1), 0);
    CHECK_INT(tree_serialize(&t2, &d2, &l2), 0);
    CHECK_INT(l1, l2);
    CHECK(memcmp(d1, d2, l1) == 0);
    Tree p;
    CHECK_INT(tree_parse(d1, l1, &p), 0);
    CHECK_STR(p.entries[0].name, "a-b");
    CHECK_STR(p.entries[1].name, "a.txt");
    CHECK_STR(p.entries[2].name, "a");        // the directory
    CHECK_STR(p.entries[3].name, "a0");
    CHECK_STR(p.entries[4].name, "b");
    tree_free(&p);
    free(d1); free(d2);
    tree_free(&t1); tree_free(&t2);
}

static void put_entry(Buf *b, const char *mode, const char *name, uint8_t fill) {
    buf_printf(b, "%s %s", mode, name);
    buf_putc(b, '\0');
    uint8_t h[HASH_SIZE];
    memset(h, fill, sizeof h);
    buf_append(b, h, sizeof h);
}

static int parse_buf(Buf *b) {
    Tree t;
    int rc = tree_parse(b->data ? b->data : "", b->len, &t);
    if (rc == 0) tree_free(&t);
    buf_free(b);
    return rc;
}

static void test_rejects_malformed(void) {
    Buf b;
    buf_init(&b); put_entry(&b, "100644", "ok", 1);
    CHECK_INT(parse_buf(&b), 0);
    buf_init(&b); put_entry(&b, "100666", "x", 1);   CHECK_INT(parse_buf(&b), -1);   // unsupported mode
    buf_init(&b); put_entry(&b, "10064x", "x", 1);   CHECK_INT(parse_buf(&b), -1);   // non-octal
    buf_init(&b); put_entry(&b, "", "x", 1);         CHECK_INT(parse_buf(&b), -1);   // empty mode (" x")
    buf_init(&b); put_entry(&b, "1006440", "x", 1);  CHECK_INT(parse_buf(&b), -1);   // mode too long
    buf_init(&b); put_entry(&b, "100644", "", 1);    CHECK_INT(parse_buf(&b), -1);   // empty name
    buf_init(&b); put_entry(&b, "100644", "a/b", 1); CHECK_INT(parse_buf(&b), -1);   // slash in name
    buf_init(&b); put_entry(&b, "100644", ".", 1);   CHECK_INT(parse_buf(&b), -1);
    buf_init(&b); put_entry(&b, "100644", "..", 1);  CHECK_INT(parse_buf(&b), -1);
    buf_init(&b); put_entry(&b, "100644", ".minigit", 1); CHECK_INT(parse_buf(&b), -1);
    // duplicate names, and unsorted entries
    buf_init(&b); put_entry(&b, "100644", "a", 1); put_entry(&b, "100644", "a", 2); CHECK_INT(parse_buf(&b), -1);
    buf_init(&b); put_entry(&b, "100644", "a", 1); put_entry(&b, "40000", "a", 2);  CHECK_INT(parse_buf(&b), -1);   // file + dir, same name
    buf_init(&b); put_entry(&b, "100644", "b", 1); put_entry(&b, "100644", "a", 2); CHECK_INT(parse_buf(&b), -1);
    // truncated: every prefix of a valid 2-entry tree that is not on an entry boundary must fail
    Buf full;
    buf_init(&full);
    put_entry(&full, "100644", "a", 1);
    put_entry(&full, "100755", "bb", 2);
    int boundary1 = 7 + 2 + 32 - 1;     // "100644 a\0" + hash
    (void)boundary1;
    for (size_t cut = 1; cut < full.len; cut++) {
        Tree t;
        int rc = tree_parse(full.data, cut, &t);
        if (rc == 0) {
            // only the cut exactly after the first entry is a valid tree
            CHECK_INT(t.count, 1);
            CHECK_INT(cut, 9 + 32);
            tree_free(&t);
        }
    }
    buf_free(&full);
    // serialisation refuses invalid entries too
    Tree t;
    tree_init(&t);
    tree_add(&t, MODE_FILE, &(ObjectID){{1}}, "bad/name");
    void *d; size_t l;
    CHECK_INT(tree_serialize(&t, &d, &l), -1);
    tree_free(&t);
    tree_init(&t);
    tree_add(&t, 0100666, &(ObjectID){{1}}, "x");
    CHECK_INT(tree_serialize(&t, &d, &l), -1);
    tree_free(&t);
    // empty tree is valid
    tree_init(&t);
    CHECK_INT(tree_serialize(&t, &d, &l), 0);
    CHECK_INT(l, 0);
    free(d);
    Tree e;
    CHECK_INT(tree_parse("", 0, &e), 0);
    CHECK_INT(e.count, 0);
}

static void add_index(Index *ix, const char *path, uint32_t mode, const char *content) {
    IndexEntry e;
    memset(&e, 0, sizeof e);
    e.mode = mode;
    object_write(OBJ_BLOB, content, strlen(content), &e.hash);
    e.path = (char *)path;
    index_set(ix, &e);
}

static void test_from_index_and_flatten(void) {
    Index ix;
    index_init(&ix);
    add_index(&ix, "README.md", MODE_FILE, "readme");
    add_index(&ix, "src/main.c", MODE_FILE, "int main;");
    add_index(&ix, "src/util/str.c", MODE_FILE, "str");
    add_index(&ix, "src/util/run.sh", MODE_EXEC, "#!/bin/sh");
    add_index(&ix, "a.txt", MODE_FILE, "a");
    add_index(&ix, "a/b", MODE_FILE, "b");           // "a" the directory next to "a.txt" the file
    add_index(&ix, "a0", MODE_FILE, "a0");
    add_index(&ix, "link", MODE_SYMLINK, "README.md");
    ObjectID root;
    CHECK_INT(tree_from_index(&ix, &root), 0);
    Index flat;
    CHECK_INT(tree_flatten(&root, &flat), 0);
    CHECK_INT(flat.count, ix.count);
    int same = flat.count == ix.count;
    for (int i = 0; same && i < ix.count; i++)
        same = strcmp(flat.entries[i].path, ix.entries[i].path) == 0 &&
               flat.entries[i].mode == ix.entries[i].mode &&
               id_equal(&flat.entries[i].hash, &ix.entries[i].hash);
    CHECK(same);
    // rebuilding from the flattened tree gives the identical root id
    ObjectID root2;
    CHECK_INT(tree_from_index(&flat, &root2), 0);
    CHECK(id_equal(&root, &root2));
    index_free(&flat);
    // insertion order must not matter
    Index ix2;
    index_init(&ix2);
    for (int i = ix.count - 1; i >= 0; i--) {
        IndexEntry e = ix.entries[i];
        index_set(&ix2, &e);
    }
    ObjectID root3;
    CHECK_INT(tree_from_index(&ix2, &root3), 0);
    CHECK(id_equal(&root, &root3));
    index_free(&ix2);
    index_free(&ix);

    // empty index -> the empty tree (Git's well-known empty tree, in SHA-256)
    Index empty;
    index_init(&empty);
    ObjectID e;
    CHECK_INT(tree_from_index(&empty, &e), 0);
    char hex[65];
    hash_to_hex(&e, hex);
    CHECK_STR(hex, "6ef19b41225c5369f1c104d45d8d85efa9b057b53b14b4b9b939dd74decc5321");
}

// Regression test for the original buffer overflow: more than 1024 entries in a
// single directory used to crash `commit`.
static void test_many_entries(void) {
    Index ix;
    index_init(&ix);
    for (int i = 0; i < 3000; i++) {
        char path[64], content[32];
        snprintf(path, sizeof path, "big/f%05d.txt", i);
        snprintf(content, sizeof content, "%d", i);
        add_index(&ix, path, MODE_FILE, content);
    }
    ObjectID root;
    CHECK_INT(tree_from_index(&ix, &root), 0);
    Index flat;
    CHECK_INT(tree_flatten(&root, &flat), 0);
    CHECK_INT(flat.count, 3000);
    index_free(&flat);
    index_free(&ix);
    // deep nesting (200 levels) also works
    index_init(&ix);
    Buf p;
    buf_init(&p);
    for (int i = 0; i < 200; i++) buf_puts(&p, "d/");
    buf_puts(&p, "leaf");
    add_index(&ix, p.data, MODE_FILE, "deep");
    CHECK_INT(tree_from_index(&ix, &root), 0);
    CHECK_INT(tree_flatten(&root, &flat), 0);
    CHECK_INT(flat.count, 1);
    index_free(&flat);
    index_free(&ix);
    buf_free(&p);
}

// found by tests/test_fuzz.c: "040000" parsed fine but serialised as "40000", so one
// logical tree could have two different byte strings (and hashes). Git rejects it too.
static void test_noncanonical_mode(void) {
    uint8_t buf[16 + HASH_SIZE];
    memcpy(buf, "040000 d", 8);
    buf[8] = '\0';
    memset(buf + 9, 0x11, HASH_SIZE);
    Tree t;
    CHECK(tree_parse(buf, 9 + HASH_SIZE, &t) != 0);
    memcpy(buf, "40000 d", 7);
    buf[7] = '\0';
    memset(buf + 8, 0x11, HASH_SIZE);
    CHECK_INT(tree_parse(buf, 8 + HASH_SIZE, &t), 0);
    tree_free(&t);
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_roundtrip_and_order();
    test_determinism_and_git_order();
    test_rejects_malformed();
    test_from_index_and_flatten();
    test_many_entries();
    test_noncanonical_mode();
    return t_report("test_tree");
}

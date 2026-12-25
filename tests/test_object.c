// test_object.c - the content-addressable object store.
#include "testlib.h"
#include "object.h"
#include "repo.h"
#include "sha256.h"
#include <sys/stat.h>

static void corrupt_byte(const ObjectID *id, long offset) {
    char path[256];
    object_path(id, path, sizeof path);
    chmod(path, 0644);
    FILE *f = fopen(path, "r+b");
    fseek(f, offset, SEEK_SET);
    int c = fgetc(f);
    fseek(f, offset, SEEK_SET);
    fputc(c ^ 0x55, f);
    fclose(f);
}

static void write_raw(const ObjectID *id, const void *data, size_t len) {
    char path[256], shard[256];
    object_path(id, path, sizeof path);
    snprintf(shard, sizeof shard, "%.*s", (int)(strlen(path) - 63), path);   // strip "/<62 hex>"
    mkdir(shard, 0755);
    FILE *f = fopen(path, "wb");
    fwrite(data, 1, len, f);
    fclose(f);
}

static void test_hex(void) {
    ObjectID id;
    char hex[65];
    const char *good = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    CHECK_INT(hex_to_hash(good, &id), 0);
    hash_to_hex(&id, hex);
    CHECK_STR(hex, good);
    CHECK_INT(id.hash[31], 0x1f);
    // uppercase digits are accepted and normalised
    CHECK_INT(hex_to_hash("ABCDEF0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789", &id), 0);
    // strictness: the old sscanf-based parser accepted several of these
    CHECK_INT(hex_to_hash("", &id), -1);
    CHECK_INT(hex_to_hash("00", &id), -1);
    CHECK_INT(hex_to_hash("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f0", &id), -1);   // 65 chars
    CHECK_INT(hex_to_hash(" 00102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", &id), -1);   // leading blank
    CHECK_INT(hex_to_hash("0x0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", &id), -1);  // 0x prefix (62 chars)
    CHECK_INT(hex_to_hash("-001020304050607 8090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", &id), -1);
    CHECK_INT(hex_to_hash("g00102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", &id), -1);   // non-hex
    CHECK_INT(id_is_zero(&id), 0);
    ObjectID z = {{0}};
    CHECK_INT(id_is_zero(&z), 1);
}

static void test_known_ids(void) {
    // These are what `git hash-object` produces in a SHA-256 repository.
    ObjectID id;
    char hex[65];
    object_compute_id(OBJ_BLOB, "", 0, &id);
    hash_to_hex(&id, hex);
    CHECK_STR(hex, "473a0f4c3be8a93681a267e3b1e9a7dcda1185436fe141f7749120a303721813");
    object_compute_id(OBJ_BLOB, "hello\n", 6, &id);
    hash_to_hex(&id, hex);
    CHECK_STR(hex, "2cf8d83d9ee29543b34a87727421fdecb7e3f3a183d337639025de576db9ebb4");
}

static void test_roundtrip(void) {
    static const ObjectType types[3] = { OBJ_BLOB, OBJ_TREE, OBJ_COMMIT };
    for (int t = 0; t < 3; t++) {
        const char *content = "Hello, minigit!\n";
        ObjectID id;
        CHECK_INT(object_write(types[t], content, strlen(content), &id), 0);
        CHECK_INT(object_exists(&id), 1);
        ObjectType ty;
        void *data;
        size_t len;
        CHECK_INT(object_read(&id, &ty, &data, &len), 0);
        CHECK_INT(ty, types[t]);
        CHECK_INT(len, strlen(content));
        CHECK(memcmp(data, content, len) == 0);
        CHECK_INT(((char *)data)[len], 0);      // NUL-terminated for safe string use
        free(data);
        // the same bytes as a different type are a different object
        ObjectID other;
        object_compute_id(types[(t + 1) % 3], content, strlen(content), &other);
        CHECK(!id_equal(&id, &other));
    }
    // empty payload
    ObjectID id;
    void *data;
    size_t len;
    ObjectType ty;
    CHECK_INT(object_write(OBJ_BLOB, "", 0, &id), 0);
    CHECK_INT(object_read(&id, &ty, &data, &len), 0);
    CHECK_INT(len, 0);
    free(data);
    // binary data with NUL bytes, 200 KB
    size_t big = 200 * 1024;
    unsigned char *b = malloc(big);
    for (size_t i = 0; i < big; i++) b[i] = (unsigned char)((i * 2654435761u) >> 13);
    CHECK_INT(object_write(OBJ_BLOB, b, big, &id), 0);
    CHECK_INT(object_read(&id, &ty, &data, &len), 0);
    CHECK_INT(len, big);
    CHECK(memcmp(data, b, big) == 0);
    free(data);
    free(b);
}

static void test_dedup_and_mode(void) {
    ObjectID a, b;
    CHECK_INT(object_write(OBJ_BLOB, "dup", 3, &a), 0);
    CHECK_INT(object_write(OBJ_BLOB, "dup", 3, &b), 0);
    CHECK(id_equal(&a, &b));
    char path[256];
    object_path(&a, path, sizeof path);
    struct stat st;
    CHECK_INT(stat(path, &st), 0);
    CHECK_INT(st.st_mode & 0777, 0444);                 // objects are immutable: read-only
    // no temp files left behind in the shard directory
    char cmd[400];
    snprintf(cmd, sizeof cmd, "ls %s/*/tmp_obj_* >/dev/null 2>&1", OBJECTS_DIR);
    CHECK(system(cmd) != 0);
}

static void test_integrity(void) {
    ObjectID id;
    ObjectType ty;
    void *data;
    size_t len;
    CHECK_INT(object_write(OBJ_BLOB, "Test integrity\n", 15, &id), 0);
    corrupt_byte(&id, 20);                               // flip a payload byte
    CHECK_INT(object_read(&id, &ty, &data, &len), -1);

    // header tampering with a *valid* hash for the tampered bytes: the file is
    // stored under a name that matches its content, but the content is invalid.
    struct { const char *label; const char *bytes; size_t n; } bad[] = {
        { "no NUL",           "blob 3abc",            9 },
        { "unknown type",     "blobb 3\0abc",        11 },
        { "size too big",     "blob 9\0abc",         10 },
        { "size too small",   "blob 1\0abc",         10 },
        { "negative size",    "blob -3\0abc",        11 },
        { "non-digit size",   "blob 3x\0abc",        11 },
        { "empty size",       "blob \0abc",           9 },
        { "empty type",       " 3\0abc",              6 },
        { "no space",         "blob\0abc",            8 },
        { "empty file",       "",                     0 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        ObjectID bid;
        uint8_t raw[HASH_SIZE];
        sha256_hash(bad[i].bytes, bad[i].n, raw);
        memcpy(bid.hash, raw, HASH_SIZE);
        write_raw(&bid, bad[i].bytes, bad[i].n);
        t_checks++;
        if (object_read(&bid, &ty, &data, &len) != -1) {
            t_failed++;
            fprintf(t_err ? t_err : stderr, "  FAIL %s:%d: malformed object accepted: %s\n", __FILE__, __LINE__, bad[i].label);
        }
    }
    // missing object
    ObjectID missing;
    memset(missing.hash, 0xEE, HASH_SIZE);
    CHECK_INT(object_read(&missing, &ty, &data, &len), -1);
    CHECK_INT(object_exists(&missing), 0);
    // typed read refuses the wrong type
    CHECK_INT(object_write(OBJ_BLOB, "x", 1, &id), 0);
    CHECK_INT(object_read_typed(&id, OBJ_TREE, &data, &len), -1);
    CHECK_INT(object_read_typed(&id, OBJ_BLOB, &data, &len), 0);
    free(data);
}

static int count_cb(const ObjectID *id, void *ctx) { (void)id; (*(int *)ctx)++; return 0; }

static void test_enumerate(void) {
    int before = 0;
    CHECK_INT(object_foreach(count_cb, &before), 0);
    ObjectID ids[30];
    for (int i = 0; i < 30; i++) {
        char s[32];
        int n = snprintf(s, sizeof s, "object number %d", i);
        object_write(OBJ_BLOB, s, (size_t)n, &ids[i]);
    }
    int count = 0;
    CHECK_INT(object_foreach(count_cb, &count), 0);
    CHECK_INT(count - before, 30);
    // abbreviations
    char hex[65];
    hash_to_hex(&ids[7], hex);
    ObjectID found;
    hex[10] = '\0';
    CHECK_INT(object_resolve_prefix(hex, &found), 0);
    CHECK(id_equal(&found, &ids[7]));
    CHECK_INT(object_resolve_prefix("abc", &found), -1);         // too short
    CHECK_INT(object_resolve_prefix("zzzzzz", &found), -1);      // not hex
    CHECK_INT(object_delete(&ids[7]), 0);
    CHECK_INT(object_resolve_prefix(hex, &found), -1);
    // find an ambiguous prefix: two objects sharing the first hex digit
    int amb_checked = 0;
    for (int i = 0; i < 30 && !amb_checked; i++)
        for (int j = i + 1; j < 30 && !amb_checked; j++) {
            if (i == 7 || j == 7) continue;
            char a[65], b[65];
            hash_to_hex(&ids[i], a); hash_to_hex(&ids[j], b);
            if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]) {
                a[4] = '\0';
                CHECK_INT(object_resolve_prefix(a, &found), -2);
                amb_checked = 1;
            }
        }
    (void)amb_checked;      // 4-digit collisions among 30 objects are rare; fine if none exists
}

int main(void) {
    t_sandbox();
    if (repo_create() != 0) return 2;
    test_hex();
    test_known_ids();
    test_roundtrip();
    test_dedup_and_mode();
    test_integrity();
    test_enumerate();
    return t_report("test_object");
}

// test_ignore.c - .minigitignore pattern semantics.
#include "testlib.h"
#include "ignore.h"
#include "util.h"

static int ign(const IgnoreList *l, const char *path, int is_dir) { return ignore_match(l, path, is_dir); }

int main(void) {
    IgnoreList l;
    ignore_init(&l);
    ignore_parse(&l,
        "# comment\n"
        "\n"
        "*.o\n"
        "build/\n"
        "/rootonly.txt\n"
        "docs/*.tmp\n"
        "!keep.o\n"
        "trailing-space  \n"
        "*.log\r\n");
    CHECK(ign(&l, "a.o", 0));
    CHECK(ign(&l, "src/deep/a.o", 0));                 // a bare pattern matches at any depth
    CHECK(!ign(&l, "a.c", 0));
    CHECK(!ign(&l, "keep.o", 0));                      // negation re-includes
    CHECK(!ign(&l, "src/keep.o", 0));
    CHECK(ign(&l, "build", 1));                        // 'build/' matches directories
    CHECK(!ign(&l, "build", 0));                       // ... but not a file called build
    CHECK(ign(&l, "build/out.txt", 0));                // everything below an ignored directory
    CHECK(ign(&l, "x/build/out.txt", 0));
    CHECK(ign(&l, "rootonly.txt", 0));                 // anchored with a leading '/'
    CHECK(!ign(&l, "sub/rootonly.txt", 0));
    CHECK(ign(&l, "docs/a.tmp", 0));                   // pattern with '/' matches the whole path
    CHECK(!ign(&l, "other/docs/a.tmp", 0));
    CHECK(!ign(&l, "docs/sub/a.tmp", 0));              // '*' does not cross '/'
    CHECK(ign(&l, "trailing-space", 0));               // trailing blanks are stripped
    CHECK(ign(&l, "x.log", 0));                        // CRLF line endings tolerated
    CHECK(!ign(&l, "comment", 0));
    ignore_free(&l);

    // empty / missing file: nothing is ignored
    ignore_init(&l);
    ignore_parse(&l, "");
    CHECK(!ign(&l, "anything", 0));
    ignore_free(&l);

    // ignore_load on a missing file
    t_sandbox();
    CHECK_INT(ignore_load(&l), 0);
    CHECK_INT(l.count, 0);
    ignore_free(&l);
    t_write(IGNORE_FILE, "*.tmp\n");
    CHECK_INT(ignore_load(&l), 0);
    CHECK(ign(&l, "x.tmp", 0));
    ignore_free(&l);
    return t_report("test_ignore");
}

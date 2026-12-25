// cmd_maint.c - fsck, gc.
#include "commands.h"
#include "cmdutil.h"
#include "commit.h"
#include "fsck.h"
#include "gc.h"
#include "history.h"
#include "ignore.h"
#include "index.h"
#include "object.h"
#include "refs.h"
#include "repo.h"
#include "tree.h"
#include "util.h"
#include "workdir.h"
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ─── fsck / gc ───────────────────────────────────────────────────────────────

int cmd_fsck(int argc, char **argv) {
    (void)argv;
    if (argc != 0) return usage_error("fsck");
    FsckReport rep;
    return fsck_run(stdout, &rep);
}

int cmd_gc(int argc, char **argv) {
    int dry = 0;
    if (argc == 1 && strcmp(argv[0], "--dry-run") == 0) dry = 1;
    else if (argc != 0) return usage_error("gc [--dry-run]");
    if (repo_lock() != 0) return 1;
    GcReport rep;
    if (gc_run(dry, stdout, &rep) != 0) return 1;
    printf("%s %d unreachable object%s (%llu bytes); %d reachable object%s kept.\n", dry ? "Would remove" : "Removed",
           rep.removed, rep.removed == 1 ? "" : "s", (unsigned long long)rep.bytes_freed, rep.kept, rep.kept == 1 ? "" : "s");
    if (rep.temp_files) printf("%s %d leftover temporary file%s.\n", dry ? "Would clean" : "Cleaned", rep.temp_files, rep.temp_files == 1 ? "" : "s");
    return 0;
}

// main.c - command-line entry point: pick the command, set up the repository.
#include "commands.h"
#include "repo.h"
#include "util.h"
#include <string.h>

#define MINIGIT_VERSION "1.0.0"

typedef struct {
    const char *name;
    int (*fn)(int, char **);
    const char *usage;
    const char *help;
    int needs_repo;
} Command;

static const Command commands[] = {
    { "init",      cmd_init,      "init",                              "Create an empty repository here", 0 },
    { "add",       cmd_add,       "add <path>...",                     "Stage files (or whole directories)", 1 },
    { "status",    cmd_status,    "status [-s]",                       "Show staged, unstaged and untracked files", 1 },
    { "commit",    cmd_commit,    "commit -m <msg> [--allow-empty]",   "Record the staged snapshot", 1 },
    { "log",       cmd_log,       "log [--oneline] [--parents] [--all] [-n N] [<rev>]", "Show history", 1 },
    { "diff",      cmd_diff,      "diff [--cached] | diff <rev> <rev>", "Show changes as a unified diff", 1 }, /*M3*/
    { "branch",    cmd_branch,    "branch [-v] | branch <name> [<rev>] | branch -d|-D <name>", "List, create or delete branches", 1 }, /*M2*/
    { "checkout",  cmd_checkout,  "checkout [-b <new>] <branch|rev>",  "Switch branches or detach HEAD at a commit", 1 }, /*M2*/
    { "merge",     cmd_merge,     "merge <rev> | merge --abort",       "Join another history into the current branch", 1 }, /*M4*/
    { "tag",       cmd_tag,       "tag | tag <name> [<rev>] | tag -d <name>", "List, create or delete lightweight tags", 1 }, /*M2*/
    { "cat-file",  cmd_cat_file,  "cat-file -t|-s|-p <object>",        "Inspect an object (type, size, contents)", 1 },
    { "fsck",      cmd_fsck,      "fsck",                              "Verify every object and ref", 1 }, /*M5*/
    { "gc",        cmd_gc,        "gc [--dry-run]",                    "Delete unreachable objects", 1 }, /*M5*/
    { "ls-files",  cmd_ls_files,  "ls-files",                          "List files in the index", 1 },
    { "rev-parse", cmd_rev_parse, "rev-parse <rev>",                   "Print the full id a name resolves to", 1 },
};

static void usage(FILE *f) {
    fprintf(f, "usage: minigit <command> [<args>]\n\ncommands:\n");
    for (size_t i = 0; i < sizeof commands / sizeof *commands; i++)
        fprintf(f, "  %-10s %s\n", commands[i].name, commands[i].help);
    fprintf(f, "\nRun 'minigit help <command>' for the exact syntax.\n");
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(stderr); return 2; }
    const char *name = argv[1];
    if (strcmp(name, "--version") == 0 || strcmp(name, "version") == 0) {
        printf("minigit %s\n", MINIGIT_VERSION);
        return 0;
    }
    if (strcmp(name, "help") == 0 || strcmp(name, "--help") == 0 || strcmp(name, "-h") == 0) {
        if (argc >= 3) {
            for (size_t i = 0; i < sizeof commands / sizeof *commands; i++)
                if (strcmp(commands[i].name, argv[2]) == 0) {
                    printf("usage: minigit %s\n\n%s\n", commands[i].usage, commands[i].help);
                    return 0;
                }
            fprintf(stderr, "error: unknown command '%s'\n", argv[2]);
            return 2;
        }
        usage(stdout);
        return 0;
    }
    for (size_t i = 0; i < sizeof commands / sizeof *commands; i++) {
        if (strcmp(commands[i].name, name) != 0) continue;
        if (commands[i].needs_repo && repo_open() != 0) return 1;
        int rc = commands[i].fn(argc - 2, argv + 2);
        return rc < 0 ? 1 : rc;                         // library helpers return -1 on error
    }
    fprintf(stderr, "error: unknown command '%s'\n\n", name);
    usage(stderr);
    return 2;
}

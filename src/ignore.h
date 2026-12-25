// ignore.h - .minigitignore support.
//
// One file at the repository root. One pattern per line:
//   # comment          blank lines are skipped
//   *.o                a name pattern: matches in any directory
//   build/             trailing '/': matches directories only
//   /secret.txt        leading '/': anchored to the repository root
//   docs/*.tmp         a pattern containing '/' is matched against the whole path
//   !keep.o            '!' negates (re-includes); the LAST matching line wins
// Not supported: '**', character-class escapes, per-directory ignore files.
// Ignoring only affects *untracked* files; files already tracked stay tracked.
#ifndef MG_IGNORE_H
#define MG_IGNORE_H

typedef struct {
    char **pat;      // pattern text (without leading '/', '!' or trailing '/')
    unsigned char *flags;
    int count;
} IgnoreList;

void ignore_init(IgnoreList *l);
void ignore_free(IgnoreList *l);
// Read .minigitignore from the current (root) directory. Missing file = no rules.
int  ignore_load(IgnoreList *l);
// Parse from memory (for tests).
void ignore_parse(IgnoreList *l, const char *text);
// Is this repo-relative path ignored? Also true when any parent directory is.
int  ignore_match(const IgnoreList *l, const char *path, int is_dir);

#endif

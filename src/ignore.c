// ignore.c - see ignore.h
#include "ignore.h"
#include "minigit.h"
#include "util.h"
#include <fnmatch.h>
#include <string.h>

enum { F_NEGATE = 1, F_DIRONLY = 2, F_ANCHORED = 4 };

void ignore_init(IgnoreList *l) { l->pat = NULL; l->flags = NULL; l->count = 0; }

void ignore_free(IgnoreList *l) {
    for (int i = 0; i < l->count; i++) free(l->pat[i]);
    free(l->pat);
    free(l->flags);
    ignore_init(l);
}

void ignore_parse(IgnoreList *l, const char *text) {
    int cap = 0;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        const char *line = p;
        p = nl ? nl + 1 : p + n;
        while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ')) n--;   // trailing blanks
        if (n == 0 || line[0] == '#') continue;
        unsigned char fl = 0;
        if (line[0] == '!') { fl |= F_NEGATE; line++; n--; }
        if (n > 0 && line[n - 1] == '/') { fl |= F_DIRONLY; n--; }
        if (n > 0 && line[0] == '/') { fl |= F_ANCHORED; line++; n--; }
        else if (memchr(line, '/', n)) fl |= F_ANCHORED;
        if (n == 0) continue;
        int count = l->count;
        MG_GROW(l->pat, count, cap);
        l->flags = xrealloc(l->flags, (size_t)cap);
        l->pat[l->count] = xstrndup(line, n);
        l->flags[l->count] = fl;
        l->count++;
    }
}

int ignore_load(IgnoreList *l) {
    ignore_init(l);
    void *data;
    size_t len;
    if (read_file(IGNORE_FILE, &data, &len) != 0) return 0;   // no file: nothing ignored
    ignore_parse(l, data);
    free(data);
    return 0;
}

// Does the single path (not considering parents) hit a rule? Returns 1 ignored,
// 0 not ignored, -1 no rule matched.
static int match_one(const IgnoreList *l, const char *path, int is_dir) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int result = -1;
    for (int i = 0; i < l->count; i++) {
        unsigned char fl = l->flags[i];
        if ((fl & F_DIRONLY) && !is_dir) continue;
        int m = (fl & F_ANCHORED) ? fnmatch(l->pat[i], path, FNM_PATHNAME) == 0
                                  : fnmatch(l->pat[i], base, 0) == 0;
        if (m) result = (fl & F_NEGATE) ? 0 : 1;
    }
    return result;
}

int ignore_match(const IgnoreList *l, const char *path, int is_dir) {
    // A parent directory that is ignored hides everything below it.
    char *copy = xstrdup(path);
    for (char *s = strchr(copy, '/'); s; s = strchr(s + 1, '/')) {
        *s = '\0';
        if (match_one(l, copy, 1) == 1) { free(copy); return 1; }
        *s = '/';
    }
    free(copy);
    return match_one(l, path, is_dir) == 1;
}

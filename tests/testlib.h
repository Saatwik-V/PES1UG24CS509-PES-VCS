// testlib.h - a tiny unit-test harness (no dependencies).
//
// CHECK(cond) records a pass or a failure and keeps going, so one run shows
// every broken expectation. The process exit code is nonzero if any failed.
#ifndef TESTLIB_H
#define TESTLIB_H

#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE  /* macOS hides mkdtemp & co. behind this when _POSIX_C_SOURCE is set */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define T_UNUSED __attribute__((unused))
static int t_checks, t_failed;
static FILE *t_err;     // failures are reported here; stderr itself is silenced (library error messages are expected)

#define CHECK(cond)                                                              \
    do {                                                                         \
        t_checks++;                                                              \
        if (!(cond)) {                                                           \
            t_failed++;                                                          \
            fprintf(t_err ? t_err : stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                        \
    } while (0)

#define CHECK_INT(got, want)                                                     \
    do {                                                                         \
        long long g_ = (long long)(got), w_ = (long long)(want);                 \
        t_checks++;                                                              \
        if (g_ != w_) {                                                          \
            t_failed++;                                                          \
            fprintf(t_err ? t_err : stderr, "  FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__, __LINE__, #got, g_, w_); \
        }                                                                        \
    } while (0)

#define CHECK_STR(got, want)                                                     \
    do {                                                                         \
        const char *g_ = (got), *w_ = (want);                                    \
        t_checks++;                                                              \
        if (!g_ || strcmp(g_, w_) != 0) {                                        \
            t_failed++;                                                          \
            fprintf(t_err ? t_err : stderr, "  FAIL %s:%d: %s == \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #got, g_ ? g_ : "(null)", w_); \
        }                                                                        \
    } while (0)

static char t_sandbox_dir[256];

T_UNUSED static void t_cleanup(void) {
    if (t_sandbox_dir[0] && strstr(t_sandbox_dir, "minigit-test-") != NULL) {
        if (chdir("/") == 0) {
            char cmd[300];
            snprintf(cmd, sizeof cmd, "rm -rf '%s'", t_sandbox_dir);
            if (system(cmd) != 0) { /* best effort */ }
        }
    }
}

// Create a fresh temp directory, chdir into it. All tests run inside such a
// sandbox, never in the developer's working directory.
T_UNUSED static void t_sandbox(void) {
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    snprintf(t_sandbox_dir, sizeof t_sandbox_dir, "%s/minigit-test-XXXXXX", base);
    if (!mkdtemp(t_sandbox_dir)) { perror("mkdtemp"); exit(2); }
    if (chdir(t_sandbox_dir) != 0) { perror("chdir"); exit(2); }
    static int registered;
    if (!registered) {
        atexit(t_cleanup);
        registered = 1;
        if (!getenv("MINIGIT_TEST_VERBOSE")) {          // library code prints "error: ..." for the failure cases we test on purpose
            t_err = fdopen(dup(2), "w");
            if (!freopen("/dev/null", "w", stderr)) { /* keep going */ }
        }
    }
}

T_UNUSED static int t_report(const char *name) {
    printf("%-14s %4d checks, %d failed\n", name, t_checks, t_failed);
    return t_failed ? 1 : 0;
}

T_UNUSED static void t_symlink(const char *target, const char *path) {
    if (symlink(target, path) != 0) { perror(path); exit(2); }
}

// write a small file
T_UNUSED static void t_write(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}

#endif

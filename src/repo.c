// repo.c - see repo.h
#include "repo.h"
#include "util.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_root[PATH_MAX];
static char g_prefix[PATH_MAX];   // starting directory relative to root, "" at root
static int  g_lock_held;

static int make_dir(const char *p) {
    if (mkdir(p, 0755) != 0 && errno != EEXIST)
        return mg_err("cannot create %s: %s", p, strerror(errno));
    return 0;
}

int repo_create(void) {
    if (make_dir(MG_DIR) || make_dir(OBJECTS_DIR) || make_dir(MG_DIR "/refs") ||
        make_dir(REFS_DIR) || make_dir(TAGS_DIR))
        return -1;
    if (access(HEAD_FILE, F_OK) != 0) {
        const char *init = "ref: refs/heads/main\n";
        if (write_file_atomic(HEAD_FILE, init, strlen(init), 0644) != 0) return -1;
    }
    return 0;
}

int repo_open(void) {
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) return mg_err("cannot determine current directory: %s", strerror(errno));
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", cwd);
    for (;;) {
        char probe[PATH_MAX + 16];
        snprintf(probe, sizeof probe, "%s/%s", dir, MG_DIR);
        if (path_is_dir(probe)) break;
        char *slash = strrchr(dir, '/');
        if (!slash) return mg_err("not a minigit repository (no %s here or in any parent); run 'minigit init'", MG_DIR);
        if (slash == dir) {                 // reached "/"
            if (dir[1] == '\0') return mg_err("not a minigit repository (no %s here or in any parent); run 'minigit init'", MG_DIR);
            dir[1] = '\0';
        } else {
            *slash = '\0';
        }
    }
    if (chdir(dir) != 0) return mg_err("cannot enter %s: %s", dir, strerror(errno));
    snprintf(g_root, sizeof g_root, "%s", dir);
    size_t rl = strlen(dir);
    g_prefix[0] = '\0';
    if (strlen(cwd) > rl) snprintf(g_prefix, sizeof g_prefix, "%s", cwd + rl + (dir[rl - 1] == '/' ? 0 : 1));
    return 0;
}

const char *repo_root(void) { return g_root; }

// Resolve symlinks in an absolute path. The last component may not exist (a deleted file that
// is being staged for removal), so resolve its directory and re-attach the name. If nothing can
// be resolved the path is returned unchanged.
static const char *abs_resolve(const char *arg, char *buf, size_t bufsz) {
    char tmp[PATH_MAX];
    if (realpath(arg, tmp)) { snprintf(buf, bufsz, "%s", tmp); return buf; }
    const char *slash = strrchr(arg, '/');
    if (!slash || slash == arg) return arg;
    char dir[PATH_MAX];
    size_t dl = (size_t)(slash - arg);
    if (dl >= sizeof dir) return arg;
    memcpy(dir, arg, dl);
    dir[dl] = '\0';
    if (!realpath(dir, tmp)) return arg;
    size_t tl = strcmp(tmp, "/") == 0 ? 0 : strlen(tmp), nl = strlen(slash + 1);
    if (tl + nl + 2 > bufsz) return arg;
    memcpy(buf, tmp, tl);
    buf[tl] = '/';
    memcpy(buf + tl + 1, slash + 1, nl + 1);
    return buf;
}

int repo_user_path(const char *arg, char *out, size_t outsz, int allow_empty) {
    char joined[PATH_MAX * 2];
    if (arg[0] == '/') {
        // g_root came from getcwd(), i.e. with every symlink resolved. The user may have typed the
        // same place through a symlink (on macOS /var is a link to /private/var, so a temp
        // directory is spelled differently by the shell and by getcwd), so compare resolved paths.
        char resolved[PATH_MAX];
        const char *abs = abs_resolve(arg, resolved, sizeof resolved);
        size_t rl = strlen(g_root);
        if (strncmp(abs, g_root, rl) != 0 || (abs[rl] != '/' && abs[rl] != '\0'))
            return mg_err("'%s' is outside the repository", arg);
        snprintf(joined, sizeof joined, "%s", abs + rl);
        // joined starts with '/' (or is empty): make it relative
        memmove(joined, joined + (joined[0] == '/' ? 1 : 0), strlen(joined) + 1);
    } else if (g_prefix[0]) {
        snprintf(joined, sizeof joined, "%s/%s", g_prefix, arg);
    } else {
        snprintf(joined, sizeof joined, "%s", arg);
    }
    if (path_normalize(joined, out, outsz, 1) != 0) return mg_err("'%s' is outside the repository", arg);
    if (out[0] == '\0') {
        if (allow_empty) return 0;
        return mg_err("empty path");
    }
    if (!path_is_trackable(out)) return mg_err("'%s' is not a valid path for minigit (it is, or lies inside, %s)", arg, MG_DIR);
    return 0;
}

void repo_unlock(void) {
    if (g_lock_held) {
        unlink(LOCK_FILE);
        g_lock_held = 0;
    }
}

int repo_lock(void) {
    if (g_lock_held) return 0;
    int fd = open(LOCK_FILE, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) {
        if (errno == EEXIST)
            return mg_err("another minigit command is running (or crashed). If you are sure none is, delete %s/%s", repo_root(), LOCK_FILE);
        return mg_err("cannot create lock file: %s", strerror(errno));
    }
    char pid[32];
    int n = snprintf(pid, sizeof pid, "%ld\n", (long)getpid());
    if (write(fd, pid, (size_t)n) < 0) { /* informational only */ }
    close(fd);
    g_lock_held = 1;
    atexit(repo_unlock);
    return 0;
}

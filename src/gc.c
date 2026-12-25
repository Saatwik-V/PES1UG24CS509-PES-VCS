// gc.c - see gc.h
#include "gc.h"
#include "object.h"
#include "reach.h"
#include "util.h"
#include <dirent.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    const IdMap *reach;
    int dry_run;
    FILE *out;
    GcReport *rep;
} SweepCtx;

static int sweep_cb(const ObjectID *id, void *vctx) {
    SweepCtx *c = vctx;
    if (idmap_has(c->reach, id)) { c->rep->kept++; return 0; }
    char path[256];
    object_path(id, path, sizeof path);
    struct stat st;
    if (stat(path, &st) == 0) c->rep->bytes_freed += (uint64_t)st.st_size;
    c->rep->removed++;
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    fprintf(c->out, "%s %s\n", c->dry_run ? "would remove" : "removed", hex);
    if (!c->dry_run && object_delete(id) != 0) return mg_err("cannot delete %s", path);
    return 0;
}

// Remove leftovers of interrupted object writes, and shard directories that
// became empty. Safe only because the caller holds the repository lock.
static void tidy_shards(int dry_run, GcReport *rep) {
    DIR *top = opendir(OBJECTS_DIR);
    if (!top) return;
    struct dirent *e;
    while ((e = readdir(top)) != NULL) {
        if (strlen(e->d_name) != 2) continue;
        char dirpath[64];
        snprintf(dirpath, sizeof dirpath, "%s/%.2s", OBJECTS_DIR, e->d_name);
        DIR *d = opendir(dirpath);
        if (!d) continue;
        struct dirent *f;
        while ((f = readdir(d)) != NULL) {
            if (strncmp(f->d_name, "tmp_obj_", 8) != 0) continue;
            char p[400];
            snprintf(p, sizeof p, "%s/%s", dirpath, f->d_name);
            rep->temp_files++;
            if (!dry_run) unlink(p);
        }
        closedir(d);
        if (!dry_run) rmdir(dirpath);               // succeeds only when empty
    }
    closedir(top);
}

int gc_run(int dry_run, FILE *out, GcReport *rep) {
    memset(rep, 0, sizeof *rep);
    IdMap reach;
    idmap_init(&reach);
    int problems = 0;
    if (reach_collect(&reach, &problems, 1) != 0) { idmap_free(&reach); return -1; }
    if (problems > 0) {
        idmap_free(&reach);
        return mg_err("%d problem%s found while marking reachable objects; refusing to delete anything. Run 'minigit fsck'.",
                      problems, problems == 1 ? "" : "s");
    }
    SweepCtx c = { &reach, dry_run, out, rep };
    int rc = object_foreach(sweep_cb, &c);
    if (rc == 0) tidy_shards(dry_run, rep);
    idmap_free(&reach);
    return rc == 0 ? 0 : -1;
}

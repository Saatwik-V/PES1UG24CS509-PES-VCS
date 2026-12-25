// fsck.c - see fsck.h
#include "fsck.h"
#include "commit.h"
#include "index.h"
#include "object.h"
#include "reach.h"
#include "refs.h"
#include "tree.h"
#include "util.h"
#include <string.h>
#include <unistd.h>

typedef struct {
    IdMap types;            // id -> ObjectType (or -1 if unreadable)
    ObjectID *ids;
    int n, cap;
    FILE *out;
    FsckReport *rep;
} FsckCtx;

static const char *tname(int t) { return t < 0 ? "unreadable" : object_type_name((ObjectType)t); }

static void say_obj(FsckCtx *c, const char *msg, const ObjectID *id) {
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    fprintf(c->out, "%s %s\n", msg, hex);
}

static int collect_cb(const ObjectID *id, void *vctx) {
    FsckCtx *c = vctx;
    ObjectType t;
    void *d;
    size_t l;
    c->rep->objects++;
    if (object_read(id, &t, &d, &l) != 0) {
        idmap_put(&c->types, id, -1);
        say_obj(c, "error: corrupt object (hash, header or size does not match)", id);
        c->rep->errors++;
    } else {
        idmap_put(&c->types, id, (int)t);
        free(d);
    }
    MG_GROW(c->ids, c->n, c->cap);
    c->ids[c->n++] = *id;
    return 0;
}

// Check that `child` exists with type `want`.
static void check_link(FsckCtx *c, const ObjectID *owner, const char *owner_kind,
                       const ObjectID *child, int want) {
    int t;
    char ohex[HASH_HEX_SIZE + 1], chex[HASH_HEX_SIZE + 1];
    hash_to_hex(owner, ohex);
    hash_to_hex(child, chex);
    if (!idmap_get(&c->types, child, &t)) {
        fprintf(c->out, "error: %s %s refers to missing object %s\n", owner_kind, ohex, chex);
        c->rep->errors++;
    } else if (t >= 0 && t != want) {
        fprintf(c->out, "error: %s %s refers to %s as a %s, but it is a %s\n", owner_kind, ohex, chex,
                object_type_name((ObjectType)want), tname(t));
        c->rep->errors++;
    }
}

static void check_ref(FsckCtx *c, const char *name, const ObjectID *id) {
    int t;
    if (!idmap_get(&c->types, id, &t) || t != OBJ_COMMIT) {
        fprintf(c->out, "error: ref %s does not point to a commit\n", name);
        c->rep->errors++;
    }
}

int fsck_run(FILE *out, FsckReport *rep) {
    memset(rep, 0, sizeof *rep);
    FsckCtx c = {0};
    c.out = out;
    c.rep = rep;
    idmap_init(&c.types);

    // 1. every object file
    if (object_foreach(collect_cb, &c) < 0) {
        fprintf(out, "error: cannot read %s\n", OBJECTS_DIR);
        rep->errors++;
    }

    // 2. links inside trees and commits
    for (int i = 0; i < c.n; i++) {
        int t;
        idmap_get(&c.types, &c.ids[i], &t);
        if (t != OBJ_TREE && t != OBJ_COMMIT) continue;
        ObjectType ty;
        void *d;
        size_t l;
        if (object_read(&c.ids[i], &ty, &d, &l) != 0) continue;       // already reported
        if (t == OBJ_TREE) {
            Tree tr;
            if (tree_parse(d, l, &tr) != 0) {
                say_obj(&c, "error: malformed tree", &c.ids[i]);
                rep->errors++;
            } else {
                for (int k = 0; k < tr.count; k++)
                    check_link(&c, &c.ids[i], "tree", &tr.entries[k].hash,
                               tr.entries[k].mode == MODE_DIR ? OBJ_TREE : OBJ_BLOB);
                tree_free(&tr);
            }
        } else {
            Commit cm;
            if (commit_parse(d, l, &cm) != 0) {
                say_obj(&c, "error: malformed commit", &c.ids[i]);
                rep->errors++;
            } else {
                check_link(&c, &c.ids[i], "commit", &cm.tree, OBJ_TREE);
                for (int k = 0; k < cm.nparents; k++)
                    check_link(&c, &c.ids[i], "commit", &cm.parents[k], OBJ_COMMIT);
                commit_free(&cm);
            }
        }
        free(d);
    }

    // 3. refs, HEAD, index
    RefList rl;
    if (ref_list(REFS_DIR, &rl) == 0) {
        for (int i = 0; i < rl.count; i++) {
            char nm[300];
            snprintf(nm, sizeof nm, "refs/heads/%s", rl.items[i].name);
            check_ref(&c, nm, &rl.items[i].id);
        }
        ref_list_free(&rl);
    } else { fprintf(out, "error: cannot read branches\n"); rep->errors++; }
    if (ref_list(TAGS_DIR, &rl) == 0) {
        for (int i = 0; i < rl.count; i++) {
            char nm[300];
            snprintf(nm, sizeof nm, "refs/tags/%s", rl.items[i].name);
            check_ref(&c, nm, &rl.items[i].id);
        }
        ref_list_free(&rl);
    } else { fprintf(out, "error: cannot read tags\n"); rep->errors++; }
    char *branch;
    if (head_branch(&branch) != 0) { fprintf(out, "error: HEAD is malformed\n"); rep->errors++; }
    else {
        ObjectID h;
        if (!branch) {
            if (head_read(&h) != 0) { fprintf(out, "error: detached HEAD is unreadable\n"); rep->errors++; }
            else check_ref(&c, "HEAD", &h);
        }
        free(branch);
    }
    Index ix;
    if (index_load(&ix) != 0) { fprintf(out, "error: index is unreadable or corrupt\n"); rep->errors++; }
    else {
        for (int i = 0; i < ix.count; i++) {
            int t;
            if (!idmap_get(&c.types, &ix.entries[i].hash, &t) || t != OBJ_BLOB) {
                fprintf(out, "error: index entry '%s' has no blob in the object store\n", ix.entries[i].path);
                rep->errors++;
            }
        }
        index_free(&ix);
    }

    // 4. dangling = present but unreachable
    IdMap reach;
    idmap_init(&reach);
    int problems = 0;
    if (reach_collect(&reach, &problems, 0) == 0) {
        for (int i = 0; i < c.n; i++) {
            if (idmap_has(&reach, &c.ids[i])) continue;
            int t;
            idmap_get(&c.types, &c.ids[i], &t);
            char hex[HASH_HEX_SIZE + 1];
            hash_to_hex(&c.ids[i], hex);
            fprintf(out, "dangling %s %s\n", tname(t), hex);
            rep->dangling++;
        }
    }
    idmap_free(&reach);
    fprintf(out, "checked %d object%s: %d error%s, %d dangling\n", rep->objects, rep->objects == 1 ? "" : "s",
            rep->errors, rep->errors == 1 ? "" : "s", rep->dangling);
    idmap_free(&c.types);
    free(c.ids);
    return rep->errors ? 1 : 0;
}

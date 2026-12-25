// reach.c - see reach.h
#include "reach.h"
#include "commit.h"
#include "index.h"
#include "object.h"
#include "refs.h"
#include "tree.h"
#include <string.h>
#include <unistd.h>

typedef struct {
    ObjectID *items;
    int n, cap;
} IdStack;

static void push(IdStack *s, const ObjectID *id) {
    MG_GROW(s->items, s->n, s->cap);
    s->items[s->n++] = *id;
}

static void report(const char *what, const ObjectID *id, int *problems, int verbose) {
    char hex[HASH_HEX_SIZE + 1];
    hash_to_hex(id, hex);
    if (verbose) fprintf(stderr, "error: %s %s\n", what, hex);
    (*problems)++;
}

static int add_ref_roots(const char *kind_dir, IdStack *st) {
    RefList l;
    if (ref_list(kind_dir, &l) != 0) return -1;
    for (int i = 0; i < l.count; i++) push(st, &l.items[i].id);
    ref_list_free(&l);
    return 0;
}

int reach_collect(IdMap *set, int *problems, int verbose) {
    *problems = 0;
    IdStack st = {0};
    int rc = -1;

    if (add_ref_roots(REFS_DIR, &st) != 0 || add_ref_roots(TAGS_DIR, &st) != 0) goto out;
    ObjectID id;
    char *branch;
    if (head_branch(&branch) != 0) goto out;
    free(branch);
    if (head_read(&id) == 0) push(&st, &id);
    if (access(MERGE_HEAD_FILE, F_OK) == 0) {
        if (ref_read("MERGE_HEAD", &id) != 0) { mg_err("MERGE_HEAD is malformed"); goto out; }
        push(&st, &id);
    }
    Index ix;
    if (index_load(&ix) != 0) goto out;
    for (int i = 0; i < ix.count; i++) push(&st, &ix.entries[i].hash);
    index_free(&ix);

    while (st.n > 0) {
        ObjectID cur = st.items[--st.n];
        if (idmap_has(set, &cur)) continue;
        ObjectType type;
        void *data;
        size_t len;
        if (object_read(&cur, &type, &data, &len) != 0) {
            idmap_put(set, &cur, -1);                 // remember we saw it, to report once
            report(object_exists(&cur) ? "corrupt object" : "missing object", &cur, problems, verbose);
            continue;
        }
        idmap_put(set, &cur, (int)type + 1);
        if (type == OBJ_COMMIT) {
            Commit c;
            if (commit_parse(data, len, &c) != 0) { report("malformed commit", &cur, problems, verbose); }
            else {
                push(&st, &c.tree);
                for (int i = 0; i < c.nparents; i++) push(&st, &c.parents[i]);
                commit_free(&c);
            }
        } else if (type == OBJ_TREE) {
            Tree t;
            if (tree_parse(data, len, &t) != 0) { report("malformed tree", &cur, problems, verbose); }
            else {
                for (int i = 0; i < t.count; i++) push(&st, &t.entries[i].hash);
                tree_free(&t);
            }
        }
        free(data);
    }
    rc = 0;
out:
    free(st.items);
    return rc;
}

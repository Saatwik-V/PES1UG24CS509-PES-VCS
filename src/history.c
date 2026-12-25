// history.c - see history.h
#include "history.h"
#include "object.h"
#include <string.h>

int history_ancestors(const ObjectID *tips, int ntips, IdMap *set) {
    ObjectID *stack = NULL;
    int sp = 0, cap = 0;
    for (int i = 0; i < ntips; i++) {
        if (!idmap_put(set, &tips[i], 1)) continue;
        MG_GROW(stack, sp, cap);
        stack[sp++] = tips[i];
    }
    int rc = 0;
    while (sp > 0 && rc == 0) {
        ObjectID id = stack[--sp];
        Commit c;
        if (commit_read(&id, &c) != 0) {
            char hex[HASH_HEX_SIZE + 1];
            hash_to_hex(&id, hex);
            rc = mg_err("commit %s is missing or corrupt", hex);
            break;
        }
        for (int i = 0; i < c.nparents; i++) {
            if (!idmap_put(set, &c.parents[i], 1)) continue;
            MG_GROW(stack, sp, cap);
            stack[sp++] = c.parents[i];
        }
        commit_free(&c);
    }
    free(stack);
    return rc;
}

int history_is_ancestor(const ObjectID *maybe_ancestor, const ObjectID *descendant) {
    IdMap set;
    idmap_init(&set);
    int rc = history_ancestors(descendant, 1, &set);
    int found = (rc == 0) && idmap_has(&set, maybe_ancestor);
    idmap_free(&set);
    return rc != 0 ? -1 : found;
}

int history_merge_base(const ObjectID *a, const ObjectID *b, ObjectID *out) {
    IdMap anc_a, anc_b;
    idmap_init(&anc_a);
    idmap_init(&anc_b);
    int rc = -1;
    if (history_ancestors(a, 1, &anc_a) != 0 || history_ancestors(b, 1, &anc_b) != 0) goto done;

    // common = ancestors of both
    ObjectID *common = NULL;
    int ncommon = 0, ccap = 0;
    for (size_t i = 0; i < anc_a.cap; i++) {
        if (!anc_a.used[i] || !idmap_has(&anc_b, &anc_a.keys[i])) continue;
        MG_GROW(common, ncommon, ccap);
        common[ncommon++] = anc_a.keys[i];
    }
    if (ncommon == 0) { rc = 0; free(common); goto done; }

    // dominated = strict ancestors of some common commit; the answer is any
    // common commit that is NOT dominated.
    IdMap dominated;
    idmap_init(&dominated);
    ObjectID *parents = NULL;
    int np = 0, pcap = 0;
    for (int i = 0; i < ncommon; i++) {
        Commit c;
        if (commit_read(&common[i], &c) != 0) { rc = -1; free(parents); free(common); idmap_free(&dominated); goto done; }
        for (int j = 0; j < c.nparents; j++) {
            MG_GROW(parents, np, pcap);
            parents[np++] = c.parents[j];
        }
        commit_free(&c);
    }
    int ok = (np == 0) || history_ancestors(parents, np, &dominated) == 0;
    free(parents);
    if (!ok) { free(common); idmap_free(&dominated); goto done; }

    int best = -1;
    uint64_t best_ts = 0;
    for (int i = 0; i < ncommon; i++) {
        if (idmap_has(&dominated, &common[i])) continue;
        Commit c;
        if (commit_read(&common[i], &c) != 0) continue;
        if (best < 0 || c.timestamp > best_ts) { best = i; best_ts = c.timestamp; }
        commit_free(&c);
    }
    if (best >= 0) { *out = common[best]; rc = 1; }
    free(common);
    idmap_free(&dominated);
done:
    idmap_free(&anc_a);
    idmap_free(&anc_b);
    return rc;
}

void history_log_free(LogEntry *entries, int n) {
    for (int i = 0; i < n; i++) commit_free(&entries[i].commit);
    free(entries);
}

int history_log_order(const ObjectID *tips, int ntips, LogEntry **out, int *n_out) {
    // 1. load every reachable commit (discovery order)
    LogEntry *all = NULL;
    int n = 0, cap = 0;
    IdMap index_of;
    idmap_init(&index_of);
    int *queue = NULL, qh = 0, qt = 0, qcap = 0;
    int rc = -1;
    for (int i = 0; i < ntips; i++) {
        if (idmap_has(&index_of, &tips[i])) continue;
        MG_GROW(all, n, cap);
        if (commit_read(&tips[i], &all[n].commit) != 0) {
            char hex[HASH_HEX_SIZE + 1];
            hash_to_hex(&tips[i], hex);
            mg_err("commit %s is missing or corrupt", hex);
            goto fail;
        }
        all[n].id = tips[i];
        idmap_put(&index_of, &tips[i], n);
        MG_GROW(queue, qt, qcap);
        queue[qt++] = n;
        n++;
    }
    while (qh < qt) {
        int cur = queue[qh++];
        for (int j = 0; j < all[cur].commit.nparents; j++) {
            ObjectID pid = all[cur].commit.parents[j];
            if (idmap_has(&index_of, &pid)) continue;
            MG_GROW(all, n, cap);
            if (commit_read(&pid, &all[n].commit) != 0) {
                char hex[HASH_HEX_SIZE + 1];
                hash_to_hex(&pid, hex);
                mg_err("commit %s is missing or corrupt", hex);
                goto fail;
            }
            all[n].id = pid;
            idmap_put(&index_of, &pid, n);
            MG_GROW(queue, qt, qcap);
            queue[qt++] = n;
            n++;
        }
    }
    // 2. Kahn's algorithm: a commit becomes "ready" once all its children are out.
    int *pending = xcalloc((size_t)(n ? n : 1), sizeof *pending);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < all[i].commit.nparents; j++) {
            int pi;
            idmap_get(&index_of, &all[i].commit.parents[j], &pi);
            pending[pi]++;
        }
    LogEntry *sorted = xmalloc((size_t)(n ? n : 1) * sizeof *sorted);
    char *done = xcalloc((size_t)(n ? n : 1), 1);
    for (int outi = 0; outi < n; outi++) {
        int pick = -1;
        for (int i = 0; i < n; i++) {
            if (done[i] || pending[i] != 0) continue;
            if (pick < 0 || all[i].commit.timestamp > all[pick].commit.timestamp) pick = i;
        }
        // pick < 0 would mean a cycle, impossible with hash-linked commits
        if (pick < 0) { free(sorted); free(done); free(pending); mg_err("commit graph has a cycle"); goto fail; }
        done[pick] = 1;
        sorted[outi] = all[pick];
        for (int j = 0; j < all[pick].commit.nparents; j++) {
            int pi;
            idmap_get(&index_of, &all[pick].commit.parents[j], &pi);
            pending[pi]--;
        }
    }
    free(done);
    free(pending);
    free(all);
    free(queue);
    idmap_free(&index_of);
    *out = sorted;
    *n_out = n;
    return 0;
fail:
    history_log_free(all, n);
    free(queue);
    idmap_free(&index_of);
    (void)rc;
    return -1;
}

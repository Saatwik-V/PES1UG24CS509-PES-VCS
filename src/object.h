// object.h - the content-addressable object store.
//
// Every blob, tree and commit is stored as one file
//   .minigit/objects/<first 2 hex chars>/<remaining 62 hex chars>
// whose content is   "<type> <size>\0<payload>"   and whose NAME is the
// SHA-256 of that whole content. Same bytes in, same name out: that is what
// "content-addressable" means.
#ifndef MG_OBJECT_H
#define MG_OBJECT_H

#include "minigit.h"

// ─── ids and hex ─────────────────────────────────────────────────────────────
void hash_to_hex(const ObjectID *id, char *hex_out);          // needs 65 bytes
// Strict: exactly 64 hex digits (either case) and nothing else. 0 or -1.
int  hex_to_hash(const char *hex, ObjectID *id_out);
int  id_equal(const ObjectID *a, const ObjectID *b);
int  id_is_zero(const ObjectID *a);

const char *object_type_name(ObjectType t);
// Parse "blob"/"tree"/"commit" (exactly len bytes). Returns 0 and sets *t, or -1.
int  object_type_parse(const char *s, size_t len, ObjectType *t);

// ─── read / write ────────────────────────────────────────────────────────────
// Hash an object without storing it.
void object_compute_id(ObjectType type, const void *data, size_t len, ObjectID *id_out);
// Store an object (idempotent: an existing object is left alone). 0 or -1.
int  object_write(ObjectType type, const void *data, size_t len, ObjectID *id_out);
// Load and VERIFY an object: the stored bytes must hash to `id`, the header
// must be well formed and its size must match. *data_out is NUL-terminated
// (the NUL is not counted in *len_out) and must be freed by the caller.
// Returns 0, or -1 (missing, truncated, corrupt, ...). Prints nothing.
int  object_read(const ObjectID *id, ObjectType *type_out, void **data_out, size_t *len_out);
// Like object_read but also requires a specific type.
int  object_read_typed(const ObjectID *id, ObjectType want, void **data_out, size_t *len_out);
int  object_exists(const ObjectID *id);
void object_path(const ObjectID *id, char *path_out, size_t path_size);
int  object_delete(const ObjectID *id);

// ─── enumeration / lookup ────────────────────────────────────────────────────
// Call fn for every well-named loose object file (does not open them).
// Stops early if fn returns nonzero and returns that value; -1 on directory error.
typedef int (*object_iter_fn)(const ObjectID *id, void *ctx);
int  object_foreach(object_iter_fn fn, void *ctx);
// Expand an abbreviated hex id (>= 4 digits). 0 found, -1 none, -2 ambiguous.
int  object_resolve_prefix(const char *hex, ObjectID *out);

#endif

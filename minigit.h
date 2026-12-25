// minigit.h — Core data structures and constants for minigit
//
// Originally supplied by the PES course skeleton; now maintained as part of minigit.

// Feature-test macro: ask libc for POSIX.1-2008 (mkstemp, O_DIRECTORY, lstat,
// fsync, ...) while still compiling in strict -std=c11 mode.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#ifndef MINIGIT_H
#define MINIGIT_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>

// ─── Constants ───────────────────────────────────────────────────────────────

#define HASH_SIZE 32        // SHA-256 produces 32 bytes
#define HASH_HEX_SIZE 64    // 32 bytes = 64 hex characters
#define MG_DIR ".minigit"
#define OBJECTS_DIR ".minigit/objects"
#define REFS_DIR ".minigit/refs/heads"
#define INDEX_FILE ".minigit/index"
#define HEAD_FILE ".minigit/HEAD"

// ─── Object Types ────────────────────────────────────────────────────────────

typedef enum {
    OBJ_BLOB,    // File content
    OBJ_TREE,    // Directory listing
    OBJ_COMMIT   // Snapshot with metadata
} ObjectType;

// ─── Object Identifier ──────────────────────────────────────────────────────

typedef struct {
    uint8_t hash[HASH_SIZE];
} ObjectID;

// ─── Utility Functions (implement in object.c) ─────────────────────────────

// Convert a binary hash to a 64-character hex string (+ null terminator).
// hex_out must be at least HASH_HEX_SIZE + 1 bytes.
void hash_to_hex(const ObjectID *id, char *hex_out);

// Convert a 64-character hex string to a binary hash.
// Returns 0 on success, -1 if hex contains invalid characters.
int hex_to_hash(const char *hex, ObjectID *id_out);

// ─── Author Configuration ───────────────────────────────────────────────────
// minigit reads the author name from the environment variable MINIGIT_AUTHOR.
// If unset, it defaults to "minigit user <minigit@localhost>".
//
// To set your name:
//   export MINIGIT_AUTHOR="Your Name <you@example.com>"

#define MG_DEFAULT_AUTHOR "minigit user <minigit@localhost>"

static inline const char* mg_author(void) {
    const char *env = getenv("MINIGIT_AUTHOR");
    return (env && env[0]) ? env : MG_DEFAULT_AUTHOR;
}

#endif // MINIGIT_H

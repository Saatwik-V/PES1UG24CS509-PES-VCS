// minigit.h - core types and constants shared by every module.
//
// The original header came from the PES University OS course skeleton; the
// project has since been renamed and extended (see docs/02-what-changed.md).

// Ask libc for POSIX.1-2008 (mkstemp, O_DIRECTORY, lstat, fsync, readlink,
// symlink, ...) while still compiling in strict -std=c11 mode.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700  /* realpath() is in XSI, not in plain POSIX.1-2008 base */
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE  /* macOS hides mkdtemp & co. behind this when _POSIX_C_SOURCE is set */
#endif

#ifndef MINIGIT_H
#define MINIGIT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

// ─── Constants ───────────────────────────────────────────────────────────────

#define HASH_SIZE 32      // SHA-256 digest: 32 bytes
#define HASH_HEX_SIZE 64  // ... = 64 hex characters

// All paths are relative to the repository root (the CLI chdir()s there first).
#define MG_DIR       ".minigit"
#define OBJECTS_DIR  ".minigit/objects"
#define REFS_DIR     ".minigit/refs/heads"
#define TAGS_DIR     ".minigit/refs/tags"
#define INDEX_FILE   ".minigit/index"
#define HEAD_FILE    ".minigit/HEAD"
#define MERGE_HEAD_FILE      ".minigit/MERGE_HEAD"
#define MERGE_MSG_FILE       ".minigit/MERGE_MSG"
#define MERGE_CONFLICTS_FILE ".minigit/MERGE_CONFLICTS"
#define LOCK_FILE    ".minigit/lock"
#define IGNORE_FILE  ".minigitignore"

// File modes stored in trees and in the index (same octal values as Git).
#define MODE_FILE    0100644u
#define MODE_EXEC    0100755u
#define MODE_SYMLINK 0120000u
#define MODE_DIR     0040000u

// ─── Object identifiers ──────────────────────────────────────────────────────

typedef enum {
    OBJ_BLOB,    // file content
    OBJ_TREE,    // directory listing
    OBJ_COMMIT   // snapshot + metadata
} ObjectType;

typedef struct {
    uint8_t hash[HASH_SIZE];
} ObjectID;

// ─── Author configuration ────────────────────────────────────────────────────
// The author is read from MINIGIT_AUTHOR ("Name <email>"). Tests and demos may
// also set MINIGIT_DATE (unix seconds) to get reproducible commit hashes.

#define MG_DEFAULT_AUTHOR "minigit user <minigit@localhost>"

#endif // MINIGIT_H

// repo.h - finding the repository, user-supplied paths, and the repository lock.
#ifndef MG_REPO_H
#define MG_REPO_H

#include "minigit.h"

// Create .minigit/ in the current directory (idempotent). Prints nothing.
int repo_create(void);

// Locate the repository by walking up from the current directory until a
// ".minigit" directory is found, chdir() there, and remember where we started.
// All library code then uses paths relative to the repository root.
int repo_open(void);
const char *repo_root(void);     // absolute path of the root (valid after repo_open)

// Convert a path typed by the user (relative to the directory they ran the
// command in, or absolute) into a normalised repo-relative path. "." becomes ""
// when allow_empty is set. Fails (with a message) if it leaves the repository
// or points into .minigit.
int repo_user_path(const char *arg, char *out, size_t outsz, int allow_empty);

// Coarse lock so two mutating commands (e.g. commit and gc) never run at the
// same time: creates .minigit/lock exclusively; released at exit.
// 0 or -1 (message printed).
int repo_lock(void);
void repo_unlock(void);

#endif

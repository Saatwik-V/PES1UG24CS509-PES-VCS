// commands.h - the user-facing commands. Each takes the arguments AFTER the
// command name and returns the process exit code (0 ok, 1 failure, 2 usage).
#ifndef MG_COMMANDS_H
#define MG_COMMANDS_H

int cmd_init(int argc, char **argv);
int cmd_add(int argc, char **argv);
int cmd_status(int argc, char **argv);
int cmd_commit(int argc, char **argv);
int cmd_log(int argc, char **argv);
int cmd_cat_file(int argc, char **argv);
int cmd_branch(int argc, char **argv);
int cmd_tag(int argc, char **argv);
int cmd_checkout(int argc, char **argv);
int cmd_diff(int argc, char **argv);
int cmd_merge(int argc, char **argv);
int cmd_fsck(int argc, char **argv);
int cmd_gc(int argc, char **argv);
int cmd_ls_files(int argc, char **argv);
int cmd_rev_parse(int argc, char **argv);

#endif

#ifndef DSSCC_FS_WALK_H
#define DSSCC_FS_WALK_H

#include <stddef.h>

/* Visit a file or directory. Return nonzero to prune a directory. */
typedef int (*DssccWalkFn)(void *ctx, const char *path, int is_dir);

/* Deterministic sorted recursive walk (depth-first). Root itself is not
 * visited; entries are visited in case-insensitive name order per level. */
int dsscc_walk_tree(const char *root, DssccWalkFn fn, void *ctx);

/* Immediate subdirectories of root (full paths, sorted). Caller frees. */
int dsscc_list_subdirs(const char *root, char ***out, size_t *count);
void dsscc_free_path_list(char **paths, size_t count);

#endif

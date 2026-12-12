#include "fs_walk.h"

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#ifndef S_IFMT
#define S_IFMT 0170000
#endif
#ifndef S_IFDIR
#define S_IFDIR 0040000
#endif

static int cmp_ci(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    while (*sa && *sb) {
        int ca = tolower((unsigned char)*sa);
        int cb = tolower((unsigned char)*sb);
        if (ca != cb) return ca - cb;
        sa++; sb++;
    }
    return (unsigned char)*sa - (unsigned char)*sb;
}

static char *join_path(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    int slash = la == 0 || (a[la - 1] != '/' && a[la - 1] != '\\');
    char *out = malloc(la + lb + 2);
    if (!out) return NULL;
    memcpy(out, a, la);
    size_t pos = la;
    if (slash) out[pos++] = '/';
    memcpy(out + pos, b, lb + 1);
    return out;
}

static int walk_dir(const char *dir, DssccWalkFn fn, void *ctx, int depth) {
    if (depth > 64) return 0;
    char **names = NULL;
    size_t count = 0, cap = 0;
    int failed = 0;
#ifdef _WIN32
    {
        char pattern[1024];
        snprintf(pattern, sizeof(pattern), "%s/*", dir);
        WIN32_FIND_DATAA data;
        HANDLE handle = FindFirstFileA(pattern, &data);
        if (handle == INVALID_HANDLE_VALUE) return 0;
        do {
            if (strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0) continue;
            if (count == cap) {
                size_t nc = cap ? cap * 2 : 16;
                char **grown = realloc(names, nc * sizeof(char *));
                if (!grown) { failed = 1; break; }
                names = grown; cap = nc;
            }
            /* Encode directory-ness in a parallel lookup below by re-stat. */
            names[count++] = xstrdup(data.cFileName);
        } while (FindNextFileA(handle, &data));
        FindClose(handle);
    }
#else
    {
        DIR *handle = opendir(dir);
        if (!handle) return 0;
        struct dirent *entry;
        while ((entry = readdir(handle)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
            if (count == cap) {
                size_t nc = cap ? cap * 2 : 16;
                char **grown = realloc(names, nc * sizeof(char *));
                if (!grown) { failed = 1; break; }
                names = grown; cap = nc;
            }
            names[count++] = xstrdup(entry->d_name);
        }
        closedir(handle);
    }
#endif
    if (!failed && count > 1) qsort(names, count, sizeof(char *), cmp_ci);
    for (size_t i = 0; !failed && i < count; i++) {
        char *full = join_path(dir, names[i]);
        if (!full) { failed = 1; break; }
        int is_dir = 0;
#ifdef _WIN32
        is_dir = GetFileAttributesA(full) & FILE_ATTRIBUTE_DIRECTORY;
#else
        {
            struct stat st;
            is_dir = stat(full, &st) == 0 && ((st.st_mode & S_IFMT) == S_IFDIR);
        }
#endif
        int prune = fn(ctx, full, is_dir);
        if (is_dir && !prune) {
            if (walk_dir(full, fn, ctx, depth + 1) != 0) failed = 1;
        }
        free(full);
        if (failed) break;
    }
    for (size_t i = 0; i < count; i++) free(names[i]);
    free(names);
    return failed ? -1 : 0;
}

int dsscc_walk_tree(const char *root, DssccWalkFn fn, void *ctx) {
    if (!root || !fn) return -1;
    return walk_dir(root, fn, ctx, 0);
}

typedef struct {
    char **paths;
    size_t count;
    size_t cap;
} ListCtx;

int dsscc_list_subdirs(const char *root, char ***out_paths, size_t *count_out) {
    *out_paths = NULL;
    *count_out = 0;
    ListCtx list = {0};
    /* Direct shallow listing of directory entries. */
#ifdef _WIN32
    {
        char pattern[1024];
        snprintf(pattern, sizeof(pattern), "%s/*", root);
        WIN32_FIND_DATAA data;
        HANDLE handle = FindFirstFileA(pattern, &data);
        if (handle == INVALID_HANDLE_VALUE) return 0;
        do {
            if (strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0) continue;
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            char *full = join_path(root, data.cFileName);
            if (!full) continue;
            if (list.count == list.cap) {
                size_t nc = list.cap ? list.cap * 2 : 16;
                char **grown = realloc(list.paths, nc * sizeof(char *));
                if (!grown) { free(full); break; }
                list.paths = grown; list.cap = nc;
            }
            list.paths[list.count++] = full;
        } while (FindNextFileA(handle, &data));
        FindClose(handle);
    }
#else
    {
        DIR *handle = opendir(root);
        if (!handle) return 0;
        struct dirent *entry;
        while ((entry = readdir(handle)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
            char *full = join_path(root, entry->d_name);
            struct stat st;
            int is_dir = full && stat(full, &st) == 0 && ((st.st_mode & S_IFMT) == S_IFDIR);
            if (!is_dir) { free(full); continue; }
            if (list.count == list.cap) {
                size_t nc = list.cap ? list.cap * 2 : 16;
                char **grown = realloc(list.paths, nc * sizeof(char *));
                if (!grown) { free(full); break; }
                list.paths = grown; list.cap = nc;
            }
            list.paths[list.count++] = full;
        }
        closedir(handle);
    }
#endif
    if (list.count > 1) qsort(list.paths, list.count, sizeof(char *), cmp_ci);
    *out_paths = list.paths;
    *count_out = list.count;
    return 0;
}

void dsscc_free_path_list(char **paths, size_t count) {
    if (!paths) return;
    for (size_t i = 0; i < count; i++) free(paths[i]);
    free(paths);
}

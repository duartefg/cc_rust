// expect-exit: 3
// `opendir`, `mkdtemp` and other C library functions only read the names they get, and
// what they return does not point into them: a buffer passed to a function that calls them
// stays its caller's to free.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char *join(const char *dir, const char *name) {
    char *path = malloc(strlen(dir) + strlen(name) + 2);
    if (!path) exit(1);
    strcpy(path, dir);
    strcat(path, "/");
    strcat(path, name);
    return path;
}

// Counts the directories under `dir`, itself included
static int count_dirs(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 1;
    struct dirent *entry;
    while ((entry = readdir(d)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char *path = join(dir, entry->d_name);
        n += count_dirs(path);
        free(path);
    }
    closedir(d);
    return n;
}

int main(void) {
    char *top = malloc(32);
    if (!top) return 1;
    strcpy(top, "/tmp/cc_rust_handlesXXXXXX");
    if (!mkdtemp(top)) return 1;
    char *a = join(top, "a"), *b = join(a, "b");
    mkdir(a, 0700);
    mkdir(b, 0700);
    int n = count_dirs(top);
    rmdir(b);
    rmdir(a);
    rmdir(top);
    free(b);
    free(a);
    free(top);
    return n;
}

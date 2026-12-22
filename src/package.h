#ifndef PACKAGE_H
#define PACKAGE_H

#include <stddef.h>

typedef struct {
    char name[128];
    char url[512];
    char tag[128];
} PackageSpec;

void get_cache_dir(char *out, size_t size);
int parse_dep_spec(const char *spec, PackageSpec *out);
int package_fetch(const PackageSpec *spec, char *out_path, size_t out_size);
int package_get_commit(const char *pkg_path, char *out_hash, size_t out_size);

#endif

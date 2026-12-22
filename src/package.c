#include "package.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define mkdir_single(p) _mkdir(p)
#define popen _popen
#define pclose _pclose
#else
#include <unistd.h>
#define mkdir_single(p) mkdir(p, 0755)
#endif

#define MAX_BUF 4096

static void mkdir_recursive(const char *path) {
    char tmp[MAX_BUF];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/' || tmp[len - 1] == '\\') tmp[len - 1] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';
            mkdir_single(tmp);
            *p = '/';
        }
    }
    mkdir_single(tmp);
}

static int dir_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & S_IFDIR);
}

void get_cache_dir(char *out, size_t size) {
#ifdef _WIN32
    const char *base = getenv("LOCALAPPDATA");
    if (base && base[0]) {
        snprintf(out, size, "%s\\tuk\\cache\\sources", base);
    } else {
        snprintf(out, size, "%s\\AppData\\Local\\tuk\\cache\\sources", getenv("USERPROFILE"));
    }
#elif __APPLE__
    snprintf(out, size, "%s/Library/Caches/tuk/sources", getenv("HOME"));
#else
    const char *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, size, "%s/tuk/sources", xdg);
    } else {
        snprintf(out, size, "%s/.cache/tuk/sources", getenv("HOME"));
    }
#endif
}

int parse_dep_spec(const char *spec, PackageSpec *out) {
    memset(out, 0, sizeof(*out));
    const char *at = strchr(spec, '@');
    if (!at) return -1;

    size_t name_len = (size_t)(at - spec);
    if (name_len == 0 || name_len >= sizeof(out->name)) return -1;
    memcpy(out->name, spec, name_len);
    out->name[name_len] = '\0';

    const char *url = at + 1;
    if (strncmp(url, "git+", 4) == 0) {
        url += 4;
    }

    const char *hash = strchr(url, '#');
    if (hash) {
        size_t url_len = (size_t)(hash - url);
        if (url_len == 0 || url_len >= sizeof(out->url)) return -1;
        memcpy(out->url, url, url_len);
        out->url[url_len] = '\0';
        strncpy(out->tag, hash + 1, sizeof(out->tag) - 1);
    } else {
        strncpy(out->url, url, sizeof(out->url) - 1);
    }

    return 0;
}

int package_fetch(const PackageSpec *spec, char *out_path, size_t out_size) {
    char cache_dir[MAX_BUF];
    get_cache_dir(cache_dir, sizeof(cache_dir));
    mkdir_recursive(cache_dir);

    const char *ver = spec->tag[0] ? spec->tag : "head";
    snprintf(out_path, out_size, "%s/%s@%s", cache_dir, spec->name, ver);

    if (dir_exists(out_path)) {
        return 0;
    }

    char cmd[MAX_BUF * 2];
    if (spec->tag[0]) {
        snprintf(cmd, sizeof(cmd),
            "git clone --depth 1 --branch \"%s\" \"%s\" \"%s\"",
            spec->tag, spec->url, out_path
        );
    } else {
        snprintf(cmd, sizeof(cmd),
            "git clone --depth 1 \"%s\" \"%s\"",
            spec->url, out_path
        );
    }

    printf("Fetching %s (%s)...\n", spec->name, ver);
    if (system(cmd) != 0) {
        fprintf(stderr, "Error: failed to fetch %s\n", spec->name);
        return -1;
    }
    return 0;
}

int package_get_commit(const char *pkg_path, char *out_hash, size_t out_size) {
    char cmd[MAX_BUF];
    snprintf(cmd, sizeof(cmd), "git -C \"%s\" rev-parse HEAD", pkg_path);

    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;

    if (!fgets(out_hash, (int)out_size, fp)) {
        pclose(fp);
        return -1;
    }
    pclose(fp);

    size_t len = strlen(out_hash);
    while (len > 0 && (out_hash[len - 1] == '\n' || out_hash[len - 1] == '\r')) {
        out_hash[--len] = '\0';
    }
    return len > 0 ? 0 : -1;
}

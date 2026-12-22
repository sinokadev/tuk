#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define mkdir_p(p) _mkdir(p)
#define real_path(p, b) _fullpath(b, p, 4096)
#else
#include <limits.h>
#include <unistd.h>
#define mkdir_p(p) mkdir(p, 0755)
#define real_path(p, b) realpath(p, b)
#endif

#define MAX_TARGETS 16
#define MAX_ITEMS 32
#define MAX_BUF 4096

typedef struct {
    char name[128];
    char type[16];
    char entry[256];
    char sources[MAX_ITEMS][256];
    int source_count;
    char includes[MAX_ITEMS][256];
    int include_count;
} Target;

typedef struct {
    char name[128];
    int cpp;
    Target targets[MAX_TARGETS];
    int target_count;
} Project;

static void trim(char *s) {
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
}

static void unquote(char *s) {
    trim(s);
    size_t len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') || (s[0] == '\'' && s[len - 1] == '\''))) {
        s[len - 1] = '\0';
        memmove(s, s + 1, len - 1);
    }
}

static void parse_array(char *val, char out[][256], int *count) {
    if (val[0] != '[') return;
    val++;
    char *end = strrchr(val, ']');
    if (end) *end = '\0';
    char *tok = strtok(val, ",");
    while (tok && *count < MAX_ITEMS) {
        unquote(tok);
        if (tok[0]) strncpy(out[(*count)++], tok, 255);
        tok = strtok(NULL, ",");
    }
}

static Target *get_or_add_target(Project *proj, const char *name) {
    for (int i = 0; i < proj->target_count; i++) {
        if (strcmp(proj->targets[i].name, name) == 0) return &proj->targets[i];
    }
    if (proj->target_count >= MAX_TARGETS) return NULL;
    Target *t = &proj->targets[proj->target_count++];
    memset(t, 0, sizeof(*t));
    strncpy(t->name, name, sizeof(t->name) - 1);
    strcpy(t->type, "bin");
    return t;
}

static int parse_toml(const char *path, Project *proj) {
    memset(proj, 0, sizeof(*proj));
    strcpy(proj->name, "app");
    proj->cpp = 20;

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "Error: cannot open %s\n", path);
        return -1;
    }

    char line[2048];
    int section = 0;
    Target *cur = NULL;

    while (fgets(line, sizeof(line), f)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';
        trim(line);
        if (line[0] == '\0') continue;

        if (line[0] == '[') {
            char *end = strchr(line, ']');
            if (!end) continue;
            *end = '\0';
            const char *sec = line + 1;
            if (strcmp(sec, "project") == 0) {
                section = 1;
                cur = NULL;
            } else if (strncmp(sec, "project.targets.", 16) == 0) {
                section = 2;
                cur = get_or_add_target(proj, sec + 16);
            } else {
                section = 0;
                cur = NULL;
            }
            continue;
        }

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        trim(k);
        trim(v);

        if (section == 1) {
            unquote(v);
            if (strcmp(k, "name") == 0) strncpy(proj->name, v, sizeof(proj->name) - 1);
            else if (strcmp(k, "cpp") == 0) proj->cpp = atoi(v);
        } else if (section == 2 && cur) {
            if (strcmp(k, "type") == 0) {
                unquote(v);
                strncpy(cur->type, v, sizeof(cur->type) - 1);
            } else if (strcmp(k, "entry") == 0) {
                unquote(v);
                strncpy(cur->entry, v, sizeof(cur->entry) - 1);
            } else if (strcmp(k, "sources") == 0) {
                parse_array(v, cur->sources, &cur->source_count);
            } else if (strcmp(k, "include") == 0) {
                parse_array(v, cur->includes, &cur->include_count);
            }
        }
    }

    fclose(f);
    return 0;
}

static int generate_cmake(const Project *proj) {
    char root[MAX_BUF];
    if (!real_path(".", root)) return -1;

    mkdir_p(".tuk");
    FILE *f = fopen(".tuk/CMakeLists.txt", "w");
    if (!f) {
        fprintf(stderr, "Error: cannot write .tuk/CMakeLists.txt\n");
        return -1;
    }

    fprintf(f, "cmake_minimum_required(VERSION 3.16)\n");
    fprintf(f, "project(%s LANGUAGES C CXX)\n", proj->name);
    fprintf(f, "set(CMAKE_CXX_STANDARD %d)\n", proj->cpp);
    fprintf(f, "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n\n");

    for (int i = 0; i < proj->target_count; i++) {
        const Target *t = &proj->targets[i];
        int is_lib = (strcmp(t->type, "lib") == 0);

        if (t->source_count > 0) {
            fprintf(f, "file(GLOB %s_SRCS", t->name);
            for (int j = 0; j < t->source_count; j++) {
                fprintf(f, " \"%s/%s\"", root, t->sources[j]);
            }
            fprintf(f, ")\n");
            fprintf(f, "%s(%s ${%s_SRCS})\n", is_lib ? "add_library" : "add_executable", t->name, t->name);
        } else if (t->entry[0]) {
            fprintf(f, "%s(%s \"%s/%s\")\n", is_lib ? "add_library" : "add_executable", t->name, root, t->entry);
        } else {
            continue;
        }

        if (t->include_count > 0) {
            fprintf(f, "target_include_directories(%s PUBLIC", t->name);
            for (int j = 0; j < t->include_count; j++) {
                fprintf(f, " \"%s/%s\"", root, t->includes[j]);
            }
            fprintf(f, ")\n");
        }
        fprintf(f, "\n");
    }

    fclose(f);
    return 0;
}

int main(int argc, char **argv) {
    Project proj;
    if (parse_toml("tuk.toml", &proj) != 0) return 1;
    if (generate_cmake(&proj) != 0) return 1;

    if (system("cmake -S .tuk -B .tuk/build -DCMAKE_BUILD_TYPE=Release") != 0) return 1;

    if (argc > 1) {
        char cmd[MAX_BUF];
        snprintf(cmd, sizeof(cmd), "cmake --build .tuk/build --target %s", argv[1]);
        return system(cmd);
    }

    return system("cmake --build .tuk/build");
}

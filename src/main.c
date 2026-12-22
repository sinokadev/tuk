#include "package.h"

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

#define MAX_TARGETS 32
#define MAX_ITEMS 64
#define MAX_DEPS 64
#define MAX_VARS 64
#define MAX_BUF 4096

typedef struct {
    char key[128];
    char val[512];
} CMakeVar;

typedef struct {
    char name[128];
    char type[16];
    char entry[256];
    char sources[MAX_ITEMS][256];
    int source_count;
    char includes[MAX_ITEMS][256];
    int include_count;
    char links[MAX_ITEMS][256];
    int link_count;
} Target;

typedef struct {
    char name[128];
    int cpp;
    char default_target[128];
    char deps[MAX_DEPS][512];
    int dep_count;
    char find_packages[MAX_ITEMS][256];
    int find_package_count;
    char subdirs[MAX_ITEMS][256];
    int subdir_count;
    CMakeVar cmake_vars[MAX_VARS];
    int cmake_var_count;
    Target targets[MAX_TARGETS];
    int target_count;
} Project;

typedef struct {
    char name[128];
    char path[MAX_BUF];
    char commit[64];
} ResolvedDep;

static ResolvedDep resolved_deps[MAX_DEPS];
static int resolved_count = 0;

static char visiting[MAX_DEPS][128];
static int visiting_count = 0;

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

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && !(st.st_mode & S_IFDIR);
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

static void parse_dep_array(char *val, char out[][512], int *count) {
    if (val[0] != '[') return;
    val++;
    char *end = strrchr(val, ']');
    if (end) *end = '\0';
    char *tok = strtok(val, ",");
    while (tok && *count < MAX_DEPS) {
        unquote(tok);
        if (tok[0]) strncpy(out[(*count)++], tok, 511);
        tok = strtok(NULL, ",");
    }
}

static void sanitize_name(const char *in, char *out, size_t size) {
    size_t i = 0;
    for (; in[i] && i + 1 < size; i++) {
        char c = in[i];
        out[i] = (c == '/' || c == '\\' || c == ' ' || c == '.') ? '_' : c;
    }
    out[i] = '\0';
}

static void replace_source_dir(const char *val, const char *root, char *out, size_t size) {
    const char *needle = "${CMAKE_CURRENT_SOURCE_DIR}";
    const char *pos = strstr(val, needle);
    if (!pos) {
        snprintf(out, size, "%s", val);
        return;
    }
    size_t prefix = (size_t)(pos - val);
    size_t nlen = strlen(needle);
    snprintf(out, size, "%.*s%s%s", (int)prefix, val, root, pos + nlen);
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

static int parse_tuk_toml(const char *path, Project *proj) {
    memset(proj, 0, sizeof(*proj));
    strcpy(proj->name, "app");
    proj->cpp = 20;

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "Error: cannot open %s\n", path);
        return -1;
    }

    char line[2048];
    /* section: 0=none, 1=[project], 2=[project.targets.*], 3=[project.cmake_vars] */
    int section = 0;
    /* array_mode: 0=none, 1=dependencies, 2=find_packages, 3=subdirectories */
    int array_mode = 0;
    Target *cur = NULL;

    while (fgets(line, sizeof(line), f)) {
        char *comment = strchr(line, '#');
        if (comment && array_mode == 0) *comment = '\0';
        trim(line);
        if (line[0] == '\0') continue;

        if (array_mode != 0) {
            if (strchr(line, ']')) {
                char *end = strchr(line, ']');
                *end = '\0';
                int finished_mode = array_mode;
                array_mode = 0;
                char *tok = strtok(line, ",");
                while (tok) {
                    unquote(tok);
                    if (tok[0]) {
                        if (finished_mode == 1 && proj->dep_count < MAX_DEPS)
                            strncpy(proj->deps[proj->dep_count++], tok, 511);
                        else if (finished_mode == 2 && proj->find_package_count < MAX_ITEMS)
                            strncpy(proj->find_packages[proj->find_package_count++], tok, 255);
                        else if (finished_mode == 3 && proj->subdir_count < MAX_ITEMS)
                            strncpy(proj->subdirs[proj->subdir_count++], tok, 255);
                    }
                    tok = strtok(NULL, ",");
                }
                continue;
            }
            char *tok = strtok(line, ",");
            while (tok) {
                unquote(tok);
                if (tok[0]) {
                    if (array_mode == 1 && proj->dep_count < MAX_DEPS)
                        strncpy(proj->deps[proj->dep_count++], tok, 511);
                    else if (array_mode == 2 && proj->find_package_count < MAX_ITEMS)
                        strncpy(proj->find_packages[proj->find_package_count++], tok, 255);
                    else if (array_mode == 3 && proj->subdir_count < MAX_ITEMS)
                        strncpy(proj->subdirs[proj->subdir_count++], tok, 255);
                }
                tok = strtok(NULL, ",");
            }
            continue;
        }

        if (line[0] == '[') {
            char *end = strchr(line, ']');
            if (!end) continue;
            *end = '\0';
            const char *sec = line + 1;
            if (strcmp(sec, "project") == 0) {
                section = 1;
                cur = NULL;
            } else if (strcmp(sec, "project.cmake_vars") == 0) {
                section = 3;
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
            if (strcmp(k, "dependencies") == 0 && v[0] == '[') {
                if (strchr(v, ']')) {
                    parse_dep_array(v, proj->deps, &proj->dep_count);
                } else {
                    array_mode = 1;
                    char *tok = strtok(v + 1, ",");
                    while (tok && proj->dep_count < MAX_DEPS) {
                        unquote(tok);
                        if (tok[0]) strncpy(proj->deps[proj->dep_count++], tok, 511);
                        tok = strtok(NULL, ",");
                    }
                }
            } else if (strcmp(k, "find_packages") == 0 && v[0] == '[') {
                if (strchr(v, ']')) {
                    parse_array(v, proj->find_packages, &proj->find_package_count);
                } else {
                    array_mode = 2;
                    char *tok = strtok(v + 1, ",");
                    while (tok && proj->find_package_count < MAX_ITEMS) {
                        unquote(tok);
                        if (tok[0]) strncpy(proj->find_packages[proj->find_package_count++], tok, 255);
                        tok = strtok(NULL, ",");
                    }
                }
            } else if (strcmp(k, "subdirectories") == 0 && v[0] == '[') {
                if (strchr(v, ']')) {
                    parse_array(v, proj->subdirs, &proj->subdir_count);
                } else {
                    array_mode = 3;
                    char *tok = strtok(v + 1, ",");
                    while (tok && proj->subdir_count < MAX_ITEMS) {
                        unquote(tok);
                        if (tok[0]) strncpy(proj->subdirs[proj->subdir_count++], tok, 255);
                        tok = strtok(NULL, ",");
                    }
                }
            } else {
                unquote(v);
                if (strcmp(k, "name") == 0) strncpy(proj->name, v, sizeof(proj->name) - 1);
                else if (strcmp(k, "cpp") == 0) proj->cpp = atoi(v);
                else if (strcmp(k, "default_target") == 0) strncpy(proj->default_target, v, sizeof(proj->default_target) - 1);
            }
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
            } else if (strcmp(k, "links") == 0) {
                parse_array(v, cur->links, &cur->link_count);
            }
        } else if (section == 3) {
            unquote(v);
            if (proj->cmake_var_count < MAX_VARS) {
                CMakeVar *cv = &proj->cmake_vars[proj->cmake_var_count++];
                strncpy(cv->key, k, sizeof(cv->key) - 1);
                strncpy(cv->val, v, sizeof(cv->val) - 1);
            }
        }
    }

    fclose(f);
    return 0;
}

static int add_dep_to_toml(const char *path, const char *dep_spec) {
    FILE *in = fopen(path, "r");
    if (!in) return -1;

    char tmp_path[MAX_BUF];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    FILE *out = fopen(tmp_path, "w");
    if (!out) {
        fclose(in);
        return -1;
    }

    char line[2048];
    int in_project = 0;
    int in_deps = 0;
    int inserted = 0;

    while (fgets(line, sizeof(line), in)) {
        char check[2048];
        strncpy(check, line, sizeof(check) - 1);
        check[sizeof(check) - 1] = '\0';
        trim(check);

        if (in_deps) {
            char *close_br = strchr(line, ']');
            if (close_br) {
                *close_br = '\0';
                fputs(line, out);
                fprintf(out, "    \"%s\",\n]%s", dep_spec, close_br + 1);
                in_deps = 0;
                inserted = 1;
                continue;
            }
            fputs(line, out);
            continue;
        }

        if (check[0] == '[') {
            if (in_project && !inserted) {
                fprintf(out, "dependencies = [\n    \"%s\",\n]\n\n", dep_spec);
                inserted = 1;
            }
            in_project = (strcmp(check, "[project]") == 0);
            fputs(line, out);
            continue;
        }

        if (in_project && !inserted && strncmp(check, "dependencies", 12) == 0) {
            const char *after = check + 12;
            while (*after == ' ' || *after == '\t') after++;
            if (*after == '=') {
                after++;
                while (*after == ' ' || *after == '\t') after++;
                if (*after == '[') {
                    char *close_br = strrchr(line, ']');
                    if (close_br) {
                        char inner[2048];
                        char *open_br = strchr(line, '[');
                        size_t inner_len = (size_t)(close_br - open_br - 1);
                        if (inner_len >= sizeof(inner)) inner_len = sizeof(inner) - 1;
                        memcpy(inner, open_br + 1, inner_len);
                        inner[inner_len] = '\0';
                        trim(inner);

                        if (inner[0] == '\0') {
                            fprintf(out, "dependencies = [\n    \"%s\",\n]\n", dep_spec);
                        } else {
                            size_t ilen = strlen(inner);
                            if (inner[ilen - 1] == ',') inner[ilen - 1] = '\0';
                            fprintf(out, "dependencies = [\n    %s,\n    \"%s\",\n]\n", inner, dep_spec);
                        }
                        inserted = 1;
                        continue;
                    } else {
                        in_deps = 1;
                        fputs(line, out);
                        continue;
                    }
                }
            }
        }

        fputs(line, out);
    }

    if (in_project && !inserted) {
        fprintf(out, "\ndependencies = [\n    \"%s\",\n]\n", dep_spec);
    }

    fclose(in);
    fclose(out);

#ifdef _WIN32
    remove(path);
#endif
    if (rename(tmp_path, path) != 0) {
        remove(tmp_path);
        return -1;
    }
    return 0;
}

static int is_visiting(const char *name) {
    for (int i = 0; i < visiting_count; i++) {
        if (strcmp(visiting[i], name) == 0) return 1;
    }
    return 0;
}

static int is_resolved(const char *name) {
    for (int i = 0; i < resolved_count; i++) {
        if (strcmp(resolved_deps[i].name, name) == 0) return 1;
    }
    return 0;
}

static int resolve_deps(const Project *proj) {
    for (int i = 0; i < proj->dep_count; i++) {
        PackageSpec spec;
        if (parse_dep_spec(proj->deps[i], &spec) != 0) {
            fprintf(stderr, "Error: invalid dependency spec '%s'\n", proj->deps[i]);
            return -1;
        }

        if (is_visiting(spec.name)) {
            fprintf(stderr, "Error: circular dependency detected involving '%s'\n", spec.name);
            return -1;
        }
        if (is_resolved(spec.name)) {
            continue;
        }

        char pkg_path[MAX_BUF];
        if (package_fetch(&spec, pkg_path, sizeof(pkg_path)) != 0) {
            return -1;
        }

        if (visiting_count < MAX_DEPS) {
            strncpy(visiting[visiting_count++], spec.name, 127);
        }

        char sub_toml[MAX_BUF];
        snprintf(sub_toml, sizeof(sub_toml), "%s/tuk.toml", pkg_path);
        if (file_exists(sub_toml)) {
            Project sub;
            if (parse_tuk_toml(sub_toml, &sub) != 0) return -1;
            if (resolve_deps(&sub) != 0) return -1;
        }

        visiting_count--;

        if (resolved_count < MAX_DEPS) {
            ResolvedDep *r = &resolved_deps[resolved_count++];
            memset(r, 0, sizeof(*r));
            strncpy(r->name, spec.name, sizeof(r->name) - 1);
            strncpy(r->path, pkg_path, sizeof(r->path) - 1);
            package_get_commit(pkg_path, r->commit, sizeof(r->commit));
        }
    }
    return 0;
}

static void write_lock(void) {
    if (resolved_count == 0) return;
    FILE *f = fopen("tuk.lock", "w");
    if (!f) return;

    for (int i = 0; i < resolved_count; i++) {
        fprintf(f, "[packages.%s]\n", resolved_deps[i].name);
        fprintf(f, "path = \"%s\"\n", resolved_deps[i].path);
        if (resolved_deps[i].commit[0]) {
            fprintf(f, "commit = \"%s\"\n", resolved_deps[i].commit);
        }
        fprintf(f, "\n");
    }
    fclose(f);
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

    fprintf(f, "cmake_minimum_required(VERSION 3.20)\n");
    fprintf(f, "project(%s LANGUAGES C CXX)\n", proj->name);
    fprintf(f, "set(CMAKE_CXX_STANDARD %d)\n", proj->cpp);
    fprintf(f, "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n\n");

    /* 1. [project.cmake_vars] */
    if (proj->cmake_var_count > 0) {
        for (int i = 0; i < proj->cmake_var_count; i++) {
            const CMakeVar *cv = &proj->cmake_vars[i];
            if (strcmp(cv->val, "ON") == 0 || strcmp(cv->val, "OFF") == 0) {
                fprintf(f, "set(%s %s CACHE BOOL \"\" FORCE)\n", cv->key, cv->val);
            } else {
                char resolved_val[MAX_BUF];
                replace_source_dir(cv->val, root, resolved_val, sizeof(resolved_val));
                const char *type = strstr(cv->val, "${CMAKE_CURRENT_SOURCE_DIR}") ? "PATH" : "STRING";
                fprintf(f, "set(%s \"%s\" CACHE %s \"\" FORCE)\n", cv->key, resolved_val, type);
            }
        }
        fprintf(f, "\n");
    }

    /* 2. find_packages */
    if (proj->find_package_count > 0) {
        for (int i = 0; i < proj->find_package_count; i++) {
            fprintf(f, "find_package(%s REQUIRED)\n", proj->find_packages[i]);
        }
        fprintf(f, "\n");
    }

    /* 3. local subdirectories */
    if (proj->subdir_count > 0) {
        for (int i = 0; i < proj->subdir_count; i++) {
            char safe_name[256];
            sanitize_name(proj->subdirs[i], safe_name, sizeof(safe_name));
            fprintf(f, "add_subdirectory(\"%s/%s\" \"${CMAKE_BINARY_DIR}/subdirs/%s\")\n",
                root, proj->subdirs[i], safe_name);
        }
        fprintf(f, "\n");
    }

    /* 4. fetched git dependencies */
    for (int i = 0; i < resolved_count; i++) {
        char cmake_path[MAX_BUF];
        snprintf(cmake_path, sizeof(cmake_path), "%s/CMakeLists.txt", resolved_deps[i].path);
        if (file_exists(cmake_path)) {
            fprintf(f, "add_subdirectory(\"%s\" \"${CMAKE_BINARY_DIR}/deps/%s\")\n",
                resolved_deps[i].path, resolved_deps[i].name);
        }
    }
    if (resolved_count > 0) fprintf(f, "\n");

    /* 5. targets */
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

        if (!is_lib && (resolved_count > 0 || t->link_count > 0)) {
            fprintf(f, "target_link_libraries(%s PRIVATE", t->name);
            for (int j = 0; j < resolved_count; j++) {
                fprintf(f, " %s", resolved_deps[j].name);
            }
            for (int j = 0; j < t->link_count; j++) {
                fprintf(f, " %s", t->links[j]);
            }
            fprintf(f, ")\n");
        }
        fprintf(f, "\n");
    }

    fclose(f);
    return 0;
}

static const Target *find_target(const Project *proj, const char *name) {
    if (proj->target_count == 0) return NULL;
    const char *want = (name && name[0]) ? name : proj->default_target;
    if (!want || !want[0]) return &proj->targets[0];
    for (int i = 0; i < proj->target_count; i++) {
        if (strcmp(proj->targets[i].name, want) == 0) return &proj->targets[i];
    }
    return NULL;
}

static int cmd_init(int argc, char **argv) {
    char dir[MAX_BUF] = ".";
    char name[128] = "";

    if (argc > 0) {
        strncpy(dir, argv[0], sizeof(dir) - 1);
        strncpy(name, argv[0], sizeof(name) - 1);
        mkdir_p(dir);
    } else {
        char cwd[MAX_BUF];
        if (real_path(".", cwd)) {
            char *sep = strrchr(cwd, '/');
            char *bsep = strrchr(cwd, '\\');
            if (bsep && (!sep || bsep > sep)) sep = bsep;
            strncpy(name, sep ? sep + 1 : cwd, sizeof(name) - 1);
        } else {
            strcpy(name, "app");
        }
    }

    char path[MAX_BUF];
    snprintf(path, sizeof(path), "%s/src", dir);
    mkdir_p(path);

    snprintf(path, sizeof(path), "%s/src/main.cpp", dir);
    if (!file_exists(path)) {
        FILE *main_f = fopen(path, "w");
        if (main_f) {
            fprintf(main_f,
                "#include <iostream>\n\n"
                "int main() {\n"
                "    std::cout << \"Hello, %s!\" << std::endl;\n"
                "    return 0;\n"
                "}\n",
                name
            );
            fclose(main_f);
        }
    }

    snprintf(path, sizeof(path), "%s/tuk.toml", dir);
    if (!file_exists(path)) {
        FILE *toml_f = fopen(path, "w");
        if (toml_f) {
            fprintf(toml_f,
                "[project]\n"
                "name = \"%s\"\n"
                "version = \"0.1.0\"\n"
                "cpp = 20\n"
                "default_target = \"%s\"\n"
                "dependencies = []\n\n"
                "[project.targets.%s]\n"
                "type = \"bin\"\n"
                "entry = \"src/main.cpp\"\n",
                name, name, name
            );
            fclose(toml_f);
        }
    }

    snprintf(path, sizeof(path), "%s/.gitignore", dir);
    if (!file_exists(path)) {
        FILE *gitignore_f = fopen(path, "w");
        if (gitignore_f) {
            fprintf(gitignore_f,
                "# auto generated from tuk\n"
                ".tuk/\n"
            );
            fclose(gitignore_f);
        }
    }

    printf("Initialized project '%s'\n", name);
    return 0;
}

static int cmd_add(int argc, char **argv) {
    if (argc < 1) {
        fprintf(stderr, "Usage: tuk-build add <name@git+url[#tag]>\n");
        return 1;
    }

    PackageSpec spec;
    if (parse_dep_spec(argv[0], &spec) != 0) {
        fprintf(stderr, "Error: expected format name@git+url[#tag]\n");
        return 1;
    }

    char pkg_path[MAX_BUF];
    if (package_fetch(&spec, pkg_path, sizeof(pkg_path)) != 0) {
        return 1;
    }

    Project proj;
    if (parse_tuk_toml("tuk.toml", &proj) != 0) return 1;

    int already_in_toml = 0;
    for (int i = 0; i < proj.dep_count; i++) {
        if (strcmp(proj.deps[i], argv[0]) == 0) {
            already_in_toml = 1;
            break;
        }
    }

    if (!already_in_toml) {
        if (add_dep_to_toml("tuk.toml", argv[0]) != 0) {
            fprintf(stderr, "Error: failed to update tuk.toml\n");
            return 1;
        }
        printf("Added \"%s\" to tuk.toml\n", argv[0]);
    } else {
        printf("\"%s\" is already in tuk.toml\n", argv[0]);
    }

    resolved_count = 0;
    visiting_count = 0;
    if (resolve_deps(&proj) != 0) return 1;

    if (!is_resolved(spec.name) && resolved_count < MAX_DEPS) {
        ResolvedDep *r = &resolved_deps[resolved_count++];
        memset(r, 0, sizeof(*r));
        strncpy(r->name, spec.name, sizeof(r->name) - 1);
        strncpy(r->path, pkg_path, sizeof(r->path) - 1);
        package_get_commit(pkg_path, r->commit, sizeof(r->commit));
    }
    write_lock();

    printf("Fetched %s -> %s\n", spec.name, pkg_path);
    return 0;
}

static int do_build(const Project *proj, const Target *t, int release) {
    resolved_count = 0;
    visiting_count = 0;
    if (resolve_deps(proj) != 0) return 1;
    write_lock();

    if (generate_cmake(proj) != 0) return 1;

    char cmd[MAX_BUF];
    snprintf(cmd, sizeof(cmd),
        "cmake -S .tuk -B .tuk/build -DCMAKE_BUILD_TYPE=%s",
        release ? "Release" : "Debug"
    );
    if (system(cmd) != 0) return 1;

    snprintf(cmd, sizeof(cmd),
        "cmake --build .tuk/build --target %s",
        t->name
    );
    return system(cmd);
}

static int cmd_build_or_run(int argc, char **argv, int run_after) {
    int release = 0;
    const char *target_name = NULL;
    int passthrough_idx = -1;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            passthrough_idx = i + 1;
            break;
        }
        if (strcmp(argv[i], "--release") == 0 || strcmp(argv[i], "-r") == 0) {
            release = 1;
        } else if (!target_name) {
            target_name = argv[i];
        }
    }

    Project proj;
    if (parse_tuk_toml("tuk.toml", &proj) != 0) return 1;

    const Target *t = find_target(&proj, target_name);
    if (!t) {
        fprintf(stderr, "Error: target not found\n");
        return 1;
    }

    if (do_build(&proj, t, release) != 0) return 1;
    if (!run_after) return 0;

    if (strcmp(t->type, "lib") == 0) {
        fprintf(stderr, "Error: cannot run library target '%s'\n", t->name);
        return 1;
    }

    char cmd[MAX_BUF];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), ".tuk\\build\\%s.exe", t->name);
#else
    snprintf(cmd, sizeof(cmd), "./.tuk/build/%s", t->name);
#endif

    if (passthrough_idx != -1) {
        for (int i = passthrough_idx; i < argc; i++) {
            strncat(cmd, " ", sizeof(cmd) - strlen(cmd) - 1);
            strncat(cmd, argv[i], sizeof(cmd) - strlen(cmd) - 1);
        }
    }

    return system(cmd);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: tuk-build <init|add|build|run> [args...]\n");
        return 1;
    }

    const char *cmd = argv[1];
    if (strcmp(cmd, "init") == 0) {
        return cmd_init(argc - 2, argv + 2);
    } else if (strcmp(cmd, "add") == 0) {
        return cmd_add(argc - 2, argv + 2);
    } else if (strcmp(cmd, "build") == 0) {
        return cmd_build_or_run(argc - 2, argv + 2, 0);
    } else if (strcmp(cmd, "run") == 0) {
        return cmd_build_or_run(argc - 2, argv + 2, 1);
    }

    fprintf(stderr, "Error: unknown command '%s'\n", cmd);
    return 1;
}

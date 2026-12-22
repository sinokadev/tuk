#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define real_path(p, b) _fullpath(b, p, 4096)
#else
#include <limits.h>
#include <unistd.h>
#define real_path(p, b) realpath(p, b)
#endif

#define MAX_ITEMS 256
#define MAX_BUF 4096

typedef struct {
    char key[128];
    char val[1024];
} Task;

static Task tasks[MAX_ITEMS];
static int task_count = 0;

static char visited[MAX_ITEMS][MAX_BUF];
static int visited_count = 0;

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

static void set_task(const char *key, const char *val) {
    for (int i = 0; i < task_count; i++) {
        if (strcmp(tasks[i].key, key) == 0) {
            strncpy(tasks[i].val, val, sizeof(tasks[i].val) - 1);
            return;
        }
    }
    if (task_count < MAX_ITEMS) {
        strncpy(tasks[task_count].key, key, sizeof(tasks[task_count].key) - 1);
        strncpy(tasks[task_count].val, val, sizeof(tasks[task_count].val) - 1);
        task_count++;
    }
}

static const char *get_task(const char *key) {
    for (int i = 0; i < task_count; i++) {
        if (strcmp(tasks[i].key, key) == 0) return tasks[i].val;
    }
    return NULL;
}

static void get_config_path(char *out, size_t size) {
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    if (base) snprintf(out, size, "%s\\tuk\\tuk.toml", base);
    else snprintf(out, size, "%s\\AppData\\Roaming\\tuk\\tuk.toml", getenv("USERPROFILE"));
#elif __APPLE__
    snprintf(out, size, "%s/Library/Application Support/tuk/tuk.toml", getenv("HOME"));
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) snprintf(out, size, "%s/tuk/tuk.toml", xdg);
    else snprintf(out, size, "%s/.config/tuk/tuk.toml", getenv("HOME"));
#endif
}

static void load_config(const char *path) {
    char resolved[MAX_BUF];
    if (!real_path(path, resolved)) return;

    for (int i = 0; i < visited_count; i++) {
        if (strcmp(visited[i], resolved) == 0) return;
    }
    if (visited_count < MAX_ITEMS) {
        strncpy(visited[visited_count++], resolved, MAX_BUF - 1);
    }

    FILE *f = fopen(resolved, "r");
    if (!f) return;

    char dir[MAX_BUF];
    strncpy(dir, resolved, MAX_BUF - 1);
    char *last_sep = strrchr(dir, '/');
    char *last_bsep = strrchr(dir, '\\');
    if (last_bsep && (!last_sep || last_bsep > last_sep)) last_sep = last_bsep;
    if (last_sep) *last_sep = '\0';

    char includes[MAX_ITEMS][MAX_BUF];
    int inc_count = 0;
    char line[2048];
    int in_tasks = 0;

    while (fgets(line, sizeof(line), f)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';
        trim(line);
        if (line[0] == '\0') continue;

        if (line[0] == '[') {
            in_tasks = (strcmp(line, "[tasks]") == 0);
            continue;
        }

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        trim(k);
        trim(v);

        if (!in_tasks && strcmp(k, "include") == 0 && v[0] == '[') {
            v++;
            char *end = strrchr(v, ']');
            if (end) *end = '\0';
            char *tok = strtok(v, ",");
            while (tok && inc_count < MAX_ITEMS) {
                unquote(tok);
                if (tok[0]) strncpy(includes[inc_count++], tok, MAX_BUF - 1);
                tok = strtok(NULL, ",");
            }
        } else if (in_tasks) {
            unquote(v);
            set_task(k, v);
        }
    }
    fclose(f);

    for (int i = 0; i < inc_count; i++) {
        char next[MAX_BUF];
        if (includes[i][0] == '/' || (strlen(includes[i]) > 1 && includes[i][1] == ':')) {
            snprintf(next, sizeof(next), "%s", includes[i]);
        } else if (access(includes[i], 0) == 0) {
            snprintf(next, sizeof(next), "%s", includes[i]);
        } else {
            snprintf(next, sizeof(next), "%s/%s", dir, includes[i]);
        }
        load_config(next);
    }
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        printf("Usage: tuk <task> [args...]\n");
        return argc < 2 ? 1 : 0;
    }

    char cfg[MAX_BUF];
    get_config_path(cfg, sizeof(cfg));
    load_config(cfg);
    load_config("tuk.toml");

    const char *tpl = get_task(argv[1]);
    if (!tpl) {
        fprintf(stderr, "Error: task '%s' not found\n", argv[1]);
        return 1;
    }

    char args_buf[MAX_BUF] = "";
    for (int i = 2; i < argc; i++) {
        if (i > 2) strncat(args_buf, " ", sizeof(args_buf) - strlen(args_buf) - 1);
        strncat(args_buf, argv[i], sizeof(args_buf) - strlen(args_buf) - 1);
    }

    char cmd[MAX_BUF * 2] = "";
    const char *pos = strstr(tpl, "{args}");
    if (pos) {
        size_t prefix = (size_t)(pos - tpl);
        strncat(cmd, tpl, prefix);
        strncat(cmd, args_buf, sizeof(cmd) - strlen(cmd) - 1);
        strncat(cmd, pos + 6, sizeof(cmd) - strlen(cmd) - 1);
    } else {
        snprintf(cmd, sizeof(cmd), "%s", tpl);
    }

    return system(cmd);
}

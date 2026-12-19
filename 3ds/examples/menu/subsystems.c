/* SPDX-License-Identifier: GPL-3.0-only */
/* Bounded TOML manifests for the SD browser. No heap or stdio. */
#include "subsystems.h"
#include <string.h>

enum { MAX_EXTENSIONS = 16, MAX_CONFIG = 2048 };
typedef struct {
    Subsystem app;
    char folder[256];
    char extensions[MAX_EXTENSIONS][16];
    int count;
} Binding;

static Binding bindings[MAX_SYSTEMS];
static int loaded;

static void spaces(const char **p) {
    while (**p == ' ' || **p == '\t') (*p)++;
}

static void comment(const char **p) {
    if (**p == '#') while (**p && **p != '\n') (*p)++;
}

static void whitespace(const char **p) {
    for (;;) {
        spaces(p);
        comment(p);
        if (**p != '\r' && **p != '\n') return;
        (*p)++;
    }
}

/* The schema needs only printable SD paths and simple extensions. Neither
 * field permits backslashes, escapes or multiline strings. */
static bool string(const char **p, char *out, size_t capacity) {
    char quote = **p;
    if (quote != '"' && quote != '\'') return false;
    (*p)++;
    size_t n = 0;
    while (**p != quote) {
        char c = **p;
        if (c < ' ' || c > '~' || c == '\\' || n + 1 >= capacity) return false;
        out[n++] = c;
        (*p)++;
    }
    (*p)++;
    out[n] = 0;
    return n != 0;
}

static bool folder(const char **p, Binding *binding) {
    if (binding->folder[0]) return false;
    memcpy(binding->folder, "/3dos/", 6);
    char *path = binding->folder + 6;
    if (!string(p, path, sizeof(binding->folder) - 6)) return false;
    size_t part = 0;
    for (const char *s = path;; s++) {
        if (!*s || *s == '/') {
            if (!part || part > 32 || s[-1] == '.' || s[-1] == ' ') return false;
            if (!*s) return true;
            part = 0;
        } else {
            if (strchr(":*?\"<>|", *s)) return false;
            part++;
        }
    }
}

static bool extensions(const char **p, Binding *binding) {
    if (binding->count || **p != '[') return false;
    (*p)++;
    whitespace(p);
    while (**p != ']') {
        if (binding->count == MAX_EXTENSIONS) return false;
        char *ext = binding->extensions[binding->count++];
        if (!string(p, ext, sizeof(binding->extensions[0]))) return false;
        for (char *s = ext; *s; s++) {
            char c = lower(*s);
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '_' && c != '-')
                return false;
        }
        if (!compare(ext, "3dox") || !compare(ext, "toml")) return false;
        whitespace(p);
        if (**p == ']') break;
        if (**p != ',') return false;
        (*p)++;
        whitespace(p);
    }
    (*p)++;
    return binding->count > 0;
}

static bool parse(Binding *binding, const char *p) {
    whitespace(&p);
    while (*p) {
        const char *key = p;
        while (*p >= 'a' && *p <= 'z') p++;
        size_t n = p - key;
        spaces(&p);
        if (*p != '=') return false;
        p++;
        spaces(&p);
        if (n == 4 && !memcmp(key, "path", 4)) {
            if (!folder(&p, binding)) return false;
        } else if (n == 10 && !memcmp(key, "extensions", 10)) {
            if (!extensions(&p, binding)) return false;
        } else return false;
        spaces(&p);
        comment(&p);
        if (*p && *p != '\n' && *p != '\r') return false;
        whitespace(&p);
    }
    return binding->count && binding->folder[0];
}

int load_subsystems(d3_dir_entry *scratch, int capacity) {
    loaded = 1;
    bindings[0] = (Binding){
        .app.name = "wemu", .folder = "/3dos/games/windows", .extensions = {"exe"}, .count = 1
    };
    int n = d3_read_dir(SUBSYSTEMS, scratch, capacity);
    if (n == D3_EXEC_NOT_FOUND) return 0;
    if (n < 0) return n;
    int skipped = n > capacity;
    for (int i = 0; i < n && i < capacity; i++) {
        const char *file = scratch[i].name;
        if (scratch[i].attributes & (D3_ATTR_DIR | D3_ATTR_HIDDEN | D3_ATTR_SYSTEM)) continue;
        size_t len = strlen(file);
        if (len <= 5 || compare(file + len - 5, ".toml") || strchr(file, '?')) continue;
        if (!compare(file, "wemu.toml")) continue;
        if (loaded == MAX_SYSTEMS) { skipped++; continue; }
        Binding *binding = &bindings[loaded];
        memset(binding, 0, sizeof(*binding));
        memcpy(binding->app.name, file, len - 5);
        char path[sizeof(SUBSYSTEMS) + 33] = SUBSYSTEMS "/";
        char data[MAX_CONFIG + 1];
        memcpy(path + sizeof(SUBSYSTEMS), file, len + 1);
        int size = d3_read_file(path, data, MAX_CONFIG);
        memcpy(path + sizeof(SUBSYSTEMS) + len - 5, ".3dox", 6);
        d3_dir_entry app;
        if (size > 0 && !d3_metadata(path, &app) &&
                !(app.attributes & (D3_ATTR_DIR | D3_ATTR_HIDDEN | D3_ATTR_SYSTEM))) {
            data[size] = 0;
            if (strlen(data) == (size_t)size && parse(binding, data)) {
                loaded++;
                continue;
            }
        }
        d3_debug_log("Skipping subsystem configuration ");
        d3_debug_log(file);
        d3_debug_log("\n");
        skipped++;
    }
    return skipped;
}

void reset_overrides(void) {
    for (int i = 0; i < loaded; i++) {
        Subsystem *app = &bindings[i].app;
        app->local = false;
        size_t len = strlen(app->name);
        memcpy(app->image, SUBSYSTEMS "/", sizeof(SUBSYSTEMS));
        memcpy(app->image + sizeof(SUBSYSTEMS), app->name, len);
        memcpy(app->image + sizeof(SUBSYSTEMS) + len, ".3dox", 6);
    }
}

void override_subsystem(const char *name, const char *path) {
    for (int i = 0; i < loaded; i++) {
        Subsystem *app = &bindings[i].app;
        if (!app->local && !compare(name, app->image + sizeof(SUBSYSTEMS))) {
            memcpy(app->image, path, strlen(path) + 1);
            app->local = true;
        }
    }
}

static size_t preference(const char *dir, const char *path) {
    size_t i = 0;
    while (path[i] && lower(dir[i]) == lower(path[i])) i++;
    return !path[i] && (!dir[i] || dir[i] == '/') ? i : 0;
}

/* Rank the longest whole-folder prefix first. Every candidate remains
 * selectable, including bindings from other folders and tied preferences. */
int match_subsystems(const char *dir, const char *name, const Subsystem **out) {
    const char *ext = NULL;
    for (const char *p = name; *p; p++) if (*p == '.') ext = p + 1;
    if (!ext || !*ext) return 0;
    int count = 0;
    size_t rank[MAX_SYSTEMS];
    for (int i = 0; i < loaded; i++) {
        const Binding *binding = &bindings[i];
        for (int j = 0; j < binding->count; j++) {
            if (compare(ext, binding->extensions[j])) continue;
            size_t score = preference(dir, binding->folder);
            int pos = count++;
            while (pos && (rank[pos - 1] < score ||
                    (rank[pos - 1] == score && compare(out[pos - 1]->name, binding->app.name) > 0))) {
                out[pos] = out[pos - 1];
                rank[pos] = rank[pos - 1];
                pos--;
            }
            out[pos] = &binding->app;
            rank[pos] = score;
            break;
        }
    }
    return count;
}

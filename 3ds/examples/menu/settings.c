/* SPDX-License-Identifier: GPL-3.0-only */
#include "settings.h"
#include <3dos.h>
#include <string.h>

#define SETTINGS "/3dos/settings.toml"
#define PREFIX "brightness = "
enum { LIMIT = 4096 };

typedef struct {
    char text[LIMIT + 1];
    int length, start, end, value;
} Document;

static char *spaces(char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

/* One decimal key in the TOML root. Keep comments, other keys and tables
 * verbatim. Refuse ambiguous input instead of replacing the whole file. */
static bool read_settings(Document *doc) {
    int n = d3_read_file(SETTINGS, doc->text, LIMIT);
    if (n < 0 && n != D3_EXEC_NOT_FOUND) return false;
    doc->length = n < 0 ? 0 : n;
    doc->text[doc->length] = 0;
    doc->value = -1;
    if (strlen(doc->text) != (size_t)doc->length) return false;
    /* A line inside a multiline string can look like a root assignment. */
    for (int i = 0; i + 2 < doc->length; i++) {
        char c = doc->text[i];
        if ((c == '"' || c == '\'') && c == doc->text[i + 1] && c == doc->text[i + 2])
            return false;
    }
    for (char *line = doc->text; *line;) {
        char *p = spaces(line);
        line = strchr(p, '\n');
        if (!line) line = doc->text + doc->length;
        else line++;
        if (*p == '[') break;
        if (*p == '#' || *p == '\r' || *p == '\n' || !*p) continue;
        if (line - p < 11 || memcmp(p, "brightness", 10) || !strchr(" \t=", p[10])) continue;
        p = spaces(p + 10);
        if (*p != '=' || doc->value >= 0) return false;
        p = spaces(p + 1);
        doc->start = p - doc->text;
        if (*p == '+') p++;
        if (*p < '0' || *p > '9') return false;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return false;
        int level = 0;
        do {
            level = 10 * level + *p++ - '0';
            if (level > 100) return false;
        } while (*p >= '0' && *p <= '9');
        doc->end = p - doc->text;
        p = spaces(p);
        if (*p && *p != '#' && *p != '\n' && *p != '\r') return false;
        doc->value = level;
    }
    return true;
}

void load_brightness(void) {
    Document doc;
    if (read_settings(&doc) && doc.value >= 0)
        d3_set_brightness(doc.value);
}

static int32_t write_settings(void *context) {
    int level = *(const unsigned *)context;
    Document doc;
    if (!read_settings(&doc)) return -1;
    if (doc.value == level) return 0;

    /* Update just the digits, or insert a root key before any tables. */
    char line[] = PREFIX "100\n";
    char *digits = line + sizeof(PREFIX) - 1;
    char *end = digits;
    if (level == 100) *end++ = '1';
    if (level >= 10) *end++ = '0' + level / 10 % 10;
    *end++ = '0' + level % 10;
    char *start = digits;
    if (doc.value < 0) {
        doc.start = doc.end = 0;
        start = line;
        *end++ = '\n';
    }
    int size = end - start;
    int length = doc.length + size - (doc.end - doc.start);
    if (length > LIMIT) return -1;
    memmove(doc.text + doc.start + size, doc.text + doc.end, doc.length - doc.end);
    memcpy(doc.text + doc.start, start, size);

    return d3_replace_file(SETTINGS, doc.text, length);
}

bool save_brightness(unsigned level) {
    return level <= 100 && d3_with_mount(write_settings, &level) == 0;
}

/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <3dos.h>

#define SUBSYSTEMS "/3dos/subsystems"
#define WEMU SUBSYSTEMS "/wemu.3dox"
enum { MAX_SYSTEMS = 32 };

typedef struct {
    char name[D3_NAME_BYTES + 1 - 5];
    char image[256];
    bool local;
} Subsystem;

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int compare(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) - lower(*b);
}

/* Use the browser's directory buffer before filling it with the current folder. */
int load_subsystems(d3_dir_entry *scratch, int capacity);
void reset_overrides(void);
void override_subsystem(const char *name, const char *path);
int match_subsystems(const char *dir, const char *name, const Subsystem **out);

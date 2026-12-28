/* SPDX-License-Identifier: GPL-3.0-only */
/* Browse the console SD and launch native images or subsystem clients. */
#include "subsystems.h"
#include "labels.h"
#include "sticks.h"
#include "settings.h"
#include <string.h>

#define BG D3_RGB(19, 23, 38)
#define CARD D3_RGB(35, 44, 65)
#define TEXT D3_RGB(251, 247, 228)
#define GRAY D3_RGB(168, 185, 208)
#define MINT D3_RGB(74, 232, 191)
#define GOLD D3_RGB(255, 208, 99)
#define RED D3_RGB(255, 132, 108)
#define BLUE D3_RGB(131, 193, 255)

#define HOME "/3dos"
#define WIFI HOME "/__sys/wifi.3dox"

enum { BRIGHTNESS, USB, INPUTS, WIRELESS, STICKS, OPTION_COUNT };
enum { CAPACITY = 4096, ROWS = 5, PATH_BYTES = D3_PATH_BYTES + 1 };
static const char *message;
static int option, brightness, initial_brightness;
static bool settings, dragging, scanned, truncated, calibrating;
static char current_dir[PATH_BYTES] = HOME;
static const Subsystem *choices[MAX_SYSTEMS], *preferred[ROWS];
static int choice_count, choice;
static bool systems_loaded;
static d3_dir_entry entries[CAPACITY];
static int count, selected;
static d3_icon icons[ROWS];
static bool has_icon[ROWS];
/* Private tag for a same-name 3DOX in an application directory. */
enum { BUNDLE = 0x80 };

static bool same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void report(int result) {
    switch (result) {
        case D3_EXEC_PATH: message = "Invalid SD path"; break;
        case D3_EXEC_ARGS: message = "Invalid arguments"; break;
        case D3_EXEC_SD: message = "Cannot mount SD"; break;
        case D3_EXEC_TARGET: message = "Expected an application image"; break;
        case D3_EXEC_NOT_FOUND: message = "Application not found"; break;
        case D3_EXEC_BAD_IMAGE: message = "Invalid 3DOX or CRC"; break;
        case D3_EXEC_CLOSE: message = "File or directory close failed"; break;
        case D3_EXEC_UNMOUNT: message = "SD unmount failed"; break;
        case D3_EXEC_BUSY: message = "Busy, please retry"; break;
        case D3_EXEC_DEBUG_REQUIRED: message = "Target needs D3_DEBUG=1"; break;
        default: message = "SD read failed"; break;
    }
    d3_debug_log(message);
    d3_debug_log("\n");
}

static bool save_changes(void) {
    if (brightness == initial_brightness) return true;
    if (!save_brightness(brightness)) {
        message = "Could not save /3dos/settings.toml";
        d3_debug_log("Could not save /3dos/settings.toml\n");
        return false;
    }
    initial_brightness = brightness;
    return true;
}

static const char *number(char buf[11], uint32_t value);

/* Over the page that is already up. The card is busy, so only resident glyphs. */
static void show_loading(uint32_t done, uint32_t total) {
    /* In place of the hints below the card. */
    enum { X = 18, Y = 190, WIDE = 364 };
    if (total < 1024 * 1024 || !d3_3ds_copy_front_to_back()) return;
    d3_fill_rect(D3_TOP, 0, Y, D3_TOP_WIDTH, D3_HEIGHT - Y, BG);
    d3_text(D3_TOP, X + 4, Y + 6, 1, TEXT, "Loading");
    char buf[11];
    const char *percent = number(buf, done / 1024 * 100 / (total / 1024));
    d3_text(D3_TOP, X + WIDE - 10 - 6 * strlen(percent), Y + 6, 1, MINT, percent);
    d3_text(D3_TOP, X + WIDE - 10, Y + 6, 1, MINT, "%");
    d3_fill_rect(D3_TOP, X, Y + 22, WIDE, 10, CARD);
    d3_fill_rect(D3_TOP, X, Y + 22, (int)(done / 1024 * WIDE / (total / 1024)), 10, MINT);
    d3_present();
}

static void launch(const char *path, int argc, const char *const argv[]) {
    if (!settings || save_changes()) report(d3_exec(path, argc, argv));
}

static void keys(bool monitor) {
    const char *args[] = {monitor ? "inputs" : "keys"};
    launch("/3dos/hello.3dox", 1, args);
}

static void open_wifi(void) {
    if (!save_changes()) return;
    int code = d3_exec(WIFI, 0, NULL);
    if (code == D3_EXEC_NOT_FOUND) message = "Install /3dos/__sys/wifi.3dox to set up Wi-Fi.";
    else report(code);
}

static void list_apps(void) {
    d3_app apps[64];
    int found = d3_list_apps(apps, 64);
    if (found < 0) { report(found); return; }
    d3_debug_log(found ? "SD applications\n" : "No SD applications\n");
    for (int i = 0; i < found && i < 64; i++) {
        d3_debug_log(apps[i].path);
        d3_debug_log("\n");
    }
    if (found > 64) d3_debug_log("Showing first 64 files\n");
}

static void open_sticks(void) {
    if (!scanned) d3_3ds_load_stick_calibration();
    sticks_open();
    calibrating = true;
}

static void command(char *line) {
    if (same(line, "keys")) keys(false);
    else if (same(line, "inputs")) keys(true);
    else if (same(line, "sticks")) open_sticks();
    else if (same(line, "wifi")) open_wifi();
    else if (same(line, "wemu")) launch(WEMU, 0, NULL);
    else if (same(line, "list")) list_apps();
    else if (same(line, "help")) d3_debug_log("keys | wemu | inputs | sticks | wifi | list | run /path.3dox [args...]\n");
    else if (line[0] == 'r' && line[1] == 'u' && line[2] == 'n' && line[3] == ' ') {
        const char *argv[32];
        int argc = 0;
        for (char *p = line + 4; *p;) {
            while (*p == ' ') p++;
            if (!*p) break;
            if (argc == 32) { report(D3_EXEC_ARGS); return; }
            bool quoted = *p == '"';
            if (quoted) p++;
            argv[argc++] = p;
            while (*p && *p != (quoted ? '"' : ' ')) p++;
            if (quoted && (!*p || (p[1] && p[1] != ' '))) {
                report(D3_EXEC_ARGS);
                return;
            }
            if (*p) *p++ = 0;
        }
        if (argc) launch(argv[0], argc - 1, argv + 1);
        else report(D3_EXEC_PATH);
    } else d3_debug_log("Unknown command. Try help.\n");
}

static bool folder(const d3_dir_entry *entry) {
    return entry->attributes & D3_ATTR_DIR;
}

static bool extension(const char *name, const char *suffix) {
    size_t n = strlen(name), size = strlen(suffix);
    return n >= size && !compare(name + n - size, suffix);
}

/* The application cannot write the idle menu slot. Reloading this same menu
 * preserves its NOINIT reservation, even though the SDK replaces argv.
 * Consume the request before either launch, including on errors and resets. */
typedef struct {
    uint32_t tag;
    char target[PATH_BYTES], after[PATH_BYTES];
} ReturnPath;
static volatile ReturnPath pending __attribute__((section(".noinit")));

static int forward_launch(int argc, char **argv) {
    const uint32_t tag = 0x31523344; /* D3R1 */
    bool returning = argc == 2 && pending.tag == tag;
    pending.tag = 0;
    if (returning) {
        ReturnPath saved = pending;
        if (!saved.target[PATH_BYTES - 1] && !saved.after[PATH_BYTES - 1]
                && same(argv[1], saved.target))
            return d3_exec(saved.after, 0, NULL);
    }
    if (argc != 3) return 0;
    const char *target = argv[1], *after = argv[2];
    if (target[0] != '/' || after[0] != '/' || strlen(target) >= PATH_BYTES ||
            strlen(after) >= PATH_BYTES || !extension(target, ".3dox") ||
            !extension(after, ".3dox")) return D3_EXEC_PATH;
    if (!compare(after, HOME "/menu.3dox")) return d3_exec(target, 0, NULL);

    d3_dir_entry entry;
    int result = d3_metadata(after, &entry);
    if (result < 0) return result;
    if (entry.attributes & D3_ATTR_DIR) return D3_EXEC_PATH;
    ReturnPath request = {0};
    memcpy(request.target, target, strlen(target) + 1);
    memcpy(request.after, after, strlen(after) + 1);
    pending = request;
    pending.tag = tag;
    result = d3_exec(target, 0, NULL);
    pending.tag = 0;
    return result;
}

static bool before(const d3_dir_entry *x, const d3_dir_entry *y) {
    if (folder(x) != folder(y)) return folder(x);
    return compare(x->name, y->name) < 0;
}

/* Shell sort keeps the launcher freestanding with constant stack space. */
static void sort_entries(void) {
    for (int gap = count / 2; gap; gap /= 2) {
        for (int i = gap; i < count; i++) {
            d3_dir_entry item = entries[i];
            int j = i;
            while (j >= gap && before(&item, &entries[j - gap])) {
                entries[j] = entries[j - gap];
                j -= gap;
            }
            entries[j] = item;
        }
    }
}

static bool path_for(const d3_dir_entry *entry, char *path) {
    size_t length = strlen(current_dir), name = strlen(entry->name);
    size_t extra = (entry->attributes & BUNDLE) ? name + 6 : 0;
    if (length + (length > 1) + name + extra >= PATH_BYTES) return false;
    memcpy(path, current_dir, length);
    if (length > 1) path[length++] = '/';
    memcpy(path + length, entry->name, name + 1);
    if (extra) {
        path[length + name] = '/';
        memcpy(path + length + name + 1, entry->name, name);
        memcpy(path + length + name * 2 + 1, ".3dox", 6);
    }
    return true;
}

static bool guest(const d3_dir_entry *entry) {
    return !(entry->attributes & (BUNDLE | D3_ATTR_DIR)) && !extension(entry->name, ".3dox");
}

static void load_labels(void) {
    labels_add(current_dir);
    if (choice_count) {
        labels_add(entries[selected].name);
        int first = choice / ROWS * ROWS;
        for (int i = first; i < first + ROWS && i < choice_count; i++)
            labels_add(choices[i]->name);
    } else {
        int first = selected / ROWS * ROWS;
        for (int row = 0; row < ROWS && first + row < count; row++) {
            labels_add(entries[first + row].name);
            if (preferred[row]) labels_add(preferred[row]->name);
        }
    }
    if (!labels_load()) message = "Check /3dos/fonts/mono12.bin and press X";
}

/* Read a subsystem icon only once per page, even for several guest files. */
static int32_t load_icons(void *unused) {
    (void)unused;
    int first = selected / ROWS * ROWS;
    for (int row = 0; row < ROWS && first + row < count; row++) {
        const d3_dir_entry *entry = &entries[first + row];
        char path[PATH_BYTES];
        preferred[row] = NULL;
        if (guest(entry)) {
            const Subsystem *matches[MAX_SYSTEMS];
            match_subsystems(current_dir, entry->name, matches);
            preferred[row] = matches[0];
            int other = 0;
            while (other < row && preferred[other] != preferred[row]) other++;
            if (other == row) {
                has_icon[row] = d3_read_icon(preferred[row]->image, &icons[row]) == 1;
            } else {
                has_icon[row] = has_icon[other];
                if (has_icon[row]) icons[row] = icons[other];
            }
        } else {
            has_icon[row] = !folder(entry) && path_for(entry, path)
                    && d3_read_icon(path, &icons[row]) == 1;
        }
    }
    load_labels();
    return 0;
}

static void check_bundle(d3_dir_entry *entry) {
    if (strlen(entry->name) + 5 > D3_NAME_BYTES) return;
    d3_dir_entry target;
    char path[PATH_BYTES];
    d3_dir_entry candidate = *entry;
    candidate.attributes = BUNDLE;
    if (path_for(&candidate, path) && d3_metadata(path, &target) == 0
            && !(target.attributes & (D3_ATTR_HIDDEN | D3_ATTR_SYSTEM | D3_ATTR_DIR))) {
        entry->attributes = BUNDLE;
        entry->size = target.size;
    }
}

struct scan_request { const char *path, *focus; };

static int32_t read_folder(void *context) {
    const struct scan_request *request = context;
    const char *path = request->path;
    if (!systems_loaded) {
        d3_3ds_load_stick_calibration();
        if (!scanned && !d3_debug_active()) load_brightness();
        int skipped = load_subsystems(entries, CAPACITY);
        if (skipped < 0) return skipped;
        if (skipped) message = "Skipped invalid or excess subsystem configurations";
        systems_loaded = true;
    }
    reset_overrides();
    int total = d3_read_dir(path, entries, CAPACITY);
    if (total < 0) return total;
    if (path != current_dir) memcpy(current_dir, path, strlen(path) + 1);
    bool home = !compare(path, HOME);
    truncated = total > CAPACITY;
    for (int i = 0; i < total && i < CAPACITY; i++) {
        d3_dir_entry *entry = &entries[i];
        entry->attributes &= ~BUNDLE;
        const char *name = entry->name;
        if (entry->attributes & (D3_ATTR_HIDDEN | D3_ATTR_SYSTEM)) continue;
        if (!*name || same(name, ".") || same(name, "..") || strchr(name, '?')) continue;
        if (folder(entry)) {
            if (home && !compare(name, "__sys")) continue;
            if (home) check_bundle(entry);
        } else if (extension(name, ".3dox")) {
            if (home && !compare(name, "menu.3dox")) continue;
            char local[PATH_BYTES];
            if (compare(current_dir, SUBSYSTEMS) && path_for(entry, local))
                override_subsystem(name, local);
        } else {
            const Subsystem *matches[MAX_SYSTEMS];
            if (!match_subsystems(current_dir, name, matches)) continue;
        }
        entries[count++] = *entry;
    }
    sort_entries();
    if (request->focus) {
        for (int i = 0; i < count; i++)
            if (!compare(entries[i].name, request->focus)) selected = i;
    }
    return load_icons(NULL);
}

/* Scan, check application folders and read icons under a single SD mount. */
static bool scan(const char *path, const char *focus) {
    struct scan_request request = {path, focus};
    message = NULL;
    choice_count = 0;
    count = selected = 0;
    int result = d3_with_mount(read_folder, &request);
    scanned = result >= 0;
    if (!scanned) {
        count = selected = 0;
        report(result);
    }
    return scanned;
}

static void refresh(void) {
    systems_loaded = false;
    labels_reset();
    char focus[D3_NAME_BYTES + 1] = "";
    if (count) memcpy(focus, entries[selected].name, sizeof(focus));
    scan(current_dir, focus);
}

/* A returning application may pass its absolute path to restore the cursor. */
static bool locate(const char *path) {
    size_t n = strlen(path);
    if (path[0] != '/' || n >= PATH_BYTES || path[n - 1] == '/') return false;
    const char *slash = path + n;
    while (*slash != '/') slash--;
    char parent[PATH_BYTES];
    size_t length = slash == path ? 1 : (size_t)(slash - path);
    memcpy(parent, path, length);
    parent[length] = 0;
    return scan(parent, slash + 1);
}

static void open_selected(void) {
    const d3_dir_entry *entry = &entries[selected];
    char path[PATH_BYTES];
    if (!path_for(entry, path)) {
        message = "Path exceeds 255 bytes";
        return;
    }
    if (folder(entry)) scan(path, NULL);
    else if (!guest(entry)) launch(path, 0, NULL);
    else {
        if (!choice_count) {
            choice = 0;
            choice_count = match_subsystems(current_dir, entry->name, choices);
            if (choice_count != 1) {
                load_labels();
                return;
            }
        }
        const Subsystem *player = choices[choice];
        const char *arg = path;
        d3_debug_log(player->image);
        d3_debug_log("\n");
        int result = d3_exec(player->image, 1, &arg);
        choice_count = 0;
        load_labels();
        if (player->local && result == D3_EXEC_BAD_IMAGE)
            message = "Invalid local subsystem image or CRC";
        else if (result == D3_EXEC_NOT_FOUND)
            message = "Subsystem missing. Check the SD card and press X.";
        else report(result);
    }
}

static bool back(const Controls *in) {
    return in->pressed & D3_BUTTON_B ||
            (in->tapped && in->y < 36 && in->x >= 240);
}

/* The file list and subsystem picker have the same five-row touch targets. */
static bool navigate(const Controls *in, int *index, int total) {
    bool touch = in->tapped;
    int pos = *index;
    if (in->pressed & D3_BUTTON_DPAD_UP) pos = (pos + total - 1) % total;
    if (in->pressed & D3_BUTTON_DPAD_DOWN) pos = (pos + 1) % total;
    if (pos >= ROWS && ((in->pressed & D3_BUTTON_DPAD_LEFT)
            || (touch && in->y >= 208 && in->x < 64))) pos -= ROWS;
    if (pos / ROWS < (total - 1) / ROWS && ((in->pressed & D3_BUTTON_DPAD_RIGHT)
            || (touch && in->y >= 208 && in->x >= 256)))
        pos = pos + ROWS < total ? pos + ROWS : total - 1;
    bool open = in->pressed & D3_BUTTON_A;
    if (touch && in->x >= 12 && in->x < 308 && in->y >= 36 && in->y < 206) {
        int y = in->y - 36;
        int item = pos / ROWS * ROWS + y / 34;
        if (y % 34 < 30 && item < total) {
            pos = item;
            open = true;
        }
    }
    *index = pos;
    return open;
}

static void files_input(const Controls *in) {
    if ((in->pressed & D3_BUTTON_X) || (!scanned && ((in->pressed & D3_BUTTON_A) || in->tapped))) {
        refresh();
        return;
    }
    if (back(in)) {
        if (current_dir[1]) {
            char path[PATH_BYTES];
            memcpy(path, current_dir, sizeof(path));
            locate(path);
        }
        return;
    }
    if (!count) return;
    int old = selected;
    bool open = navigate(in, &selected, count);
    if (old != selected) message = NULL;
    if (old / ROWS != selected / ROWS) {
        memset(has_icon, 0, sizeof(has_icon));
        memset(preferred, 0, sizeof(preferred));
        int result = d3_with_mount(load_icons, NULL);
        if (result < 0) { report(result); return; }
    }
    if (open) open_selected();
}

static const char *number(char buf[11], uint32_t value) {
    char *p = buf + 10;
    *p = 0;
    do {
        *--p = '0' + value % 10;
        value /= 10;
    } while (value);
    return p;
}

static void draw_icon(int screen, int x, int y, int scale, int index) {
    int row = index % ROWS;
    if (has_icon[row]) {
        for (int sy = 0; sy < 24; sy++) {
            for (int sx = 0; sx < 24; sx++) {
                uint16_t c = icons[row].pixels[sy][sx];
                if (!(c & 0x8000)) continue;
                uint16_t rgb = ((c & 0x7fe0) << 1) | ((c >> 4) & 0x20) | (c & 31);
                d3_fill_rect(screen, x + sx * scale, y + sy * scale, scale, scale, rgb);
            }
        }
        return;
    }
    const d3_dir_entry *entry = &entries[index];
    if (folder(entry)) {
        d3_fill_rect(screen, x + 2 * scale, y + 4 * scale, 8 * scale, 4 * scale, GOLD);
        d3_fill_rect(screen, x + 2 * scale, y + 6 * scale, 20 * scale, 14 * scale, GOLD);
        d3_fill_rect(screen, x + 2 * scale, y + 9 * scale, 20 * scale, scale, CARD);
    } else {
        bool file = guest(entry);
        d3_color color = file ? BLUE : MINT;
        d3_fill_rect(screen, x + 2 * scale, y + 3 * scale, 20 * scale, 18 * scale, color);
        d3_fill_rect(screen, x + 4 * scale, y + 7 * scale, 16 * scale, 12 * scale, BG);
        d3_text(screen, x + 7 * scale, y + 10 * scale, scale, color, file ? ">" : "3D");
    }
}

static void draw_files(void) {
    int first = selected / ROWS * ROWS;
    d3_fill_rect(D3_TOP, 18, 45, 364, 136, CARD);
    label(D3_TOP, 34, 66, 330, false, true, GRAY, current_dir);
    if (count) {
        const d3_dir_entry *entry = &entries[selected];
        bool dir = folder(entry), file = guest(entry);
        d3_color color = dir ? GOLD : file ? BLUE : MINT;
        draw_icon(D3_TOP, 34, 87, 3, selected);
        label(D3_TOP, 126, 108, 240, true, false, TEXT, entry->name);
        if (file) {
            const Subsystem *player = preferred[selected % ROWS];
            label(D3_TOP, 126, 135, 138, false, false, color, player ? player->name : "Game");
            d3_text(D3_TOP, 126, 151, 1, GRAY, player && player->local ? "LOCAL SUBSYSTEM" : "SUBSYSTEM");
        } else d3_text(D3_TOP, 126, 140, 1, color, dir ? "FOLDER" : "NATIVE  /  3DOX");
        if (!dir) {
            char buf[11];
            const char *size = number(buf, entry->size);
            d3_text(D3_TOP, 326 - 6 * strlen(size), 140, 1, GRAY, size);
            d3_text(D3_TOP, 332, 140, 1, GRAY, "bytes");
        }
    } else {
        d3_text(D3_TOP, 34, 98, 2, TEXT, scanned ? "No launchable files" : "SD browser");
        d3_text(D3_TOP, 34, 146, 1, GRAY, scanned ? "Add folders, 3DOX apps or supported games" :
                "Press X to read the console SD card");
    }
    const char *hint = truncated && scanned ? "Only the first 4096 entries were scanned" :
            "A  Open     B  Up     X  Refresh     START  Settings";
    d3_text(D3_TOP, 22, 204, 1, message ? RED : GRAY, message ? message : hint);

    label(D3_BOTTOM, 14, 19, 216, false, true, GRAY, current_dir);
    if (current_dir[1]) d3_text(D3_BOTTOM, 270, 15, 1, MINT, "B  Up");
    for (int row = 0; row < ROWS && first + row < count; row++) {
        int y = 36 + 34 * row;
        const d3_dir_entry *entry = &entries[first + row];
        bool active = selected == first + row;
        bool dir = folder(entry), file = guest(entry);
        d3_color color = dir ? GOLD : file ? BLUE : MINT;
        d3_fill_rect(D3_BOTTOM, 12, y, 296, 30, active ? D3_RGB(48, 62, 90) : CARD);
        if (active) d3_fill_rect(D3_BOTTOM, 12, y, 4, 30, color);
        draw_icon(D3_BOTTOM, 22, y + 3, 1, first + row);
        label(D3_BOTTOM, 54, y + 15, 204, true, false, TEXT, entry->name);
        d3_text(D3_BOTTOM, 264, y + 11, 1, color, dir ? "DIR >" : file ? "OPEN" : "3DOX");
    }
    if (!count) d3_text(D3_BOTTOM, 88, 108, 1, GRAY, scanned ? "No launchable files" : "Tap to read the SD card");
    d3_text(D3_BOTTOM, 20, 219, 1, first ? MINT : GRAY, "< Prev");
    d3_text(D3_BOTTOM, 115, 219, 1, TEXT, "START  Settings");
    d3_text(D3_BOTTOM, 264, 219, 1, first + ROWS < count ? MINT : GRAY, "Next >");
}

static void draw_choices(void) {
    const Subsystem *player = choices[choice];
    const char *file = entries[selected].name;
    d3_fill_rect(D3_TOP, 18, 45, 364, 136, CARD);
    d3_text(D3_TOP, 34, 62, 1, MINT, "OPEN WITH");
    label(D3_TOP, 34, 96, 324, true, false, TEXT, file);
    d3_text(D3_TOP, 34, 124, 1, BLUE, player->local ? "LOCAL SUBSYSTEM" : "SUBSYSTEM");
    label(D3_TOP, 34, 149, 324, false, true, TEXT, player->image);
    d3_text(D3_TOP, 22, 204, 1, GRAY, "Up / Down  Choose    A  Open    B  Cancel");
    d3_text(D3_BOTTOM, 14, 15, 1, TEXT, "Choose a subsystem");
    d3_text(D3_BOTTOM, 250, 15, 1, MINT, "B  Cancel");
    int first = choice / ROWS * ROWS;
    for (int row = 0; row < ROWS && first + row < choice_count; row++) {
        const Subsystem *item = choices[first + row];
        int y = 36 + 34 * row;
        bool active = choice == first + row;
        d3_fill_rect(D3_BOTTOM, 12, y, 296, 30, active ? D3_RGB(48, 62, 90) : CARD);
        if (active) d3_fill_rect(D3_BOTTOM, 12, y, 4, 30, MINT);
        label(D3_BOTTOM, 26, y + 15, 216, true, false, TEXT, item->name);
        if (item->local) d3_text(D3_BOTTOM, 262, y + 11, 1, GOLD, "LOCAL");
    }
    if (first) d3_text(D3_BOTTOM, 20, 219, 1, MINT, "< Prev");
    if (first + ROWS < choice_count) d3_text(D3_BOTTOM, 264, 219, 1, MINT, "Next >");
}

enum { SETTING_Y = 112, SETTING_STEP = 32 };

static void draw_settings(void) {
    static const char *const labels[] = {"Brightness", "USB Debug", "Input monitor", "Wi-Fi", "Calibrate sticks"};
    static const char *const details[] = {
        "Left / Right or drag. Saved when you leave.",
        "Connect DSpico to a trusted computer, then press A.",
        "Test the buttons, touch screen and Circle Pad.",
        "Choose a network and test the connection.",
        "Set the center and range of each stick."
    };
    bool active = d3_debug_active();
    d3_fill_rect(D3_TOP, 18, 45, 364, 136, CARD);
    d3_text(D3_TOP, 34, 63, 1, MINT, "QUICK SETTINGS");
    d3_text(D3_TOP, 34, 90, 2, TEXT, labels[option]);
    d3_text(D3_TOP, 34, 123, 1, TEXT, option == USB && active ?
            "USB debugging is already active." : details[option]);
    d3_text(D3_TOP, 22, 204, 1, message ? RED : GRAY, message ? message :
            "Up / Down  Choose    A  Open    B or START  Back");

    d3_text(D3_BOTTOM, 17, 17, 1, GRAY, "SETTINGS");
    d3_text(D3_BOTTOM, 258, 17, 1, MINT, "B  Back");
    for (int i = 0; i < OPTION_COUNT; i++) {
        int y = i == BRIGHTNESS ? 38 : SETTING_Y + (i - 1) * SETTING_STEP;
        int h = i == BRIGHTNESS ? 66 : SETTING_STEP - 3;
        d3_color color = i == BRIGHTNESS ? GOLD : MINT;
        d3_fill_rect(D3_BOTTOM, 16, y, 288, h, CARD);
        if (option == i) d3_fill_rect(D3_BOTTOM, 16, y, 4, h, color);
        d3_text(D3_BOTTOM, 32, y + (i ? 7 : 12), 2, option == i ? color : TEXT, labels[i]);
        if (i == USB && active) d3_text(D3_BOTTOM, 232, y + 10, 1, MINT, "Connected");
        else if (i) d3_text(D3_BOTTOM, 274, y + 7, 2, GRAY, ">");
    }
    char buf[11];
    const char *level = number(buf, brightness);
    d3_text(D3_BOTTOM, 272 - 12 * strlen(level), 50, 2, GOLD, level);
    d3_text(D3_BOTTOM, 274, 50, 2, GOLD, "%");
    int extent = brightness * 240 / 100;
    d3_fill_rect(D3_BOTTOM, 40, 84, 240, 4, BG);
    d3_fill_rect(D3_BOTTOM, 40, 84, extent, 4, GOLD);
    d3_fill_circle(D3_BOTTOM, 40 + extent, 86, 7, GOLD);
}

static void draw(void) {
    d3_3ds_begin_frame(BG, BG);
    uint32_t status = d3_3ds_status();
    d3_text(D3_TOP, 19, 17, 2, TEXT, "3DOS");
    d3_text(D3_TOP, 120, 20, 1, GRAY, status & D3_CPU_804MHZ ? "ARM11 804 MHz" : "ARM11 268 MHz");
    d3_text(D3_TOP, 216, 20, 1, GRAY, status & D3_L2_ENABLED ? "L2 On" : "L2 Off");
    d3_text(D3_TOP, 305, 20, 1, MINT, d3_debug_active() ? "USB CONNECTED" : "CONSOLE SD");
    if (calibrating) sticks_draw();
    else if (choice_count) draw_choices();
    else if (settings) draw_settings();
    else draw_files();
    d3_present();
}

static void enter_usb(void) {
    if (d3_debug_active() || !save_changes()) return;
    message = "Checking DSpico...";
    draw();
    int code = d3_3ds_enter_usb_debug();
    if (code == D3_USB_NO_CARD) message = "Insert DSpico and try again";
    else if (code == D3_USB_UNAVAILABLE) message = "Boot the matching 3dos.firm from SD";
    else if (code > 0) {
        static char error[] = "DSpico probe failed (00). Check card and retry.";
        static const char hex[] = "0123456789ABCDEF";
        error[21] = hex[(code >> 4) & 15];
        error[22] = hex[code & 15];
        message = error;
    } else report(code);
}

static void close_settings(void) {
    settings = dragging = false;
    message = NULL;
    save_changes();
}

static void save_on_power(void) {
    if (settings) save_changes();
}

static void settings_input(const Controls *in) {
    bool touch = in->tapped && in->x >= 16 && in->x < 304;
    if ((in->pressed & D3_BUTTON_B) || (touch && in->y < 36 && in->x >= 230)) {
        close_settings();
        return;
    }
    int old = option;
    if (in->pressed & D3_BUTTON_DPAD_UP) option = (option + OPTION_COUNT - 1) % OPTION_COUNT;
    if (in->pressed & D3_BUTTON_DPAD_DOWN) option = (option + 1) % OPTION_COUNT;
    bool open = in->pressed & D3_BUTTON_A;
    if (touch && in->y >= 38 && in->y < 104) {
        option = BRIGHTNESS;
        dragging = in->y >= 70;
    } else if (touch && in->y >= SETTING_Y &&
               in->y < SETTING_Y + (OPTION_COUNT - USB) * SETTING_STEP) {
        option = USB + (in->y - SETTING_Y) / SETTING_STEP;
        open = true;
    }
    if (old != option) message = NULL;
    if (!in->down) dragging = false;
    if (option == BRIGHTNESS) {
        int value = brightness;
        if (in->pressed & D3_BUTTON_DPAD_LEFT) value = (value - 1) / 10 * 10;
        if (in->pressed & D3_BUTTON_DPAD_RIGHT) value = (value / 10 + 1) * 10;
        if (dragging) value = ((int)in->x - 40) * 100 / 240;
        value = value < 0 ? 0 : value > 100 ? 100 : value;
        if (value != brightness && d3_set_brightness(value)) brightness = value;
    } else if (open) {
        if (option == USB) enter_usb();
        else if (option == INPUTS) keys(true);
        else if (option == WIRELESS) open_wifi();
        else open_sticks();
    }
}

static void show_settings(int item) {
    option = item;
    dragging = false;
    initial_brightness = brightness = d3_brightness();
    message = NULL;
    settings = true;
}

int main(int argc, char **argv) {
    int result = forward_launch(argc, argv);
    d3_debug_log("3DOS menu ready\n");
    d3_atexit(save_on_power);
    d3_3ds_on_launch_progress(show_loading);
    ControlHistory history = {0};
    const char *focus = argc > 1 ? argv[1] : "";
    if (d3_3ds_boot_source() == D3_BOOT_SD) {
        /* A held Luma START or a returning game's exit chord is not a new press. */
        (void)read_controls(&history);
        if (same(focus, WIFI) || !locate(focus))
            scan(HOME, same(focus, "keys") ? "hello.3dox" : "games");
    }
    if (same(focus, "inputs")) show_settings(INPUTS);
    if (same(focus, WIFI)) show_settings(WIRELESS);
    if (result < 0) report(result);
    draw();
    for (;;) {
        Controls in = read_controls(&history);
        if (d3_debug_active()) {
            char line[D3_DEBUG_LINE_SIZE];
            if (d3_debug_readline(line, sizeof(line)) > 0) command(line);
        }
        if (calibrating) {
            calibrating = sticks_input(&in);
        } else if (choice_count) {
            int page = choice / ROWS;
            if (back(&in)) {
                choice_count = 0;
                load_labels();
            } else if (navigate(&in, &choice, choice_count)) open_selected();
            else if (page != choice / ROWS) load_labels();
        } else if (in.pressed & D3_BUTTON_START) {
            if (!settings) show_settings(BRIGHTNESS);
            else close_settings();
        } else if (settings) settings_input(&in);
        else if (in.tapped && in.y >= 208 && in.x >= 80 && in.x < 240)
            show_settings(BRIGHTNESS);
        else files_input(&in);
        draw();
    }
}

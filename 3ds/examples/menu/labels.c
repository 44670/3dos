/* SPDX-License-Identifier: GPL-3.0-only */
/* Keep the menu in its 768 KiB slot. Only page changes can read the SD font. */
#include "labels.h"
#include <string.h>

/* A 255-byte path, five filenames and five subsystem names fit even when
 * every non-ASCII scalar on the page is different. */
enum { LIMIT = 512 };
static uint32_t codes[LIMIT], pending[LIMIT];
static d3_glyph12 glyphs[LIMIT];
static bool used[LIMIT];
static int loaded, needed;

void labels_reset(void) {
    loaded = needed = 0;
    memset(used, 0, sizeof(used));
}

static int lookup(uint32_t code) {
    for (int i = 0; i < loaded; i++) if (codes[i] == code) return i;
    return -1;
}

void labels_add(const char *text) {
    uint32_t code;
    int n;
    while ((n = d3_utf8_decode(text, &code)) > 0) {
        text += n;
        if (code < 128) continue;
        int i = lookup(code);
        if (i >= 0) {
            used[i] = true;
            continue;
        }
        /* Sort and deduplicate misses so each font block is read once. */
        i = 0;
        while (i < needed && pending[i] < code) i++;
        if (needed == LIMIT || (i < needed && pending[i] == code)) continue;
        for (int j = needed++; j > i; j--) pending[j] = pending[j - 1];
        pending[i] = code;
    }
}

bool labels_load(void) {
    if (loaded + needed > LIMIT) {
        int keep = 0;
        for (int i = 0; i < loaded; i++) {
            if (!used[i]) continue;
            codes[keep] = codes[i];
            glyphs[keep++] = glyphs[i];
        }
        loaded = keep;
    }
    memset(used, 0, sizeof(used));
    if (!needed) return true;
    int n = needed;
    needed = 0;
    if (loaded + n > LIMIT) return false;
    bool ok = d3_3ds_load_glyphs(pending, glyphs + loaded, n);
    memcpy(codes + loaded, pending, n * sizeof(*codes));
    loaded += n;
    return ok;
}

void label(int screen, int x, int center_y, int width, bool enlarge, bool tail,
           d3_color color, const char *text) {
    /* Most filenames can use a single call to the small ASCII renderer. */
    int ascii = 0;
    while (text[ascii] && (unsigned char)text[ascii] < 128) ascii++;
    if (!text[ascii] && ascii * 6 <= width) {
        int scale = enlarge && ascii * 12 <= width ? 2 : 1;
        d3_text(screen, x, center_y - 4 * scale, scale, color, text);
        return;
    }

    /* Measure in pixels. Keep a path's suffix or a filename's prefix and
     * leave space for an ellipsis without cutting through a UTF-8 scalar. */
    struct cell { const d3_glyph12 *glyph; char ascii; int advance; };
    struct cell cells[D3_PATH_BYTES];
    int count = 0, pixels = 0, n;
    uint32_t code;
    const char *p = text;
    while (count < D3_PATH_BYTES && (n = d3_utf8_decode(p, &code)) > 0) {
        p += n;
        int index = code < 128 ? -1 : lookup(code);
        const d3_glyph12 *g = index < 0 ? NULL : &glyphs[index];
        int advance = g ? g->advance : 6;
        cells[count++] = (struct cell){g, code < 128 ? (char)code : '?', advance};
        pixels += advance;
    }
    int scale = enlarge && pixels * 2 <= width ? 2 : 1;
    int start = 0;
    bool shorten = pixels > width;
    if (shorten && tail) {
        while (start < count && (pixels > width - 18 || !cells[start].advance))
            pixels -= cells[start++].advance;
        d3_text(screen, x, center_y - 4, 1, color, "...");
        x += 18;
    }
    if (shorten && !tail) {
        while (count && pixels > width - 18) pixels -= cells[--count].advance;
    }
    int base = x;
    for (int i = start; i < count; i++) {
        const struct cell *cell = &cells[i];
        if (cell->advance) base = x;
        if (cell->glyph) {
            d3_draw_glyph(screen, base, center_y - 6 * scale, scale, color, cell->glyph);
        } else {
            char s[2] = {cell->ascii, 0};
            d3_text(screen, base, center_y - 4 * scale, scale, color, s);
        }
        x += scale * cell->advance;
    }
    if (shorten && !tail) d3_text(screen, x, center_y - 4, 1, color, "...");
}

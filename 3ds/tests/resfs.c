/* SPDX-License-Identifier: GPL-3.0-only */
/* Reads its own ResourceFS. The harness starts it once as a file on the card
 * and once from inside another 3DOX, and looks at the results. */
#include <3dos.h>

static volatile int32_t results[8] __attribute__((used));
static char text[16];

int main(int argc, char **argv) {
    (void)argv;
    results[1] = d3_resfs_size("hello.txt");
    results[2] = d3_resfs_read("hello.txt", 7, text, sizeof(text));
    results[3] = text[0] << 8 | text[4];
    results[4] = d3_resfs_load("hello.txt", text, 4);
    results[5] = d3_resfs_load("hello.txt", text, sizeof(text));
    results[6] = d3_resfs_size("nothing");
    results[7] = argc;
    results[0] = 1;
    for (;;) d3_present();
}

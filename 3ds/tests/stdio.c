/* SPDX-License-Identifier: GPL-3.0-only */
/* A C application using devkitARM's standard headers and newlib. */
#define _POSIX_C_SOURCE 200809L
#include <3dos.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static unsigned char buffer[16384];

/* Exercise the by-value C declaration and isolate equal slot names by game. */
int exercise_saves(void) {
    const d3_save a = {"orchard/one.sav", 4096};
    const d3_save b = {"harbor/one.sav", 1024};
    CHECK(d3_save_read(a, buffer, sizeof(buffer)) == D3_EXEC_NOT_FOUND);
    CHECK(d3_save_prepare(a) == 0 && d3_3ds_save_prepare_2d(b) == 0);
    CHECK(d3_save_read(b, buffer, sizeof(buffer)) == 0);
    CHECK(d3_save_write(a, "pears", 5) == 0);
    CHECK(d3_3ds_save_write_2d(b, "boats", 5) == 0);
    CHECK(d3_save_write(a, "apples", 6) == 0);
    CHECK(d3_save_read(a, buffer, sizeof(buffer)) == 6 && !memcmp(buffer, "apples", 6));
    CHECK(d3_save_read(b, buffer, sizeof(buffer)) == 5 && !memcmp(buffer, "boats", 5));
    return 0;
}

/* Called only by the ARM emulator with a disposable filesystem. */
int exercise_writes(void) {
    const char *path = "/saves/Slot 1.dat";
    CHECK(!mkdir("saves", 0777));
    CHECK(mkdir("saves", 0777) < 0 && errno == EEXIST);
    FILE *a = fopen(path, "w+b");
    CHECK(a && ftell(a) == 0);
    CHECK(!fopen(path, "rb") && errno == EBUSY);
    CHECK(!fopen("/SAVES/slot 1.DAT", "wb") && errno == EBUSY);
    CHECK(remove(path) != 0 && errno == EBUSY);
    for (unsigned i = 0; i < sizeof(buffer); ++i) buffer[i] = (unsigned char)i;
    CHECK(fwrite(buffer + 1, 1, sizeof(buffer) - 1, a) == sizeof(buffer) - 1);
    CHECK(!fflush(a) && !fsync(fileno(a)));
    CHECK(!fseek(a, 16499, SEEK_SET));
    CHECK(fputc('A', a) == 'A' && !fclose(a));
    CHECK(!fopen(path, "wbx") && errno == EEXIST);
    a = fopen(path, "r+");
    CHECK(a && fgetc(a) == 1);
    CHECK(!fseek(a, 1, SEEK_SET) && fputc('B', a) == 'B' && !fclose(a));
    a = fopen(path, "a+");
    CHECK(a && !fseek(a, 0, SEEK_SET));
    CHECK(fputc('C', a) == 'C' && !fflush(a) && ftell(a) == 16501);
    rewind(a);
    CHECK(fread(buffer, 1, sizeof(buffer), a) == sizeof(buffer));
    for (unsigned i = 0; i < sizeof(buffer); ++i)
        CHECK(buffer[i] == (i == 1 ? 'B' : (unsigned char)(i + 1)));
    for (unsigned i = 16384; i < 16499; ++i) CHECK(fgetc(a) == 0);
    CHECK(fgetc(a) == 'A' && fgetc(a) == 'C' && fgetc(a) == EOF && !fclose(a));
    a = fopen(path, "ab");
    CHECK(a && !fseek(a, 1, SEEK_SET) && fputs("end", a) >= 0 && !fclose(a));
    CHECK(!rename(path, "/saves/save.bin"));
    a = fopen("/saves/save.bin", "rb");
    CHECK(a && !fseek(a, -3, SEEK_END) && ftell(a) == 16501);
    CHECK(fread(buffer, 1, 3, a) == 3 && !memcmp(buffer, "end", 3));
    CHECK(!fclose(a));
    /* Use the descriptor API directly, without stdio read-ahead. */
    int fd = open("/saves/save.bin", O_RDWR);
    struct stat st;
    CHECK(fd >= 3 && lseek(fd, 700, SEEK_SET) == 700);
    CHECK(ftruncate(fd, -1) == -1 && errno == EINVAL);
    CHECK(ftruncate(fd, (off_t)UINT32_MAX + 1) == -1 && errno == EFBIG);
    CHECK(!fstat(fd, &st) && st.st_size == 16504);
    CHECK(!ftruncate(fd, 1025) && lseek(fd, 0, SEEK_CUR) == 700);
    CHECK(read(fd, buffer, 1) == 1 && buffer[0] == (unsigned char)701);
    CHECK(!ftruncate(fd, 513) && lseek(fd, 0, SEEK_CUR) == 701);
    CHECK(read(fd, buffer, 1) == 0 && !fstat(fd, &st) && st.st_size == 513);
    CHECK(!ftruncate(fd, 513) && !ftruncate(fd, 2050));
    CHECK(lseek(fd, 0, SEEK_CUR) == 701 && write(fd, "x", 1) == 1);
    CHECK(!close(fd) && ftruncate(fd, 0) == -1 && errno == EBADF);
    fd = open("/saves/save.bin", O_RDONLY);
    CHECK(fd >= 3 && ftruncate(fd, 2050) == -1 && errno == EBADF);
    CHECK(read(fd, buffer, sizeof(buffer)) == 2050);
    CHECK(buffer[0] == 1 && buffer[1] == 'B' && buffer[512] == 1);
    for (unsigned i = 513; i < 2050; ++i)
        CHECK(buffer[i] == (i == 701 ? 'x' : 0));
    CHECK(!close(fd));
    fd = open("/saves/save.bin", O_WRONLY | O_APPEND);
    CHECK(fd >= 3 && !ftruncate(fd, 0) && write(fd, "a", 1) == 1);
    CHECK(!fstat(fd, &st) && st.st_size == 1 && !close(fd));
    a = fopen("/saves/save.bin", "wb");
    CHECK(a && !fclose(a));
    a = fopen("/saves/save.bin", "r");
    CHECK(a && fgetc(a) == EOF && feof(a) && !fclose(a));
    CHECK(!remove("/saves/save.bin"));
    CHECK(!remove("/saves"));
    const char *utf8 = "/存档/遊戲-日本語-한글-\U00030021.dat";
    CHECK(!mkdir("/存档", 0777));
    a = fopen(utf8, "wbx");
    CHECK(a && fputs("ok", a) >= 0 && !fclose(a));
    CHECK(!rename(utf8, "/存档/세이브.dat"));
    a = fopen("/存档/세이브.DAT", "rb");
    CHECK(a && fgetc(a) == 'o' && fgetc(a) == 'k' && !fclose(a));
    CHECK(!remove("/存档/세이브.dat") && !rmdir("/存档"));
    return 0;
}

int buffer_save(void) {
    FILE *file = fopen("/save.dat", "wx");
    CHECK(file && fputs("buffered", file) >= 0);
    return 0;
}

static FILE *exit_stream;

static void first(void) {
    fputc('A', exit_stream);
}

static void poll_during_exit(void) {
    /* Re-entering either API must not run more callbacks or consume input. */
    d3_input in = d3_process_events_and_scan_input();
    char line[D3_DEBUG_LINE_SIZE];
    if (in.pad[0].connected || in.touch[0].connected || in.timestamp_us || d3_debug_readline(line, sizeof line) != 0)
        fputc('!', exit_stream);
    fputc('B', exit_stream);
}

int prepare_exit(void) {
    exit_stream = fopen("/exit.dat", "wx");
    CHECK(exit_stream && fputs("buffered", exit_stream) >= 0);
    CHECK(d3_atexit(NULL) == -1);
    CHECK(atexit(first) == 0 && d3_atexit(poll_during_exit) == 0);
    return 0;
}

static int exercise(void) {
    CHECK(!d3_set_brightness(101));
    CHECK(d3_set_brightness(0));
    CHECK(d3_brightness() == 0);
    errno = 0;
    CHECK(!fopen("/../boot.firm", "rb") && errno == EINVAL);
    errno = 0;
    CHECK(!fopen("/3dos/missing.bin", "r") && errno == ENOENT);
    FILE *a = fopen("/boot.firm", "rb");
    CHECK(a && ftell(a) == 0);
    FILE *b = fopen("boot.firm", "r");
    CHECK(b && a != b);
    CHECK(fread(buffer, 2, 2, a) == 2 && memcmp(buffer, "FIRM", 4) == 0);
    CHECK(fgetc(b) == 'F' && ftell(b) == 1 && ftell(a) == 4);
    CHECK(fseek(a, -2, SEEK_CUR) == 0 && fgetc(a) == 'R');
    CHECK(fseek(b, -2, SEEK_SET) != 0);
    rewind(b);
    CHECK(fread(buffer, 1, sizeof(buffer), b) == sizeof(buffer));
    CHECK(!memcmp(buffer, "FIRM", 4) && !ferror(b));
    CHECK(fseek(a, 0, SEEK_END) == 0);
    long length = ftell(a);
    CHECK(length >= (long)sizeof(buffer));
    CHECK(fread(buffer, 1, 1, a) == 0 && feof(a) && !ferror(a));
    CHECK(fseek(a, -3, SEEK_END) == 0 && !feof(a));
    CHECK(fread(buffer, 2, 2, a) == 1 && feof(a));
    CHECK(ftell(a) == length);
    CHECK(fseek(a, length + 7, SEEK_SET) == 0 && ftell(a) == length + 7);
    CHECK(fgetc(a) == EOF && feof(a));
    rewind(a);
    CHECK(!feof(a) && !ferror(a) && ftell(a) == 0);
    CHECK(fread(buffer, 0, 3, a) == 0 && ftell(a) == 0);
    FILE *others[14];
    for (unsigned i = 0; i < 14; ++i) {
        others[i] = fopen("/boot.firm", "rb");
        CHECK(others[i] && fgetc(others[i]) == 'F');
    }
    errno = 0;
    CHECK(!fopen("/boot.firm", "rb") && errno == EMFILE);
    for (unsigned i = 0; i < 14; ++i) CHECK(!fclose(others[i]));
    CHECK(!fclose(b));
    CHECK(fgetc(a) == 'F');
    CHECK(!fclose(a));
    CHECK(printf("stdio: %ld bytes, %04x, %.2f\n", length, 0x3d, 1.25) > 0);
    CHECK(fprintf(stderr, "stderr ok\n") == 10);
    return 0;
}

int main(void) {
    int rc = exercise();
    if (rc) printf("stdio FAILED at line %d errno %d\n", rc, errno);
    else printf("stdio OK");
    return rc;
}

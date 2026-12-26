/* SPDX-License-Identifier: GPL-3.0-only */
/* Optional devkitARM newlib bindings for the single foreground core.
 * No system services, user-mode startup objects or libctru are involved. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <reent.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/lock.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ff.h"

extern void __d3_core0(void);
extern int __d3_open(const char *, unsigned);
extern int __d3_close(int);
extern int __d3_read(int, void *, size_t);
extern int __d3_write(int, const void *, size_t);
extern int __d3_sync(int);
extern int __d3_truncate(int, uint32_t);
extern int __d3_path_op(unsigned, const char *, const char *);
extern int64_t __d3_seek(int, int64_t, int);
extern int64_t __d3_size(int);
extern void __d3_console_write(const void *, size_t);
extern void __d3_exit(void);

_Static_assert(sizeof(_off_t) == 8 && SEEK_SET == 0 && SEEK_CUR == 1 && SEEK_END == 2,
               "Check the newlib seek ABI");

static int fail(struct _reent *r, int error) {
    _REENT_ERRNO(r) = error;
    return -1;
}

static int result(struct _reent *r, int value) {
    if (value >= 0) return value;
    switch (-value) {
    case FR_NO_FILE: return fail(r, ENOENT);
    case FR_INVALID_NAME:
    case FR_INVALID_PARAMETER: return fail(r, EINVAL);
    case FR_DENIED: return fail(r, EACCES);
    case FR_EXIST: return fail(r, EEXIST);
    case FR_INVALID_OBJECT: return fail(r, EBADF);
    case FR_WRITE_PROTECTED: return fail(r, EROFS);
    case FR_TIMEOUT: return fail(r, EBUSY);
    case FR_TOO_MANY_OPEN_FILES: return fail(r, EMFILE);
    case 21: return fail(r, EOVERFLOW);
    case 22: return fail(r, ENOSPC);
    case 23: return fail(r, EISDIR);
    case 24: return fail(r, ENOTDIR);
    default: return fail(r, EIO);
    }
}

int _open_r(struct _reent *r, const char *path, int flags, int mode) {
    __d3_core0();
    (void)mode;
    unsigned access;
    switch (flags & O_ACCMODE) {
    case O_RDONLY: access = FA_READ; break;
    case O_WRONLY: access = FA_WRITE; break;
    case O_RDWR: access = FA_READ | FA_WRITE; break;
    default: return fail(r, EINVAL);
    }
    if (!(access & FA_WRITE) && (flags & (O_CREAT | O_TRUNC | O_APPEND)))
        return fail(r, EINVAL);
    if (flags & O_CREAT) {
        access |= flags & O_EXCL ? FA_CREATE_NEW :
                  flags & O_TRUNC ? FA_CREATE_ALWAYS : FA_OPEN_ALWAYS;
    } else if (flags & O_TRUNC) {
        return fail(r, EINVAL);
    }
    if (flags & O_APPEND) access |= 0x20; /* Seek before each write. */
    return result(r, __d3_open(path, access));
}

int _close_r(struct _reent *r, int fd) {
    __d3_core0();
    return (unsigned)fd < 3 ? 0 : result(r, __d3_close(fd));
}

_ssize_t _read_r(struct _reent *r, int fd, void *dst, size_t count) {
    __d3_core0();
    if (fd == 0) return 0; /* Console commands stay in d3_debug_readline. */
    return result(r, __d3_read(fd, dst, count));
}

_off_t _lseek_r(struct _reent *r, int fd, _off_t pos, int whence) {
    __d3_core0();
    if ((unsigned)fd < 3) return fail(r, ESPIPE);
    int64_t value = __d3_seek(fd, pos, whence);
    return value < 0 ? result(r, (int)value) : value;
}

int _fstat_r(struct _reent *r, int fd, struct stat *st) {
    __d3_core0();
    if (!st) return fail(r, EFAULT);
    *st = (struct stat){.st_nlink = 1};
    if ((unsigned)fd < 3) {
        st->st_mode = S_IFCHR | 0600;
        st->st_blksize = 256;
        return 0;
    }
    int64_t len = __d3_size(fd);
    if (len < 0) return result(r, (int)len);
    st->st_mode = S_IFREG | 0666;
    st->st_size = len;
    st->st_blksize = 16384;
    st->st_blocks = (len + 511) / 512;
    return 0;
}

int _isatty_r(struct _reent *r, int fd) {
    __d3_core0();
    if ((unsigned)fd < 3) return 1;
    _REENT_ERRNO(r) = __d3_size(fd) < 0 ? EBADF : ENOTTY;
    return 0;
}

_ssize_t _write_r(struct _reent *r, int fd, const void *src, size_t count) {
    __d3_core0();
    if (count > INT_MAX || (!src && count)) return fail(r, EINVAL);
    if (fd != 1 && fd != 2) return result(r, __d3_write(fd, src, count));
    if (count) __d3_console_write(src, count);
    return (_ssize_t)count;
}

int fsync(int fd) {
    __d3_core0();
    return result(_REENT, __d3_sync(fd));
}

int ftruncate(int fd, off_t length) {
    __d3_core0();
    if (length < 0) return fail(_REENT, EINVAL);
    if (length > UINT32_MAX) return fail(_REENT, EFBIG);
    return result(_REENT, __d3_truncate(fd, (uint32_t)length));
}

int mkdir(const char *path, mode_t mode) {
    __d3_core0();
    (void)mode;
    return result(_REENT, __d3_path_op(0, path, NULL));
}

/* FatFs can remove either type in one operation. Avoid newlib's retry as
 * rmdir after any unlink failure, which would mask the first error. */
int remove(const char *path) {
    __d3_core0();
    return result(_REENT, __d3_path_op(1, path, NULL));
}

int _unlink_r(struct _reent *r, const char *path) {
    __d3_core0();
    return result(r, __d3_path_op(3, path, NULL));
}

int _rmdir_r(struct _reent *r, const char *path) {
    __d3_core0();
    return result(r, __d3_path_op(4, path, NULL));
}

int rmdir(const char *path) {
    return _rmdir_r(_REENT, path);
}

int _rename_r(struct _reent *r, const char *from, const char *to) {
    __d3_core0();
    return result(r, __d3_path_op(2, from, to));
}

/* The SDK starts a single foreground owner. Interrupts never call newlib. */
struct _reent *__getreent(void) {
    __d3_core0();
    return _GLOBAL_REENT;
}

void __libc_lock_acquire(_LOCK_T *lock) { (void)lock; __d3_core0(); }
void __libc_lock_release(_LOCK_T *lock) { (void)lock; __d3_core0(); }
void __libc_lock_acquire_recursive(_LOCK_RECURSIVE_T *lock) { (void)lock; __d3_core0(); }
void __libc_lock_release_recursive(_LOCK_RECURSIVE_T *lock) { (void)lock; __d3_core0(); }

/* Reserve space only in applications using newlib allocation. The linker
 * checks the area against the stack. Never share it with a Rust allocator. */
void *_sbrk_r(struct _reent *r, ptrdiff_t increment) {
    __d3_core0();
    static _Alignas(8) unsigned char pool[320 * 1024];
    static size_t used;
    if (increment > (ptrdiff_t)(sizeof(pool) - used) || increment < -(ptrdiff_t)used) {
        fail(r, ENOMEM);
        return (void *)-1;
    }
    void *old = pool + used;
    used = (size_t)((ptrdiff_t)used + increment);
    return old;
}

/* Only called from the foreground, before closing any descriptors. */
int __d3_stdio_flush(void) {
    __d3_core0();
    return fflush(NULL);
}

/* Satisfy newlib's abort path without advertising a process or signal API. */
int _getpid_r(struct _reent *r) { (void)r; __d3_core0(); return 1; }
int _kill_r(struct _reent *r, int pid, int sig) {
    __d3_core0();
    (void)pid;
    (void)sig;
    return fail(r, ENOSYS);
}

_Noreturn void _exit(int status) {
    (void)status;
    __d3_exit();
    for (;;) __asm__ volatile("wfi");
}

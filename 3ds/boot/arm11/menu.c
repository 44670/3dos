/* SPDX-License-Identifier: GPL-3.0-only */
/* Single-owner FatFs boundary. Cold boot only links the read-only subset. */
#include <stddef.h>
#include "ff.h"
#include "diskio.h"

static FATFS volume;
static FIL file;
static DIR directory;
static unsigned high_capacity;
static unsigned read_budget;
extern unsigned sd_read(unsigned hc, unsigned sector, BYTE *buf, unsigned count);

#if !FF_FS_READONLY
static unsigned card_rca, card_protected;
static int write_failed;
extern unsigned sd_writable(void);
extern unsigned sd_write(unsigned hc, unsigned sector, const BYTE *buf, unsigned count, unsigned rca);
#endif

DSTATUS disk_status(BYTE drive) {
    if (drive) return STA_NOINIT;
#if !FF_FS_READONLY
    if (card_protected || !sd_writable()) return STA_PROTECT;
#endif
    return 0;
}
DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }
DRESULT disk_read(BYTE drive, BYTE *buf, LBA_t sector, UINT count) {
    if (drive || !buf || !count || count > read_budget) return RES_PARERR;
#if !FF_FS_READONLY
    if (write_failed) return RES_ERROR;
#endif
    read_budget -= count;
    return sd_read(high_capacity, sector, buf, count) ? RES_ERROR : RES_OK;
}

#if !FF_FS_READONLY
DRESULT disk_write(BYTE drive, const BYTE *buf, LBA_t sector, UINT count) {
    if (drive || !buf || !count) return RES_PARERR;
    if (write_failed) return RES_ERROR;
    /* Do not write the partition table, boot sector or unused tail.
     * FAT32 may also update the FSInfo sector next to the boot sector. */
    uint64_t end = volume.database + (uint64_t)(volume.n_fatent - 2) * volume.csize;
    int fsinfo = volume.fs_type == FS_FAT32 && sector == volume.volbase + 1 && count == 1;
    if (!volume.fs_type || sector <= volume.volbase || (!fsinfo && sector < volume.fatbase) ||
        (uint64_t)sector + count > end || disk_status(drive) ||
        sd_write(high_capacity, sector, buf, count, card_rca)) {
        /* FatFs does not inspect every mirror FAT and FSInfo write result.
         * Keep failure sticky until the volume is detached. */
        write_failed = 1;
        return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE command, void *buffer) {
    (void)buffer;
    if (drive || command != CTRL_SYNC) return RES_PARERR;
    /* Every sd_write already waited for DATAEND, idle and CMD13 ready. */
    return write_failed ? RES_ERROR : RES_OK;
}
#endif

/* FatFs converts UTF-8 to VFAT UTF-16 directly. Only the 8.3 aliases
 * use OEM conversion. Let FatFs generate numbered aliases for CJK. */
WCHAR ff_oem2uni(WCHAR ch, WORD cp) { (void)cp; return ch < 128 ? ch : 0; }
WCHAR ff_uni2oem(DWORD ch, WORD cp) { (void)cp; return ch < 128 ? (WCHAR)ch : 0; }
DWORD ff_wtoupper(DWORD ch) {
    return ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch;
}

unsigned d3_volume_begin(unsigned hc, unsigned rca, unsigned protected) {
    high_capacity = hc;
#if !FF_FS_READONLY
    card_rca = rca;
    card_protected = protected;
    write_failed = 0;
#else
    (void)rca;
    (void)protected;
#endif
    read_budget = 8192;
    return f_mount(&volume, "", 1);
}

unsigned d3_volume_open(const char *path, unsigned *length) {
    read_budget = 8192;
    FRESULT result = f_open(&file, path, FA_READ);
    if (result == FR_OK) {
        *length = f_size(&file);
        read_budget = 2 * (*length / 512) + 8;
    }
    return result;
}

unsigned d3_volume_seek(unsigned offset) {
    FRESULT result = f_lseek(&file, offset);
    return result == FR_OK && f_tell(&file) == offset ? FR_OK : FR_DISK_ERR;
}

unsigned d3_volume_close(void) {
    return f_close(&file);
}

unsigned d3_volume_dir_open(const char *path) {
    read_budget = 8192;
    return f_opendir(&directory, path);
}

unsigned d3_volume_dir_next(char *name) {
    FILINFO info;
    _Static_assert(sizeof(info.fname) == 97, "SDK name buffer size");
    for (;;) {
        FRESULT result = f_readdir(&directory, &info);
        if (result != FR_OK) return result;
        if (info.fname[0] && (info.fattrib & (AM_HID | AM_SYS | AM_DIR))) continue;
        for (unsigned i = 0; i < sizeof(info.fname); i++) {
            name[i] = info.fname[i];
            if (!name[i]) return FR_OK;
        }
        return FR_INVALID_NAME;
    }
}

unsigned d3_volume_dir_close(void) {
    return f_closedir(&directory);
}

unsigned d3_volume_unmount(void) {
    FRESULT result = f_unmount("");
#if !FF_FS_READONLY
    if (write_failed) return FR_DISK_ERR;
#endif
    return result;
}
/* The loader does not link newlib. FatFs uses this only for ASCII delimiters. */
__attribute__((weak)) char *strchr(const char *s, int c) {
    for (;;) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
        ++s;
    }
}

unsigned d3_volume_read(void *dest, unsigned length) {
    UINT received = 0;
    FRESULT result = f_read(&file, dest, length, &received);
    if (result != FR_OK) return result;
    return received == length ? FR_OK : FR_DISK_ERR;
}

#if !FF_FS_READONLY
/* SDK streams have separate sector caches and cursors. */
static FIL streams[16] __attribute__((section(".bss.d3_private")));

/* Allocation can scan the FAT. Truncation can walk a fragmented chain. */
static void metadata_budget(void) {
    read_budget = 8192 + volume.n_fatent;
}

unsigned d3_file_open(unsigned slot, const char *path, unsigned mode, unsigned *length) {
    if (slot >= sizeof(streams) / sizeof(streams[0])) return FR_TOO_MANY_OPEN_FILES;
    /* A fixed save must never flush another stream's pending directory window. */
    if (mode & 0x100) {
        if (volume.wflag) return FR_LOCKED;
        if (volume.fs_type != FS_FAT16 && volume.fs_type != FS_FAT32) return FR_DENIED;
        mode &= FA_READ | FA_WRITE;
    }
    if (mode & FA_WRITE) metadata_budget();
    else read_budget = 8192;
    FRESULT result = f_open(&streams[slot], path, mode);
    if (result == FR_OK) *length = f_size(&streams[slot]);
    return result;
}

unsigned d3_file_read(unsigned slot, void *dest, unsigned length, unsigned *received) {
    /* Each data sector may require a FAT lookup. Include partial sectors. */
    read_budget = 2 * (length / 512) + 8;
    return f_read(&streams[slot], dest, length, received);
}

unsigned d3_file_write(unsigned slot, const void *src, unsigned length, unsigned *written) {
    metadata_budget();
    FRESULT result = f_write(&streams[slot], src, length, written);
    if (result == FR_OK && *written) result = f_sync(&streams[slot]);
    return write_failed ? FR_DISK_ERR : result;
}

/* Only the SDK builds the FatFs extension for preallocated saves. */
extern FRESULT __d3_fat_commit(FIL *, unsigned, const BYTE *, unsigned, const BYTE *);

unsigned __d3_file_commit(unsigned slot, unsigned side, const BYTE *src, unsigned size,
                          const BYTE *header) {
    if (slot >= sizeof(streams) / sizeof(streams[0])) return FR_INVALID_OBJECT;
    /* One complete chain check, then a second walk up to the last payload sector. */
    read_budget = 8 + 2 * (f_size(&streams[slot]) / 512);
    FRESULT result = __d3_fat_commit(&streams[slot], side, src, size, header);
    return write_failed ? FR_DISK_ERR : result;
}

static unsigned fill(unsigned slot, unsigned end, unsigned *size, const BYTE *zeros, unsigned chunk) {
    FIL *fp = &streams[slot];
    metadata_budget();
    FRESULT result = f_lseek(fp, f_size(fp));
    while (result == FR_OK && f_size(fp) < end) {
        UINT bytes = end - f_size(fp), written;
        if (bytes > chunk) bytes = chunk;
        result = f_write(fp, zeros, bytes, &written);
        if (written < bytes) break;
    }
    *size = f_size(fp);
    if (result == FR_OK && *size < end) result = f_sync(fp);
    return write_failed ? FR_DISK_ERR : result;
}

unsigned d3_file_fill(unsigned slot, unsigned end, unsigned *size) {
    static const BYTE zeros[512];
    return fill(slot, end, size, zeros, sizeof(zeros));
}

/* Only the initial allocation needs to zero the full file. Feed FatFs one
 * controller transfer at a time and sync the final directory size once. */
unsigned __d3_file_reserve(unsigned slot, unsigned end, unsigned *size) {
    const BYTE zeros[16384] = {0};
    return fill(slot, end, size, zeros, sizeof(zeros));
}

unsigned d3_file_sync(unsigned slot) {
    read_budget = 8;
    FRESULT result = f_sync(&streams[slot]);
    return write_failed ? FR_DISK_ERR : result;
}

unsigned d3_file_truncate(unsigned slot, unsigned end) {
    metadata_budget();
    FIL *fp = &streams[slot];
    FRESULT result = f_lseek(fp, end);
    if (result == FR_OK) result = f_truncate(fp);
    if (result == FR_OK) result = f_sync(fp);
    return write_failed ? FR_DISK_ERR : result;
}

unsigned d3_file_seek(unsigned slot, unsigned position) {
    read_budget = position / 512 + 8;
    return f_lseek(&streams[slot], position);
}

unsigned d3_file_close(unsigned slot) {
    read_budget = 8;
    FRESULT result = f_close(&streams[slot]);
    return write_failed ? FR_DISK_ERR : result;
}

unsigned d3_fs_mkdir(const char *path) {
    metadata_budget();
    return f_mkdir(path);
}

unsigned d3_fs_rename(const char *from, const char *to) {
    metadata_budget();
    return f_rename(from, to);
}

unsigned d3_fs_remove(const char *path) {
    metadata_budget();
    return f_unlink(path);
}

/* Layout shared with fs::DirEntry. Keep the FatFs types private. */
struct entry {
    uint32_t size;
    uint8_t attributes;
    char name[FF_LFN_BUF + 1];
    uint8_t reserved[2];
};
_Static_assert(sizeof(struct entry) == 104, "Directory entry ABI");

static void copy_entry(struct entry *out, const FILINFO *info) {
    *out = (struct entry){ .size = info->fsize, .attributes = info->fattrib };
    for (unsigned i = 0; i < sizeof(out->name) - 1 && info->fname[i]; ++i)
        out->name[i] = info->fname[i];
}

unsigned d3_fs_stat(const char *path, struct entry *out) {
    FILINFO info;
    read_budget = 8192;
    FRESULT result = f_stat(path, &info);
    if (result == FR_OK) copy_entry(out, &info);
    return result;
}

unsigned d3_fs_list(const char *path, struct entry *out, unsigned capacity, unsigned *total) {
    FRESULT result = d3_volume_dir_open(path);
    if (result != FR_OK) return result;
    *total = 0;
    FILINFO info;
    while ((result = f_readdir(&directory, &info)) == FR_OK && info.fname[0]) {
        if (*total < capacity) copy_entry(&out[*total], &info);
        ++*total;
    }
    if (f_closedir(&directory) != FR_OK) return FR_DISK_ERR;
    return result;
}
#endif

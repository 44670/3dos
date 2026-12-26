/* SPDX-License-Identifier: GPL-3.0-only */
/* Compile the SDK copy here to reuse FatFs's private, read-only chain walker.
 * The vendor sources and the read-only FIRM build remain independent. */
#include "ff.c"

_Static_assert(FF_MIN_SS == 512 && FF_MAX_SS == 512 && !FF_FS_TINY &&
               !FF_FS_REENTRANT && FF_FS_LOCK, "Fixed saves need the SDK FatFs configuration");

/* Check for a chain of exactly the expected length before any write. This
 * rejects short chains and cycles, including a link back into the other slot. */
static FRESULT check_chain(FIL *fp, DWORD start, DWORD *first, int *contiguous) {
    FATFS *fs = fp->obj.fs;
    DWORD cl = fp->obj.sclust;
    DWORD eoc = fs->fs_type == FS_FAT32 ? 0x0FFFFFF8 : 0xFFF8;
    DWORD count = (f_size(fp) - 1) / (512u * fs->csize) + 1;
    if (count > fs->n_fatent - 2 || start >= count) return FR_INT_ERR;
    *contiguous = 1;
    for (DWORD i = 0; i < count; ++i) {
        if (cl < 2 || cl >= fs->n_fatent || cl >= eoc - 8 ||
            (fs->fs_type == FS_FAT32 && cl == fs->dirbase)) return FR_INT_ERR;
        uint64_t base = fs->database + (uint64_t)(cl - 2) * fs->csize;
        if (base + fs->csize - 1 > UINT32_MAX ||
            (fp->dir_sect >= base && fp->dir_sect < base + fs->csize)) return FR_INT_ERR;
        if (i == start) *first = cl;
        if (i > start && cl != *first + (i - start)) *contiguous = 0;
        cl = get_fat(&fp->obj, cl);
        if (cl == 0xFFFFFFFF) return FR_DISK_ERR;
    }
    return cl >= eoc ? FR_OK : FR_INT_ERR;
}

/* A freshly opened, exclusive file. f_write would mark its directory entry
 * for update on close. Only write complete sectors inside this slot instead.
 * No caller supplies a physical sector address. */
FRESULT __d3_fat_commit(FIL *fp, unsigned side, const BYTE *src, unsigned size,
                        const BYTE header[512]) {
    FATFS *fs;
    FRESULT result = validate(&fp->obj, &fs);
    if (result != FR_OK) return result;
    if (fp->flag != (FA_READ | FA_WRITE) || fp->err || f_tell(fp) || fs->wflag ||
        (fs->fs_type != FS_FAT16 && fs->fs_type != FS_FAT32)) return FR_DENIED;
    if (side > 1 || f_size(fp) < 2048 || f_size(fp) % 1024 ||
        size > f_size(fp) / 2 - 512 || !header || (!src && size)) return FR_INVALID_PARAMETER;
    DWORD skip = side * (f_size(fp) / 1024);
    DWORD cl = 0;
    int contiguous;
    result = check_chain(fp, skip / fs->csize, &cl, &contiguous);
    if (result != FR_OK) return result;

    skip %= fs->csize;
    LBA_t commit = clst2sect(fs, cl) + skip;
    ++skip;
    while (size) {
        if (!contiguous && skip == fs->csize) {
            cl = get_fat(&fp->obj, cl);
            if (!clst2sect(fs, cl)) return FR_DISK_ERR;
            skip = 0;
        }
        LBA_t sector = clst2sect(fs, cl) + skip;
        /* Let TMIO batch consecutive sectors even on small-cluster volumes. */
        UINT run = contiguous ? 32 : fs->csize - skip;
        if (run > size / 512) run = size / 512;
        if (!run) {
            BYTE tail[512] = {0};
            memcpy(tail, src, size);
            if (disk_write(fs->pdrv, tail, sector, 1) != RES_OK) return FR_DISK_ERR;
            break;
        }
        if (disk_write(fs->pdrv, src, sector, run) != RES_OK) return FR_DISK_ERR;
        size -= run * 512;
        src += run * 512;
        skip += run;
    }
    if (disk_ioctl(fs->pdrv, CTRL_SYNC, 0) != RES_OK ||
        disk_write(fs->pdrv, header, commit, 1) != RES_OK ||
        disk_ioctl(fs->pdrv, CTRL_SYNC, 0) != RES_OK) return FR_DISK_ERR;
    return FR_OK;
}

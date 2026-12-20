# FatFs R0.16 with patches 1 and 2

Source files `ff.c`, `ff.h` and `diskio.h` come from [ChaN's R0.16 distribution](https://elm-chan.org/fsw/ff/arc/ff16.zip). The two [published patches](https://elm-chan.org/fsw/ff/patches.html) were applied in order to `ff.c` after normalizing CRLF to LF. The original copyright and redistribution terms are in the source headers.

| Input | SHA-256 |
| --- | --- |
| [ff16.zip](https://elm-chan.org/fsw/ff/arc/ff16.zip) | `99f7dc1f7e095356e4a9e3dbe29959090d8b948afe2bbc5441e52fdf4b85449e` |
| [ff16p1.diff](https://elm-chan.org/fsw/ff/patch/ff16p1.diff) | `7996ddc3135f3d534a8153f7d75d587030e5c8551b003c3b7ee823ffb7fc64bf` |
| [ff16p2.diff](https://elm-chan.org/fsw/ff/patch/ff16p2.diff) | `5cd39f1fc299f0f1dec9fa1ce544dc0bc048b2f6eb3b8161476ed20f9cf1e290` |

`ffconf.h` configures one FAT volume with 512-byte sectors and a static LFN buffer for 32 UTF-16 units per component. FatFs converts VFAT names to and from UTF-8 with a 96-byte output buffer plus the terminator. OEM conversion for short aliases and case folding cover ASCII. The FIRM builds read-only objects. The SDK defines `D3_SDK_FS` for its separate read/write objects, with 18 sharing locks for 16 game files, the loader file and one directory. Both configurations omit formatting, exFAT and the full Unicode tables.

[menu.c](../../boot/arm11/menu.c) adapts the file and sector interfaces. [tmio.rs](../../boot/arm11/tmio.rs) completes each write synchronously before returning. The adapter retains write failures until unmount, including errors updating the second FAT and FSInfo. The [SDK file table](../../sdk/src/fs.rs) retains a mount while files or a scoped batch are active. Files are synchronized and closed before unmount and clock shutdown.

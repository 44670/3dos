#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack the two flat boot binaries in the homebrew FIRM format for Luma."""

import argparse
import hashlib
import struct
import zipfile
from pathlib import Path

ARM9 = 0x08008000
ARM11 = 0x200C0000
ENTRY11 = ARM11 + 0x1400


def pack(directory):
    image = bytearray(512)
    struct.pack_into("<4sIIIB", image, 0, b"FIRM", 0, ENTRY11, ARM9, 1)
    for index, (cpu, base, entry, end) in enumerate(
        [
            ("arm9", ARM9, ARM9, 0x080F8000),
            ("arm11", ARM11, ENTRY11, 0x200E0000),
        ]
    ):
        elf = (directory / (cpu + ".elf")).read_bytes()
        if (
            elf[:6] != b"\x7fELF\x01\x01"
            or struct.unpack_from("<I", elf, 24)[0] != entry
        ):
            raise ValueError(f"{cpu} ELF has an unexpected entry point")
        raw = (directory / (cpu + ".bin")).read_bytes()
        if entry - base + 4 > len(raw) or (base == ARM11 and any(raw[:4096])):
            raise ValueError(f"Invalid {cpu} flat image layout")
        section = raw + bytes(-len(raw) % 512)
        if base + len(section) > end:
            raise ValueError(f"{cpu} section exceeds reserved memory")
        struct.pack_into(
            "<4I32s",
            image,
            0x40 + index * 48,
            len(image),
            base,
            len(section),
            index,
            hashlib.sha256(section).digest(),
        )
        image.extend(section)
    # Luma checks for overlap with its source buffer, including the end.
    if 0x20001000 + len(image) >= ARM11:
        raise ValueError("FIRM would overlap Luma's staging buffer")
    return bytes(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--sd", action="store_true")
    args = parser.parse_args()
    firmware = pack(args.directory)
    output = args.directory / "3dos.firm"
    output.write_bytes(firmware)
    digest = hashlib.sha256(firmware).hexdigest()
    print(f"{output}  {len(firmware)} bytes  SHA256 {digest}")
    if args.sd:
        from kit import notices

        copying = notices()
        for menu in (None, "demo", "hello", "menu"):
            filename = f"3dos-{menu}-sd.zip" if menu else "3dos-sd.zip"
            with zipfile.ZipFile(args.directory / filename, "w") as bundle:
                bundle.writestr(zipfile.ZipInfo("luma/payloads/3dos.firm"), firmware)
                if menu:
                    image = (args.directory / f"{menu}.3dox").read_bytes()
                    bundle.writestr(zipfile.ZipInfo("3dos/menu.3dox"), image)
                if menu == "menu":
                    for name in ("mono12.bin", "NOTICES.txt"):
                        bundle.writestr(
                            zipfile.ZipInfo(f"3dos/fonts/{name}"),
                            Path("vendor/fusion-pixel", name).read_bytes(),
                            zipfile.ZIP_DEFLATED,
                        )
                    bundle.writestr(
                        zipfile.ZipInfo("3dos/hello.3dox"),
                        (args.directory / "hello.3dox").read_bytes(),
                    )
                bundle.writestr(
                    zipfile.ZipInfo("3dos/COPYING.txt"), copying, zipfile.ZIP_DEFLATED
                )


if __name__ == "__main__":
    main()

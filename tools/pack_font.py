# SPDX-License-Identifier: GPL-3.0-only
"""Repack the pinned Fusion Pixel BDF for the optional 3DOS CJK font."""

import argparse
import hashlib
import zipfile
from pathlib import Path

SOURCE = "fusion-pixel-12px-monospaced-zh_hant.bdf"
SHA256 = "bbf8efa39f165dee5e52ed1c2ccc21f7d7d32dd6e536190cba55065220b2c0a5"


def convert(bdf):
    records = {}
    for block in bdf.split("\nSTARTCHAR ")[1:]:
        header, bitmap = block.split("\nBITMAP\n")
        fields = dict(line.split(" ", 1) for line in header.splitlines()[1:])
        code = int(fields["ENCODING"])
        width = int(fields["DWIDTH"].split()[0])
        w, h, x, y = map(int, fields["BBX"].split())
        top = 10 - y - h  # The pinned font has an ascent of ten pixels.
        # Leave room for a menu and its stack in the 768 KiB menu slot.
        # Exclude Hangul syllables, .notdef, combining and oversize glyphs.
        if 0xAC00 <= code <= 0xD7A3 or code == 0xFFFE or width not in (6, 12):
            continue
        if not (0 <= x <= x + w <= width and 0 <= top <= top + h <= 12):
            continue
        lines = bitmap.split("ENDCHAR")[0].splitlines()
        if len(lines) != h or code in records:
            raise ValueError(f"Malformed BDF record U+{code:04X}")
        rows = [0] * 12
        for i, line in enumerate(lines):
            # BDF pads each row with zero bits on the right to a whole byte.
            rows[top + i] = (int(line, 16) >> (len(line) * 4 - w)) << (12 - x - w)
        key = (code << 1) | (width == 12)
        pairs = [(rows[i] << 12) | rows[i + 1] for i in range(0, 12, 2)]
        records[code] = b"".join(n.to_bytes(3, "big") for n in [key, *pairs])
    return b"".join(records[code] for code in sorted(records))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--out", type=Path, default=Path("vendor/fusion-pixel"))
    args = parser.parse_args()
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != SHA256:
        parser.error("Expected the original 12px monospaced BDF v2026.11.10 ZIP")
    with zipfile.ZipFile(args.archive) as archive:
        data = convert(archive.read(SOURCE).decode("utf-8"))
        notices = []
        for name in sorted(archive.namelist()):
            if name.endswith(".txt"):
                lines = archive.read(name).decode("utf-8").splitlines()
                notices.append(
                    name + "\n\n" + "\n".join(s.rstrip() for s in lines).rstrip()
                )
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "mono12.bin").write_bytes(data)
    (args.out / "NOTICES.txt").write_text("\n\n".join(notices) + "\n", encoding="utf-8")
    print(
        f"{len(data) // 21} glyphs, {len(data)} bytes, {hashlib.sha256(data).hexdigest()}"
    )


if __name__ == "__main__":
    main()

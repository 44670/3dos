# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the v3 file layout separately from the USB block protocol."""

import gc
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

import d3ox
from fixture import BASE, BUILD, Console, fat_card, u32
from test_switch import KEYS, SCRATCH, call, menu

SIZE = 0x10000


class ImageTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_payload_offset_and_usb_wire_size(self):
        self.assertEqual(d3ox.HEADER_SIZE, SIZE)
        self.assertEqual(KEYS[:8], b"3DOX\x03\x00\x80\x00")
        body = (BUILD / "hello.bin").read_bytes()
        self.assertEqual(len(KEYS), SIZE + len(body))
        self.assertEqual(KEYS[SIZE:], body)
        self.assertEqual(d3ox.check(KEYS), (len(body), zlib.crc32(body)))
        self.assertEqual(KEYS[40:44], b"D3I1")
        bitmap = d3ox.read_icon(Path("3ds/examples/keys/hello.icon"))
        self.assertEqual(len(bitmap), 1152)
        self.assertEqual(KEYS[44:48], u32(zlib.crc32(bitmap)))
        self.assertEqual(KEYS[512:1664], bitmap)
        self.assertFalse(any(KEYS[1664:SIZE]))
        m = Console()
        m.run()
        m.enumerate()
        start = len(m.pico.commands)
        d3ox.upload(m, KEYS)
        transfers = sum(cmd[0] == 0xEA for cmd in m.pico.commands[start:])
        self.assertEqual(transfers, 1 + (len(body) + 511) // 512)
        self.assertEqual(m.a11.mem_read(BASE, len(body)), body)

    def test_sd_loader_skips_padding_and_rejects_a_v2_descriptor(self):
        demo = (BUILD / "demo.3dox").read_bytes()
        m = Console(fat_card(demo))
        m.run()
        self.assertEqual(m.pc(), BASE)
        self.assertIn((2852, 1), m.sd.reads)
        self.assertIn((2852 + 64 * 6, 1), m.sd.reads)
        self.assertFalse(any(2852 < sector < 2852 + 64 * 6 for sector, _ in m.sd.reads))
        for version, blocks in [(2, 512), (3, 127), (3, 129)]:
            bad = bytearray(demo)
            struct.pack_into("<HH", bad, 4, version, blocks)
            bad[36:40] = u32(zlib.crc32(bad[:36]))
            with self.assertRaises(ValueError):
                d3ox.check(bad)
            m = Console(fat_card(bytes(bad)))
            m.run()
            self.assertEqual(m.sd_error, 0x31)
            m.enumerate()
            m.request(d3ox.BEGIN)
            m.write(bytes(bad[:512]))
            self.assertEqual(m.status()[:2], (4, 0x31))

    def test_icon_only_read_does_not_touch_payload(self):
        m = menu()
        m.frame()
        m.a11.mem_write(SCRATCH, b"/3dos/hello.3dox\0")
        dest = SCRATCH + 256
        m.a11.mem_write(dest, b"!" * 1153)
        self.assertEqual(call(m, "d3_read_icon", 0, dest), -1)
        self.assertEqual(call(m, "d3_read_icon", SCRATCH, 0), -2)
        self.assertEqual(call(m, "d3_read_icon", SCRATCH, dest), 1)
        self.assertEqual(m.a11.mem_read(dest, 1153), KEYS[512:1664] + b"!")
        bad = bytearray(KEYS)
        bad[1234] ^= 1
        with self.assertRaisesRegex(ValueError, "icon"):
            d3ox.check(bad)
        m.sd.disk = fat_card(files={"hello.3dox": bytes(bad)})
        m.sd.reads.clear()
        self.assertEqual(call(m, "d3_read_icon", SCRATCH, dest), -7)
        self.assertFalse(any(s >= 2852 + 2 * 6 for s, _ in m.sd.reads))
        self.assertEqual(m.a11.mem_read(dest, 1153), KEYS[512:1664] + b"!")
        m.sd.disk = fat_card(files={"hello.3dox": d3ox.pack(b"body")})
        self.assertEqual(call(m, "d3_read_icon", SCRATCH, dest), 0)

    def test_same_name_icon_and_invalid_dot_matrices(self):
        with tempfile.TemporaryDirectory(dir="tmp") as tmp:
            root = Path(tmp)
            src, image, icon = (root / f"Test.{ext}" for ext in ("bin", "3dox", "icon"))
            src.write_bytes(b"ARM!")
            row = " ".join(["....", "fc00", "83e0", "801f"] * 6)
            for text in (
                "",
                (row + "\n") * 23,
                ("xyz\n" * 24),
                (row.replace("fc00", "GGGG") + "\n") * 24,
            ):
                icon.write_text(text)
                with self.assertRaises(ValueError):
                    d3ox.read_icon(icon)
            icon.write_text((row + "\n") * 24)
            subprocess.run(
                [sys.executable, "3ds/tools/d3ox.py", "pack", src, image],
                capture_output=True,
                check=True,
            )
            data = image.read_bytes()
            self.assertEqual(data[512:520], bytes.fromhex("0000 00fc e083 1f80"))
            self.assertEqual(data[SIZE:], b"ARM!")
            self.assertEqual(d3ox.check(data), d3ox.check(d3ox.pack(b"ARM!")))
            info = subprocess.check_output(
                [sys.executable, "3ds/tools/d3ox.py", "info", image], text=True
            )
            self.assertIn("3DOX v3  65540 bytes", info)
            self.assertIn("Header 65536 bytes  Payload offset 0x10000", info)
            self.assertIn("Payload 4 bytes at 0x20100000", info)
            self.assertIn("Icon 24x24, ARGB1555", info)

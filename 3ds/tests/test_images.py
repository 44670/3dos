# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the v4 file layout separately from the USB block protocol."""

import gc
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

import d3ox
from fixture import BASE, BUILD, Console, fat_card, u32, word
from sdk_fixture import App, symbols
from test_switch import KEYS, SCRATCH, call, execute, menu

SIZE = 0x10000


class ImageTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_payload_offset_and_usb_wire_size(self):
        self.assertEqual(d3ox.HEADER_SIZE, SIZE)
        self.assertEqual(KEYS[:8], b"3DOX\x04\x00\x80\x00")
        body = KEYS[SIZE:]
        self.assertEqual(len(KEYS), SIZE + len(body))
        self.assertEqual(struct.unpack_from("<II", KEYS, 0x100), (40, 0x03D5))
        self.assertFalse(any(KEYS[0x108:512]))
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
        for seg in d3ox.parse_header(KEYS).segments:
            self.assertEqual(
                m.a11.mem_read(seg.address, seg.file_size), seg.contents(KEYS)
            )

    def test_data_arrives_at_the_linked_boundary_before_startup(self):
        layout = symbols("hello")
        code, data, zero = d3ox.parse_header(KEYS).segments
        self.assertEqual((code.flags, data.flags, zero.flags), (5, 6, 6))
        self.assertEqual(data.address, layout["__d3_ro_end"])
        align = 4096 if layout["__d3_small_pages"] else 1 << 20
        self.assertEqual(data.address, (layout["__d3_data_load"] + align - 1) & -align)
        self.assertLess(data.address - code.address - code.file_size, align)
        self.assertEqual(data.offset % 512, 0)
        self.assertLess(data.offset - code.offset - code.file_size, 512)
        self.assertGreater(data.file_size, 0)
        self.assertEqual(data.address + data.file_size, layout["__d3_data_end"])
        self.assertEqual(zero.address, layout["__d3_l1"])
        self.assertEqual(zero.file_size, 0)
        for usb in (False, True):
            m = App(usb=usb)
            self.assertEqual(
                m.a11.mem_read(data.address, data.file_size), data.contents(KEYS)
            )
            self.assertEqual(
                m.a11.mem_read(zero.address, zero.memory_size), bytes(zero.memory_size)
            )

    def test_small_pages_are_opt_in_and_relink_in_place(self):
        env = os.environ.copy()
        for key in ("MAKEFLAGS", "MFLAGS", "MAKEOVERRIDES", "D3_SMALL_PAGES"):
            env.pop(key, None)
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            out = Path(folder).resolve()
            command = [
                "make",
                "-s",
                "-C",
                "3ds/examples/keys",
                "d3app",
                "D3_DEBUG=0",
                f"D3_OUT={out}",
                f"D3_SDK={BUILD}/sdk",
            ]

            def build(*options):
                subprocess.run([*command, *options], env=env, check=True)
                return (out / "hello.3dox").read_bytes()

            normal = build()
            compact = build("D3_SMALL_PAGES=1")
            self.assertEqual(build(), normal)
            invalid = subprocess.run(
                [*command, "D3_SMALL_PAGES=2"],
                env=env,
                capture_output=True,
                check=False,
            )
            self.assertNotEqual(invalid.returncode, 0)
            self.assertIn(b"D3_SMALL_PAGES", invalid.stderr)

        default = d3ox.parse_header(normal)
        small = d3ox.parse_header(compact)
        code, data = small.segments[:2]
        self.assertEqual(default.segments[1].address, BASE + (1 << 20))
        self.assertEqual(data.address, (BASE + code.file_size + 4095) & ~4095)
        self.assertEqual(data.offset, default.segments[1].offset)
        self.assertEqual(len(normal), len(compact))
        self.assertLess(small.memory_end, default.memory_end)
        m = App(image=compact, usb=True)
        m.frame()
        l1 = m.a11.cpr_read(15, 0, 2, 0, 0, 0, False) & ~0x3FFF
        mixed = word(m.a11, l1 + 4 * (BASE >> 20))
        self.assertEqual(mixed & 1023, 1)
        entry = (mixed & ~1023) + 4 * ((data.address - BASE) >> 12)
        self.assertEqual(word(m.a11, entry - 4), (data.address - 4096) | 0x65E)
        self.assertEqual(word(m.a11, entry), data.address | 0x45E)

    def test_all_loaders_preserve_noinit_and_clear_each_exact_tail(self):
        parts = [
            (BASE, b"code!", 5, d3ox.RX),
            (BASE + 16, b"table", 5, d3ox.R),
            (BASE + 21, b"", 7, d3ox.NOINIT),
            (BASE + 29, b"ab", 10, d3ox.RW),
            (BASE + 45, b"", 7, d3ox.RW),
            (BASE + 61, b"last", 13, d3ox.RW),
            (BASE + 75, b"", 18, d3ox.NOINIT),
        ]
        image = d3ox.pack_segments(BASE, parts)
        seed = bytes(range(96))
        loaded, ready = bytearray(seed), bytearray(seed)
        self.assertEqual(d3ox.parse_header(image).memory_end, BASE + 93)
        for address, data, size, flags in parts:
            if flags == d3ox.NOINIT:
                continue
            p = address - BASE
            loaded[p : p + len(data)] = data
            ready[p : p + size] = data.ljust(size, b"\0")
        for path in ("sd", "usb", "menu"):
            with self.subTest(path=path):
                if path == "menu":
                    m = menu(app=image)
                    m.frame()
                    m.a11.mem_write(BASE, seed)
                    execute(m, success=True)
                else:
                    m = Console(fat_card(image) if path == "sd" else None)
                    m.a11.mem_write(BASE, seed)
                    m.run()
                    if path == "usb":
                        m.enumerate()
                        d3ox.upload(m, image, False)
                        self.assertEqual(m.a11.mem_read(BASE, len(seed)), loaded)
                        m.request(d3ox.EXECUTE)
                self.assertEqual(m.pc(), BASE)
                self.assertEqual(m.a11.mem_read(BASE, len(seed)), ready)

    def test_noinit_counts_toward_slot_limit_without_adding_file_bytes(self):
        for base, capacity in d3ox.SLOTS.items():
            end = base + capacity
            code = base, b"code", 4, d3ox.RX
            image = d3ox.pack_segments(base, [code, (end - 4, b"", 4, d3ox.NOINIT)])
            self.assertEqual(len(image), SIZE + 4)
            self.assertEqual(d3ox.parse_header(image).memory_end, end)
            for invalid in (
                (end - 4, b"", 5, d3ox.NOINIT),
                (end - 4, b"x", 4, d3ox.NOINIT),
                (base + 2, b"", 9, d3ox.NOINIT),
                (base + 4, b"", 0, d3ox.NOINIT),
            ):
                with self.assertRaises(ValueError):
                    d3ox.pack_segments(base, [code, invalid])
            # Forge an out-of-bounds final reservation with a valid CRC.
            data = bytearray(image)
            struct.pack_into("<I", data, d3ox.TABLE + d3ox.SEGMENT.size + 12, 5)
            data[36:40] = u32(d3ox.descriptor_crc(data))
            m = Console(fat_card(bytes(data)))
            m.a11.mem_write(base, b"seed")
            m.run()
            self.assertEqual(m.sd_error, 0x35)
            m.enumerate()
            m.request(d3ox.BEGIN)
            m.write(bytes(data[:512]))
            self.assertEqual(m.status()[:2], (4, 0x35))
            self.assertEqual(m.a11.mem_read(base, 4), b"seed")

    def test_elf_noinit_is_distinct_from_bss(self):
        api = BUILD / "api.3dox"
        header = d3ox.parse_header(api.read_bytes())
        zero, reserve = header.segments[-2:]
        self.assertEqual(zero.flags, d3ox.RW)
        self.assertEqual(reserve, (0, symbols("api")["preserved"], 0, 4, d3ox.NOINIT))
        info = subprocess.check_output(
            [sys.executable, "3ds/tools/d3ox.py", "info", api], text=True
        )
        self.assertIn("NOINIT", info)
        self.assertIn(f"Static RAM [{BASE:#010x}, {reserve.address + 4:#010x})", info)

    def test_nonzero_sector_padding_is_rejected_even_with_matching_crc(self):
        parts = [(BASE, b"code", 4, d3ox.RX), (BASE + 32, b"data", 4, d3ox.RW)]
        image = bytearray(d3ox.pack_segments(BASE, parts))
        image[SIZE + 4] = 1
        image[24:28] = u32(zlib.crc32(image[SIZE:]))
        image[36:40] = u32(d3ox.descriptor_crc(image))
        with self.assertRaisesRegex(ValueError, "padding"):
            d3ox.check(image)
        m = Console(fat_card(bytes(image)))
        m.run()
        self.assertEqual(m.sd_error, 0x34)
        m.enumerate()
        m.request(d3ox.BEGIN)
        m.write(bytes(image[:512] + image[SIZE : SIZE + 512]))
        self.assertEqual(m.status()[:2], (4, 0x62))
        self.assertEqual(m.a11.mem_read(BASE + 32, 4), b"\xa5" * 4)

    def test_sd_loader_skips_padding_and_rejects_older_descriptors(self):
        demo = (BUILD / "demo.3dox").read_bytes()
        m = Console(fat_card(demo))
        m.run()
        self.assertEqual(m.pc(), BASE)
        self.assertIn((2852, 1), m.sd.reads)
        self.assertIn((2852 + 64 * 6, 1), m.sd.reads)
        self.assertFalse(any(2852 < sector < 2852 + 64 * 6 for sector, _ in m.sd.reads))
        for version, blocks in [(2, 512), (3, 128), (4, 127), (4, 129)]:
            bad = bytearray(demo)
            struct.pack_into("<HH", bad, 4, version, blocks)
            bad[36:40] = u32(d3ox.descriptor_crc(bad))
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
            self.assertIn("3DOX v4  65540 bytes", info)
            self.assertIn("Header 65536 bytes  Payload offset 0x10000", info)
            self.assertIn("Payload 4 bytes at 0x20100000", info)
            self.assertIn("Icon 24x24, ARGB1555", info)

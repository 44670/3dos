# SPDX-License-Identifier: GPL-3.0-only
"""ResourceFS: files behind the payload of a 3DOX, and programs among them."""

import gc
import unittest

import d3ox
from fixture import BASE, BUILD
from sdk_fixture import App, symbols
from test_switch import KEYS, MENU, args, disk, execute

PROGRAM = (BUILD / "resfs.3dox").read_bytes()
TEXT = b"Hello, world"
WITH_TEXT = d3ox.add_resources(PROGRAM, [("other", b"x" * 700), ("hello.txt", TEXT)])
NESTED = d3ox.add_resources(KEYS, [("inner.3dox", WITH_TEXT), ("empty", b"")])


class ResourceTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def launch(self, image, path):
        m = App("menu", disk=disk(app=image))
        execute(m, path, success=True)
        return m

    def test_directory(self):
        self.assertEqual(d3ox.resources(KEYS), {})
        self.assertEqual(d3ox.check(WITH_TEXT), d3ox.check(PROGRAM))
        offset, size = d3ox.resources(WITH_TEXT)["hello.txt"]
        self.assertEqual(WITH_TEXT[offset : offset + size], TEXT)
        self.assertEqual(offset % 512, 0)
        for files in ([("a", b""), ("a", b"")], [("a/b", b"")], [("n" * 32, b"")]):
            with self.assertRaises(ValueError):
                d3ox.add_resources(KEYS, files)
        with self.assertRaises(ValueError):
            d3ox.add_resources(WITH_TEXT, [("again", b"")])

    def test_program_reads_its_own_file(self):
        for image, path in (
            (WITH_TEXT, b"/3dos/hello.3dox"),
            (NESTED, b"/3dos/hello.3dox/inner.3dox"),
        ):
            m = self.launch(image, path)
            self.assertEqual(args(m.a11), [path])
            code = d3ox.parse_header(PROGRAM).segments[0]
            self.assertEqual(m.a11.mem_read(BASE, code.file_size), code.contents(PROGRAM))
            m.pico.stop_on_idle = False
            at = symbols("resfs")["results"]
            m.a11.emu_start(BASE, 0xFFFFFFFC, timeout=20_000_000, count=60_000_000)
            got = [
                int.from_bytes(m.a11.mem_read(at + 4 * i, 4), "little", signed=True)
                for i in range(8)
            ]
            self.assertEqual(
                got, [1, len(TEXT), 5, ord("w") << 8 | ord("d"), -2, len(TEXT), -6, 1]
            )

    def test_missing_or_damaged(self):
        m = App("menu", disk=disk(app=NESTED))
        self.assertEqual(execute(m, b"/3dos/hello.3dox/other.3dox"), -6)
        self.assertEqual(execute(m, b"/3dos/other.3dox/inner.3dox"), -6)
        broken = bytearray(NESTED)
        broken[(d3ox.HEADER_SIZE + d3ox.parse_header(KEYS).size + 511) // 512 * 512 + 20] ^= 1
        m = App("menu", disk=disk(app=bytes(broken)))
        self.assertEqual(execute(m, b"/3dos/hello.3dox/inner.3dox"), -7)
        m = App("menu", disk=disk(app=KEYS))
        self.assertEqual(execute(m, b"/3dos/hello.3dox/inner.3dox"), -6)
        self.assertEqual(len(MENU) > 0, True)


if __name__ == "__main__":
    unittest.main()

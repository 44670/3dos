# SPDX-License-Identifier: GPL-3.0-only
"""Run host and helper together on the emulated ARM11 and DSpico."""

import gc
import io
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

import d3ox
import transfer
from fixture import BASE, BUILD, fat_card, word
from sdk_fixture import App, symbols


def device(files=None):
    m = App("hello", debug=True, disk=fat_card(files=files))
    m.frame()
    return m


class TransferTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def idle(self, m):
        self.assertEqual(m.status()[0], 0)
        self.assertFalse(m.sd.fifo or m.sd.remaining or m.sd.awaiting_status)
        self.assertEqual(word(m.a11, symbols("transfer")["FatFs"]), 0)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_template_and_stale_payload_cannot_write(self):
        m = device()
        t = transfer.Transfer(m)
        layout = symbols("transfer")
        start = layout["__d3_payload"]
        self.assertEqual(start, t.area)
        template = d3ox.parse_header((BUILD / "transfer.3dox").read_bytes())
        self.assertEqual(
            template.segments[-2],
            (0, start, 0, transfer.HEADER + transfer.WINDOW, d3ox.NOINIT),
        )
        self.assertEqual(
            layout["__d3_payload_end"] - start, transfer.HEADER + transfer.WINDOW
        )
        self.assertGreaterEqual(t.bss[0], layout["__d3_payload_end"])
        m.a11.mem_write(start, transfer.record(transfer.PUSH, "/test.bin", token=1))
        state = d3ox.reload_app(m, (BUILD / "transfer.3dox").read_bytes())
        self.assertEqual(state[:2], (d3ox.STOPPED, 5))
        self.assertIn(b"D3T1 ERR", d3ox.logs(m)[1])
        # The request starts on the writable side of the protection boundary.
        l1 = layout["__d3_l1"]
        self.assertEqual(start, (layout["__d3_data_end"] + 511) & ~511)
        desc = word(m.a11, l1 + 4 * 0x201)
        if layout["__d3_small_pages"]:
            self.assertEqual(start, (layout["__d3_data_load"] + 4095) & ~4095)
            self.assertEqual(desc & 1023, 1)
            entry = (desc & ~1023) + 4 * ((start - BASE) // 4096)
            self.assertEqual(word(m.a11, entry), start | 0x45E)
        else:
            self.assertEqual(start, BASE + 0x100000)
            self.assertEqual(desc, BASE | 0x1940E)
        self.assertEqual(word(m.a11, l1 + 4 * 0x202), 0x2021140E)
        self.assertFalse(m.sd.cmds)
        bad = transfer.record(transfer.PUSH, "/test.bin", data=b"xx", total=2, token=1)
        for data in (bad[:-1], bad[:-1] + b"y", b"X" + bad[1:]):
            with self.assertRaisesRegex(OSError, "InvalidPath"):
                t.run([data])
        self.assertFalse(m.sd.cmds)
        self.idle(m)

    def test_directory_upload_rename_and_verified_download(self):
        m = device()
        t = transfer.Transfer(m)
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "copy.bin"
            root = Path(tmp) / "assets"
            folder = root / "dir"
            folder.mkdir(parents=True)
            file = folder / "A file.dat"
            data = bytes(range(239)) * 27
            file.write_bytes(data)
            (root / "empty.bin").touch()
            (root / "empty folder").mkdir()
            self.assertEqual(t.push(root, "/games/assets/"), len(data))
            self.assertEqual(m.sd.cmds.count((0x300, 0)), 1)
            self.idle(m)
            self.assertCountEqual(
                t.entries("/games/assets/"),
                [("dir", True, 0), ("empty.bin", False, 0), ("empty folder", True, 0)],
            )
            path = "/games/assets/dir/A file.dat"
            self.assertEqual(t.pull(path, target), len(data))
            self.assertEqual(target.read_bytes(), data)
            with self.assertRaises(FileExistsError):
                t.pull(path, target)
            writes = len(m.sd.writes)
            file.write_bytes(b"replacement")
            with self.assertRaisesRegex(OSError, "AlreadyExists"):
                t.push(file, path.upper())
            self.assertEqual(len(m.sd.writes), writes)
            self.assertEqual(t.push(file, "/games/assets/dir/", replace=True), 11)
            self.assertEqual(
                t.entries("/games/assets/dir"), [("A file.dat", False, 11)]
            )
            self.assertEqual(t.pull(path, target, replace=True), 11)
            self.assertEqual(target.read_bytes(), b"replacement")
            self.assertEqual(t.pull("/games/assets/empty.bin", target, replace=True), 0)
            self.assertEqual(target.read_bytes(), b"")
            self.idle(m)

    def test_utf8_names_survive_create_list_replace_and_read(self):
        m = device()
        t = transfer.Transfer(m)
        folder = "/3dos/简体中文/繁體中文/かなカナ/한국어"
        with tempfile.TemporaryDirectory() as tmp:
            local = Path(tmp) / "data"
            local.write_bytes(b"first")
            names = ["測" * 32, "\U00030021" * 16, "進度-저장-セーブ.dat"]
            for name in names:
                self.assertEqual(t.push(local, folder + "/" + name), 5)
            self.assertCountEqual(t.entries(folder), [(s, False, 5) for s in names])
            for name in names:
                path = folder + "/" + name
                local.write_bytes(b"second")
                self.assertEqual(t.push(local, path, replace=True), 6)
                target = Path(tmp) / name
                self.assertEqual(t.pull(path, target), 6)
                self.assertEqual(target.read_bytes(), b"second")
            self.assertCountEqual(t.entries(folder), [(s, False, 6) for s in names])
        self.idle(m)

    def test_interrupted_upload_keeps_original_and_checks_chunk_offset(self):
        m = device({"save.dat": b"old"})
        t = transfer.Transfer(m)

        def chunk(data, offset):
            return transfer.record(
                transfer.PUSH,
                "/3dos/save.dat",
                data=data,
                total=6,
                offset=offset,
                replace=True,
                token=0xFA55FEDE,
            )

        t.run([chunk(b"123", 0)])
        self.assertEqual(
            t.run([transfer.record(transfer.PULL, "/3dos/save.dat")]), (b"old", 3)
        )
        with self.assertRaisesRegex(OSError, "UnexpectedEof"):
            t.run([chunk(b"x", 2)])
        with self.assertRaisesRegex(OSError, "AlreadyExists"):
            t.run([chunk(b"xx", 0)])
        t.run([chunk(b"456", 3)])
        self.assertEqual(
            t.run([transfer.record(transfer.PULL, "/3dos/save.dat")]), (b"123456", 6)
        )
        self.assertEqual(t.entries("/3dos"), [("save.dat", False, 6)])
        self.idle(m)

    def test_crc_mismatch_does_not_overwrite_local_file(self):
        m = device({"save.dat": b"input"})
        t = transfer.Transfer(m)
        fetch = d3ox.fetch

        def damage(dev, op, address, length):
            data = fetch(dev, op, address, length)
            return b"?" + data[1:] if op == d3ox.READ else data

        with tempfile.TemporaryDirectory() as tmp, patch.object(d3ox, "fetch", damage):
            target = Path(tmp) / "save.dat"
            target.write_bytes(b"keep")
            with self.assertRaisesRegex(OSError, "CRC mismatch"):
                t.pull("/3dos/save.dat", target, replace=True)
            self.assertEqual(target.read_bytes(), b"keep")
            self.assertEqual(list(Path(tmp).iterdir()), [target])
        self.idle(m)

    def test_invalid_local_inputs_preserve_running_program(self):
        m = device()
        before = m.status()
        t = transfer.Transfer(m)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "file").touch()
            for path in (
                "",
                "abc",
                "/../abc",
                "//",
                "/3dos//path",
                "/a.",
                "/NUL:",
                "/a*/b",
                "/\x7f",
                "/\u009f",
                "/" + "\U00030021" * 17,
                "/中文" * 37,
                "/" + "x" * 33,
                "/a" * 128,
            ):
                with self.assertRaises(ValueError):
                    t.push(root / "file", path)
            (root / "FILE").touch()
            with self.assertRaisesRegex(ValueError, "collision"):
                t.push(root, "/")
            alias = root / "link"
            alias.symlink_to(root / "file")
            with self.assertRaises(ValueError):
                t.push(alias, "/")
        self.assertEqual(m.status(), before)
        self.assertFalse(m.sd.cmds)

    def test_read_only_card_and_debug_console(self):
        m = device({"save.dat": b"original"})
        m.sd.writable = False
        t = transfer.Transfer(m)
        with self.assertRaisesRegex(OSError, "ReadOnly"):
            t.run(
                [
                    transfer.record(
                        transfer.PUSH, "/3dos/save.dat", replace=True, token=1234
                    )
                ]
            )
        self.assertFalse(m.sd.writes)
        out = io.StringIO()
        with redirect_stdout(out), tempfile.TemporaryDirectory() as tmp:
            cli = d3ox.DebugConsole(m)
            local = Path(tmp) / "save copy.dat"
            self.assertTrue(cli.process(":ls /3dos/"))
            self.assertTrue(cli.process(f':pull /3dos/save.dat "{local}"'))
            self.assertEqual(local.read_bytes(), b"original")
            m.sd.writable = True
            self.assertTrue(cli.process(f':push "{local}" /3dos/copy.dat'))
        self.assertIn("save.dat", out.getvalue())
        self.assertEqual(
            t.run([transfer.record(transfer.PULL, "/3dos/copy.dat")]), (b"original", 8)
        )
        self.idle(m)

# SPDX-License-Identifier: GPL-3.0-only
"""Run the SDK's actual ARM file writer against disposable console SD cards."""

import gc
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

import d3ox
from fixture import fat_card, word
from sdk_fixture import symbols
from test_files import BODY, disk, invoke, open_file, start
from test_switch import MENU, SCRATCH
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_SPSR,
)

SAVE = b"/3dos/Slot 1.dat"
CREATE_NEW = 2 | 4
DATA = SCRATCH + 513


def save(m, fd, data):
    m.a11.mem_write(DATA, data)
    return invoke(m, "__d3_write", fd, DATA, len(data))


def load(m, path, n):
    fd = open_file(m, path)
    assert fd >= 3, fd
    received = invoke(m, "__d3_read", fd, DATA, n + 1)
    assert received == n, received
    assert invoke(m, "__d3_close", fd) == 0
    return bytes(m.a11.mem_read(DATA, n))


class StorageTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def detached(self, m):
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertFalse(m.sd.awaiting_status or m.sd.remaining or m.sd.fifo)
        self.assertEqual(word(m.a11, symbols("stdio")["FatFs"]), 0)

    def test_recover_interrupted_replacement(self):
        # Recreate each durable state on both kinds of card, including a
        # power cut between the two renames and a partially written .tmp.
        def create(m, suffix, data):
            fd = open_file(m, SAVE + suffix, CREATE_NEW)
            self.assertGreaterEqual(fd, 3)
            self.assertEqual(save(m, fd, data), len(data))
            self.assertEqual(invoke(m, "__d3_close", fd), 0)

        def recover(m, finish=False):
            m.a11.mem_write(SCRATCH, SAVE + b"\0")
            fn = "d3_finish_file_recovery" if finish else "d3_recover_file"
            return invoke(m, fn, SCRATCH)

        for fat32 in (False, True):
            m = start(disk(fat32))

            create(m, b".tmp", b"part")
            self.assertEqual(recover(m), -6)
            self.assertEqual(recover(m, finish=True), -6)
            self.assertEqual(load(m, SAVE + b".tmp", 4), b"part")
            create(m, b".bak", b"old")
            m.sd.writable = False
            self.assertLess(recover(m), 0)
            m.sd.writable = True
            self.assertEqual(load(m, SAVE + b".bak", 3), b"old")
            self.assertEqual(recover(m), 1)
            self.assertEqual(recover(m), 0)
            self.assertEqual(load(m, SAVE, 3), b"old")
            self.assertEqual(load(m, SAVE + b".tmp", 4), b"part")
            self.assertEqual(open_file(m, SAVE + b".bak"), -4)
            self.assertEqual(recover(m, finish=True), 0)
            self.assertEqual(open_file(m, SAVE + b".tmp"), -4)

            # A completed installation awaiting backup removal. Reading
            # the primary must leave the backup for the caller to verify.
            create(m, b".bak", b"older")
            self.assertEqual(recover(m), 0)
            self.assertEqual(load(m, SAVE, 3), b"old")
            self.assertEqual(load(m, SAVE + b".bak", 5), b"older")
            self.assertEqual(recover(m, finish=True), 0)
            self.assertEqual(recover(m, finish=True), 0)
            m.a11.mem_write(DATA, b"new")
            self.assertEqual(invoke(m, "d3_replace_file", SCRATCH, DATA, 3), 0)
            self.assertEqual(load(m, SAVE, 3), b"new")
            self.detached(m)

    def test_recovery_rejects_invalid_names_and_directories(self):
        m = start(disk())
        for name in (b"/", b"../slot", b"/" + b"x" * 29, b"/bad\xff"):
            m.a11.mem_write(SCRATCH, name + b"\0")
            for fn in ("d3_recover_file", "d3_finish_file_recovery"):
                self.assertEqual(invoke(m, fn, 0), -1)
                self.assertEqual(invoke(m, fn, SCRATCH), -1)
        self.assertFalse(m.sd.cmds)
        m.a11.mem_write(SCRATCH, SAVE + b".bak\0")
        self.assertEqual(invoke(m, "__d3_path_op", 0, SCRATCH, 0), 0)
        m.a11.mem_write(SCRATCH, SAVE + b"\0")
        self.assertLess(invoke(m, "d3_recover_file", SCRATCH), 0)
        self.assertEqual(open_file(m, SAVE), -4)
        for path in (SAVE, SAVE + b".tmp"):
            fd = open_file(m, path, CREATE_NEW)
            self.assertGreaterEqual(fd, 3)
            self.assertEqual(invoke(m, "__d3_close", fd), 0)
        m.a11.mem_write(SCRATCH, SAVE + b"\0")
        self.assertLess(invoke(m, "d3_finish_file_recovery", SCRATCH), 0)
        self.assertEqual(load(m, SAVE + b".tmp", 0), b"")
        m.a11.mem_write(SCRATCH, SAVE + b".bak\0")
        self.assertEqual(invoke(m, "__d3_path_op", 4, SCRATCH, 0), 0)
        self.detached(m)

    def test_guest_pages_and_file_resize(self):
        m = start(disk(), "sdk_memory")
        end = symbols("sdk_memory")["__d3_exit"]
        m.a11.emu_start(m.pc(), end, timeout=10_000_000, count=25_000_000)
        self.assertEqual(m.pc(), end)
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
        log = d3ox.logs(m)[1]
        self.assertIn(b"Page mappings passed", log)
        self.assertIn(b"File resize passed", log)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_c_stdio_update_append_truncate_rename_and_remove(self):
        for fat32 in (False, True):
            m = start(disk(fat32))
            m.sd.sdsc = not fat32
            m.sd.busy_polls = 2
            self.assertEqual(invoke(m, "exercise_writes"), 0)
            self.assertTrue(any(n > 1 for _, n in m.sd.writes))
            self.assertTrue(any(n == 1 for _, n in m.sd.writes))
            self.assertEqual(
                m.sd.cmds.count((0x40D, 0x12340000)),
                len(m.sd.writes) * 3 + m.sd.cmds.count((0x300, 0)),
            )
            self.assertEqual(load(m, b"/3dos/boot.firm", len(BODY)), BODY)
            self.assertEqual(open_file(m, b"/saves/save.bin"), -4)
            self.detached(m)

    def test_unaligned_buffer_and_write_protection(self):
        for protected in ("switch", 0x10, 0x20):
            card = disk()
            m = start(card)
            if protected == "switch":
                m.sd.writable = False
            else:
                m.sd.csd = protected
            self.assertEqual(open_file(m, SAVE, CREATE_NEW), -10)
            self.assertEqual(load(m, b"/3dos/boot.firm", len(BODY)), BODY)
            self.assertFalse(m.sd.writes)
            m.sd.writable = True
            m.sd.csd = 0
            fd = open_file(m, SAVE, CREATE_NEW)
            self.assertGreaterEqual(fd, 3)
            self.assertEqual(invoke(m, "__d3_read", fd, DATA, 1), -9)
            self.assertEqual(save(m, fd, BODY), len(BODY))
            self.assertEqual(invoke(m, "__d3_close", fd), 0)
            self.assertEqual(open_file(m, SAVE, CREATE_NEW), -8)
            self.assertEqual(load(m, SAVE, len(BODY)), BODY)
            fd = open_file(m, SAVE)
            self.assertEqual(save(m, fd, b"x"), -9)
            self.assertEqual(invoke(m, "__d3_close", fd), 0)
            self.detached(m)

    def test_sync_failure_never_claims_a_successful_close(self):
        for failure in ("crc", "r1", "timeout", "wp"):
            with self.subTest(failure=failure):
                m = start(fat_card())
                fd = open_file(m, SAVE, CREATE_NEW)
                if failure == "crc":
                    m.sd.fail_write = 2852
                elif failure == "r1":
                    m.sd.write_status = 0x900 | (1 << 19)
                elif failure == "timeout":
                    m.sd.busy_polls = 50000
                else:
                    m.sd.writable = False
                self.assertEqual(save(m, fd, BODY), -1)
                n = len(m.sd.writes)
                self.assertLess(invoke(m, "__d3_sync", fd), 0)
                self.assertLess(invoke(m, "__d3_close", fd), 0)
                self.assertEqual(len(m.sd.writes), n)
                self.detached(m)

    def test_short_write_and_full_card_preserve_written_prefix(self):
        card = fat_card()
        info = bytearray(512)
        struct.pack_into("<I", info, 0, 0x41615252)
        struct.pack_into("<III", info, 484, 0x61417272, 1, 3)
        struct.pack_into("<I", info, 508, 0xAA550000)
        card[2049] = info
        m = start(card)
        fd = open_file(m, SAVE, CREATE_NEW)
        self.assertEqual(save(m, fd, BODY), 1024)
        self.assertEqual(save(m, fd, BODY[1024:]), -22)
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assertEqual(load(m, SAVE, 1024), BODY[:1024])
        # Keep the one allocated cluster, then fail partway through an
        # extension. The prefix and logical offset must survive the error.
        fd = open_file(m, SAVE, 3)
        self.assertGreaterEqual(fd, 3)
        # AAPCS passes off_t in the aligned r2/r3 pair after the descriptor.
        self.assertEqual(invoke(m, "ftruncate", fd, 0, 512, 0), 0)
        self.assertEqual(invoke(m, "ftruncate", fd, 0, 2048, 0), -1)
        self.assertEqual(invoke(m, "__d3_size", fd), 1024)
        self.assertEqual(save(m, fd, b"+"), 1)
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assertEqual(load(m, SAVE, 1024), b"+" + BODY[1:512] + bytes(512))
        self.detached(m)

    def test_usb_cannot_pause_or_reset_during_a_write(self):
        m = start(fat_card())
        fd = open_file(m, SAVE, CREATE_NEW)
        u = m.a11
        u.mem_write(DATA, BODY)
        names = symbols("stdio")
        for i, value in enumerate((fd, DATA, len(BODY))):
            u.reg_write(UC_ARM_REG_R0 + i, value)
        end = SCRATCH + 0x8000
        u.reg_write(UC_ARM_REG_LR, end)
        u.emu_start(names["__d3_write"], names["sd_write"], count=8_000_000)
        self.assertEqual(m.pc(), names["sd_write"])
        # Enter the real debug IRQ just before the first sector is issued.
        cpsr = u.reg_read(UC_ARM_REG_CPSR)
        u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x92)
        u.reg_write(UC_ARM_REG_SPSR, cpsr)
        u.reg_write(UC_ARM_REG_LR, names["sd_write"] + 4)
        u.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
        struct.pack_into("<I", m.aux, 0x10C, 30)
        self.assertEqual(d3ox.console_info(m).flags, 1)
        for op in (d3ox.RESET, d3ox.PAUSE):
            with self.assertRaises(OSError):
                m.request(op)
        m.pico.stop_on_idle = False
        u.emu_start(m.pc(), end, count=15_000_000)
        self.assertEqual(m.pc(), end)
        self.assertEqual(u.reg_read(UC_ARM_REG_R0), len(BODY))
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assertEqual(load(m, SAVE, len(BODY)), BODY)
        self.detached(m)

    def test_buffered_save_is_flushed_before_normal_exit_or_handoff(self):
        for handoff in (False, True):
            card = fat_card(MENU)
            m = start(card)
            self.assertEqual(invoke(m, "buffer_save"), 0)
            if handoff:
                m.a11.mem_write(SCRATCH, b"/3dos/menu.3dox\0")
                invoke(m, "d3_exec", SCRATCH, 0, 0, success=True)
            else:
                m.a11.reg_write(UC_ARM_REG_PC, symbols("stdio")["__d3_exit"])
                self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
            self.detached(m)
            self.assertEqual(load(start(card), b"/save.dat", 8), b"buffered")

    def test_buffered_flush_error_stops_launch(self):
        m = start(fat_card(MENU))
        self.assertEqual(invoke(m, "buffer_save"), 0)
        m.sd.write_status = 0x900 | (1 << 19)
        m.a11.mem_write(SCRATCH, b"/3dos/menu.3dox\0")
        self.assertEqual(invoke(m, "d3_exec", SCRATCH, 0, 0), -10)

    def test_no_writes_in_firm(self):
        self.assertFalse(
            {"sd_write", "disk_write", "f_write"} & symbols("arm11").keys()
        )


class Image:
    """Sparse file backing shared with dosfstools, always a local temporary file."""

    def __init__(self, stream):
        self.stream = stream

    def get(self, sector, default):
        self.stream.seek(sector * 512)
        data = self.stream.read(512)
        assert len(data) == 512
        return data

    def __setitem__(self, sector, data):
        assert len(data) == 512
        self.stream.seek(sector * 512)
        self.stream.write(data)


MKFS, FSCK = (
    shutil.which(name, path="/usr/sbin:/sbin:/usr/bin")
    for name in ("mkfs.fat", "fsck.fat")
)


@unittest.skipUnless(MKFS and FSCK, "dosfstools is optional")
class FormattedTests(unittest.TestCase):
    def test_real_fat_images_with_two_tables(self):
        for fat, sectors, kib in [(16, 64, 262144), (32, 1, 65536)]:
            with self.subTest(fat=fat), tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "card.img"
                subprocess.check_output(
                    [MKFS, "-C", "-F", str(fat), "-s", str(sectors), path, str(kib)]
                )
                with path.open("r+b") as stream:
                    image = Image(stream)
                    m = start(image)
                    self.assertEqual(invoke(m, "exercise_writes"), 0)
                    fd = open_file(m, b"/unaligned.bin", CREATE_NEW)
                    data = BODY * 2
                    self.assertEqual(save(m, fd, data), len(data))
                    self.assertEqual(invoke(m, "__d3_close", fd), 0)
                    self.assertEqual(load(m, b"/unaligned.bin", len(data)), data)
                    if fat == 16:
                        self.assertIn(32, [n for _, n in m.sd.writes])
                    boot = image.get(0, None)
                    base = struct.unpack_from("<H", boot, 14)[0]
                    length = (
                        struct.unpack_from("<H", boot, 22)[0]
                        or struct.unpack_from("<I", boot, 36)[0]
                    )
                    self.assertEqual(boot[16], 2)
                    stream.seek(base * 512)
                    self.assertEqual(
                        stream.read(length * 512), stream.read(length * 512)
                    )
                check = subprocess.run(
                    [FSCK, "-n", path], check=False, capture_output=True, text=True
                )
                self.assertEqual(check.returncode, 0, check.stdout + check.stderr)
                # FatFs itself ignores the mirror write result. The SDK must not.
                with path.open("r+b") as stream:
                    m = start(Image(stream))
                    m.sd.fail_write = base + length
                    fd = open_file(m, b"/mirror.tmp", CREATE_NEW)
                    self.assertEqual(save(m, fd, b"mirror"), -1)
                    self.assertLess(invoke(m, "__d3_close", fd), 0)

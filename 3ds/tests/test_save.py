# SPDX-License-Identifier: GPL-3.0-only
"""Check the ARM11 save API against disposable cards, including the actual write LBAs."""

import gc
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

from fixture import fat_card
from sdk_fixture import pages, symbols
from test_files import invoke, open_file, start
from test_storage import FSCK, MKFS, Image
from test_switch import SCRATCH
from unicorn import UC_HOOK_CODE

NAME = b"garden/slot.sav"
PATH = b"/3dos_save/" + NAME
LIMIT = 1501
DATA = SCRATCH + 515  # The game can supply an unaligned byte buffer.


def call(m, action, *args, name=NAME, limit=LIMIT):
    m.a11.mem_write(SCRATCH, name + b"\0")
    return invoke(m, "d3_save_" + action, SCRATCH, limit, *args)


def write(m, body, **kwargs):
    m.a11.mem_write(DATA, body)
    return call(m, "write", DATA, len(body), **kwargs)


def read(m, capacity=LIMIT, **kwargs):
    n = call(m, "read", DATA, capacity, **kwargs)
    return bytes(m.a11.mem_read(DATA, n)) if n >= 0 else n


def sectors(runs):
    return [s for first, count in runs for s in range(first, first + count)]


def prepared(fat32=True, limit=LIMIT):
    # Existing files leave holes between the free clusters.
    card = fat_card(fat32=fat32, files={"other.dat": bytes(12288)})
    m = start(card)
    assert call(m, "prepare", limit=limit) == 0
    fd = open_file(m, PATH)
    assert fd >= 3
    size = 1024 * (1 + (limit + 511) // 512)
    # Ask the ordinary FatFs reader for the exact sectors of the new file.
    m.sd.reads.clear()
    assert invoke(m, "__d3_read", fd, DATA, size + 1) == size
    assert invoke(m, "__d3_close", fd) == 0
    base = 2848 if fat32 else 2145
    mapping = [s for s in sectors(m.sd.reads) if s >= base]
    assert len(mapping) == size // 512 == len(set(mapping))
    m.sd.writes.clear()
    return m, mapping


class SaveTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_c_declaration_and_game_directories(self):
        self.assertEqual(invoke(start(fat_card()), "exercise_saves"), 0)

    def test_full_card_and_occupied_names(self):
        card = fat_card()
        info = bytearray(512)
        struct.pack_into("<I", info, 0, 0x41615252)
        # Two directories and one cluster left for the entire two-slot file.
        struct.pack_into("<III", info, 484, 0x61417272, 3, 3)
        struct.pack_into("<I", info, 508, 0xAA550000)
        card[2049] = info
        m = start(card)
        self.assertEqual(call(m, "prepare"), -16)
        self.assertEqual(read(m), -6)
        # An unrelated file must survive another preparation attempt.
        fd = open_file(m, PATH, 2 | 4)
        self.assertGreaterEqual(fd, 3)
        m.a11.mem_write(DATA, b"somebody else's file")
        self.assertEqual(invoke(m, "__d3_write", fd, DATA, 20), 20)
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        m.sd.writes.clear()
        self.assertEqual(call(m, "prepare"), -15)
        self.assertEqual(write(m, b"do not truncate"), -15)
        self.assertFalse(m.sd.writes)

    def test_reader_lock_and_pending_directory_changes(self):
        m, _ = prepared()
        for name, mode in ((PATH, 1), (b"/other.dat", 2 | 4)):
            fd = open_file(m, name, mode)
            self.assertGreaterEqual(fd, 3)
            m.sd.writes.clear()
            self.assertEqual(write(m, b"hold"), -12)
            self.assertFalse(m.sd.writes)
            self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assertEqual(write(m, b"resume"), 0)
        self.assertEqual(read(m), b"resume")

    def test_wrap_and_cold_fallback(self):
        m, mapping = prepared()
        self.assertEqual(write(m, b"old"), 0)
        # Move A to the last generation before wrap and discard the empty B.
        header = m.sd.disk[mapping[0]]
        struct.pack_into("<I", header, 12, 0xFFFFFFFF)
        struct.pack_into("<I", header, 508, zlib.crc32(header[:508]))
        m.sd.disk[mapping[4]] = bytes(512)
        self.assertEqual(write(m, b"after wrap"), 0)
        self.assertEqual(read(m), b"after wrap")
        m.sd.disk[mapping[5]][0] ^= 1
        cold = start(m.sd.disk)
        self.assertEqual(write(cold, b"repair"), 0)
        self.assertEqual(sectors(cold.sd.writes), [mapping[5], mapping[4]])
        self.assertEqual(read(cold), b"repair")

    def test_fragmented_slots_write_only_payload_then_header(self):
        for fat32 in (False, True):
            with self.subTest(fat32=fat32):
                m, mapping = prepared(fat32)
                m.sd.sdsc = not fat32
                self.assertNotEqual(mapping, list(range(mapping[0], mapping[0] + 8)))
                self.assertEqual(read(m), b"")
                self.assertEqual(call(m, "prepare"), 0)
                self.assertFalse(m.sd.writes)
                for i, n in enumerate((1, 511, 512, 513, 1024, LIMIT, 39)):
                    m.sd.writes.clear()
                    body = bytes([i + 1]) * n
                    self.assertEqual(write(m, body), 0)
                    slot = (i % 2) * 4
                    self.assertEqual(
                        sectors(m.sd.writes),
                        mapping[slot + 1 : slot + 1 + (n + 511) // 512]
                        + [mapping[slot]],
                    )
                    self.assertEqual(m.sd.writes[-1], (mapping[slot], 1))
                    m.sd.writes.clear()
                    self.assertEqual(read(m, n), body)
                    self.assertEqual(read(m, n - 1), -2)
                    self.assertFalse(m.sd.writes)
                self.assertEqual(read(start(m.sd.disk)), body)

    def test_power_cut_after_each_sector_and_torn_commit(self):
        for fat32 in (False, True):
            m, mapping = prepared(fat32)
            old = b"last complete village"
            now = bytes(range(250)) * 6
            self.assertEqual(write(m, b"first"), 0)
            self.assertEqual(write(m, old), 0)
            before = m.sd.disk.copy()
            m.sd.writes.clear()
            self.assertEqual(write(m, now), 0)
            writes = sectors(m.sd.writes)
            self.assertEqual(writes, mapping[1:4] + [mapping[0]])
            # Replay each durable prefix, then start a fresh ARM11 image.
            for i, sector in enumerate(writes):
                self.assertEqual(read(start(before)), old)
                if i == len(writes) - 1:
                    torn = before.copy()
                    torn[sector] = m.sd.disk[sector][:256] + before[sector][256:]
                    self.assertEqual(read(start(torn)), old)
                before[sector] = m.sd.disk[sector]
            self.assertEqual(read(start(before)), now)

    def test_rename_invalidates_verified_payload(self):
        m, mapping = prepared()
        other = b"garden/other.sav"
        self.assertEqual(call(m, "prepare", name=other), 0)
        for name in (NAME, other):
            self.assertEqual(write(m, b"good", name=name), 0)
            self.assertEqual(write(m, b"latest", name=name), 0)
        # Identical headers, but only one file still has a valid second slot.
        m.sd.disk[mapping[5]][0] ^= 1
        target = b"/3dos_save/" + other
        for src, dst in ((target, target + b".bak"), (PATH, target)):
            m.a11.mem_write(SCRATCH, src + b"\0")
            m.a11.mem_write(DATA, dst + b"\0")
            self.assertEqual(invoke(m, "__d3_path_op", 2, SCRATCH, DATA), 0)
        m.sd.writes.clear()
        self.assertEqual(write(m, b"next", name=other), 0)
        self.assertEqual(sectors(m.sd.writes), [mapping[5], mapping[4]])
        self.assertEqual(read(m, name=other), b"next")

    def test_bad_payload_preserves_only_surviving_slot(self):
        m, mapping = prepared()
        self.assertEqual(write(m, b"good"), 0)
        self.assertEqual(write(m, b"newer"), 0)
        m.sd.disk[mapping[5]][0] ^= 1
        self.assertEqual(read(m), b"good")
        m.sd.writes.clear()
        self.assertEqual(write(m, b"recovered"), 0)
        self.assertEqual(sectors(m.sd.writes), [mapping[5], mapping[4]])
        self.assertEqual(read(m), b"recovered")
        for index in (0, 4):
            m.sd.disk[mapping[index]][508] ^= 1
        m.sd.writes.clear()
        self.assertEqual(read(m), -15)
        self.assertEqual(call(m, "prepare"), -15)
        self.assertEqual(write(m, b"ignore"), -15)
        self.assertFalse(m.sd.writes)

    def test_invalid_inputs_never_create_resize_or_truncate(self):
        m = start(fat_card())
        for name in (
            b"",
            b"single",
            b"/root/path",
            b"a/b/c",
            b"../x",
            b"x/..",
            b"a/\\b",
            b"bad/\xff",
            b"x/" + b"a" * 33,
        ):
            self.assertEqual(call(m, "prepare", name=name), -1)
        self.assertEqual(invoke(m, "d3_save_prepare", 0, LIMIT), -1)
        for limit in (0, 0x80000000, 0xFFFFFFFF):
            self.assertEqual(call(m, "prepare", limit=limit), -2)
        self.assertEqual(call(m, "write", 0, 1), -2)
        self.assertEqual(call(m, "read", 0, 100), -2)
        self.assertEqual(call(m, "write", DATA, 0), -2)
        self.assertEqual(call(m, "write", DATA, LIMIT + 1), -2)
        self.assertFalse(m.sd.cmds)
        self.assertEqual(read(m), -6)
        self.assertEqual(write(m, b"missing"), -6)
        self.assertFalse(m.sd.writes)
        self.assertEqual(call(m, "prepare"), 0)
        self.assertEqual(write(m, b"kept"), 0)
        m.sd.writes.clear()
        for limit in (100, LIMIT - 1, LIMIT + 1, 4096):
            self.assertEqual(call(m, "prepare", limit=limit), -15)
            self.assertEqual(read(m, limit=limit), -15)
            self.assertEqual(write(m, b"wrong", limit=limit), -15)
        self.assertEqual(read(m), b"kept")
        self.assertFalse(m.sd.writes)

    def test_bad_chain_and_read_errors_never_allocate(self):
        for fat32 in (False, True):
            m, mapping = prepared(fat32)
            self.assertEqual(write(m, b"keep"), 0)
            m = start(m.sd.disk)  # Cold session must verify the previous payload.
            m.sd.fail_sector = mapping[1]
            self.assertLess(write(m, b"new"), 0)
            m.sd.fail_sector = None
            self.assertFalse(m.sd.writes)
            fat, data, fmt = (2080, 2848, "<I") if fat32 else (2049, 2145, "<H")
            cluster = 2 + (mapping[-1] - data) // 2
            first = 2 + (mapping[0] - data) // 2
            for link in (0, 1, first, cluster, 0xFFF7):
                struct.pack_into(
                    fmt, m.sd.disk[fat], cluster * struct.calcsize(fmt), link
                )
                self.assertLess(write(m, b"new"), 0)
                self.assertFalse(m.sd.writes)

    def test_faults_keep_previous_generation_and_restore_display(self):
        m, mapping = prepared()
        self.assertEqual(write(m, b"prior"), 0)
        for fail in mapping[4:] + [None]:
            with self.subTest(fail=fail):
                device = start(m.sd.disk.copy())
                device.sd.fail_write = fail
                device.sd.writable = fail is not None
                self.assertLess(write(device, bytes(LIMIT)), 0)
                self.assertEqual(device.display.frames[-1], pages(0))
                self.assertEqual(device.sd.regs[0x24:0x26], bytes(2))
                self.assertEqual(read(start(device.sd.disk)), b"prior")
                self.assertTrue(set(sectors(device.sd.writes)) <= set(mapping[4:]))

    def test_notice_latches_before_writes_and_preserves_game_pages(self):
        m = start(fat_card())
        display = m.display
        bottom = [pages(i)[1] for i in range(2)]
        for i, address in enumerate(bottom):
            m.a11.mem_write(address, bytes([0x40 + i]) * 153600)
        addr = symbols("stdio")["sd_write"]
        active = []

        def observe(uc, pc, size, context):
            slot = (display.reg(0x57C) >> 4) & 1
            self.assertEqual(slot, display.reg(0x578) & 1)
            self.assertEqual(slot, display.reg(0x478) & 1)
            self.assertGreater(m.ticks // 16667, display.swap_tick[0x500])
            active.append(display.reg(0x568 + slot * 4))

        m.a11.hook_add(UC_HOOK_CODE, observe, None, addr, addr)
        self.assertTrue(invoke(m, "d3_3ds_set_swap_interval", 2))
        self.assertEqual(call(m, "prepare"), 0)
        self.assertEqual(display.frames[-1], pages(0))
        page = display.frames[-2][1]
        self.assertNotIn(page, bottom)
        self.assertEqual(set(active), {page})
        self.assertEqual(zlib.crc32(m.a11.mem_read(page, 153600)), 0xEB609573)
        active.clear()
        # Enter a save during an async, stereo VRAM swap.
        m.mcu.model = 0
        self.assertTrue(invoke(m, "d3_3ds_set_top_mode", 2))
        left, right, lower = 0x18000000, 0x18100000, 0x18200000
        self.assertTrue(invoke(m, "d3_3ds_present_async", left, right, lower))
        original = [display.reg(i) for i in (0x468, 0x46C, 0x494, 0x498, 0x568, 0x56C)]
        self.assertEqual(write(m, b"playing"), 0)
        self.assertEqual(display.frames[-2:], [[left, page], [left, lower]])
        self.assertEqual(zlib.crc32(m.a11.mem_read(page, 153600)), 0x85CC084D)
        self.assertEqual(set(active), {page})
        self.assertEqual(
            original,
            [display.reg(i) for i in (0x468, 0x46C, 0x494, 0x498, 0x568, 0x56C)],
        )
        self.assertTrue(invoke(m, "d3_3ds_present_ready"))
        for i, address in enumerate(bottom):
            self.assertEqual(
                m.a11.mem_read(address, 153600), bytes([0x40 + i]) * 153600
            )
        self.assertTrue(invoke(m, "d3_present"))
        self.assertEqual(display.frames[-1], pages(0))
        self.assertFalse(invoke(m, "d3_3ds_present_due"))

    def test_display_timeout_cancels_before_modifying_card(self):
        m = start(fat_card())
        m.display.stalled = True
        self.assertEqual(call(m, "prepare"), -12)
        self.assertFalse(m.sd.writes)
        m.display.stalled = False
        self.assertEqual(call(m, "prepare"), 0)
        m.sd.writes.clear()
        m.display.stalled = True
        self.assertEqual(write(m, b"data"), -12)
        self.assertFalse(m.sd.writes)
        self.assertEqual(read(m), b"")

    def test_restore_timeout_does_not_release_a_live_page(self):
        m, _ = prepared()
        addr = symbols("stdio")["sd_write"]
        m.a11.hook_add(
            UC_HOOK_CODE,
            lambda *_: setattr(m.display, "stalled", True),
            None,
            addr,
            addr,
        )
        m.a11.ctl_flush_tb()
        self.assertEqual(write(m, b"complete"), 0)
        self.assertTrue(m.display.stalled)
        self.assertFalse(invoke(m, "d3_3ds_present_ready"))
        self.assertFalse(invoke(m, "d3_framebuffer", 1))
        m.display.stalled = False
        m.ticks += 20000
        self.assertTrue(invoke(m, "d3_3ds_present_ready"))
        self.assertTrue(invoke(m, "d3_present"))
        self.assertEqual(m.display.frames[-1], pages(1))
        self.assertEqual(read(m), b"complete")

    @unittest.skipUnless(MKFS and FSCK, "dosfstools is optional")
    def test_eight_mib_slots_on_a_formatted_card(self):
        # A fresh FAT32 volume with 32 KiB clusters and both FAT copies.
        # The sparse backing file occupies only the sectors used by this test.
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "card.img"
            subprocess.check_output(
                [MKFS, "-C", "-F", "32", "-s", "64", path, "4194304"]
            )
            with path.open("r+b") as stream:
                image = Image(stream)
                m = start(image)
                limit, data = 8 << 20, 0x21000001
                m.a11.mem_write(SCRATCH, NAME + b"\0")

                def large(action, *args):
                    m.sd.writes.clear()
                    m.sd.reads.clear()
                    return invoke(
                        m,
                        "d3_save_" + action,
                        SCRATCH,
                        limit,
                        *args,
                        timeout=60_000_000,
                        count=0,
                    )

                self.assertEqual(large("prepare"), 0)
                # The final allocation write publishes the empty B header.
                second = m.sd.writes[-1][0]
                first = second - 1 - limit // 512
                boot = image.get(0, None)
                base = struct.unpack_from("<H", boot, 14)[0]
                length = struct.unpack_from("<I", boot, 36)[0]
                self.assertEqual(boot[16], 2)
                self.assertGreater(first, base + 2 * length)
                stream.seek(0)
                metadata = stream.read(first * 512)
                big = bytes(range(256)) * (limit // 256)
                m.a11.mem_write(data, big)
                self.assertEqual(large("write", data, limit), 0)
                self.assertEqual(
                    sectors(m.sd.writes), list(range(first + 1, second)) + [first]
                )
                self.assertEqual(len(m.sd.writes), 513)
                m.a11.mem_write(data, bytes(limit))
                self.assertEqual(large("read", data, limit), limit)
                self.assertEqual(m.a11.mem_read(data, limit), big)
                self.assertFalse(m.sd.writes)
                self.assertEqual(large("write", data, 4003), 0)
                self.assertEqual(
                    sectors(m.sd.writes), list(range(second + 1, second + 9)) + [second]
                )
                self.assertLess(len(sectors(m.sd.reads)), 64)
                self.assertEqual(large("read", data, limit), 4003)
                self.assertFalse(m.sd.writes)
                self.assertEqual(large("write", data, limit + 1), -2)
                self.assertFalse(m.sd.writes)
                stream.seek(0)
                self.assertEqual(stream.read(len(metadata)), metadata)
                stream.seek(base * 512)
                self.assertEqual(stream.read(length * 512), stream.read(length * 512))
            subprocess.check_output([FSCK, "-n", path])

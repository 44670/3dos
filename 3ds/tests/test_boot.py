# SPDX-License-Identifier: GPL-3.0-only
import gc
import hashlib
import struct
import unittest
import zlib

import d3ox
from fixture import (
    BASE,
    BOOT,
    BOTTOM,
    BUILD,
    MENU_BASE,
    SCREEN,
    Console,
    fat_card,
    u32,
    word,
)
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3

DEMO = (BUILD / "demo.3dox").read_bytes()
BODY = DEMO[d3ox.HEADER_SIZE :]
BSS = d3ox.parse_header(DEMO).segments[1]
BSS_RANGE = BSS.address - BASE, BSS.memory_size
SECOND = d3ox.TABLE + d3ox.SEGMENT.size


def altered(image, pos, value):
    data = bytearray(image)
    data[pos : pos + 4] = u32(value)
    data[36:40] = u32(d3ox.descriptor_crc(data))
    return bytes(data)


class BootTests(unittest.TestCase):
    def tearDown(self):
        # Unicorn memory hooks hold references to the synthetic console.
        gc.collect()

    def assert_demo_bss(self, m, previous=None):
        offset, size = BSS_RANGE
        self.assertGreater(offset, len(BODY))
        self.assertEqual(size, 4)
        end = offset + size
        if previous is None:
            previous = b"\xa5" * (end + 32)
        self.assertEqual(
            m.a11.mem_read(BASE, end + 32),
            BODY
            + previous[len(BODY) : offset]
            + bytes(size)
            + previous[end : end + 32],
        )

    def assert_handoff(self, m, body, source):
        self.assertEqual(m.error, 0)
        self.assertEqual(m.pc(), BASE)
        self.assertEqual(m.mailbox[0], 7)
        self.assertEqual(m.a11.mem_read(BASE, len(body)), body)
        self.assertEqual(m.a11.mem_read(0x27FFF000, 4096), b"\xa5" * 4096)
        self.assertEqual(
            [
                m.a11.reg_read(r)
                for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
            ],
            [SCREEN, source, len(body), BOTTOM],
        )
        if source:
            self.assertTrue(m.pico.finished)
            self.assertFalse(m.pico.connected)
            self.assertEqual(word(m.a9, 0x1000000C) & 0xFFFF, 0x10)
            self.assertEqual(word(m.a9, 0x10000010) & 0xFF, 8)
        else:
            self.assertFalse(m.pico.commands)
            self.assertEqual(word(m.a9, 0x1000000C) & 0xFFFF, 0x113)
        if body == BODY:
            offset, length = BSS_RANGE
            self.assertEqual(m.a11.mem_read(BASE + offset, length), bytes(length))
            # Execute the actual menu entry up to the next column of pixels.
            m.a11.emu_start(BASE, 0x28000000, count=40000)
            b, g, r = m.a11.mem_read(BOTTOM + 7 * 240 * 3, 3)
            self.assertEqual(r, 20)
            self.assertEqual((b, g), (3, 20) if source else (20, 3))

    def test_firm_layout(self):
        raw = (BUILD / "3dos.firm").read_bytes()
        self.assertEqual(raw[:4], b"FIRM")
        arm11, arm9, screen = struct.unpack_from("<IIB", raw, 8)
        self.assertEqual((arm11, arm9, screen), (BOOT + 0x1400, 0x08008000, 1))
        self.assertEqual(raw[0xA0:512], bytes(352))
        tail = 512
        for i, (entry, base, name) in enumerate(
            [(arm9, 0x08008000, "arm9"), (arm11, BOOT, "arm11")]
        ):
            start, addr, n, mode, digest = struct.unpack_from(
                "<4I32s", raw, 64 + i * 48
            )
            self.assertEqual((start, addr, n % 512, mode), (tail, base, 0, i))
            self.assertTrue(addr <= entry < addr + n)
            self.assertLessEqual(addr + n, 0x200E0000 if i else 0x08100000)
            section = raw[start : start + n]
            self.assertEqual(hashlib.sha256(section).digest(), digest)
            self.assertEqual(
                section, (BUILD / (name + ".bin")).read_bytes().ljust(n, b"\0")
            )
            tail += n
        self.assertEqual(tail, len(raw))

    def test_valid_sd_menu_takes_priority_over_connected_cartridge(self):
        menu = (BUILD / "menu.3dox").read_bytes()
        self.assertEqual((BUILD / "arm11.bin").read_bytes()[:4096], bytes(4096))
        m = Console(fat_card(menu))
        m.run()
        self.assertEqual(m.pc(), MENU_BASE)
        for seg in d3ox.parse_header(menu).segments:
            self.assertEqual(
                m.a11.mem_read(seg.address, seg.file_size), seg.contents(menu)
            )
        self.assertFalse(m.pico.commands)
        self.assertEqual(m.power_requests, 0)

    def test_normal_firm_ignores_old_usb_mailbox_tag(self):
        m = Console(fat_card(DEMO))
        m.a11.mem_write(BOOT + 68, b"USB1")
        m.run()
        self.assert_handoff(m, BODY, 0)

    def test_fat32_menu_without_cartridge(self):
        m = Console(fat_card(DEMO), card_power=1)
        self.assertEqual(word(m.a9, 0x10000020) & 0xFFFF, 0x1CA)
        m.run()
        self.assertEqual(m.sd_error, 0)
        self.assertEqual(m.sd.reads[0], (0, 1))
        self.assert_demo_bss(m)
        self.assert_handoff(m, BODY, 0)

    def test_fragmented_fat16_sdsc(self):
        body = bytes(range(256)) * 32 + b"xyz"
        m = Console(fat_card(d3ox.pack(body), partition=0, fat32=False), sdsc=True)
        m.run()
        self.assertIn((0x410, 512), m.sd.cmds)
        self.assertTrue(any(n > 1 for _, n in m.sd.reads))
        self.assertEqual(m.a11.mem_read(BASE + len(body), 256), b"\xa5" * 256)
        self.assert_handoff(m, body, 0)

    def test_missing_menu_to_usb(self):
        m = Console(fat_card())
        m.run()
        self.assertEqual(m.sd_error, 4)
        self.assertEqual(m.mailbox[0], 7)  # no ARM9 polling while USB is idle
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        self.assertEqual(d3ox.upload(m, DEMO)[:2], (3, 0))
        self.assert_demo_bss(m)
        self.assert_handoff(m, BODY, 1)

    def test_corrupt_menu_replaced_with_smaller_usb_image(self):
        bad = bytearray(d3ox.pack(b"old data" * 800))
        bad[-1] ^= 1
        m = Console(fat_card(bad), card_power=8)
        m.run()
        self.assertEqual(m.sd_error, 0x34)
        self.assertNotEqual(m.pc(), BASE)
        m.enumerate()
        d3ox.upload(m, DEMO)
        self.assert_demo_bss(m, bad[d3ox.HEADER_SIZE :])
        self.assert_handoff(m, BODY, 1)

    def test_broken_menu_fallback(self):
        for file, expected in [
            (b"short", 0x30),
            (DEMO[:-1], 0x32),
            (DEMO + b"x", 0x32),
            (altered(DEMO, 8, BASE + 4), 0x31),
            (altered(DEMO, SECOND + 4, BASE + len(BODY) - 1), 0x35),
        ]:
            with self.subTest(length=len(file)):
                m = Console(fat_card(file))
                m.run()
                self.assertEqual(m.sd_error, expected)
                self.assertTrue(m.pico.connected)
                self.assertNotEqual(m.pc(), BASE)
                del m
                gc.collect()

    def test_command_timeout_and_bad_itcm(self):
        m = Console()
        m.sd.hang = True
        m.pico.hang = True
        m.run()
        self.assertEqual(m.sd_error, 0x100)
        self.assertEqual(m.error, 0x52)
        self.assertNotEqual(m.pc(), BASE)
        m = Console()
        m.a9.mem_write(0x01FFE428, bytes(0x1048))
        m.run()
        self.assertEqual(m.error, 0x58)
        self.assertNotEqual(m.pc(), BASE)

    def test_unknown_cartridge(self):
        m = Console()
        m.pico.id = 0x12345678
        m.run()
        self.assertEqual(m.error, 0x53)
        self.assertEqual(word(m.a11, BOOT + 19 * 4), m.pico.id)
        self.assertEqual(len(m.pico.commands), 2)
        self.assertEqual(m.pico.control, [])

    def test_unresponsive_cartridge_and_handshake_errors(self):
        for step, reply, error, count in (
            (1, 0, 0x53, 80),
            (1, 0xFFFFFFFF, 0x53, 80),
            (1, 0x12345678, 0x53, 2),
            (7, 0x12345678, 0x54, 8),
            (13, 0xF0F0F0F0, 0x55, 14),
        ):
            with self.subTest(step=step, reply=hex(reply)):
                m = Console()
                m.pico.id_overrides[step] = reply
                m.run()
                self.assertEqual(m.error, error)
                self.assertEqual(word(m.a11, BOOT + 19 * 4), reply)
                self.assertEqual(len(m.pico.commands), count)
                self.assertEqual(m.pico.control, [])
                del m
                gc.collect()

    def test_usb_fallback_recovers_from_initial_silent_probes(self):
        m = Console(fat_card())
        m.pico.probe_replies.extend([0xFFFFFFFF] * 20 + [0] * 19)
        m.run()
        self.assertEqual(m.error, 0)
        self.assertEqual(m.power_requests, 1)
        self.assertEqual(m.pico.probe_retries, 39)
        self.assertEqual(word(m.a11, BOOT + 19 * 4), m.pico.id)
        self.assertEqual(len(m.pico.commands), 39 * 2 + 14 + len(m.pico.control))
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        self.assertEqual(m.sd_error, 4)

    def test_card_inserted_while_waiting(self):
        m = Console(card_power=1)
        m.insert_after = 2
        m.run()
        self.assertEqual(m.power_requests, 3)
        self.assertTrue(m.pico.connected)
        self.assertEqual(m.error, 0)

    def test_usb_event_gap_during_enumeration_recovers_without_reinit(self):
        m = Console(fat_card())
        m.run()
        m.pico.events.extend([0x80000001] + [0xFFFFFFFF] * 17)
        m.run()
        self.assertEqual(m.error, 0)
        self.assertEqual(m.pico.link_checks, 2)
        self.assertGreaterEqual(m.ticks, 13 * 50_000)
        # A lost second word must not fabricate a valid USB SETUP.
        m.pico.events.extend([0x60400000, 0xFFFFFFFF])
        m.run()
        self.assertEqual(m.pico.control, [(1, 0, 0, 0), (17, 0, 0, 0), (4, 0, 0, 0)])
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        self.assertEqual(sum(item[0] == 1 for item in m.pico.control), 1)
        self.assertEqual(m.sd_error, 4)
        d3ox.upload(m, DEMO)
        self.assert_handoff(m, BODY, 1)

    def test_usb_event_gap_invalidates_pending_execution(self):
        m = Console()
        m.run()
        m.enumerate()
        d3ox.upload(m, DEMO, False)
        m.pico.hold_ack = True
        m.request(d3ox.EXECUTE)
        m.pico.hold_ack = False
        m.pico.events.extend([0xFFFFFFFF, 0xB0000080])
        m.run()
        self.assertNotEqual(m.pc(), BASE)
        self.assertEqual(m.status()[0], 3)
        self.assertEqual(m.pico.link_checks, 0)
        m.request(d3ox.EXECUTE)
        self.assert_handoff(m, BODY, 1)

    def test_usb_execution_requires_final_ack(self):
        m = Console()
        m.run()
        m.enumerate()
        d3ox.upload(m, DEMO, False)
        m.pico.hold_ack = True
        m.request(d3ox.EXECUTE)
        self.assertTrue(m.pico.connected)
        self.assertNotEqual(m.pc(), BASE)
        offset, size = BSS_RANGE
        self.assertEqual(m.a11.mem_read(BASE + offset, size), b"\xa5" * size)
        m.pico.hold_ack = False
        m.enumerate()  # invalidate the old request before its completion
        m.pico.events.append(0xB0000080)
        m.run()
        self.assertNotEqual(m.pc(), BASE)
        self.assertEqual(m.status()[0], 0)

    def test_fallback_when_reading_the_payload_fails(self):
        m = Console(fat_card(DEMO))
        m.sd.fail_sector = 2852 + 6 * (d3ox.HEADER_SIZE // 1024)
        m.run()
        self.assertTrue(m.pico.connected)
        self.assertEqual(m.sd_error, 0x33)
        self.assertNotEqual(m.pc(), BASE)

    def test_even_a_verified_image_needs_a_launch_request(self):
        m = Console()
        m.run()
        m.enumerate()
        body = bytes(range(255)) * 148
        r = d3ox.upload(m, d3ox.pack(body), False)
        self.assertEqual(r, (3, 0, len(body), len(body), zlib.crc32(body)))
        self.assertNotEqual(m.pc(), BASE)
        self.assertTrue(m.pico.connected)
        # A bus reset discards the staged launch without another USB INIT.
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        with self.assertRaises(OSError):
            m.request(d3ox.EXECUTE)
        d3ox.upload(m, DEMO)
        self.assert_handoff(m, BODY, 1)

    def test_reject_and_resume(self):
        m = Console()
        m.run()
        m.enumerate()
        images = [
            (altered(DEMO, 8, 0x08000000), 0x31),
            (altered(DEMO, 12, BASE + 4), 0x31),
            (altered(DEMO, 16, 0), 0x32),
            (altered(DEMO, 16, d3ox.LIMIT + 4), 0x32),
            (altered(DEMO, 20, 1), 0x31),
            (altered(DEMO, 28, 0), 0x31),
            (altered(DEMO, 28, 9), 0x31),
            (altered(DEMO, 32, 24), 0x31),
            (altered(DEMO, 0x100, 183), 0x31),
            (altered(DEMO, 0x104, 0), 0x31),
            (altered(DEMO, d3ox.TABLE, 0), 0x35),
            (altered(DEMO, d3ox.TABLE + 16, d3ox.RW), 0x35),
            (altered(DEMO, SECOND, 512), 0x35),
            (altered(DEMO, SECOND + 16, 7), 0x35),
            (DEMO[:40] + b"x" + DEMO[41:], 0x31),
            (DEMO[:36] + bytes(4) + DEMO[40:], 0x31),
            (altered(DEMO, SECOND + 4, BASE + len(BODY) - 1), 0x35),
            (altered(DEMO, SECOND + 4, BASE + d3ox.LIMIT - 3), 0x35),
            (altered(DEMO, SECOND + 4, 0xFFFFFFFE), 0x35),
            (altered(DEMO, SECOND + 12, 0xFFFFFFFF), 0x35),
            (altered(DEMO, SECOND + 12, 0), 0x35),
        ]
        for data, expected in images:
            with self.assertRaises(ValueError):
                d3ox.check(data)
            m.request(d3ox.BEGIN)
            m.write(data[:512])
            self.assertEqual(m.status()[:2], (4, expected))
            with self.assertRaises(OSError):
                m.request(d3ox.EXECUTE)
        self.assertEqual(m.a11.mem_read(BASE, 64), b"\xa5" * 64)

        for data, code in [
            (BODY, 0x61),
            (BODY.ljust(512, b"!"), 0x62),
            (bytes(512), 0x34),
        ]:
            m.request(d3ox.BEGIN)
            m.write(DEMO[:512])
            m.write(data)
            self.assertEqual(m.status()[:2], (4, code))
            self.assertNotEqual(m.pc(), BASE)
        # Simulate a sender dying mid-file, then use the real host retry logic.
        m.request(d3ox.BEGIN)
        m.write(d3ox.pack(b"x" * 1024)[:512] + b"x" * 512)
        self.assertEqual(m.status()[2], 512)
        with self.assertRaises(OSError):
            m.request(d3ox.EXECUTE)
        d3ox.upload(m, DEMO)
        self.assert_handoff(m, BODY, 1)

    def test_card_seed_vectors(self):
        for i in range(8):
            with self.subTest(selector=i):
                m = Console(selector=i)
                if i & 1:
                    m.pico.id = 0xC00000C2
                m.run()
                self.assertTrue(m.pico.connected)
                del m
                gc.collect()

    def test_reject_legacy_header(self):
        body = b"abcd123"
        prefix = struct.pack(
            "<4sHH5I", b"3DOX", 1, 512, BASE, BASE, len(body), 0, zlib.crc32(body)
        )
        legacy = (prefix + u32(zlib.crc32(prefix))).ljust(512, b"\0") + body
        with self.assertRaises(ValueError):
            d3ox.check(legacy)
        m = Console(fat_card(legacy))
        m.run()
        self.assertEqual(m.sd_error, 0x31)
        m.enumerate()
        m.request(d3ox.BEGIN)
        m.write(legacy[:512])
        self.assertEqual(m.status()[:2], (4, 0x31))
        self.assertEqual(m.a11.mem_read(BASE, 32), b"\xa5" * 32)
        self.assertNotEqual(m.pc(), BASE)

    def test_bss_clear_exact_bytes_after_execute(self):
        body = b"abcde"
        for offset, size in [(5, 1), (37, 317), (1024, 8193), (d3ox.LIMIT - 7, 7)]:
            with self.subTest(offset=offset, size=size):
                image = d3ox.pack(body, bss_offset=offset, bss_size=size)
                m = Console()
                m.run()
                m.enumerate()
                d3ox.upload(m, image, False)
                self.assertEqual(m.a11.mem_read(BASE + offset, size), b"\xa5" * size)
                m.request(d3ox.EXECUTE)
                self.assertEqual(m.pc(), BASE)
                self.assertEqual(m.a11.mem_read(BASE, len(body)), body)
                self.assertEqual(m.a11.mem_read(BASE + offset, size), bytes(size))
                if offset > len(body):
                    self.assertEqual(m.a11.mem_read(BASE + offset - 1, 1), b"\xa5")
                if offset + size < d3ox.LIMIT:
                    self.assertEqual(m.a11.mem_read(BASE + offset + size, 1), b"\xa5")
                del m
                gc.collect()

    def test_packer_checks_bss(self):
        self.assertEqual(
            d3ox.elf_layout(BUILD / "demo.elf")[1][-1], (BSS.address, b"", 4, d3ox.RW)
        )
        self.assertEqual(
            d3ox.parse_header(d3ox.pack(BODY, bss_size=7)).segments[1],
            (0, BASE + len(BODY), 0, 7, d3ox.RW),
        )
        for offset, size in [
            (0, 1),
            (3, 5),
            (4, -1),
            (4, 0),
            (4, d3ox.LIMIT),
            (0xFFFFFFFF, 2),
        ]:
            with self.assertRaises(ValueError):
                d3ox.pack(b"ARM!", bss_offset=offset, bss_size=size)

    def test_menu_and_app_bounds_checked_before_usb_writes(self):
        m = Console()
        m.run()
        m.enumerate()
        room = BOOT - MENU_BASE
        low = d3ox.pack(BODY, base=MENU_BASE)
        for image, expected in (
            (altered(low, 20, 0), 0x31),  # Former low-linked application.
            (altered(low, 12, BASE), 0x31),
            (altered(low, 16, room + 1), 0x32),
            (
                altered(
                    d3ox.pack(BODY, base=MENU_BASE, bss_size=2), SECOND + 4, BOOT - 1
                ),
                0x35,
            ),
            (altered(altered(DEMO, 8, BOOT), 12, BOOT), 0x31),
            (altered(altered(DEMO, 8, BASE + 4096), 12, BASE + 4096), 0x31),
        ):
            with self.assertRaises(ValueError):
                d3ox.check(image)
            m.request(d3ox.BEGIN)
            m.write(image[:512])
            self.assertEqual(m.status()[:2], (4, expected))
        self.assertEqual(m.a11.mem_read(BASE, 64), b"\xa5" * 64)
        self.assertEqual(m.a11.mem_read(MENU_BASE, 64), bytes(64))
        for base in (MENU_BASE, BASE):
            with self.assertRaises(ValueError):
                d3ox.pack(BODY, base=base, bss_offset=d3ox.SLOTS[base], bss_size=1)
        with self.assertRaises(ValueError):
            d3ox.pack(b"a" * (room + 1), base=MENU_BASE)
        with self.assertRaises(ValueError):
            d3ox.pack(BODY, base=BOOT)

    def test_last_menu_bytes_do_not_reach_the_firm_mailbox(self):
        m = Console()
        m.run()
        m.enumerate()
        m.a11.mem_write(BOOT - 8, b"!" * 8)
        initial = m.a11.mem_read(BOOT, 512)
        data = d3ox.pack(
            BODY, base=MENU_BASE, bss_offset=BOOT - MENU_BASE - 7, bss_size=7
        )
        d3ox.upload(m, data)
        self.assertEqual(m.pc(), MENU_BASE)
        self.assertEqual(m.a11.mem_read(BOOT - 8, 8), b"!" + bytes(7))
        self.assertEqual(m.a11.mem_read(BOOT, 512), initial)

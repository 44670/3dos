# SPDX-License-Identifier: GPL-3.0-only
"""Run the no_std example, newlib stdio and shared file lifetime on ARM11."""

import gc
import unittest

import d3ox
from fixture import BUILD, MENU_BASE, fat_card, word
from sdk_fixture import App, symbols
from test_switch import MENU, SCRATCH, call
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0

BODY = b"FIRM" + bytes(range(251)) * 92


def disk(fat32=True):
    card = fat_card(files={"boot.firm": BODY}, fat32=fat32)
    # Alias the VFAT file at the root, in front of the end marker.
    root = 2048 + (32 + 768 if fat32 else 1 + 64)
    directory = root + (2 if fat32 else 34)
    card[root][32:96] = card[directory][:64]
    return card


def start(card, name="stdio"):
    m = App(name, debug=True, disk=card)
    m.pico.stop_on_idle = False
    entry = symbols(name)["main"]
    m.a11.emu_start(m.pc(), entry, timeout=5_000_000, count=8_000_000)
    assert m.pc() == entry
    return m


def invoke(m, name, *args, **kwargs):
    return call(m, name, *args, owner="stdio", **kwargs)


def open_file(m, path=b"/3dos/boot.firm", mode=1):
    m.a11.mem_write(SCRATCH, path + b"\0")
    return invoke(m, "__d3_open", SCRATCH, mode)


def inject_failure(m, name):
    def fail(uc, pc, size, ctx):
        uc.reg_write(UC_ARM_REG_R0, 1)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    addr = symbols("stdio")[name]
    hook = m.a11.hook_add(UC_HOOK_CODE, fail, None, addr, addr)
    m.a11.ctl_flush_tb()
    return hook


class FileTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def assert_detached(self, m, name="stdio"):
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertFalse(m.sd.fifo)
        self.assertEqual(word(m.a11, symbols(name)["FatFs"]), 0)

    def test_rust_and_c_applications(self):
        for fat32 in (False, True):
            for name in ("stdio", "read"):
                with self.subTest(fat32=fat32, name=name):
                    card = disk(fat32)
                    before = {s: bytes(b) for s, b in card.items()}
                    m = App(name, debug=True, disk=card)
                    self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
                    log = d3ox.logs(m)[1]
                    if name == "stdio":
                        self.assertIn(
                            b"stdio: 23096 bytes, 003d, 1.25\nstderr ok\nstdio OK", log
                        )
                        # One missing file attempt, then one mount for all 16 streams.
                        self.assertEqual(m.sd.cmds.count((0x300, 0)), 2)
                    else:
                        self.assertIn(
                            b"23096 bytes, magic [46, 49, 52, 4d]\nRead complete", log
                        )
                        self.assertEqual(m.sd.cmds.count((0x300, 0)), 1)
                    self.assertEqual(before, card)
                    self.assert_detached(m, name)

    def test_rust_eof_and_missing_file(self):
        for body, message in ((None, b"NotFound"), (b"FI", b"UnexpectedEof")):
            card = fat_card(files={"boot.firm": body or b""})
            if body:
                card[2848][32:96] = card[2850][:64]
            m = App("read", debug=True, disk=card)
            self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
            self.assertIn(b"SD read failed: " + message, d3ox.logs(m)[1])
            self.assert_detached(m, "read")

    def test_malformed_paths_do_not_mount(self):
        m = start(disk())
        for path in (
            b"",
            b"/",
            b"/./x",
            b"file:",
            b"a//b",
            b"/a./b",
            b"a/../b",
            b"utf8-\xc3",
            b"\xed\xa0\x80",
            b"\xe0\x80\xaf",
            b"/control-\xc2\x85",
            ("\U00030021" * 17).encode(),
            ("/" + "/".join(["\u4e2d" * 29] * 3)).encode(),
            b"a" * 33,
            b"/x" * 128,
        ):
            self.assertLess(open_file(m, path), 0)
        self.assertLess(invoke(m, "__d3_open", 0), 0)
        self.assertLess(invoke(m, "__d3_close", 3), 0)
        self.assertFalse(m.sd.cmds)

    def test_scans_and_failed_launch_preserve_stream(self):
        m = start(disk())
        fd = open_file(m)
        self.assertGreaterEqual(fd, 3)
        ptr = SCRATCH + 513
        self.assertEqual(invoke(m, "__d3_read", fd, ptr, 517), 517)
        self.assertEqual(m.a11.mem_read(ptr, 517), BODY[:517])
        self.assertEqual(invoke(m, "d3_list_apps", 0, 0), 0)
        self.assertLess(open_file(m, b"/3dos/missing.bin"), 0)
        m.a11.mem_write(SCRATCH, b"/3dos/menu.3dox\0")
        self.assertEqual(invoke(m, "d3_exec", SCRATCH, 0, 0), -6)
        self.assertEqual(invoke(m, "__d3_read", fd, ptr, 4027), 4027)
        self.assertEqual(m.a11.mem_read(ptr, 4027), BODY[517:4544])
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assertLess(invoke(m, "__d3_read", fd, ptr, 4), 0)
        self.assertEqual(m.sd.cmds.count((0x300, 0)), 1)
        self.assert_detached(m)

    def test_idle_stream_survives_usb_disconnect_and_detaches_on_reset(self):
        m = start(disk())
        fd = open_file(m)
        self.assertGreaterEqual(fd, 3)
        # A host disconnect does not take the local filesystem offline.
        m.pico.events.append(0x80000002)
        call(m, "__d3_save_and_poll", owner="arm11")
        self.assertEqual(invoke(m, "__d3_read", fd, SCRATCH, 512), 512)
        self.assertEqual(m.a11.mem_read(SCRATCH, 512), BODY[:512])
        self.assertNotEqual(m.sd.regs[0x24:0x26], bytes(2))
        poll = symbols("arm11")["__d3_save_and_poll"]
        m.a11.reg_write(UC_ARM_REG_LR, poll)
        m.a11.reg_write(UC_ARM_REG_PC, poll)
        m.enumerate()
        self.assertFalse(d3ox.console_info(m).flags)
        self.assertEqual(d3ox.change_pause(m, True)[0], d3ox.PAUSED)
        m.pico.hold_ack = True
        m.request(d3ox.RESET)
        self.assertNotEqual(m.sd.regs[0x24:0x26], bytes(2))
        m.pico.hold_ack = False
        m.pico.events.append(0x30000080)
        m.run()
        self.assertEqual(m.status()[0], 0)
        self.assert_detached(m)

    def test_local_read_while_ep0_remains_stalled(self):
        m = start(disk())
        fd = open_file(m)
        self.assertGreaterEqual(fd, 3)
        # A zero-length console line leaves EP0 stalled. Do not send Status
        # or another SETUP before the application resumes its local reads.
        m.pico.events.extend(
            [0x40000000, 0xC0000000 | (d3ox.CONSOLE_LINE << 16) | d3ox.COOKIE]
        )
        call(m, "__d3_save_and_poll", owner="arm11")
        self.assertTrue(m.pico.stall)
        self.assertEqual(invoke(m, "__d3_read", fd, SCRATCH, 16), 16)
        self.assertEqual(m.a11.mem_read(SCRATCH, 16), BODY[:16])
        self.assertTrue(m.pico.stall)
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assert_detached(m)

    def test_verified_handoff_closes_all_streams_before_jump(self):
        m = start(fat_card(MENU, files={"boot.firm": BODY}))
        for _ in range(3):
            self.assertGreaterEqual(open_file(m), 3)
        closed = []
        addr = symbols("stdio")["d3_file_close"]
        m.a11.hook_add(UC_HOOK_CODE, lambda *args: closed.append(1), None, addr, addr)
        m.a11.mem_write(SCRATCH, b"/3dos/menu.3dox\0")
        invoke(m, "d3_exec", SCRATCH, 0, 0, success=True)
        self.assertEqual(m.pc(), MENU_BASE)
        self.assertEqual(len(closed), 3)
        self.assertEqual(m.sd.cmds.count((0x300, 0)), 1)
        self.assert_detached(m)

    def test_teardown_errors_abort_handoff_and_allow_reopen(self):
        for failure, code in [("d3_file_close", -10), ("d3_volume_unmount", -11)]:
            m = start(fat_card(MENU, files={"boot.firm": BODY}))
            fd = open_file(m)
            hook = inject_failure(m, failure)
            m.a11.mem_write(SCRATCH, b"/3dos/menu.3dox\0")
            self.assertEqual(invoke(m, "d3_exec", SCRATCH, 0, 0), code)
            m.a11.hook_del(hook)
            self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
            fresh = open_file(m)
            self.assertGreaterEqual(fresh, 3)
            self.assertNotEqual(fresh, fd)
            self.assertLess(invoke(m, "__d3_close", fd), 0)
            self.assertEqual(invoke(m, "__d3_close", fresh), 0)
            self.assert_detached(m)

    def test_crc_error_is_not_eof_and_controller_recovers(self):
        m = start(disk())
        fd = open_file(m)
        m.sd.fail_sector = 2852
        self.assertLess(invoke(m, "__d3_read", fd, SCRATCH, 512), 0)
        invoke(m, "__d3_close", fd)
        self.assert_detached(m)
        m.sd.fail_sector = None
        fd = open_file(m)
        self.assertEqual(invoke(m, "__d3_read", fd, SCRATCH, 512), 512)
        self.assertEqual(m.a11.mem_read(SCRATCH, 512), BODY[:512])
        self.assertEqual(invoke(m, "__d3_close", fd), 0)
        self.assert_detached(m)

    def test_only_stdio_pulls_in_libc(self):
        for name in ("hello", "menu", "read", "stdio"):
            link = (BUILD / (name + ".map")).read_text()
            self.assertEqual("libc.a(" in link, name == "stdio")
            self.assertNotIn("libctru", link)

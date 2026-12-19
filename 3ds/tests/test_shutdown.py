# SPDX-License-Identifier: GPL-3.0-only
"""Exercise physical POWER events against the real ARM11 FIRM and SDK."""

import gc
import struct
import unittest

import d3ox
from fixture import BOTTOM, BUILD, SCREEN, Console, fat_card, word
from power_fixture import CTRL, FLUSH, Power
from sdk_fixture import App, half, symbols
from test_files import BODY, invoke, open_file, start
from test_storage import CREATE_NEW, SAVE, load, save
from test_switch import MENU, PARAMS, PATH, SCRATCH, args, call, execute, menu
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_SPSR,
)

PDC = 0x10400400
MASK, LCD, OFF = (0x18, 0xA4), (0x22, 1), (0x20, 1)
SCAN = "d3_process_events_and_scan_input"


def enter_poll(m, fn=SCAN):
    # ARM returns the input snapshot through a hidden pointer in r0.
    m.a11.reg_write(UC_ARM_REG_R0, SCRATCH)
    m.a11.reg_write(UC_ARM_REG_R1, 65)
    m.a11.reg_write(UC_ARM_REG_PC, symbols("stdio")[fn])


def run(m, count=25_000_000):
    m.pico.stop_on_idle = False
    m.a11.emu_start(m.pc(), 0x28000000, timeout=6_000_000, count=count)


def irq(m):
    u = m.a11
    cpsr = u.reg_read(UC_ARM_REG_CPSR)
    u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x92)
    u.reg_write(UC_ARM_REG_SPSR, cpsr)
    u.reg_write(UC_ARM_REG_LR, m.pc() + 4)
    u.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
    struct.pack_into("<I", m.aux, 0x10C, 30)


class ShutdownTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def check_power(self, m):
        m.mcu.press()
        run(m)
        self.assertEqual(m.mcu.writes, [MASK, LCD, OFF])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertFalse(m.sd.awaiting_status or m.sd.remaining or m.sd.fifo)
        self.assertTrue(m.a11.reg_read(UC_ARM_REG_CPSR) & 0x80)
        self.assertEqual(word(m.a11, 0x10202000), 0)
        self.assertEqual(word(m.a11, PDC + 0x5C) & 0xFFFF, 400)
        for port, fb, width in [(PDC, SCREEN, 400), (PDC + 256, BOTTOM, 320)]:
            self.assertEqual(word(m.a11, port + 0x68), fb)
            self.assertEqual(word(m.a11, port + 0x90), 720)
            page = m.a11.mem_read(fb, width * 240 * 3)
            self.assertEqual(page, m.a11.mem_read(fb + 0x100000, len(page)))
            self.assertTrue(any(page))
            # Centered 2x "Shutting down..." in the rotated BGR8 pages.
            x = (width - 12 * len("Shutting down...")) // 2
            line = page[x * 720 : (width - x) * 720]
            stroke = 3 * 4  # Three color bytes per pixel, four pixels per dot.
            glyphs = [15, 14, 12, 11, 11, 9, 12, 16, 0, 16, 12, 12, 12, 4, 4, 4]
            cell = 12 * 720
            for i, dots in enumerate(glyphs):
                self.assertEqual(
                    line[i * cell : (i + 1) * cell].count(255), stroke * dots
                )
            self.assertEqual(page.count(255), line.count(255))
            self.assertTrue(all(c in (0, 255) for c in line))

    def test_cold_event_mask_unrelated_keys_and_i2c_recovery(self):
        m = Console()
        m.mcu.events = 1
        m.mcu.nacks = 1
        m.run()
        self.assertEqual(m.mcu.mask, 0xA4)
        self.assertEqual(m.mcu.events, 0)
        self.assertEqual(m.mcu.writes, [MASK])
        m.enumerate()
        for event in (0xFF, 0x64, 2):
            m.mcu.events = event
            m.ticks += 50_000
            self.assertEqual(m.status()[0], 0)
            self.assertEqual(m.mcu.events, 0)
        m.mcu.model = None
        m.ticks += 50_000
        self.assertEqual(m.status()[0], 0)
        m.mcu.model = 0
        m.mcu.nacks = 1
        self.check_power(m)
        self.assertEqual(m.sd.cmds, [(0x300, 0)])

    def test_late_mcu_and_missing_cartridge(self):
        m = Console(card_power=1)
        m.mcu.model = None
        run(m, 1_500_000)
        self.assertFalse(m.mcu.writes)
        m.mcu.model = 2
        # Allow for the cold SD probe and the first cartridge poll.
        run(m, 3_000_000)
        self.assertGreater(m.power_requests, 0)
        self.assertEqual(m.mcu.writes, [MASK])
        self.check_power(m)

    def test_usb_wait_ready_partial_upload_and_boot_error(self):
        for stage in ("wait", "ready", "receiving", "error"):
            with self.subTest(stage=stage):
                m = Console(fat_card())
                if stage == "error":
                    m.pico.id = 0x12345678
                m.run()
                if stage == "error":
                    self.assertEqual(m.error, 0x53)
                if stage in ("ready", "receiving"):
                    m.enumerate()
                if stage == "receiving":
                    m.request(d3ox.BEGIN)
                    m.write(MENU[:512])
                self.assertEqual(m.sd_error, 4)
                commands = m.sd.cmds.copy()
                self.check_power(m)
                self.assertEqual(m.sd.cmds, commands)

    def test_browser_app_and_usb_pause(self):
        for stage in ("menu", "running", "pause", "irq", "exited"):
            with self.subTest(stage=stage):
                m = menu() if stage == "menu" else App(debug=True)
                power = Power(m, name="menu") if stage == "menu" else None
                m.frame()
                if stage == "irq":
                    irq(m)
                if stage in ("pause", "irq"):
                    d3ox.change_pause(m, True)
                if stage == "exited":
                    d3ox.send_line(m, "press SELECT", timeout=2)
                    self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
                self.check_power(m)
                self.assertEqual(half(m.a11, 0x10103002), 1)
                if power:
                    self.assertIn((FLUSH, 0xFFFF), power.writes)
                    self.assertEqual(power.writes[-1], (CTRL, 0))

    def test_power_in_settings_commits_the_preview_before_sd_shutdown(self):
        m = menu()
        for key in (0, 8, 16):  # START, then Right
            m.keys(key)
            m.frame()
        self.assertFalse(m.sd.writes)
        self.check_power(m)
        self.assertTrue(m.sd.writes)
        reboot = App("menu", disk=m.sd.disk)
        reboot.frame()
        self.assertEqual(call(reboot, "d3_brightness"), 60)

    def test_only_explicit_scan_samples_input(self):
        m = menu(debug=True)
        m.frame()
        samples = m.spi.fifo_reads
        for keys, buttons in ((1, 0x1000), (1, 0x1000), (0, 0)):
            m.keys(keys)
            self.assertEqual(call(m, "d3_present"), 1)
            self.assertEqual(call(m, "d3_debug_readline", SCRATCH, 65), 0)
            self.assertEqual(m.spi.fifo_reads, samples)
            call(m, SCAN, SCRATCH)
            samples += 1
            self.assertEqual(m.spi.fifo_reads, samples)
            self.assertEqual(
                struct.unpack("<Q", m.a11.mem_read(SCRATCH + 24, 8))[0], buttons
            )

    def test_present_leaves_power_for_foreground_events(self):
        m = menu()
        m.frame()
        m.ticks += 50_000
        m.mcu.press()
        self.assertEqual(call(m, "d3_present"), 1)
        self.assertEqual(m.mcu.events, 1)
        self.assertEqual(m.mcu.writes, [MASK])
        run(m)
        self.assertEqual(m.mcu.writes, [MASK, LCD, OFF])

    def test_callbacks_and_buffered_output_on_return_and_power(self):
        for stage in ("return", "power", "console", "paused"):
            with self.subTest(stage=stage):
                card = fat_card()
                m = start(card)
                self.assertEqual(invoke(m, "prepare_exit"), 0)
                self.assertEqual(invoke(m, "d3_3ds_set_top_mode", 2), 1)
                names = symbols("stdio")
                if stage == "return":
                    m.a11.reg_write(UC_ARM_REG_PC, names["__d3_exit"])
                    self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
                else:
                    enter_poll(m, "d3_debug_readline" if stage == "console" else SCAN)
                    if stage == "paused":
                        irq(m)
                        d3ox.change_pause(m, True)
                    m.ticks += 50_000
                self.check_power(m)
                self.assertEqual(m.spi.fifo_reads, 0)
                self.assertEqual(word(m.a11, names["FatFs"]), 0)
                self.assertEqual(load(start(card), b"/exit.dat", 10), b"bufferedBA")

    def test_press_during_programming_is_consumed_after_the_write(self):
        card = fat_card()
        m = start(card)
        fd = open_file(m, SAVE, CREATE_NEW)
        m.sd.busy_polls = 3

        def press(uc, kind, addr, size, value, ctx):
            if m.sd.remaining:
                m.mcu.press()

        fifo = 0x10100030
        hook = m.a11.hook_add(UC_HOOK_MEM_WRITE, press, None, fifo, fifo)
        self.assertEqual(save(m, fd, BODY), len(BODY))
        m.a11.hook_del(hook)
        self.assertEqual(m.mcu.events, 1)
        self.assertFalse(m.sd.awaiting_status)
        self.assertEqual(m.mcu.writes, [MASK])
        enter_poll(m)
        run(m)
        self.assertEqual(m.mcu.writes, [MASK, LCD, OFF])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(load(start(card), SAVE, len(BODY)), BODY)

    def test_callback_capacity_and_standalone_exit(self):
        m = start(fat_card())
        names = symbols("stdio")
        callback = names["poll_during_exit"]
        for _ in range(32):
            self.assertEqual(invoke(m, "atexit", callback), 0)
        self.assertEqual(invoke(m, "d3_atexit", callback), -1)
        m = App("api")
        m.frame()
        run(m, 150_000)
        self.assertEqual(half(m.a11, 0x10103002), 1)
        self.check_power(m)

    def test_failed_flush_requires_a_second_press(self):
        m = start(fat_card())
        self.assertEqual(invoke(m, "prepare_exit"), 0)
        m.sd.write_status = 0x900 | (1 << 19)
        enter_poll(m)
        m.mcu.press()
        run(m, 6_000_000)
        self.assertEqual(m.mcu.writes, [MASK])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(word(m.a11, symbols("stdio")["FatFs"]), 0)
        self.assertIn(b"\x55\x78\xff", m.a11.mem_read(SCREEN, 400 * 240 * 3))
        writes = m.sd.writes.copy()
        self.check_power(m)
        self.assertEqual(m.sd.writes, writes)

    def test_menu_launch_cleans_up_before_return_or_reports_failure(self):
        for failure in (None, "menu", "flush"):
            with self.subTest(failure=failure):
                m = menu(app=(BUILD / "stdio.3dox").read_bytes())
                m.frame()
                execute(m, success=True)
                names = symbols("stdio")
                m.a11.emu_start(m.pc(), names["main"], timeout=5_000_000)
                self.assertEqual(m.pc(), names["main"])
                if failure == "menu":
                    m.sd.disk = fat_card()
                self.assertEqual(invoke(m, "prepare_exit"), 0)
                if failure == "flush":
                    m.sd.write_status = 0x900 | (1 << 19)
                m.a11.reg_write(UC_ARM_REG_PC, names["__d3_exit"])
                if failure:
                    run(m, 8_000_000)
                    self.assertEqual(word(m.a11, PARAMS + 28), 1)
                    self.assertIn(
                        b"\x55\x78\xff", m.a11.mem_read(SCREEN, 400 * 240 * 3)
                    )
                    self.check_power(m)
                else:
                    m.frame()
                    self.assertEqual(args(m.a11), [b"/3dos/menu.3dox", PATH])
                    self.assertEqual(
                        load(start(m.sd.disk), b"/exit.dat", 10), b"bufferedBA"
                    )
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

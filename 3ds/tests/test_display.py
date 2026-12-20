# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the CPU-writable pages, PDC mode changes and USB power policy."""

import gc
import struct
import unittest
from unittest.mock import patch

import d3ox
from fixture import BOTTOM, BUILD, SCREEN, Console, u32, word
from sdk_fixture import App, half, pages, symbols
from test_files import disk, invoke, start
from test_switch import SCRATCH, menu
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_R0

LIGHT = (0x10202240, 0x10202A40)
PDC = 0x10400400
BARRIER = 0x10202000


class DisplayTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_framebuffer_benchmark_checks_scalar_and_block_pixels(self):
        # The device timer is synthetic here. Only check pixels and control flow.
        m = start(disk(), "fbbench")
        m.mcu.model = 4
        end = symbols("fbbench")["__d3_exit"]
        m.a11.emu_start(m.pc(), end, timeout=25_000_000, count=1_000_000_000)
        self.assertEqual(m.pc(), end)
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
        log = d3ox.logs(m)[1]
        self.assertIn(b"Benchmark complete", log)
        for width in (400, 800):
            for op in ("read16", "blend16", "stage16", "block16", "stageBlock16"):
                self.assertIn(f"{width} {op} FCRAM ".encode(), log)

    def test_usb_dims_after_status_ack_only(self):
        m = Console()
        m.run()
        self.assertEqual([word(m.a11, a) for a in LIGHT], [95, 95])
        m.pico.hold_ack = True
        m.setup(0, 9, 1)
        self.assertEqual([word(m.a11, a) for a in LIGHT], [95, 95])
        m.pico.hold_ack = False
        m.pico.events.append(0x30000080)
        m.run()
        self.assertEqual([word(m.a11, a) for a in LIGHT], [13, 13])
        m.setup(0, 9, 0)
        m.a11.mem_write(LIGHT[0], u32(7))
        m.a11.mem_write(LIGHT[1], u32(0))
        m.setup(0, 9, 1)
        self.assertEqual([word(m.a11, a) for a in LIGHT], [7, 0])

    def test_brightness_curve_and_sd_default(self):
        sd = App()
        sd.frame()
        self.assertEqual([word(sd.a11, a) for a in LIGHT], [55, 119])
        m = start(disk())
        for level, result, expected in [
            (100, 1, [143, 310]),
            (0, 1, [15, 32]),
            (50, 1, [55, 119]),
            (101, 0, [55, 119]),
            (-1, 0, [55, 119]),
        ]:
            self.assertEqual(invoke(m, "d3_set_brightness", level), result)
            self.assertEqual([word(m.a11, a) for a in LIGHT], expected)
            self.assertEqual([word(m.a11, a + 4) for a in LIGHT], [0x1023E] * 2)
        m.a11.mem_write(LIGHT[0] + 4, u32(0x100FF))
        m.a11.mem_write(LIGHT[1] + 4, u32(0))
        self.assertEqual(invoke(m, "d3_set_brightness", 100), 1)
        self.assertEqual([word(m.a11, a) for a in LIGHT], [63, 119])

    def test_monitor_reconnect_and_reset_dim_again(self):
        m = menu(debug=True)
        m.frame()
        for reg in LIGHT:
            m.a11.mem_write(reg, u32(65))
        m.enumerate()
        self.assertEqual([word(m.a11, a) for a in LIGHT], [13, 13])
        for reg in LIGHT:
            m.a11.mem_write(reg, u32(65))
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual([word(m.a11, a) for a in LIGHT], [13, 13])

    def test_modes_and_direct_writes(self):
        m = App("display", debug=True)
        m.mcu.model = 4
        self.assertEqual(m.frame(), pages(1))
        u = m.a11
        self.assertFalse(m.mcu.request)
        for idx, (name, fmt, width, total, end) in enumerate(
            [
                ("wide", 0x80102, 800, 827, 802),
                ("stereo", 0x80122, 400, 827, 802),
                ("mono", 0x80142, 400, 413, 402),
            ]
        ):
            self.assertFalse(d3ox.send_line(m, name))
            top, bottom = m.frame()
            self.assertEqual([top, bottom], pages(idx % 2))
            self.assertEqual(word(u, PDC + 0x70), fmt)
            self.assertEqual(word(u, PDC + 0x24), total)
            self.assertEqual(word(u, PDC + 0x5C), (240 << 16) | width)
            self.assertEqual(word(u, PDC + 0x64), (end << 16) | 2)
            self.assertEqual(word(u, PDC + 0x40), ((end + 4) << 16) | end)
            self.assertEqual(word(u, PDC + 0x170), 0x80102)
            self.assertEqual(word(u, BARRIER), 0x10001 if name == "stereo" else 0)
            self.assertEqual(m.pixel(0, width // 2, 120), 0xFDA6)
            self.assertEqual(m.pixel(0, width - 2, 100), 0xFFFF)
            self.assertEqual(m.pixel(0, width - 1, 100), 0)
            self.assertEqual(m.pixel(1, 0, 8), 0xFFFF)
            self.assertEqual(m.pixel(1, 319, 8), 0)
            with d3ox.halted(m):
                basic = m.control(d3ox.DISPLAYS, d3ox.COOKIE, 8)
                full = m.control(d3ox.DISPLAYS, d3ox.COOKIE, 16)
                self.assertEqual(basic, full[:8])
                right = top + 400 * 240 * 2 if name == "stereo" else 0
                self.assertEqual(
                    struct.unpack("<4I", full), (top, bottom, right, width)
                )
                if right:
                    self.assertEqual(word(u, BARRIER + 4), 0x0A390A39)
                    self.assertEqual(half(u, top + (230 * 240 + 119) * 2), 0xFDA6)
                    self.assertNotEqual(half(u, right + (230 * 240 + 119) * 2), 0xFDA6)
        self.assertEqual(m.mcu.raw_bytes, 19)

    def test_panel_capability_and_depth_without_a_mode_change(self):
        for model in (0, 1, 2, 3, 4, 5):
            with self.subTest(model=model):
                m = start(disk())
                m.mcu.model = model
                wide = model not in (3, 5)
                before = m.display.regs[:]
                self.assertEqual(invoke(m, "d3_3ds_is_800_240_supported"), wide)
                for raw, percent in ((14, 0), (47, 0), (48, 8), (132, 50), (240, 100)):
                    m.mcu.slider = raw if wide else None
                    self.assertEqual(
                        invoke(m, "d3_3ds_get_3d_slider"), percent if wide else 0
                    )
                self.assertEqual(m.mcu.raw_bytes, 19)
                self.assertEqual(m.display.regs, before)
                self.assertFalse(m.expander.outputs)
                self.assertEqual(word(m.a11, BARRIER), 0)

    def test_protected_mcu_restores_dacr_and_interrupts_on_every_exit(self):
        m = start(disk())
        u = m.a11
        m.mcu.slider = 132
        entry = symbols("stdio")["d3_3ds_get_3d_slider"]
        seen = set()

        def permissions():
            dacr = u.cpr_read(15, 0, 3, 0, 0, 0, False)
            return dacr, u.reg_read(UC_ARM_REG_CPSR) & 0xC0

        # Unicorn reports the physical address after translating the alias.
        u.hook_add(
            UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE,
            lambda *_: seen.add(permissions()),
            None,
            0x10144000,
            0x10144FFF,
        )
        initial = u.reg_read(UC_ARM_REG_CPSR) & ~0xC0
        for mask in (0, 0x40, 0x80, 0xC0):
            for failure in ("ok", "nack", "busy"):
                seen.clear()
                m.mcu.model = None if failure == "busy" else 0
                m.mcu.nacks = int(failure == "nack")
                u.reg_write(UC_ARM_REG_CPSR, initial | mask)
                u.reg_write(UC_ARM_REG_LR, SCRATCH)
                u.emu_start(entry, SCRATCH, count=50000)
                self.assertEqual(m.pc(), SCRATCH)
                self.assertEqual(
                    u.reg_read(UC_ARM_REG_R0), 50 if failure == "ok" else 0xFFFFFFFF
                )
                self.assertEqual(seen, {(5, 0xC0)})
                self.assertEqual(permissions(), (1, mask))

    def test_slider_read_failure_is_distinct_from_zero_depth(self):
        m = start(disk())
        m.mcu.nacks = 1
        self.assertFalse(invoke(m, "d3_3ds_is_800_240_supported"))
        self.assertTrue(invoke(m, "d3_3ds_is_800_240_supported"))
        for raw, percent in (
            (48, 8),
            (None, -1),
            (33, 1),
            (32, 0),
            (47, 0),
            (255, 100),
        ):
            m.mcu.slider = raw
            m.mcu.nacks = int(raw is None)
            self.assertEqual(invoke(m, "d3_3ds_get_3d_slider"), percent)

    def test_2ds_and_unresponsive_mcu_keep_mono(self):
        for model in (3, 5, None):
            m = start(disk())
            m.mcu.model = model
            self.assertEqual(invoke(m, "d3_3ds_set_top_mode", 99), 0)
            self.assertEqual(invoke(m, "d3_3ds_set_top_mode", 2), 0)
            self.assertEqual(invoke(m, "d3_3ds_top_mode"), 0)
            self.assertEqual(invoke(m, "d3_screen_width", 0), 400)
            self.assertEqual(invoke(m, "d3_framebuffer", 2), 0)
            self.assertEqual(word(m.a11, BARRIER), 0)
            self.assertEqual(word(m.a11, PDC + 0x70), 0x80142)

    def test_c_stereo_clear_and_mode_timeout(self):
        for stall in (False, True):
            m = start(disk())
            m.mcu.model = 0
            self.assertEqual(invoke(m, "d3_3ds_set_top_mode", 2), 1)
            self.assertEqual(invoke(m, "d3_3ds_top_mode"), 2)
            self.assertEqual(invoke(m, "d3_screen_width", 2), 400)
            self.assertEqual(invoke(m, "d3_screen_width", 1), 320)
            left = invoke(m, "d3_framebuffer", 0)
            right = invoke(m, "d3_framebuffer", 2)
            bottom = invoke(m, "d3_framebuffer", 1)
            self.assertEqual(left + 192000, right)
            m.display.stalled = stall
            invoke(m, "d3_3ds_begin_frame", 0x1234, 0x4321)
            for addr in (left, right, right + 191998):
                self.assertEqual(half(m.a11, addr), 0x1234)
            self.assertEqual(half(m.a11, bottom), 0x4321)
            self.assertEqual(invoke(m, "d3_3ds_set_top_mode", 1), int(not stall))
            self.assertEqual(invoke(m, "d3_3ds_top_mode"), 2 if stall else 1)

    def test_reset_from_stereo_restores_2d_for_firm(self):
        m = App("display", debug=True)
        m.mcu.model = 2
        m.frame()
        d3ox.send_line(m, "stereo")
        m.frame()
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual(word(m.a11, BARRIER), 0)
        self.assertEqual(word(m.a11, PDC + 0x5C), 0xF00190)
        self.assertEqual(word(m.a11, PDC + 0x70), 0x80341)
        self.assertEqual(word(m.a11, PDC + 0x24), 413)

    def test_quit_command_completes_without_another_poll(self):
        m = App("display", debug=True)
        m.frame()
        self.assertFalse(d3ox.send_line(m, "quit", timeout=1))
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
        self.assertFalse(d3ox.console_info(m).flags)

    def test_exit_restores_usb_screen_and_retains_the_last_app_frame(self):
        for mode in ("wide", "stereo"):
            with self.subTest(mode=mode):
                m = App("display", debug=True)
                m.mcu.model = 4
                m.frame()
                d3ox.send_line(m, mode)
                m.frame()
                with d3ox.halted(m):
                    report = m.control(d3ox.DISPLAYS, d3ox.COOKIE, 16)
                top, bottom, right, width = struct.unpack("<4I", report)
                self.assertEqual(width, 800 if mode == "wide" else 400)
                self.assertEqual(bool(right), mode == "stereo")
                self.assertEqual(bottom, m.display.frames[-1][1])
                frame = m.a11.mem_read(top, 800 * 240 * 2)
                for duty in LIGHT:
                    m.a11.mem_write(duty, u32(65))
                self.assertFalse(d3ox.send_line(m, "quit", timeout=2))
                self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
                self.assertIn(b"Application exited", d3ox.logs(m)[1])
                self.assertEqual(m.control(d3ox.DISPLAYS, d3ox.COOKIE, 16), report)
                self.assertEqual(m.control(d3ox.DISPLAYS, d3ox.COOKIE, 8), report[:8])
                self.assertEqual(m.a11.mem_read(top, len(frame)), frame)
                self.assertEqual(word(m.a11, BARRIER), 0)
                self.assertEqual(word(m.a11, PDC + 0x5C), 0xF00190)
                self.assertEqual(word(m.a11, PDC + 0x70), 0x80341)
                self.assertEqual(word(m.a11, PDC + 0x68), SCREEN)
                self.assertEqual(word(m.a11, PDC + 0x168), BOTTOM)
                self.assertEqual([word(m.a11, a) for a in LIGHT], [13, 13])
                # The exit notice is visible on both Luma pages. Unplugging
                # and reconfiguring USB changes only the connection hint.
                size = 400 * 240 * 3
                ready = m.a11.mem_read(SCREEN, size)
                self.assertEqual(ready, m.a11.mem_read(SCREEN + 0x100000, size))
                self.assertTrue(any(ready))
                m.pico.events.append(0x80000002)
                m.run()
                self.assertNotEqual(ready, m.a11.mem_read(SCREEN, size))
                m.enumerate()
                self.assertEqual(ready, m.a11.mem_read(SCREEN, size))
                self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
                self.assertFalse(m.sd.cmds)

    def test_direct_usb_select_allows_the_next_upload_without_an_sd_menu(self):
        m = App(debug=True)
        m.frame()
        self.assertFalse(d3ox.send_line(m, "press SELECT", timeout=2))
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
        log = d3ox.logs(m)
        image = (BUILD / "display.3dox").read_bytes()
        with self.assertRaises(ValueError):
            d3ox.upload(m, image[:-1])
        self.assertEqual(d3ox.logs(m), log)
        before = len(m.display.frames)
        self.assertEqual(d3ox.upload(m, image, debug=True)[3:], d3ox.check(image))
        # The static test card presents once before the first console poll
        # answers the upload's status request. A second frame needs a command.
        self.assertEqual(len(m.display.frames), before + 1)
        self.assertEqual(m.pixel(0, 200, 120), 0xFDA6)
        self.assertFalse(m.sd.cmds)
        self.assertEqual(sum(op[0] == 1 for op in m.pico.control), 1)
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_png_dimensions_and_eye_selection(self):
        m = menu(debug=True)
        m.frame()
        u = m.a11
        u.mem_write(PDC + 0x5C, u32(0xF00320))
        u.mem_write(PDC + 0x70, u32(0x80102))
        with patch.object(
            d3ox, "fetch", side_effect=lambda dev, req, ptr, n: bytes(n)
        ) as fetch:
            png = d3ox.capture(m, 0)
            self.assertEqual(struct.unpack_from(">II", png, 16), (800, 240))
            self.assertEqual(fetch.call_args.args[-2:], (pages(1)[0], 384000))
            with self.assertRaisesRegex(OSError, "right-eye"):
                d3ox.capture(m, 2)
            u.mem_write(PDC + 0x5C, u32(0xF00190))
            u.mem_write(PDC + 0x70, u32(0x80122))
            for off in (0x94, 0x98):
                u.mem_write(PDC + off, u32(0x1802EE00))
            png = d3ox.capture(m, 2)
            self.assertEqual(struct.unpack_from(">II", png, 16), (400, 240))
            self.assertEqual(fetch.call_args.args[-2:], (0x1802EE00, 192000))
            for invalid in (0x200C0000, 0x27FFFFE0, 0xFFFFFFFE):
                for off in (0x94, 0x98):
                    u.mem_write(PDC + off, u32(invalid))
                with self.assertRaisesRegex(OSError, "RGB565"):
                    d3ox.capture(m, 2)

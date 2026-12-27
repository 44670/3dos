# SPDX-License-Identifier: GPL-3.0-only
"""Run the SDK and monitor against the New 3DS power and PL310 registers."""

import gc
import unittest

import d3ox
from fixture import BASE, word
from power_fixture import CLEAN, CLEAN_LINE, CTRL, FLUSH, INV, LGR, MODE, SYNC, Power
from sdk_fixture import App, half, pages, symbols
from test_sdk import CSND, open_piano
from test_switch import SCRATCH, args, call, execute, menu


class PowerTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_cache_api_alignment_bounds_and_large_ranges(self):
        m = App("fbbench", debug=True)
        p = Power(m, "fbbench")
        m.pico.stop_on_idle = False
        entry = symbols("fbbench")["main"]
        m.a11.emu_start(m.pc(), entry, count=5_000_000)
        self.assertEqual(m.pc(), entry)
        p.writes.clear()

        def clean(ptr, size):
            return call(m, "d3_3ds_clean_data_cache", ptr, size, owner="fbbench")

        self.assertEqual(clean(0, 0), 1)
        for ptr, size in [(0, 4), (0x18300000, 4), (0x27FFFFFF, 2), (BASE, 0xFFFFFFFF)]:
            self.assertEqual(clean(ptr, size), 0)
        self.assertFalse(p.writes)
        self.assertEqual(clean(0x27FFFFDF, 33), 1)
        self.assertEqual(
            p.writes, [(CLEAN_LINE, 0x27FFFFC0), (CLEAN_LINE, 0x27FFFFE0), (SYNC, 0)]
        )
        p.writes.clear()
        self.assertEqual(clean(SCRATCH, 2 << 20), 1)
        self.assertEqual(p.writes, [(CLEAN, 0xFFFF), (SYNC, 0)])

    def test_static_pcm_reuses_published_samples_and_checks_arguments(self):
        m = App("api")
        p = Power(m, "api")
        m.pico.stop_on_idle = False
        entry = symbols("api")["main"]
        m.a11.emu_start(m.pc(), entry, count=5_000_000)
        self.assertEqual(m.pc(), entry)
        p.writes.clear()
        self.assertTrue(call(m, "d3_3ds_clean_data_cache", SCRATCH, 32, owner="api"))
        self.assertEqual(p.writes, [(CLEAN_LINE, SCRATCH), (SYNC, 0)])
        p.writes.clear()
        play = "d3_3ds_audio_play_static"
        args = (8, SCRATCH, 16, 16000, 64, 80, 1)
        self.assertTrue(call(m, play, *args, owner="api"))
        ch = CSND + 0x500
        state = m.a11.mem_read(ch, 32)
        self.assertEqual(half(m.a11, ch), 0xD440)
        self.assertEqual(word(m.a11, ch + 12), SCRATCH)
        for addr, n, rate in ((0, 16, 16000), (SCRATCH, 3, 16000), (SCRATCH, 16, 0)):
            self.assertFalse(call(m, play, 8, addr, n, rate, 0, 0, 0, owner="api"))
            self.assertEqual(m.a11.mem_read(ch, 32), state)
        self.assertFalse(p.writes)
        self.assertTrue(call(m, "d3_audio_play", *args, owner="api"))
        self.assertEqual(m.a11.mem_read(ch, 32), state)
        self.assertEqual(p.writes, [(CLEAN_LINE, SCRATCH), (SYNC, 0)])

    def test_fast_clock_timers_audio_and_usb_reset(self):
        m = App(debug=True)
        p = Power(m)
        open_piano(m)
        m.spi.pen((1400, 2890))
        m.frame()
        self.assertEqual(p.waits, 1)
        self.assertEqual(p.reg(8), 0xF0)
        self.assertEqual(p.reg(0x608), (200 << 8) | 3)
        self.assertEqual(p.reg(0x620), 20_000)
        self.assertEqual(p.reg(0x628), (200 << 8) | 7)
        self.assertEqual(half(m.a11, 0x10140400), 3)
        self.assertEqual(call(m, "d3_3ds_status", owner="hello"), 0x1F)
        self.assertEqual(p.writes[:3], [(INV, 0xFFFF), (SYNC, 0), (CTRL, 1)])
        pcm = word(m.a11, CSND + 0x40C)
        top, bottom = pages(1)
        expected = [(CLEAN_LINE, a) for a in range(pcm, pcm + 16000, 32)] + [(SYNC, 0)]
        expected += [(CLEAN_LINE, a) for a in range(bottom, top + 400 * 480, 32)]
        expected += [(SYNC, 0)]
        self.assertEqual(p.writes[-len(expected) :], expected)

        # Freeze presentation so the following trace only sees monitor writes.
        self.assertEqual(d3ox.change_pause(m, True)[0], d3ox.PAUSED)
        p.writes.clear()
        d3ox.write_memory(m, SCRATCH + 30, b"ABCD")
        self.assertEqual(
            p.writes, [(CLEAN_LINE, SCRATCH), (CLEAN_LINE, SCRATCH + 32), (SYNC, 0)]
        )
        p.writes.clear()
        d3ox.write_memory(m, 0x18500000, b"abcd")
        self.assertFalse(p.writes)
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual(p.writes, [(FLUSH, 0xFFFF), (SYNC, 0), (CTRL, 0)])
        self.assertEqual(p.reg(0x608), (200 << 8) | 3)
        self.assertEqual(p.reg(0x628), 0)

    def test_change_profiles_without_resetting_time(self):
        m = App("api")
        p = Power(m, "api")
        m.pico.stop_on_idle = False
        main = symbols("api")["main"]
        m.a11.emu_start(m.pc(), main, count=5_000_000)
        self.assertEqual(m.pc(), main)

        def change(mode):
            return call(m, "d3_3ds_set_cpu_mode", mode, owner="api")

        def check_bank():
            self.assertEqual(call(m, "d3_3ds_extended_fcram_size", owner="api"), 128 << 20)
            l1 = symbols("api")["__d3_l1"]
            for section in (0x280, 0x2FF):
                entry = word(m.a11, l1 + 4 * section)
                self.assertEqual(entry & 0xFFF00013, section << 20 | 0x12)
            self.assertFalse(word(m.a11, l1 + 4 * 0x300))

        check_bank()
        p.writes.clear()
        self.assertFalse(change(2))
        self.assertTrue(change(1))
        self.assertEqual(call(m, "d3_3ds_cpu_hz", owner="api"), 804335568)
        self.assertFalse(p.writes)
        self.assertEqual(p.waits, 1)
        before = call(m, "d3_time_us", owner="api")
        p.ack = 0x8001
        self.assertTrue(change(0))
        self.assertEqual(call(m, "d3_3ds_cpu_hz", owner="api"), 268111856)
        check_bank()
        self.assertEqual(p.writes, [(FLUSH, 0xFFFF), (SYNC, 0), (CTRL, 0)])
        self.assertEqual(call(m, "d3_3ds_status", owner="api"), 7)
        self.assertEqual(p.reg(0x608), (66 << 8) | 3)
        self.assertEqual(p.reg(0x628), 0)
        self.assertTrue(change(0))
        self.assertEqual(p.waits, 2)
        self.assertGreater(call(m, "d3_time_us", owner="api"), before)
        p.ack = 0x8005
        self.assertTrue(change(1))
        self.assertEqual(p.writes[-3:], [(INV, 0xFFFF), (SYNC, 0), (CTRL, 1)])
        self.assertEqual(call(m, "d3_3ds_status", owner="api"), 31)
        self.assertEqual(p.reg(0x608), (200 << 8) | 3)
        self.assertEqual(p.reg(0x628), 0)
        p.ack = None
        self.assertFalse(change(0))
        self.assertEqual(call(m, "d3_3ds_status", owner="api"), 31)
        self.assertEqual(p.reg(0x628), 0)

    def test_usb_timer_survives_profile_switch(self):
        m = App("stdio", debug=True)
        p = Power(m, "stdio")
        m.pico.stop_on_idle = False
        main = symbols("stdio")["main"]
        m.a11.emu_start(m.pc(), main, count=5_000_000)
        self.assertEqual(m.pc(), main)
        for mode, ack, divider in [(0, 0x8001, 66), (1, 0x8005, 200)]:
            p.ack = ack
            self.assertTrue(call(m, "d3_3ds_set_cpu_mode", mode, owner="stdio"))
            self.assertEqual(p.reg(0x608), (divider << 8) | 3)
            self.assertEqual(p.reg(0x620), 20_000)
            self.assertEqual(p.reg(0x628), (divider << 8) | 7)
            self.assertEqual(p.ctrl, mode)

    def test_timer_extends_the_fast_counter(self):
        m = App("api")
        p = Power(m, "api", mode=5)
        m.frame()
        self.assertEqual(p.waits, 0)
        self.assertFalse(p.pdn_writes)
        m.ticks = 0xFFFFFC00
        times = [call(m, "d3_time_us", owner="api") & 0xFFFFFFFF for _ in range(5)]
        self.assertEqual(times, [0x7FFFFE00 + 250 * i for i in range(1, 6)])

    def test_no_clock_or_cache_for_old_console_or_active_secondary(self):
        for soc, status in [(3, 0xF0), (7, 0x30), (7, 0xC0)]:
            with self.subTest(soc=soc, status=status):
                m = App(debug=True)
                p = Power(m, soc=soc, status=status)
                m.frame()
                self.assertFalse(p.pdn_writes)
                self.assertFalse(p.writes)
                self.assertEqual(call(m, "d3_3ds_status", owner="hello"), 7)
                self.assertEqual(p.reg(8), status)
                self.assertEqual(p.reg(0x608), (133 << 8) | 3)
                self.assertEqual(p.reg(0x620), 10_000)

    def test_no_cache_on_timeout_or_wrong_ack(self):
        for ack in (None, 0x8001):
            with self.subTest(ack=ack):
                m = App(usb=True)
                p = Power(m, ack=ack)
                m.frame()
                self.assertEqual(p.waits, 1)
                self.assertEqual(p.pdn_writes[-2:], [(MODE, 0), (LGR, 0)])
                self.assertFalse(p.writes)
                self.assertEqual(p.reg(0x608), (133 << 8) | 3)
                self.assertEqual(half(m.a11, 0x10140400), 0)
                self.assertEqual(call(m, "d3_3ds_status", owner="hello"), 7)

    def test_unknown_cache_id(self):
        m = App(usb=True)
        p = Power(m, mode=5, cache_id=0)
        m.frame()
        self.assertEqual(call(m, "d3_3ds_status", owner="hello"), 15)
        self.assertFalse(p.writes)

    def test_stale_lines_and_normal_return(self):
        m = App("read", debug=True)
        p = Power(m, "read", mode=5, enabled=1)
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 5))
        self.assertEqual(p.writes[:4], [(INV, 0xFFFF), (SYNC, 0), (CTRL, 0), (CTRL, 1)])
        self.assertEqual(p.writes[-3:], [(FLUSH, 0xFFFF), (SYNC, 0), (CTRL, 0)])

    def test_menu_handoff_drains_then_reenables_l2(self):
        m = menu(debug=True)
        p = Power(m, "menu")
        m.frame()
        p.writes.clear()
        execute(m, extra=[b"fast"], success=True)
        self.assertEqual(args(m.a11), [b"/3dos/hello.3dox", b"fast"])
        self.assertEqual(p.writes, [(FLUSH, 0xFFFF), (SYNC, 0), (CTRL, 0)])
        m.frame()
        self.assertEqual(p.writes[3:6], [(INV, 0xFFFF), (SYNC, 0), (CTRL, 1)])
        self.assertEqual(p.waits, 1)
        self.assertEqual(call(m, "d3_3ds_status", owner="hello"), 0x1F)

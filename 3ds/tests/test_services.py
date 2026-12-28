# SPDX-License-Identifier: GPL-3.0-only
"""Core 0 service timer, standalone IRQ clients and New 3DS LCD drive."""

import gc
import struct
import unittest

import d3ox
from fixture import BASE, fat_card, word
from sdk_fixture import App, symbols
from test_files import invoke, start
from test_switch import SCRATCH, call
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
)

PWM = 0x10202000
PDC_FORMAT = 0x10400470
IRQ_BOTTOM = 0x200E8000
IRQ_TOP = 0x200F0000


class ServiceTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_mcu_calendar_read(self):
        m = start(fat_card())
        writes = m.mcu.writes.copy()
        m.mcu.rtc = bytes.fromhex("56 34 12 02 29 02 00")
        self.assertEqual(
            invoke(m, "d3_3ds_rtc_seconds"), 59 * 86400 + 12 * 3600 + 34 * 60 + 56
        )
        m.mcu.rtc = bytes.fromhex("00 00 00 00 29 02 01")
        self.assertEqual(invoke(m, "d3_3ds_rtc_seconds"), -1)
        self.assertEqual(m.mcu.writes, writes)
        self.assertFalse(m.mcu.request)

    def test_timer_debug_without_sdk_or_foreground_calls(self):
        m = App("irq_only", debug=True)
        u = m.a11
        spin = symbols("irq_only")["spin"]
        u.emu_start(m.pc(), spin, count=1_000_000)
        self.assertEqual(m.pc(), spin)
        self.assertEqual(struct.unpack_from("<I", m.aux, 0x620)[0], 10_000)
        self.assertFalse(u.reg_read(UC_ARM_REG_CPSR) & 0x80)
        u.mem_write(IRQ_BOTTOM, b"\xa5" * (IRQ_TOP - IRQ_BOTTOM))
        m.timer_irq()
        m.request(d3ox.PAUSE)
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(d3ox.fetch(m, d3ox.REGS, 68, 4), struct.pack("<I", spin))
        self.assertEqual(d3ox.read_memory(m, spin, 4), bytes.fromhex("feffffea"))
        d3ox.write_memory(m, BASE + 0x200000, bytes(range(64)))
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual(u.mem_read(IRQ_BOTTOM, 16384), b"\xa5" * 16384)

    def test_stereo_uses_one_tick_and_releases_both_phases(self):
        for debug in (False, True):
            with self.subTest(debug=debug):
                m = App(debug=debug)
                m.mcu.model = 4 if debug else 2
                m.keys(128)
                m.frame()
                self.assertFalse(m.expander.outputs)
                m.keys(1)
                m.frame()
                self.assertEqual(m.expander.outputs, [0, 0x0E0F])
                self.assertEqual(struct.unpack_from("<I", m.aux, 0x620)[0], 10_000)
                self.assertEqual(word(m.a11, PWM), 0x10001)
                m.timer_irq()
                if debug:
                    m.request(d3ox.PAUSE)
                    self.assertEqual(m.status()[0], d3ox.PAUSED)
                    self.assertEqual(m.expander.outputs[-1], 0x11F0)
                    self.assertFalse(word(m.a11, 0x10147020) & 0x800)
                    # Simulate minutes at a breakpoint and a USB reconnection.
                    # Neither port may drive a fixed polarity while paused.
                    writes = len(m.expander.outputs)
                    m.ticks += 180_000_000
                    m.enumerate()
                    self.assertEqual(m.status()[0], d3ox.PAUSED)
                    self.assertEqual(len(m.expander.outputs), writes)
                    self.assertEqual(m.expander.config, 0xFFFF)
                    self.assertEqual(d3ox.reset(m)[0], 0)
                else:
                    m.keys(2)
                    m.frame()
                    self.assertEqual(m.expander.outputs[-1], 0x11F0)
                    self.assertFalse(word(m.a11, 0x10147020) & 0x800)
                self.assertEqual(m.aux[0x628], 0)
                self.assertEqual(word(m.a11, PWM), 0)
                self.assertEqual(word(m.a11, PDC_FORMAT) & 0x60, 0x40)

    def test_expander_rejects_masked_foreground_and_bad_irq_key(self):
        for debug, owner in ((False, "hello"), (True, "arm11")):
            m = App(debug=debug)
            m.frame()
            u = m.a11
            entry = next(
                pc
                for name, pc in symbols(owner).items()
                if name.endswith("barrier_irq")
            )
            # Call the compiled driver with the arguments for OUTPUT = 0.
            for mode, key in ((0x13, 0x3E418B57), (0x12, 0)):
                with self.subTest(owner=owner, mode=mode):
                    u.reg_write(UC_ARM_REG_CPSR, 0xC0 | mode)
                    for i, value in enumerate((key, 2, 1, 0)):
                        u.reg_write(UC_ARM_REG_R0 + i, value)
                    u.reg_write(UC_ARM_REG_LR, SCRATCH)
                    u.emu_start(entry, SCRATCH, count=1000)
                    self.assertEqual(m.pc(), SCRATCH)
                    self.assertEqual(u.reg_read(UC_ARM_REG_R0), 0)
                    self.assertEqual(u.cpr_read(15, 0, 3, 0, 0, 0, False), 1)
                    self.assertEqual(m.expander.accesses, 0)

    def test_debug_capture_reads_latch_and_pins_only_during_requested_ticks(self):
        m = App(debug=True)
        m.mcu.model = 4
        m.keys(128)
        m.frame()
        m.keys(1)
        m.frame()
        start = m.ticks
        self.assertEqual(m.expander.reads, [6])
        m.request(d3ox.BARRIER)
        m.keys(0)
        m.frame()
        u = m.a11
        original = u.context_save()
        for i in range(5):
            m.ticks = start + i * 10_000
            u.reg_write(UC_ARM_REG_PC, SCRATCH)
            m.timer_irq()
            u.emu_start(m.pc(), SCRATCH, count=100_000)
            self.assertEqual(m.pc(), SCRATCH)
            self.assertEqual(u.cpr_read(15, 0, 3, 0, 0, 0, False), 1)
        u.context_restore(original)
        report = d3ox.barrier_report(m)
        self.assertEqual(report[:3], ("active", 0x10001, True))
        self.assertEqual([s.mask for s in report.samples], [0x11F0, 0x0E0F] * 2)
        for i, sample in enumerate(report.samples):
            self.assertEqual(sample.time_us - report.samples[0].time_us, 10_000 * i)
            self.assertEqual((sample.latch, sample.pins), (sample.mask, sample.mask))
        self.assertEqual(m.expander.reads, [6] + [2, 0] * 4)
        d3ox.change_pause(m, True)
        self.assertEqual(d3ox.capture_barrier(m), ("suspended", 0, False, ()))
        d3ox.change_pause(m, False)
        m.frame()
        m.timer_irq()
        m.frame()
        self.assertEqual(d3ox.barrier_report(m)[:3], ("active", 0x10001, True))
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_positions_wait_for_complete_polarity_pairs(self):
        for debug in (False, True):
            with self.subTest(debug=debug):
                m = App(debug=debug)
                m.mcu.model = 4 if debug else 2

                def select(position, m=m):
                    return call(
                        m, "d3_3ds_set_barrier_position", position, owner="hello"
                    )

                def tick(m=m):
                    # Use an unused return address outside translated application code.
                    m.a11.reg_write(UC_ARM_REG_PC, SCRATCH)
                    m.timer_irq()
                    m.a11.emu_start(m.pc(), SCRATCH, count=100_000)
                    self.assertEqual(m.pc(), SCRATCH)

                m.keys(128)
                m.frame()
                self.assertEqual(select(0), 0)
                m.keys(1)
                m.frame()
                previous = 0x0E0F
                for index in (*range(12), 13):
                    before = len(m.expander.outputs)
                    self.assertEqual(select(4), 1)
                    self.assertEqual(select(index), 1)
                    for invalid in (12, 14, -1):
                        self.assertEqual(select(invalid), 0)
                    # Only the IRQ writes the ports, even during a rapid drag.
                    tick()
                    tick()
                    mask = sum(1 << ((index + bit) % 12) for bit in range(4, 10))
                    if index == 13:
                        mask = 0x0E0F
                    self.assertEqual(
                        m.expander.outputs[before:], [previous ^ 0x1FFF, mask]
                    )
                    previous = mask

    def test_missing_irq_or_expander_and_runtime_failure(self):
        for failure in ("no_irq", "nack", "busy", "lost"):
            with self.subTest(failure=failure):
                m = App()
                m.mcu.model = 4
                m.expander.deliver = failure != "no_irq"
                m.expander.nack = failure == "nack"
                if failure == "busy":
                    m.aux[0x628] = 9
                m.keys(128)
                m.frame()
                m.keys(1)
                m.frame()
                if failure in ("no_irq", "busy"):
                    self.assertEqual(m.expander.accesses, 0)
                if failure == "lost":
                    m.expander.nack = True
                    m.timer_irq()
                    m.frame()
                    self.assertFalse(word(m.a11, 0x10147020) & 0x800)
                else:
                    self.assertFalse(any(m.expander.outputs))
                self.assertEqual(m.aux[0x628], 9 if failure == "busy" else 0)
                self.assertEqual(word(m.a11, PWM), 0)
                self.assertEqual(word(m.a11, PDC_FORMAT), 0x80142)

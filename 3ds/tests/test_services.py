# SPDX-License-Identifier: GPL-3.0-only
"""Core 0 service timer, standalone IRQ clients and New 3DS LCD drive."""

import gc
import struct
import unittest

import d3ox
from fixture import BASE, word
from sdk_fixture import App, symbols
from test_switch import SCRATCH, call
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_PC

PWM = 0x10202000
PDC_FORMAT = 0x10400470
IRQ_BOTTOM = 0x200E8000
IRQ_TOP = 0x200F0000


class ServiceTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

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
                    self.assertEqual(m.expander.outputs[-2:], [0x11F0, 0])
                    # Simulate minutes at a breakpoint and a USB reconnection.
                    # Neither port may drive a fixed polarity while paused.
                    writes = len(m.expander.outputs)
                    m.ticks += 180_000_000
                    m.enumerate()
                    self.assertEqual(m.status()[0], d3ox.PAUSED)
                    self.assertEqual(len(m.expander.outputs), writes)
                    self.assertEqual(m.expander.outputs[-1], 0)
                    self.assertEqual(d3ox.reset(m)[0], 0)
                else:
                    m.keys(2)
                    m.frame()
                    self.assertEqual(m.expander.outputs[-2:], [0x11F0, 0])
                self.assertEqual(m.aux[0x628], 0)
                self.assertEqual(word(m.a11, PWM), 0)
                self.assertEqual(word(m.a11, PDC_FORMAT) & 0x60, 0x40)

    def test_positions_wait_for_complete_polarity_pairs(self):
        for debug in (False, True):
            with self.subTest(debug=debug):
                m = App(debug=debug)
                m.mcu.model = 4 if debug else 2

                def select(position, m=m):
                    return call(m, "d3_3ds_set_barrier_position", position, owner="hello")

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

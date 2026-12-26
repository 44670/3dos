# SPDX-License-Identifier: GPL-3.0-only
"""Decode the actual no-draw list at GPU ownership changes in the ARM model."""

import gc
import struct
import unittest

from fixture import SCREEN, u32, word
from test_files import disk, invoke, start
from test_switch import SCRATCH
from unicorn import UC_HOOK_MEM_WRITE

POWER = 0x10141200
GX = 0x10400000
P3D = GX + 0x1000


def monitor_init(m):
    # Complete the first list after a P3D reset. The caller still controls
    # all ordinary submissions and any parallel PSC or PPF jobs.
    m.first_list = m.stall_draw = False
    m.gpu_lists = []

    def event(uc, access, addr, size, value, ctx):
        if addr == POWER:
            if value & 0xC == 0:
                m.first_list = True
            return
        pending = m.display.reg(0x34)
        if addr == P3D and not value:
            pending &= ~(1 << 31)
        elif addr == P3D + 0x8F0 and value and m.first_list:
            m.first_list = False
            base = word(uc, P3D + 0x8E8) << 3
            length = word(uc, P3D + 0x8E0) << 3
            assert base % 8 == length % 16 == 0 and 0 < length < 4096
            m.gpu_lists.append(bytes(uc.mem_read(base, length)))
            if not m.stall_draw:
                pending |= 1 << 31
        m.display.regs[0x34:0x38] = u32(pending)

    for reg in (POWER, P3D, P3D + 0x8F0):
        m.a11.hook_add(UC_HOOK_MEM_WRITE, event, None, reg, reg)


def watch(m, *addresses):
    writes = []

    def record(uc, access, addr, size, value, ctx):
        writes.append((addr, value))

    for reg in addresses:
        m.a11.hook_add(UC_HOOK_MEM_WRITE, record, None, reg, reg)
    return writes


def packets(data):
    words = struct.unpack(f"<{len(data) // 4}I", data)
    i = 0
    while i < len(words):
        value, header = words[i : i + 2]
        count = 1 + (header >> 20 & 0x7FF)
        reg, mask = header & 0xFFFF, header >> 16 & 15
        assert count <= 256 and i + count < len(words)
        for k in range(count):
            yield reg + k * (header >> 31), mask, value if k == 0 else words[i + 1 + k]
        i += count + 1 + (count % 2 == 0)
    assert i == len(words)


class ResetTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def check_list(self, data):
        # No implicit zeros. Each bank starts with stale nonzero values.
        banks = {r: [0xA5A5A5A5] * 384 for r in (0x280, 0x2B0)}
        regs = [0x5A5A5A5A] * 0x300
        at = {}
        for r, mask, v in packets(data):
            self.assertNotIn(r, (0x22E, 0x22F, 0x23C, 0x23D))
            if r in (0x290, 0x2C0):
                self.assertEqual((mask, v), (15, 0x80000000))
                at[r - 0x10] = 0
            elif r in (0x291, 0x2C1):
                self.assertEqual(mask, 15)
                base = r - 0x11
                banks[base][at[base]] = v
                at[base] += 1
            lanes = sum(255 << (8 * k) for k in range(4) if mask & (1 << k))
            regs[r] = (regs[r] & ~lanes) | (v & lanes)
        self.assertEqual((r, mask, v), (0x10, 15, 0x12345678))
        for base, values in banks.items():
            self.assertEqual(at[base], 384)
            self.assertEqual(values, [0] * 384)
            self.assertEqual(regs[base : base + 5], [0x7FFF0000, 0, 0, 0, 0])
        self.assertEqual(regs[0x229] & 0xFF00FFFF, 0)
        self.assertEqual(regs[0x253] & 0xFFFF, 0)
        self.assertEqual(regs[0x244] & 255, 0)
        self.assertEqual(regs[0x80], 0x11000)
        for unit, fmt in ((0x81, 0x8E), (0x91, 0x96), (0x99, 0x9E)):
            self.assertEqual(regs[unit : unit + 5], [0, 0x80008, 0, 0, SCREEN >> 3])
            self.assertEqual(regs[fmt], 7)
        self.assertEqual(regs[0x86:0x8B], [(SCREEN >> 3) & 0x3FFFFF] * 5)
        self.assertEqual(regs[0x8B], 1)

    def test_live_init_failure_cannot_publish_ready_or_touch_displays(self):
        m = start(disk())
        m.a11.mem_map(P3D, 4096)
        m.a11.mem_write(POWER, u32(0x1007F))
        m.display.regs[0x34:0x38] = u32(0xC0000000)
        monitor_init(m)
        trace = watch(
            m, POWER, GX + 0x474, GX + 0x574, GX + 0x1C, GX + 0x2C, GX + 0xC18
        )
        screens = bytes(m.display.regs[0x400:0x600])
        tile = bytes(m.a11.mem_read(SCREEN, 64))
        m.stall_draw = True
        self.assertFalse(invoke(m, "d3_3ds_gpu_init"))
        self.assertFalse(invoke(m, "d3_3ds_gpu_submit", SCRATCH, 16))
        m.stall_draw = False
        self.assertTrue(invoke(m, "d3_3ds_gpu_init"))
        self.assertEqual(trace, [(POWER, 0x10073), (POWER, 0x1007F)] * 3)
        self.assertEqual(m.gpu_lists, [m.gpu_lists[0]] * 2)
        self.assertEqual(m.display.reg(0x34), 1 << 30)
        self.assertEqual(bytes(m.display.regs[0x400:0x600]), screens)
        self.assertEqual(m.a11.mem_read(SCREEN, 64), tile)
        self.check_list(m.gpu_lists[-1])

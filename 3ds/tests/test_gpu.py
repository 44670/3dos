# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the ARM11 submission and LCD contracts without emulating PICA draws."""

import gc
import unittest

from fixture import u32, word
from sdk_fixture import pages
from test_files import disk, invoke, start
from test_gpu_reset import monitor_init
from test_switch import SCRATCH
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_PC

POWER = 0x10141200
GX = 0x10400000
P3D = GX + 0x1000
VRAM = 0x18000000
END = 0x18600000
FILL0, FILL1, COPY, DRAW = (1 << bit for bit in (26, 27, 30, 31))
DIM = (400 << 16) | 240
EYE = 240 * 400 * 2


class GpuTests(unittest.TestCase):
    def setUp(self):
        self.m = start(disk())
        self.m.display.gpu = True
        self.arm = self.m.a11
        self.arm.mem_map(P3D, 4096)
        self.arm.mem_write(POWER, u32(0x1007F))
        monitor_init(self.m)
        self.arm.hook_add(UC_HOOK_MEM_WRITE, self.ack, None, GX, P3D)

    def tearDown(self):
        del self.m, self.arm
        gc.collect()

    def ack(self, uc, access, addr, size, value, ctx):
        # A zero to one channel clears only its own completion bit.
        if not value:
            channel = {0x1C: FILL0, 0x2C: FILL1, 0xC18: COPY, 0x1000: DRAW}
            self.mark(self.m.display.reg(0x34) & ~channel.get(addr - GX, 0))

    def mark(self, bits):
        self.m.display.regs[0x34:0x38] = u32(bits)

    def gpu(self, op, *args):
        return invoke(self.m, "d3_3ds_gpu_" + op, *args)

    def test_submission_and_latched_completion(self):
        self.mark(DRAW | FILL1)
        self.assertFalse(self.gpu("submit", SCRATCH, 16))
        self.assertFalse(self.gpu("wait", DRAW, 0))
        self.arm.mem_write(POWER, u32(0))
        self.assertFalse(self.gpu("init"))
        self.arm.mem_write(POWER, u32(0x1007F))
        self.assertTrue(self.gpu("init"))
        self.assertEqual(word(self.arm, POWER), 0x1007F)
        self.assertEqual(self.m.display.reg(0x50), 0x22221200)
        self.assertEqual(self.m.display.reg(0x54), 0xFF2)
        self.assertEqual(word(self.arm, P3D + 0x80), 0x12345678)
        for base, size in (
            (SCRATCH, 8),
            (SCRATCH + 4, 16),
            (END - 8, 16),
            (0, 16),
            (0x27FFFFF8, 16),
        ):
            self.assertFalse(self.gpu("submit", base, size))
        self.assertTrue(self.gpu("submit", SCRATCH, 32))
        self.assertEqual(word(self.arm, P3D + 0x8E0), 4)
        self.assertEqual(word(self.arm, P3D + 0x8E8), SCRATCH >> 3)
        self.assertEqual(word(self.arm, P3D + 0x8F0), 1)
        self.assertFalse(self.gpu("wait", DRAW, 50))
        self.assertFalse(self.gpu("submit", VRAM, 16))
        self.mark(DRAW | FILL1)
        self.assertTrue(self.gpu("wait", DRAW, 0))
        self.assertFalse(self.gpu("wait", DRAW | FILL1, 0))
        self.assertFalse(self.gpu("wait", DRAW | 1, 0))
        self.assertFalse(self.gpu("wait", 0, 0))
        self.assertTrue(self.gpu("submit", VRAM, 16))
        self.assertEqual(self.m.display.reg(0x34), FILL1)
        self.assertFalse(self.gpu("wait", DRAW, 0))

    def test_parallel_fill(self):
        self.assertTrue(self.gpu("init"))
        for channel, base, size in (
            (2, VRAM, 16),
            (0, VRAM, 12),
            (0, VRAM, 0),
            (1, END - 8, 16),
        ):
            self.assertFalse(self.gpu("fill", channel, base, size, 0))
        self.assertTrue(self.gpu("fill", 0, VRAM, EYE, 0x12345678))
        self.assertTrue(self.gpu("fill", 1, END - EYE, EYE, 0))
        r = self.m.display.reg
        self.assertEqual(
            [r(i) for i in range(0x10, 0x20, 4)],
            [VRAM >> 3, (VRAM + EYE) >> 3, 0x12345678, 0x201],
        )
        self.assertEqual(r(0x24), END >> 3)
        self.assertFalse(self.gpu("init"))
        self.mark(FILL1)
        self.assertFalse(self.gpu("wait", FILL0 | FILL1, 0))
        self.assertFalse(self.gpu("fill", 0, VRAM, EYE, 0))
        self.mark(FILL0 | FILL1)
        self.assertTrue(self.gpu("wait", FILL0 | FILL1, 0))
        self.assertTrue(self.gpu("fill", 0, VRAM, EYE, 0))
        self.assertEqual(r(0x34), FILL1)

    def test_display_transfer(self):
        self.assertTrue(self.gpu("init"))
        dst = END - EYE
        for output, flags in (
            (VRAM, 0x2200),
            (dst + 8, 0x2200),
            (dst, 0x2208),
            (dst, 0x6200),
            (dst, 0x03002200),
            (SCRATCH, 0x2200),
        ):
            self.assertFalse(self.gpu("transfer", VRAM, output, DIM, DIM, flags))
        # PPF dimensions describe the unscaled image, including on output.
        big = DIM * 2
        self.assertTrue(self.gpu("transfer", VRAM, dst, big, big, 0x02002200))
        self.assertEqual(
            [self.m.display.reg(i) for i in range(0xC00, 0xC1C, 4)],
            [VRAM >> 3, dst >> 3, big, big, 0x02002200, 0, 1],
        )
        self.assertFalse(self.gpu("transfer", VRAM, dst, DIM, DIM, 0x2200))
        self.mark(COPY)
        self.assertTrue(self.gpu("transfer", VRAM, dst, DIM, DIM, 0x2200))
        self.assertFalse(self.gpu("wait", COPY, 0))

    def test_texture_copy_row_padding_and_shared_engine(self):
        self.assertTrue(self.gpu("init"))
        pitch = (16 << 16) | 240
        dst = END - EYE - 49 * 256
        for src, out, size, src_dim, dst_dim in (
            (VRAM, dst, 0, 0, pitch),
            (VRAM, dst, 24, 0, pitch),
            (VRAM, dst, EYE, 1 << 16, 0),
            (VRAM, dst + 8, EYE, 0, pitch),
            (VRAM, VRAM + EYE, EYE, pitch, 0),
            (VRAM, dst, EYE, 0, 0xFFFF0001),
        ):
            self.assertFalse(self.gpu("texture_copy", src, out, size, src_dim, dst_dim))
        self.assertTrue(self.gpu("texture_copy", VRAM, dst, EYE, 0, pitch))
        r = self.m.display.reg
        self.assertEqual(
            [r(i) for i in (0xC00, 0xC04, 0xC10, 0xC18, 0xC20, 0xC24, 0xC28)],
            [VRAM >> 3, dst >> 3, 8, 1, EYE, 0, pitch],
        )
        self.assertFalse(self.gpu("transfer", VRAM, dst, DIM, DIM, 0x2200))
        self.mark(COPY)
        self.assertTrue(self.gpu("transfer", VRAM, dst, DIM, DIM, 0x2200))
        self.assertFalse(self.gpu("texture_copy", dst, VRAM, EYE, pitch, 0))
        self.mark(COPY)
        self.assertTrue(self.gpu("texture_copy", dst, VRAM, EYE, pitch, 0))

    def test_queued_swap_protects_both_pages_until_both_lcds_latch(self):
        m = self.m
        lcd = m.display
        lcd.stalled = True
        submit = "d3_3ds_present_async"
        ready = "d3_3ds_present_ready"
        self.assertTrue(invoke(m, ready))
        self.assertFalse(invoke(m, submit, 0, 0, VRAM))
        self.assertFalse(invoke(m, submit, END - 8, 0, 0))
        self.assertTrue(invoke(m, submit, VRAM, 0, 0))
        self.assertEqual(lcd.frames[-1], [VRAM, pages(1)[1]])
        self.assertFalse(invoke(m, ready))
        lcd.regs[0x47C] = 0x10
        self.assertFalse(invoke(m, ready))
        self.assertFalse(invoke(m, "d3_framebuffer", 0))
        self.assertFalse(invoke(m, "d3_3ds_set_top_mode", 1))
        self.assertFalse(invoke(m, "d3_present"))
        self.assertFalse(invoke(m, submit, 0, 0, 0))
        lcd.regs[0x57C] = 0x10
        self.assertTrue(invoke(m, ready))
        self.assertEqual(invoke(m, "d3_framebuffer", 0), pages(0)[0])
        self.assertTrue(invoke(m, submit, 0, 0, 0))
        self.assertEqual(lcd.frames[-1], pages(0))
        self.assertFalse(invoke(m, ready))
        lcd.stalled = False
        m.ticks += 16667
        self.assertTrue(invoke(m, ready))
        self.assertTrue(invoke(m, "d3_present"))
        self.assertEqual(lcd.frames[-1], pages(1))

    def test_interval_counts_work_and_paces_cpu_and_vram_pages(self):
        m = self.m
        interval = "d3_3ds_set_swap_interval"

        def present(frames, vram=False, work=0):
            before = m.ticks // 16667
            m.ticks += work
            ok = self.gpu("present", VRAM, 0, 0) if vram else invoke(m, "d3_present")
            self.assertTrue(ok)
            self.assertEqual(m.ticks // 16667 - before, frames)

        self.assertTrue(invoke(m, "d3_present"))
        present(1)
        self.assertTrue(invoke(m, interval, 2))
        present(1, True)
        for invalid in (0, 3, 0xFFFFFFFF):
            self.assertFalse(invoke(m, interval, invalid))
        present(2)
        present(2, True, 24000)
        present(3, work=37000)
        present(2)
        self.assertTrue(invoke(m, interval, 1))
        present(1)

    def test_async_interval_separates_page_ownership_from_pacing(self):
        m = self.m
        interval = "d3_3ds_set_swap_interval"
        due = "d3_3ds_present_due"
        submit = "d3_3ds_present_async"
        self.assertTrue(invoke(m, interval, 2))
        self.assertTrue(invoke(m, "d3_present"))
        before = m.ticks
        count = len(m.display.frames)
        self.assertFalse(invoke(m, due))
        self.assertFalse(invoke(m, submit, VRAM, 0, 0))
        self.assertEqual(len(m.display.frames), count)
        self.assertLess(m.ticks - before, 16667)
        m.ticks += 20000
        self.assertTrue(invoke(m, due))
        self.assertTrue(invoke(m, submit, VRAM, 0, 0))
        self.assertFalse(invoke(m, due))
        self.assertFalse(invoke(m, interval, 1))
        m.ticks += 16667
        self.assertTrue(invoke(m, "d3_3ds_present_ready"))
        self.assertTrue(invoke(m, "d3_framebuffer", 0))
        self.assertFalse(invoke(m, due))
        self.assertFalse(invoke(m, submit, 0, 0, 0))
        self.assertTrue(invoke(m, interval, 1))
        self.assertTrue(invoke(m, due))
        self.assertTrue(invoke(m, submit, 0, 0, 0))

    def test_interval_resets_after_mode_change_or_timeout(self):
        m = self.m
        m.mcu.model = 0
        self.assertTrue(invoke(m, "d3_3ds_set_swap_interval", 2))
        self.assertTrue(invoke(m, "d3_present"))
        self.assertTrue(invoke(m, "d3_3ds_set_top_mode", 1))
        before = m.ticks
        self.assertTrue(invoke(m, "d3_present"))
        self.assertLess(m.ticks - before, 18000)
        m.display.stalled = True
        before = m.ticks
        self.assertFalse(invoke(m, "d3_present"))
        self.assertLess(m.ticks - before, 38000)
        m.display.stalled = False
        before = m.ticks
        self.assertTrue(invoke(m, "d3_present"))
        self.assertLess(m.ticks - before, 18000)

    def test_alternate_vram_and_cpu_scanout(self):
        self.m.mcu.model = 0
        lcd = self.m.display
        right, bottom = VRAM + EYE, VRAM + 2 * EYE
        self.assertFalse(self.gpu("present", VRAM, right, 0))
        self.assertFalse(self.gpu("present", END - EYE + 8, 0, 0))
        self.assertTrue(invoke(self.m, "d3_3ds_set_top_mode", 2))
        self.assertFalse(self.m.expander.outputs)
        self.assertFalse(self.gpu("present", VRAM, 0, 0))
        self.assertTrue(self.gpu("present", VRAM, right, bottom))
        self.assertEqual(lcd.frames[-1], [VRAM, bottom])
        self.assertEqual(lcd.reg(0x498), right)
        self.assertTrue(self.gpu("present", VRAM + 3 * EYE, VRAM + 4 * EYE, 0))
        self.assertEqual(lcd.frames[-1], [VRAM + 3 * EYE, pages(0)[1]])
        for page in (1, 0, 1):
            self.assertTrue(invoke(self.m, "d3_present"))
            self.assertEqual(lcd.frames[-1], pages(page))
            self.assertEqual(lcd.reg(0x494 + 4 * page), pages(page)[0] + EYE)
        self.assertTrue(invoke(self.m, "d3_3ds_set_top_mode", 1))
        self.assertFalse(self.gpu("present", END - EYE, 0, bottom))
        self.assertTrue(self.gpu("present", END - 2 * EYE, 0, bottom))
        self.assertEqual(lcd.last_width, 800)

    def test_new_panel_failure_keeps_the_left_vram_page_visible(self):
        m = self.m
        m.mcu.model = 4
        self.assertTrue(invoke(m, "d3_3ds_set_top_mode", 2))
        self.assertEqual(m.expander.outputs, [0, 0x0E0F])
        self.assertTrue(self.gpu("present", VRAM, VRAM + EYE, 0))
        m.expander.nack = True
        self.arm.reg_write(UC_ARM_REG_PC, SCRATCH)
        m.timer_irq()
        self.arm.emu_start(m.pc(), SCRATCH, count=100_000)
        self.assertEqual(m.pc(), SCRATCH)
        left = VRAM + 2 * EYE
        self.assertTrue(self.gpu("present", left, left + EYE, 0))
        self.assertEqual(invoke(m, "d3_3ds_top_mode"), 0)
        self.assertFalse(m.display.last_stereo)
        self.assertEqual(m.display.frames[-1][0], left)
        self.assertEqual(m.display.reg(0x494), left)
        self.assertTrue(self.gpu("present", VRAM, 0, 0))

    def test_fixed_vram_pairs_only_request_a_swap(self):
        self.m.mcu.model = 0
        self.assertTrue(invoke(self.m, "d3_3ds_set_top_mode", 2))
        bottom = END - EYE
        for left in (VRAM, VRAM + 2 * EYE):
            self.assertTrue(self.gpu("present", left, left + EYE, bottom))

        writes = []

        def record(uc, access, addr, size, value, ctx):
            writes.append(addr - GX)

        self.arm.hook_add(UC_HOOK_MEM_WRITE, record, None, GX + 0x400, GX + 0x59C)
        self.assertTrue(self.gpu("present", VRAM, VRAM + EYE, bottom))
        self.assertEqual(writes, [0x478, 0x578])
        self.assertTrue(invoke(self.m, "d3_3ds_set_top_mode", 1))
        self.assertTrue(self.gpu("present", VRAM + 2 * EYE, 0, bottom))
        self.assertEqual(self.m.display.reg(0x470) & 0x377, 0x102)
        self.assertEqual(self.m.display.reg(0x494), VRAM + 2 * EYE)

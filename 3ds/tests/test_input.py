# SPDX-License-Identifier: GPL-3.0-only
"""Exercise integrated controls on each model via the C result pointer."""

import gc
import struct
import unittest

from fixture import fat_card
from power_fixture import Power
from sdk_fixture import App
from test_menu import RIGHT, START, UP, A, B, X, step
from test_switch import KEYS, MENU, SCRATCH, call, menu

SCAN = "d3_process_events_and_scan_input"
ENABLE = "d3_3ds_enable_new3ds_inputs"


def read_pad(m, owner="hello"):
    m.a11.mem_write(SCRATCH, b"\xa5" * 1504)
    call(m, SCAN, SCRATCH, owner=owner)
    raw = m.a11.mem_read(SCRATCH, 1504)
    assert not any(raw[968:1488])
    assert raw[1488:] == b"\xa5" * 16
    return struct.unpack_from("<BB6xQQhhhhHH", raw, 8)


class InputTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_old_model_has_no_extra_bus_access(self):
        m = App()
        m.frame()
        self.assertEqual(call(m, ENABLE, owner="hello"), 0)
        m.keys(1 | 1 << 10)
        m.spi.pen(None, (300, -500))
        self.assertEqual(read_pad(m), (1, 2, 1, 0x5000, 7679, -12800, 0, 0, 0, 0))
        self.assertEqual(m.extra.reads, 0)

    def test_late_first_adc_block_never_reaches_the_game(self):
        m = App()
        m.spi.delay_startup = True
        m.frame()
        self.assertEqual(m.spi.drained, 0)
        m.spi.delay_startup = False
        m.spi.pen(None, (300, -500))
        self.assertEqual(read_pad(m)[4:6], (0, 0))
        self.assertEqual(m.spi.drained, 1)
        self.assertEqual(read_pad(m)[4:6], (7679, -12800))

    def test_new_model_requires_opt_in(self):
        m = menu()
        Power(m, name="menu")
        m.frame()
        self.assertEqual(read_pad(m, "menu")[2], 1)
        self.assertEqual(m.extra.reads, 0)

    def test_new_model_change_and_release(self):
        m = App()
        Power(m)
        m.frame()
        first = m.extra.reads
        self.assertTrue(first)
        self.assertEqual(call(m, ENABLE, owner="hello"), 1)
        self.assertEqual(read_pad(m)[2], 7)
        self.assertEqual(m.extra.reads, first)
        for i, (x, y) in enumerate(((100, 0), (0, 100), (-100, 0), (0, -100))):
            m.extra.set(x, y, i & 1 != 0, i & 2 != 0)
            m.ticks += 40_000
            sample = read_pad(m)
            self.assertEqual(
                sample[6:8],
                (
                    int(x * (32768 if x < 0 else 32767) / 112),
                    int(y * (32768 if y < 0 else 32767) / 112),
                ),
            )
            self.assertEqual(sample[8:], (65535 if i & 1 else 0, 65535 if i & 2 else 0))
        m.extra.set(0, 0)
        m.ticks += 40_000
        self.assertEqual(read_pad(m)[6:], (0, 0, 0, 0))

    def test_missing_device_and_failed_read_cannot_stick(self):
        m = App()
        Power(m)
        m.extra.nack = True
        m.frame()
        self.assertEqual(read_pad(m)[2], 1)
        self.assertEqual(m.extra.reads, 1)
        m.extra.nack = False
        m.extra.set(99, 0, zl=True)
        self.assertEqual(call(m, ENABLE, owner="hello"), 1)
        self.assertEqual(read_pad(m)[8], 65535)
        m.extra.nack = True
        m.extra.set(14, 17)
        m.ticks += 50_000
        self.assertEqual(read_pad(m)[6:], (0, 0, 0, 0))
        m.extra.nack = False
        m.ticks += 600_000
        self.assertEqual(read_pad(m)[2], 7)

    def test_startup_ignores_a_held_stick_and_expires_without_relearning(self):
        m = App()
        m.spi.pen(None, (900, 0))
        m.frame()
        m.ticks += 1_000_000
        # The sensor later settles near the nominal center. It must stay
        # visible because the one-second automatic window has already closed.
        m.spi.pen(None, (35, -35))
        for _ in range(10):
            m.ticks += 20_000
            self.assertEqual(read_pad(m)[4:6], (895, -896))
        self.assertFalse(m.sd.writes)

    def test_manual_calibration_round_trip_and_reset(self):
        card = fat_card(MENU, files={"hello.3dox": KEYS})
        m = App("menu", disk=card)
        for key in (0, START, UP, A, 0, A):
            step(m, key)
        for _ in range(18):
            m.keys(0)
            m.spi.pen(None, (27, -16))
            m.frame()
        for point in ((1200, 0), (-1130, 0), (0, 1290), (0, -1260)):
            m.spi.pen(None, point)
            m.frame()
        step(m, A)  # Inspect the candidate before writing anything.
        self.assertFalse(m.sd.writes)
        step(m)
        step(m, A)
        self.assertTrue(m.sd.writes)
        self.assertFalse(m.extra.reads)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        for point, expected in [
            ((27, -16), (0, 0)),
            ((28, -17), (27, -26)),
            ((1200, -1260), (32767, -32768)),
        ]:
            m.spi.pen(None, point)
            self.assertEqual(read_pad(m, "menu")[4:6], expected)
        for key in (0, B, 0, B, 0, A):
            step(m, key)
        # A separately linked SDK reads the same profile on application entry.
        m.spi.pen(None, (27, -16))
        self.assertEqual(read_pad(m)[4:6], (0, 0))
        step(m, 4)
        step(m)
        step(m, START)
        step(m, touch=(71, 212))
        step(m)
        writes = len(m.sd.writes)
        for key in (X, 0, B):
            step(m, key)
        self.assertEqual(len(m.sd.writes), writes)
        for key in (0, X, 0, A):
            step(m, key)
        self.assertGreater(len(m.sd.writes), writes)
        m.spi.pen(None, (27, -16))
        self.assertEqual(read_pad(m, "menu")[4:6], (691, -409))

    def test_right_stick_can_use_a_file_but_does_not_auto_center(self):
        m = menu()
        Power(m, name="menu")
        for key in (0, START, UP, A, RIGHT):
            step(m, key)
        m.extra.set(5, -3)
        for _ in range(12):
            step(m)
        self.assertEqual(read_pad(m, "menu")[6:8], (1462, -877))
        step(m, A)
        for _ in range(18):
            step(m)
        for point in ((110, 0), (-105, 0), (0, 102), (0, -100)):
            m.extra.set(*point)
            step(m)
        m.extra.set(5, -3)
        for key in (A, 0, A):
            step(m, key)
        self.assertEqual(read_pad(m, "menu")[6:8], (0, 0))
        self.assertTrue(m.sd.writes)
        m.extra.set(6, -4)
        self.assertEqual(read_pad(m, "menu")[6:8], (312, -337))
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

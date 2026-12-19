# SPDX-License-Identifier: GPL-3.0-only
"""Exercise integrated controls on each model via the C result pointer."""

import gc
import struct
import unittest

from power_fixture import Power
from sdk_fixture import App
from test_switch import SCRATCH, call, menu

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
        self.assertEqual(read_pad(m), (1, 2, 1, 0x5000, 4800, -8000, 0, 0, 0, 0))
        self.assertEqual(m.extra.reads, 0)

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
                sample[6:8], (int(x * 2 * 32767 / 255), int(y * 2 * 32767 / 255))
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

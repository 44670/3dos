# SPDX-License-Identifier: GPL-3.0-only
"""Exercise both ARM11 entry paths and inject interrupts at the GIC."""

import gc
import struct
import unittest

import d3ox
from fixture import BASE, BOOT, Console, u32, word
from sdk_fixture import App, symbols
from test_shutdown import OFF, run
from test_switch import PATH, SCRATCH, args, call, execute, menu
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_CPSR

RELEASE = 0x1FFFFFDC
AXI = 0x1FF80000
AXI_END = 0x1FFFF000
AXI_LIMIT = BOOT + 25 * 4
STATE, REQUEST = BOOT + 128, BOOT + 160
SGIR = 0x17E01F00
COLD, ONLINE = 0x30574649, 0x31574649


class DualConsole(Console):
    def timer(self, uc, off, size, ctx):
        if off == 4:
            return 1
        return super().timer(uc, off, size, ctx)


def peer(m):
    signals = []

    def interrupt(u, _kind, _addr, size, value, ctx):
        assert size == 4 and value in (0x20001, 0x20002)
        signals.append(value)
        if value == 0x20002:
            assert word(u, REQUEST)
            u.mem_write(REQUEST, u32(0))
        elif word(u, STATE) == COLD:
            assert not word(u, REQUEST)
            u.mem_write(STATE, u32(ONLINE))

    m.a11.hook_add(UC_HOOK_MEM_WRITE, interrupt, None, SGIR, SGIR)
    return signals


def hold(m):
    m.a11.mem_write(STATE, u32(ONLINE))
    m.a11.mem_write(REQUEST, u32(0x20102000))
    return peer(m)


class WorkerTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_boot_sets_only_release_word(self):
        m = DualConsole()
        page = RELEASE & ~4095
        m.a11.mem_map(page, 4096)
        before = bytearray(b"\xa5" * 4096)
        m.a11.mem_write(page, bytes(before))
        m.run()
        self.assertEqual(word(m.a11, STATE), COLD)
        self.assertEqual(word(m.a11, AXI_LIMIT), 0)
        self.assertEqual(word(m.a11, STATE + 4), 0xA5A5A5A5)
        entry = word(m.a11, RELEASE)
        self.assertTrue(BOOT + 0x1400 <= entry < symbols("arm11")["__firm_ro_end"])
        before[RELEASE - page : RELEASE - page + 4] = u32(entry)
        self.assertEqual(m.a11.mem_read(page, 4096), before)

    def test_firm_dispatches_cancels_and_reuses_the_worker(self):
        # Run the two CPUs serially. Pass the SDK's actual page tables and
        # mailbox between them. Only interrupt delivery is synthetic.
        worker = DualConsole()
        u = worker.a11
        u.mem_map(RELEASE & ~4095, 4096)
        u.mem_write(RELEASE, u32(0x12345678))
        worker.run()
        u.mem_unmap(0x17E00000, 4096)
        u.mem_map(0x17E00000, 8192)
        u.emu_start(word(u, RELEASE), 0, count=1000)
        idle = worker.pc()  # WFI
        self.assertEqual(word(u, RELEASE), 0x12345678)
        self.assertEqual(word(u, STATE), ONLINE)

        app = App("mp", debug=True)
        a, names = app.a11, symbols("mp")
        app.pico.stop_on_idle = False
        a.emu_start(app.pc(), names["main"], count=5_000_000)
        self.assertEqual(app.pc(), names["main"])
        a.mem_write(STATE, u32(ONLINE))
        for fn in ("transform", "stuck", "transform"):
            self.assertTrue(call(app, "d3_mp_start_excore", 1, names[fn], SCRATCH, 1, owner="mp"))
            u.mem_write(BASE, bytes(a.mem_read(BASE, names["__d3_private_end"] - BASE)))
            u.mem_write(REQUEST, bytes(a.mem_read(REQUEST, 32)))
            u.mem_write(SCRATCH, u32(17))
            u.mem_write(0x17E0010C, u32(1))
            if fn == "stuck":
                u.emu_start(idle, names[fn], count=1000)
                self.assertEqual(worker.pc(), names[fn])
                self.assertFalse(u.reg_read(UC_ARM_REG_CPSR) & 0x80)
                self.assertNotEqual(word(u, REQUEST), 0)
                u.mem_write(0x17E0010C, u32(2))
                u.reg_write(UC_ARM_REG_CPSR, 0x92)
                u.emu_start(0xFFFF0018, 0, count=1000)
                self.assertEqual(word(u, 0x17E00110), 2)
            else:
                u.emu_start(idle, 0, count=1000)
                # Unicorn's MPIDR identifies its single CPU as core 0.
                self.assertEqual(word(u, SCRATCH), 17 * 17)
            self.assertEqual(worker.pc(), idle)
            self.assertEqual(word(u, REQUEST), 0)
            a.mem_write(REQUEST, bytes(u.mem_read(REQUEST, 32)))
            self.assertEqual(call(app, "d3_mp_join_excore", 1, owner="mp"), fn != "stuck")

    def scratch_app(self):
        m = App("mp", debug=True)
        u, names = m.a11, symbols("mp")
        m.pico.stop_on_idle = False
        u.emu_start(m.pc(), names["main"], count=5_000_000)
        self.assertEqual(m.pc(), names["main"])
        slot = names["__d3_l1"] + 4 * 0x1FF

        def request(address, size):
            return call(m, "d3_3ds_request_fast_mem", address, size, owner="mp")

        return u, slot, request

    def test_boot_can_reserve_an_axi_tail(self):
        u, slot, request = self.scratch_app()
        for limit in (AXI, AXI - 4096, AXI + 1, AXI_END + 4096):
            u.mem_write(AXI_LIMIT, u32(limit))
            self.assertFalse(request(AXI, 1))
            self.assertEqual(word(u, slot), 0)
        u.mem_write(AXI_LIMIT, u32(AXI + 4096))
        self.assertFalse(request(AXI, 4097))
        self.assertTrue(request(AXI, 4096))
        self.assertFalse(request(AXI + 4096, 1))
        table = word(u, slot) - 1
        self.assertEqual(word(u, table + 128 * 4), AXI | 0x45F)
        self.assertEqual(word(u, table + 129 * 4), 0)

    def test_fixed_scratch_ranges_and_rejected_requests(self):
        u, slot, request = self.scratch_app()
        for address, size in (
            (0, 1),
            (AXI - 1, 2),
            (AXI, 0),
            (AXI, 0xFFFFFFFF),
            (AXI_END - 1, 2),
            (AXI_END, 1),
            (RELEASE, 4),
            (0xFFFFFFFF, 2),
        ):
            self.assertFalse(request(address, size), (address, size))
            self.assertEqual(word(u, slot), 0)

        # An occupied coarse table cannot be replaced, even for a valid range.
        u.mem_write(slot, u32(0x1FF1140E))
        self.assertFalse(request(AXI, 1))
        self.assertEqual(word(u, slot), 0x1FF1140E)
        u.mem_write(slot, u32(0))
        self.assertTrue(request(AXI, 1))
        table = word(u, slot) - 1
        self.assertEqual(word(u, table + 128 * 4), AXI | 0x45F)
        self.assertEqual(word(u, table + 129 * 4), 0)
        u.mem_write(AXI, b"X")
        self.assertFalse(request(AXI, 2))
        self.assertTrue(request(AXI + 1, 31))
        self.assertEqual(word(u, table + 129 * 4), 0)
        self.assertTrue(request(AXI + 32, 4096))
        self.assertEqual(u.mem_read(AXI, 1), b"X")
        self.assertEqual(word(u, table + 129 * 4), (AXI + 4096) | 0x45F)
        self.assertTrue(request(AXI + 3 * 4096, 1))
        self.assertFalse(request(AXI + 2 * 4096, 1))
        self.assertEqual(word(u, table + 130 * 4), 0)
        self.assertEqual(word(u, table + 131 * 4), (AXI + 3 * 4096) | 0x45F)
        self.assertFalse(request(AXI_END - 1, 2))
        self.assertTrue(request(AXI_END - 1, 1))
        self.assertFalse(request(AXI_END - 1, 1))
        self.assertEqual(word(u, table + 254 * 4), (AXI_END - 4096) | 0x45F)
        self.assertEqual(word(u, table + 255 * 4), 0)

    def test_dispatch_arguments_private_tables_and_late_scratch_mapping(self):
        m = App("mp", debug=True)
        u, names = m.a11, symbols("mp")
        m.pico.stop_on_idle = False
        u.emu_start(m.pc(), names["main"], count=5_000_000)
        self.assertEqual(m.pc(), names["main"])
        signals = peer(m)

        def start(core=1, entry=names["transform"]):
            return call(m, "d3_mp_start_excore", core, entry, 0x201A9870, 4096, owner="mp")

        def join(core=1):
            return call(m, "d3_mp_join_excore", core, owner="mp")

        def scratch():
            return call(m, "d3_3ds_request_fast_mem", AXI, AXI_END - AXI, owner="mp")

        self.assertFalse(start())  # Older FIRM or single-core fixture
        u.mem_write(STATE, u32(COLD))
        self.assertFalse(join())
        self.assertFalse(start(0))
        self.assertFalse(start(2))
        self.assertFalse(start(entry=0))
        self.assertFalse(signals)
        self.assertTrue(start())
        self.assertEqual(signals, [0x20001, 0x20001])
        self.assertEqual(
            struct.unpack("<5I", u.mem_read(REQUEST, 20)),
            (names["__d3_mp_entry"], 0, names["transform"], 0x201A9870, 4096),
        )
        self.assertFalse(start())
        self.assertFalse(join(3))
        self.assertFalse(scratch())
        table = names["__d3_mp_l1"]
        for slot in (0, 0x101, 0x180, 0x1F0, 0x1FF, 0x280, 0xF00, 0xF01):
            self.assertEqual(word(u, table + 4 * slot), 0)
        self.assertEqual(word(u, table + 4 * 0x200), 0x2001940E)
        self.assertEqual(word(u, table + 4 * 0x201), 0x2011940E)
        self.assertEqual(word(u, table + 4 * 0x202), 0x2021140E)
        u.mem_write(REQUEST, u32(0) + u32(1))
        self.assertFalse(start())  # Retain the previous result until join.
        self.assertFalse(scratch())
        self.assertTrue(join())
        self.assertFalse(join())
        self.assertTrue(scratch())
        self.assertFalse(scratch())
        self.assertTrue(start())
        desc = word(u, names["__d3_l1"] + 4 * 0x1FF)
        self.assertEqual(word(u, table + 4 * 0x1FF), desc)
        self.assertEqual(desc & 1023, 1)
        for i in range(256):
            expected = 0x1FF00000 | (i << 12) | 0x45F if 128 <= i < 255 else 0
            self.assertEqual(word(u, desc - 1 + i * 4), expected)
        u.mem_write(REQUEST, u32(0))
        self.assertFalse(join())  # Private exception vector reported a job fault.

    def test_return_power_and_monitor_reset_cancel_stuck_worker(self):
        for mode in ("return", "power", "reset"):
            with self.subTest(mode=mode):
                if mode == "return":
                    m = menu()
                    m.frame()
                    execute(m, success=True)
                else:
                    m = App(debug=True)
                m.frame()
                signals = hold(m)
                if mode == "return":
                    m.keys(4)
                    m.frame()
                    self.assertEqual(args(m.a11), [b"/3dos/menu.3dox", PATH])
                elif mode == "power":
                    m.mcu.press()
                    run(m)
                    self.assertIn(OFF, m.mcu.writes)
                else:
                    d3ox.change_pause(m, True)
                    with self.assertRaises(OSError):
                        m.control(d3ox.WRITE, SCRATCH, payload=b"busy")
                    with self.assertRaises(OSError):
                        m.control(d3ox.PATCH_RO, BASE, payload=b"busy")
                    self.assertEqual(d3ox.reset(m)[0], 0)
                    self.assertEqual(m.status()[0], 0)
                self.assertEqual(signals, [0x20002])
                self.assertFalse(word(m.a11, REQUEST))

    def test_menu_stops_worker_before_probing_the_usb_card(self):
        m = menu()
        m.frame()
        m.a9.mem_write(0x10000010, b"\1")  # No card. Return to the menu.
        signals = hold(m)
        self.assertEqual(call(m, "d3_3ds_enter_usb_debug"), 0x51)
        self.assertEqual(signals, [0x20002])
        self.assertFalse(word(m.a11, REQUEST))
        m.frame()

    def test_leaving_stereo_keeps_the_shared_distributor_on_during_a_job(self):
        m = App("stdio")
        m.mcu.model = 4
        pc = symbols("stdio")["main"]
        m.a11.emu_start(m.pc(), pc, count=5_000_000)
        self.assertEqual(m.pc(), pc)
        self.assertTrue(call(m, "d3_3ds_set_top_mode", 2, owner="stdio"))
        hold(m)
        self.assertFalse(call(m, "d3_3ds_set_cpu_mode", 0, owner="stdio"))
        self.assertTrue(call(m, "d3_3ds_set_top_mode", 0, owner="stdio"))
        self.assertEqual(m.aux[0x628], 0)
        self.assertEqual(word(m.a11, 0x17E01000), 1)

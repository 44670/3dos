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
AXI_SECTION = 0x1FF1141E  # Shared WB, privileged RW, XN.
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
        a.mem_write(STATE, u32(ONLINE))
        app.pico.stop_on_idle = False
        a.emu_start(app.pc(), names["main"], count=5_000_000)
        self.assertEqual(app.pc(), names["main"])
        for fn in ("transform", "stuck", "transform"):
            self.assertTrue(
                call(app, "d3_mp_start_excore", 1, names[fn], SCRATCH, 1, owner="mp")
            )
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
            self.assertEqual(
                call(app, "d3_mp_join_excore", 1, owner="mp"), fn != "stuck"
            )

    def scratch_app(self, state=ONLINE, limit=0):
        m = App("mp", debug=True)
        u, names = m.a11, symbols("mp")
        u.mem_write(STATE, u32(state))
        u.mem_write(AXI_LIMIT, u32(limit))
        m.pico.stop_on_idle = False
        u.emu_start(m.pc(), names["main"], count=5_000_000)
        self.assertEqual(m.pc(), names["main"])
        slot = names["__d3_l1"] + 4 * 0x1FF

        def request(address, size):
            return call(m, "d3_3ds_request_fast_mem", address, size, owner="mp")

        return u, slot, request

    def test_boot_can_reserve_an_axi_tail(self):
        for limit in (AXI, AXI - 4096, AXI + 1, AXI_END + 4096):
            u, slot, request = self.scratch_app(limit=limit)
            self.assertFalse(request(AXI, 1))
            self.assertEqual(word(u, slot), 0)
        u, slot, request = self.scratch_app(limit=AXI + 4096)
        self.assertEqual(word(u, slot), AXI_SECTION)
        self.assertFalse(request(AXI, 4097))
        self.assertTrue(request(AXI, 4096))
        self.assertFalse(request(AXI + 4096, 1))
        self.assertEqual(word(u, slot), AXI_SECTION)

    def test_missing_or_unresponsive_worker_keeps_release_word_unmapped(self):
        for state in (0, COLD):
            u, slot, request = self.scratch_app(state=state)
            self.assertEqual(word(u, slot), 0)
            self.assertFalse(request(AXI, 1))
            # A late reply must not let a query reconfigure the MMU.
            u.mem_write(STATE, u32(ONLINE))
            self.assertFalse(request(AXI, 1))
            self.assertEqual(word(u, slot), 0)

    def test_unavailable_worker_rejects_dispatch(self):
        m = App("mp", debug=True)
        names = symbols("mp")
        m.pico.stop_on_idle = False
        m.a11.emu_start(m.pc(), names["main"], count=5_000_000)
        self.assertEqual(m.pc(), names["main"])
        self.assertFalse(
            call(m, "d3_mp_start_excore", 1, names["transform"], SCRATCH, 1, owner="mp")
        )

    def test_dsp_scratch_requires_idle_and_linear_arm_banks(self):
        u, slot, request = self.scratch_app()
        base, banks, power = 0x1FF00000, 0x10140000, 0x10141230
        linear = bytes(0x80 | ((i & 7) << 2) for i in range(16))
        self.assertFalse(request(base, 1))
        u.mem_write(banks, linear)
        self.assertTrue(request(base, AXI - base))
        self.assertTrue(request(AXI - 1, 1))
        self.assertFalse(request(base - 1, 1))
        self.assertFalse(request(base, AXI - base + 1))
        self.assertFalse(request(base, 0))
        self.assertFalse(request(base, 0xFFFFFFFF))
        for mode in (1, 2, 3):
            u.mem_write(power, bytes([mode]))
            self.assertFalse(request(base, 1))
            self.assertTrue(request(AXI, 1))
        u.mem_write(power, b"\x00")
        for i in range(16):
            for diff in (1, 4, 0x80):
                u.mem_write(banks + i, bytes([linear[i] ^ diff]))
                self.assertFalse(request(base, 1))
                self.assertEqual(u.mem_read(banks + i, 1)[0], linear[i] ^ diff)
            u.mem_write(banks, linear)
        self.assertEqual(word(u, slot), AXI_SECTION)
        self.assertTrue(request(base, AXI - base))
        u.mem_write(slot, u32(0))
        self.assertFalse(request(base, 1))

    def test_scratch_queries_are_read_only(self):
        u, slot, request = self.scratch_app()
        self.assertEqual(word(u, slot), AXI_SECTION)
        writes = []
        u.hook_add(
            UC_HOOK_MEM_WRITE, lambda *args: writes.append(1), None, slot, slot + 3
        )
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

        u.mem_write(AXI, b"X")
        for address, size in (
            (AXI_END - 1, 1),
            (AXI + 3 * 4096, 1),
            (AXI + 1, 31),
            (AXI, AXI_END - AXI),
            (AXI, AXI_END - AXI),
        ):
            self.assertTrue(request(address, size))
        self.assertEqual(u.mem_read(AXI, 1), b"X")
        self.assertEqual(word(u, slot), AXI_SECTION)
        self.assertFalse(writes)

    def test_startup_wakes_worker_before_mapping_shared_section(self):
        m = App("mp", debug=True)
        u, names = m.a11, symbols("mp")
        slot = names["__d3_l1"] + 4 * 0x1FF
        u.mem_write(STATE, u32(COLD))
        signals = peer(m)
        installs = []

        def mapped(cpu, kind, addr, size, value, ctx):
            installs.append((word(cpu, STATE), value))

        u.hook_add(UC_HOOK_MEM_WRITE, mapped, None, slot, slot + 3)
        m.pico.stop_on_idle = False
        u.emu_start(m.pc(), names["main"], count=5_000_000)
        self.assertEqual(m.pc(), names["main"])
        self.assertEqual(signals, [0x20001])
        self.assertEqual(installs, [(ONLINE, AXI_SECTION)])

        def start(core=1, entry=names["transform"]):
            return call(
                m, "d3_mp_start_excore", core, entry, 0x201A9870, 4096, owner="mp"
            )

        def join(core=1):
            return call(m, "d3_mp_join_excore", core, owner="mp")

        def ready(core=1):
            return call(m, "d3_mp_ready", core, owner="mp")

        def scratch():
            return call(m, "d3_3ds_request_fast_mem", AXI, AXI_END - AXI, owner="mp")

        self.assertFalse(ready())
        self.assertFalse(join())
        self.assertFalse(start(0))
        self.assertFalse(start(2))
        self.assertFalse(start(entry=0))
        self.assertEqual(signals, [0x20001])
        self.assertTrue(start())
        self.assertEqual(signals, [0x20001, 0x20001])
        self.assertEqual(
            struct.unpack("<5I", u.mem_read(REQUEST, 20)),
            (names["__d3_mp_entry"], 0, names["transform"], 0x201A9870, 4096),
        )
        self.assertFalse(start())
        self.assertFalse(ready())
        self.assertFalse(join(3))
        self.assertTrue(scratch())
        table = names["__d3_mp_l1"]
        self.assertEqual(word(u, table + 4 * 0x1FF), AXI_SECTION)
        for slot in (0, 0x101, 0x180, 0x1F0, 0x280, 0xF00, 0xF01):
            self.assertEqual(word(u, table + 4 * slot), 0)
        self.assertEqual(word(u, table + 4 * 0x200), 0x2001940E)
        # Both cores use the same section or the same small-page table.
        desc = word(u, names["__d3_l1"] + 4 * 0x201)
        if names["__d3_small_pages"]:
            self.assertEqual(desc & 1023, 1)
        else:
            self.assertEqual(desc, BASE | 0x1940E)
        self.assertEqual(word(u, table + 4 * 0x201), desc)
        self.assertEqual(word(u, table + 4 * 0x202), 0x2021140E)
        u.mem_write(REQUEST, u32(0) + u32(1))
        self.assertFalse(ready(0))
        self.assertFalse(ready(2))
        self.assertTrue(ready())
        self.assertTrue(ready())
        self.assertFalse(start())  # Retain the previous result until join.
        self.assertTrue(scratch())
        self.assertTrue(join())
        self.assertFalse(ready())
        self.assertFalse(join())
        self.assertTrue(scratch())
        self.assertTrue(start())
        desc = word(u, names["__d3_l1"] + 4 * 0x1FF)
        self.assertEqual(word(u, table + 4 * 0x1FF), desc)
        self.assertEqual(desc, AXI_SECTION)
        self.assertEqual(installs, [(ONLINE, AXI_SECTION)])
        u.mem_write(REQUEST, u32(0))
        self.assertTrue(ready())
        self.assertFalse(join())  # Private exception vector reported a job fault.
        self.assertFalse(ready())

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

# SPDX-License-Identifier: GPL-3.0-only
"""Drive the real ARM11 sampling IRQ and USB monitor with a simulated clock."""

import csv
import gc
import io
import os
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import Mock

import d3ox
from fixture import BUILD, word
from power_fixture import Power
from sdk_fixture import App, symbols
from test_switch import SCRATCH, call, menu
from unicorn import UC_HOOK_INSN_INVALID
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_SP,
)


def ticks(m, count, pc=SCRATCH):
    """Interrupt the same instruction at 10 ms intervals with no foreground work."""
    u = m.a11
    original = u.context_save()
    m.pico.stop_on_idle = False
    base = m.ticks
    reload = int.from_bytes(m.aux[0x620:0x624], "little")
    assert reload in (10_000, 20_000)
    u.ctl_remove_cache(pc, pc + 4)
    for i in range(count):
        m.ticks = base + i * reload
        u.reg_write(UC_ARM_REG_PC, pc)
        m.timer_irq()
        u.emu_start(m.pc(), pc, count=100_000)
        assert m.pc() == pc
    u.context_restore(original)


class ProfileTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_live_wrap_and_stall_recovery(self):
        m = App(debug=True)
        m.frame()
        lr = m.a11.reg_read(UC_ARM_REG_LR)
        sp = m.a11.reg_read(UC_ARM_REG_SP)
        ticks(m, 150)
        info, live = d3ox.read_profile(m)
        self.assertEqual((info.serial, info.count, info.period_us), (1, 128, 10_000))
        self.assertEqual(
            (info.stalls, info.stall_us, info.max_tick_us), (1, 500_000, 10_000)
        )
        self.assertEqual(info.max_input_us, live[-1].input_age_us)
        self.assertGreater(info.max_input_us, 1_400_000)
        for i, row in enumerate(live):
            self.assertEqual(row.time_us - live[0].time_us, 10_000 * i)
            self.assertEqual(row[1:5], (SCRATCH, lr, sp, 1))
            self.assertEqual(row[6:], (None, None))
        saved, stall = d3ox.read_profile(m, stall=True)
        self.assertEqual(saved.serial, 1)
        self.assertLess(stall[-2].input_age_us, info.stall_us)
        self.assertGreaterEqual(stall[-1].input_age_us, info.stall_us)
        self.assertEqual(m.status()[0], d3ox.RUNNING)
        m.frame()
        ticks(m, 3, SCRATCH + 4)
        info, recent = d3ox.read_profile(m)
        self.assertEqual((info.serial, info.count), (2, 3))
        self.assertTrue(all(r.pc == SCRATCH + 4 for r in recent))
        self.assertEqual(d3ox.read_profile(m, stall=True)[1], stall)
        m.frame()
        ticks(m, 65, SCRATCH + 8)
        saved, latest = d3ox.read_profile(m, stall=True)
        self.assertEqual((saved.serial, latest[-1].pc), (2, SCRATCH + 8))
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_console_symbols_and_csv(self):
        m = App(debug=True)
        m.frame()
        pc = symbols("hello")["main"]
        ticks(m, 4, pc)
        with (
            tempfile.TemporaryDirectory(dir="tmp") as folder,
            redirect_stdout(io.StringIO()) as output,
        ):
            path = Path(folder) / "trace.csv"
            d3ox.DebugConsole(m).process(f":profile --elf {BUILD}/hello.elf -o {path}")
            self.assertIn("100.0%  main", output.getvalue())
            with path.open(newline="", encoding="utf-8") as stream:
                rows = list(csv.DictReader(stream))
            self.assertEqual(len(rows), 4)
            self.assertEqual(rows[0]["function"], "main")
            self.assertIn("main.c:", rows[0]["source"])
            self.assertEqual(rows[0]["pc"], hex(pc))
            self.assertEqual(rows[-1]["net_poll_age_us"], "")
            d3ox.DebugConsole(m).process(f":profile --stall -o {path}")
            self.assertIn("No input stall recorded", output.getvalue())
            self.assertEqual(len(path.read_text().splitlines()), 1)
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_handoff_starts_with_empty_banks(self):
        m = menu(debug=True)
        m.frame()  # The loading screen precedes the first input check.
        m.frame()
        self.assertGreater(m.spi.fifo_reads, 0)
        ticks(m, 65)
        for stall in (False, True):
            self.assertTrue(d3ox.read_profile(m, stall=stall)[1])
        self.assertTrue(d3ox.send_line(m, "inputs", timeout=2))
        for op in (d3ox.PROFILE, d3ox.STALL_PROFILE):
            info = d3ox.profile_info(m, op)
            self.assertEqual((info.generation, info.count, info.stalls), (2, 0, 0))
            with self.assertRaises(OSError):
                m.control(op, 0, 32)
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_thread_and_no_input_before_first_check(self):
        m = App("threads", debug=True)
        # Unicorn 2.1.4 reports the ARM YIELD hint as invalid after advancing
        # the PC. Resume only that hint while all cooperating threads sleep.
        m.a11.hook_add(
            UC_HOOK_INSN_INVALID, lambda u, _: word(u, m.pc() - 4) == 0xE320F001
        )
        worker = symbols("threads")["worker"]
        m.a11.emu_start(m.pc(), worker, count=5_000_000)
        self.assertEqual(m.pc(), worker)
        m.ticks += 600_000
        m.timer_irq()
        self.assertEqual(d3ox.wait_for(m, d3ox.STOPPED)[:2], (d3ox.STOPPED, 5))
        info, rows = d3ox.read_profile(m)
        self.assertEqual((info.count, info.stalls), (1, 0))
        self.assertEqual((rows[0].pc, rows[0].thread), (worker, 2))
        self.assertIsNone(rows[0].input_age_us)
        self.assertGreaterEqual(rows[0].yield_age_us, 600_000)
        self.assertIn(b"PASS cooperative threads", d3ox.logs(m)[1])
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_pause_and_clock_wrap(self):
        m = App(debug=True)
        m.frame()
        ticks(m, 2)
        d3ox.change_pause(m, True)
        info, rows = d3ox.read_profile(m)
        self.assertEqual(info.count, 2)
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        m.ticks = 0xFFF90000
        d3ox.change_pause(m, False)
        m.frame()
        m.ticks = 0xFFFF0000
        call(m, "d3_process_events_and_scan_input", SCRATCH, owner="hello")
        ticks(m, 12)
        info, rows = d3ox.read_profile(m)
        self.assertEqual(info.count, 12)
        self.assertLess(rows[-1].time_us, rows[0].time_us)
        self.assertEqual(info.max_tick_us, 10_000)
        self.assertLess(info.max_input_us, 500_000)
        self.assertEqual(d3ox.read_profile(m, stall=True)[1], [])

    def test_gap_that_ends_between_samples(self):
        m = App(debug=True)
        m.frame()
        ticks(m, 3)
        # Model masked interrupts. No tick can see the missed deadline.
        m.ticks += 500_000
        call(m, "d3_process_events_and_scan_input", SCRATCH, owner="hello")
        info, rows = d3ox.read_profile(m, stall=True)
        self.assertEqual((info.stalls, info.count), (1, 3))
        self.assertGreaterEqual(info.max_input_us, 500_000)
        self.assertLess(rows[-1].input_age_us, info.stall_us)
        # A second missed deadline with no ticks must not reuse stale PCs.
        m.frame()
        m.ticks += 500_000
        call(m, "d3_process_events_and_scan_input", SCRATCH, owner="hello")
        info, rows = d3ox.read_profile(m, stall=True)
        self.assertEqual((info.stalls, rows), (2, []))

    def test_new_3ds_uses_microseconds_at_double_timer_rate(self):
        m = App(debug=True)
        power = Power(m, mode=5)
        m.frame()
        self.assertEqual(power.reg(0x620), 20_000)
        ticks(m, 60)
        info, rows = d3ox.read_profile(m, stall=True)
        self.assertEqual((info.stalls, info.max_tick_us), (1, 10_000))
        self.assertLess(rows[-2].input_age_us, 500_000)
        self.assertGreaterEqual(rows[-1].input_age_us, 500_000)
        self.assertEqual(rows[-1].time_us - rows[-2].time_us, 10_000)

    def test_session_requires_both_a_debug_client_and_timer(self):
        m = App("irq_only", debug=True)
        pc = symbols("irq_only")["spin"]
        m.a11.emu_start(m.pc(), pc, count=1_000_000)
        m.timer_irq()
        m.request(d3ox.PAUSE)
        with self.assertRaisesRegex(OSError, "D3_DEBUG=1"):
            d3ox.read_profile(m)
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(d3ox.reset(m)[0], 0)
        m = App(debug=True)
        m.aux[0x628] = 9
        m.frame()
        with self.assertRaisesRegex(OSError, "timer"):
            d3ox.read_profile(m, stall=True)
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_poll_only_client_with_and_without_debug(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            root = Path(folder).resolve()
            (root / "Makefile").write_text(
                "D3_WIRELESS := wifi\n"
                "D3_WIFI_LIB := mock.a\n"
                "D3_SOURCES := $(TESTS)/profile.c\n"
                "include $(D3_SDK)/3dos.mk\n"
                "mock.a: $(TESTS)/wifi_profile.c\n"
                "\t$(CROSS)gcc $(D3_FLAGS) -I$(D3_WIFI_DIR) -c $< -o mock.o\n"
                "\t$(CROSS)ar rcsD $@ mock.o\n"
            )
            env = os.environ.copy()
            for flag in ("MAKEFLAGS", "MAKEOVERRIDES", "MFLAGS"):
                env.pop(flag, None)
            for debug in (1, 0):
                subprocess.run(
                    [
                        "make",
                        "-s",
                        "d3app",
                        f"D3_DEBUG={debug}",
                        f"D3_SDK={BUILD}/sdk",
                        f"TESTS={Path(__file__).resolve().parent}",
                    ],
                    cwd=root,
                    env=env,
                    check=True,
                )
                image = (root / "build/app.3dox").read_bytes()
                names = symbols(str(root / "build/app"))
                self.assertEqual(d3ox.debug_capable(image), bool(debug))
                self.assertEqual("__wrap_d3_net_poll" in names, bool(debug))
                if not debug:
                    self.assertNotIn(b"D3P1", image)
                    continue
                m = App(image=image, debug=True)
                u = m.a11
                poll = names["d3_net_poll"]
                u.emu_start(m.pc(), poll, count=5_000_000)
                self.assertEqual(m.pc(), poll)
                self.assertEqual(word(u, u.reg_read(UC_ARM_REG_R0)), 42)
                self.assertEqual(
                    (u.reg_read(UC_ARM_REG_R1), u.reg_read(UC_ARM_REG_R2)), (1, 7)
                )
                m.timer_irq()
                self.assertEqual(d3ox.wait_for(m, d3ox.STOPPED)[:2], (d3ox.STOPPED, 5))
                self.assertIn(b"PASS offline poll", d3ox.logs(m)[1])
                _, (row,) = d3ox.read_profile(m)
                self.assertEqual(row.pc, poll)
                self.assertLess(row.net_poll_age_us, row.input_age_us)
                self.assertIsNone(row.yield_age_us)

    def test_unacknowledged_and_invalid_requests(self):
        m = App(debug=True)
        m.frame()
        ticks(m, 3)
        m.pico.hold_ack = True
        m.request(d3ox.PROFILE)
        m.pico.hold_ack = False
        m.enumerate()
        self.assertEqual(d3ox.profile_info(m, d3ox.PROFILE).count, 0)
        self.assertEqual(d3ox.read_profile(m)[0].count, 3)
        for op, start, length in (
            (d3ox.STALL_PROFILE, 0, 32),
            (d3ox.PROFILE, 0, 31),
            (d3ox.PROFILE, 2, 64),
            (d3ox.PROFILE, 3, 32),
            (d3ox.PROFILE, 0xFFFFFFFF, 32),
            (d3ox.PROFILE, d3ox.COOKIE, 32),
            (d3ox.STALL_PROFILE, d3ox.COOKIE, 0),
        ):
            with (
                self.subTest(op=op, start=start, length=length),
                self.assertRaises(OSError),
            ):
                m.control(op, start, length)
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_host_refuses_mixed_snapshots(self):
        info = d3ox.ProfileInfo(3, 1, 1, 10_000, 500_000, 10_000, 520_000, 1, 0)
        for change in ({"generation": 4}, {"serial": 2}, {"count": 2}):
            dev = Mock(spec=d3ox.Transport)
            dev.status.return_value = (d3ox.RUNNING, 0, 0, 0, 0)
            dev.control.side_effect = [
                d3ox.PROFILE_REPORT.pack(b"D3P1", *info),
                bytes(32),
                d3ox.PROFILE_REPORT.pack(b"D3P1", *info._replace(**change)),
            ]
            with self.assertRaisesRegex(OSError, "changed"):
                d3ox.read_profile(dev, stall=True)
            dev.request.assert_not_called()

    def test_exit_chord_waits_for_the_foreground(self):
        m = App(debug=True)
        m.frame()
        m.keys(0x30C)
        ticks(m, 240)
        m.keys(0)
        self.assertEqual(d3ox.read_profile(m, stall=True)[0].exit_requested, 0)
        m.frame()
        m.keys(0x30C)
        ticks(m, 260)
        # The interrupted instruction resumed each time. Release all keys
        # before the app runs so only the foreground latch can cause exit.
        m.keys(0)
        self.assertEqual(d3ox.wait_for(m, d3ox.STOPPED)[:2], (d3ox.STOPPED, 5))
        self.assertEqual(d3ox.read_profile(m, stall=True)[0].exit_requested, 1)
        self.assertEqual(d3ox.reset(m)[0], 0)

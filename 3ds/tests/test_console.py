# SPDX-License-Identifier: GPL-3.0-only
"""Check debug console transactions across the EP0 and application boundaries."""

import gc
import io
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

import d3ox
from fixture import BASE, BUILD
from test_switch import KEYS, MENU, NAMES, SCRATCH, call, menu
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_SPSR,
)


class ConsoleTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_stall_recovery_never_replays_the_command(self):
        dev = d3ox.Transport()
        requests = []

        def transfer(handle, kind, op, value, index, data, size, timeout):
            requests.append((kind, op, value, index, size))
            if op != d3ox.STATUS:
                return d3ox.LIBUSB_ERROR_PIPE
            d3ox.REPORT.pack_into(data, 0, b"3DOS", 1, d3ox.RUNNING, 0, 0, 1, 0)
            return size

        with (
            patch.object(dev.lib, "libusb_control_transfer", transfer),
            self.assertRaisesRegex(OSError, "LIBUSB_ERROR_PIPE"),
        ):
            dev.control(d3ox.CONSOLE_LINE, payload=b"state")
        self.assertEqual(
            requests,
            [
                (0x40, d3ox.CONSOLE_LINE, d3ox.COOKIE, 0, 5),
                (0xC0, d3ox.STATUS, d3ox.COOKIE, 0, d3ox.REPORT.size),
            ],
        )

    def test_stall_recovery_is_bounded_and_preserves_the_original_error(self):
        dev = d3ox.Transport()
        stall = d3ox.LIBUSB_ERROR_PIPE
        for op, results, error in [
            (d3ox.PAUSE, [stall, -7], "LIBUSB_ERROR_PIPE"),
            (d3ox.RESET, [stall, stall], "LIBUSB_ERROR_PIPE"),
            (d3ox.STATUS, [stall], "LIBUSB_ERROR_PIPE"),
            (d3ox.RESET, [-7], "LIBUSB_ERROR_TIMEOUT"),
        ]:
            with (
                self.subTest(op=op, results=results),
                patch.object(
                    dev.lib, "libusb_control_transfer", side_effect=results
                ) as transfer,
            ):
                with self.assertRaisesRegex(OSError, error):
                    dev.request(op)
                self.assertEqual(transfer.call_count, len(results))

    def test_order_and_buffer_sizes(self):
        m = menu(debug=True)
        m.frame()
        self.assertEqual(d3ox.console_info(m), (64, 8, 0, 0, 1, 0))
        lines = ["x" * 64, "a", "\u03bb", "cmd with spaces", "5", "6", "7", "8"]

        # Keep the application rendering, but do not let its main loop
        # drain the queue until the consumer below has tested capacity.
        def skip_consumer(uc, pc, size, unused):
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            uc.reg_write(UC_ARM_REG_R0, 0)

        addr = NAMES["d3_debug_readline"]
        hook = m.a11.hook_add(UC_HOOK_CODE, skip_consumer, None, addr, addr)
        for line in lines:
            d3ox.send_line(m, line)
        self.assertEqual(d3ox.console_info(m).accepted, 8)
        with self.assertRaisesRegex(OSError, "full"):
            d3ox.send_line(m, "overflow")
        with self.assertRaises(OSError):
            m.control(d3ox.CONSOLE_LINE, payload=b"overflow")
        self.assertEqual(d3ox.console_info(m).consumed, 0)
        m.a11.hook_del(hook)
        self.assertEqual(call(m, "d3_debug_readline", SCRATCH, 64), -1)
        for line in lines:
            data = line.encode()
            self.assertEqual(call(m, "d3_debug_readline", SCRATCH, 65), len(data))
            self.assertEqual(m.a11.mem_read(SCRATCH, len(data) + 1), data + b"\0")
        self.assertEqual(call(m, "d3_debug_readline", SCRATCH, 65), 0)
        self.assertEqual(d3ox.console_info(m), (64, 8, 8, 8, 1, 0))

    def test_reject_invalid_and_unacknowledged_commands(self):
        m = menu(debug=True)
        m.frame()
        for line in ("", "z" * 65, "\u03bb" * 33, "a\n", "\ra", "a\0b"):
            with self.assertRaises(ValueError):
                d3ox.send_line(m, line)
        for timeout in (-1, float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                d3ox.send_line(m, "keys", timeout)
        for data in (b"", b"\xff", b"x" * 65, b"\r", b"\n", b"a\0b"):
            with self.assertRaises(OSError):
                m.control(d3ox.CONSOLE_LINE, payload=data)
        self.assertEqual(d3ox.console_info(m).accepted, 0)
        m.pico.hold_ack = True
        m.control(d3ox.CONSOLE_LINE, payload=b"keys")
        m.pico.hold_ack = False
        m.enumerate()
        self.assertEqual(d3ox.console_info(m).accepted, 0)
        d3ox.change_pause(m, True)
        with self.assertRaisesRegex(OSError, "Resume"):
            d3ox.send_line(m, "keys")
        with self.assertRaises(OSError):
            m.control(d3ox.CONSOLE_LINE, payload=b"keys")
        d3ox.change_pause(m, False)
        m.frame()
        self.assertFalse(m.sd.cmds)
        self.assertEqual(m.status()[3:], d3ox.check(MENU))

    def test_same_image_and_pipelined_commands(self):
        m = menu(debug=True)
        m.frame()
        for generation in [2, 3]:
            self.assertEqual(d3ox.reload_app(m, MENU)[3:], d3ox.check(MENU))
            self.assertEqual(d3ox.console_info(m).generation, generation)
        self.assertTrue(d3ox.send_line(m, "inputs", timeout=1))
        self.assertFalse(d3ox.send_line(m, "state", timeout=1))
        self.assertIn(b"Inputs\nVoice pluck", d3ox.logs(m)[1])
        self.assertTrue(d3ox.send_line(m, "menu", timeout=1))
        self.assertEqual(d3ox.console_info(m), (64, 8, 0, 0, 5, 0))

    def test_reset_and_pause_cannot_preempt_unmount(self):
        for request in (d3ox.RESET, d3ox.PAUSE, d3ox.CONSOLE_LINE, None):
            with self.subTest(request=request):
                self.check_interrupt(request)

    def check_interrupt(self, request):
        m = menu(debug=True)
        m.frame()
        m.keys(1 << 10)  # Explicit SD scan in a USB-launched browser.
        m.frame()
        m.keys(1)
        m.pico.stop_on_idle = False
        u = m.a11
        # The preceding directory scan may have compiled this exit block.
        u.ctl_flush_tb()
        u.emu_start(
            m.pc(), NAMES["d3_volume_unmount"], timeout=5_000_000, count=12_000_000
        )
        self.assertEqual(m.pc(), NAMES["d3_volume_unmount"])
        self.assertNotEqual(m.sd.regs[0x24:0x26], bytes(2))
        # Take a real timer interrupt immediately before FatFs detaches.
        pc = m.pc()
        cpsr = u.reg_read(UC_ARM_REG_CPSR)
        u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x92)
        u.reg_write(UC_ARM_REG_SPSR, cpsr)
        u.reg_write(UC_ARM_REG_LR, pc + 4)
        u.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
        struct.pack_into("<I", m.aux, 0x10C, 30)
        if request is None:
            with self.assertRaisesRegex(OSError, "SD operation"):
                d3ox.send_line(m, "inputs")
        else:
            self.assertEqual(d3ox.console_info(m).flags, 1)
            with self.assertRaises(OSError):
                if request == d3ox.CONSOLE_LINE:
                    m.control(request, payload=b"inputs")
                else:
                    m.request(request)
        self.assertEqual(m.status()[3:], d3ox.check(MENU))
        m.frame()
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(m.status()[3:], d3ox.check(KEYS))
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_interactive_console_script(self):
        m = menu(debug=True)
        m.frame()
        # Real stdin file descriptor, including the last unterminated line.
        commands = b"help\ninputs\r\nstate\npress START\ntap 112 175\nmenu\n:status\n:pause\n:regs\n:resume\n:reset\n:restart\n:quit"
        with tempfile.TemporaryFile(dir="tmp") as f:
            f.write(commands)
            f.seek(0)
            out = io.TextIOWrapper(io.BytesIO(), write_through=True)
            err = io.StringIO()
            with (
                patch.object(sys, "stdin", f),
                redirect_stdout(out),
                redirect_stderr(err),
            ):
                d3ox.DebugConsole(m).run(BUILD / "menu.3dox")
            result = out.buffer.getvalue()
        for expected in (
            b"run /path.3dox",
            b"Arg inputs",
            b"Voice pluck",
            b"Pluck E4",
            b"PC ",
            b"CPSR ",
            b"paused",
            b"idle",
        ):
            self.assertIn(expected, result)
        self.assertNotIn("3dos:", err.getvalue())
        self.assertEqual(m.status()[0], d3ox.RUNNING)
        self.assertEqual(m.status()[3:], d3ox.check(MENU))

    def test_console_patches_only_the_loaded_copy(self):
        m = menu(debug=True)
        m.frame()
        addr = NAMES["__d3_image_start"] + 32
        with redirect_stdout(io.StringIO()):
            cli = d3ox.DebugConsole(m)
            cli.process(f':write {addr:#x} --unlock-ro --hex "55 53 42 21"')
        self.assertEqual(m.status()[0], d3ox.RUNNING)
        self.assertEqual(d3ox.read_memory(m, addr, 4), b"USB!")
        self.assertEqual(m.status()[3:], d3ox.check(MENU))
        d3ox.reload_app(m, MENU)
        self.assertEqual(d3ox.read_memory(m, addr, 4), b"D3DB")

    def test_restart_uses_cached_image_and_reload_reads_disk(self):
        m = menu(debug=True)
        m.frame()
        with (
            tempfile.TemporaryDirectory(dir="tmp") as root,
            redirect_stdout(io.StringIO()),
        ):
            path = Path(root) / "my app.3dox"
            path.write_bytes(MENU)
            cli = d3ox.DebugConsole(m)
            cli.process(f':reload "{path}"')
            path.write_bytes(KEYS)
            cli.process(":restart")
            self.assertEqual(m.status()[3:], d3ox.check(MENU))
            cli.process(":reload")
            self.assertEqual(m.status()[3:], d3ox.check(KEYS))
            path.write_bytes(b"invalid")
            with self.assertRaises(ValueError):
                cli.process(":reload")
            self.assertEqual(m.status()[3:], d3ox.check(KEYS))
            cli.process(":restart")
            self.assertEqual(m.status()[3:], d3ox.check(KEYS))
            cli.process(":pause")
            cli.process(f":write {BASE + 0x200000:#x} --hex 12345678")
            self.assertEqual(
                m.a11.mem_read(BASE + 0x200000, 4), bytes.fromhex("12345678")
            )
            cli.process(":resume")
            self.assertFalse(cli.process(":quit"))
            self.assertEqual(m.status()[0], d3ox.RUNNING)

# SPDX-License-Identifier: GPL-3.0-only
"""Exercise host log recovery with injected libusb results."""

import ctypes as ct
import unittest
from contextlib import redirect_stderr
from io import StringIO
from unittest.mock import Mock, call, patch

import d3ox

IMAGE = (123456, 0x12345678)


def running(end):
    return (d3ox.RUNNING, 0, end, *IMAGE)


class LogRecovery(unittest.TestCase):
    def setUp(self):
        self.dev = Mock(spec=d3ox.Transport)
        self.messages = self.enterContext(redirect_stderr(StringIO()))
        self.sleep = self.enterContext(patch.object(d3ox.time, "sleep"))

    def test_reopen_after_partial_read(self):
        self.dev.status.side_effect = [running(73), running(79)]
        self.dev.control.side_effect = [
            b"a" * 64,
            d3ox.USBLinkError("lost"),
            b"a" * 64,
            b"b" * 8,
        ]
        self.dev.reopen.side_effect = [d3ox.USBLinkError("unplugged"), None]
        result = d3ox.read_session_log(self.dev, IMAGE, 7, 1)
        self.assertEqual(result, (running(79), b"a" * 64 + b"b" * 8))
        self.assertEqual(
            self.dev.mock_calls,
            [
                call.status(),
                call.control(d3ox.LOG, 7, 64),
                call.control(d3ox.LOG, 71, 2),
                call.reopen(),
                call.reopen(),
                call.status(),
                call.control(d3ox.LOG, 7, 64),
                call.control(d3ox.LOG, 71, 8),
            ],
        )
        self.assertIn("verified", self.messages.getvalue())

    def test_stopped_during_disconnect_and_wrapped_cursor(self):
        stopped = (d3ox.STOPPED, 5, 4, *IMAGE)
        self.dev.status.side_effect = [d3ox.USBLinkError("I/O"), stopped]
        self.dev.control.return_value = b"finished"
        result = d3ox.read_session_log(self.dev, IMAGE, 0xFFFFFFFC, 1)
        self.assertEqual(result, (stopped, b"finished"))
        self.dev.control.assert_called_once_with(d3ox.LOG, 0xFFFFFFFC, 8)
        self.dev.request.assert_not_called()

    def test_reject_changed_image_or_missing_log(self):
        for state in [
            (0, 0, 5, *IMAGE),
            (d3ox.RUNNING, 0, 5, IMAGE[0], 0),
            (d3ox.RUNNING, 0, 5, 1, IMAGE[1]),
            running(5 + d3ox.LOG_SIZE),
            running(2),
        ]:
            with self.subTest(state=state):
                self.dev.status.side_effect = [d3ox.USBLinkError("lost"), state]
                with self.assertRaisesRegex(OSError, "changed|overflow"):
                    d3ox.read_session_log(self.dev, IMAGE, 4, 1)
                self.dev.control.assert_not_called()
                self.dev.request.assert_not_called()

    def test_do_not_retry_other_errors(self):
        for error, wait in [
            (d3ox.USBLinkError("I/O"), 0),
            (PermissionError("access"), 5),
            (OSError("LIBUSB_ERROR_PIPE"), 5),
        ]:
            with self.subTest(error=error), self.assertRaises(type(error)):
                self.dev.status.side_effect = error
                d3ox.read_session_log(self.dev, IMAGE, 0, wait)
        self.dev.reopen.assert_not_called()
        self.sleep.assert_not_called()

    def test_disconnect_deadline_and_invalid_duration(self):
        for duration in (-1, float("nan"), float("inf")):
            with self.assertRaises(ValueError):
                d3ox.read_session_log(self.dev, IMAGE, 0, duration)
        self.dev.status.assert_not_called()
        self.dev.status.side_effect = d3ox.USBLinkError("absent")
        with (
            patch.object(d3ox.time, "monotonic", side_effect=[1, 1, 1.25, 1.5]),
            self.assertRaises(TimeoutError),
        ):
            d3ox.read_session_log(self.dev, IMAGE, 0, 0.5)
        self.assertEqual(self.dev.reopen.call_count, 2)
        self.assertEqual(self.sleep.call_count, 2)

    def test_handle_lifetime_after_missing_device(self):
        dev = d3ox.Transport()
        events = []

        def init(target):
            ct.cast(target, ct.POINTER(ct.c_void_p))[0] = 42
            return 0

        def configured(handle, target):
            ct.cast(target, ct.POINTER(ct.c_int))[0] = 1
            return 0

        def read(handle, kind, op, value, index, data, size, timeout):
            events.append((kind, op))
            self.assertEqual((kind, op), (0xC0, d3ox.STATUS))
            d3ox.REPORT.pack_into(data, 0, b"3DOS", 1, *running(0))
            return size

        release, close, shutdown = Mock(), Mock(), Mock()
        with (
            patch.multiple(
                dev.lib,
                libusb_init=init,
                libusb_open_device_with_vid_pid=Mock(side_effect=[11, None, 22]),
                libusb_get_configuration=configured,
                libusb_claim_interface=Mock(return_value=0),
                libusb_control_transfer=read,
                libusb_release_interface=release,
                libusb_close=close,
                libusb_exit=shutdown,
            ),
            patch.object(
                d3ox, "usb_access_error", return_value=d3ox.USBLinkError("lost")
            ),
            dev,
        ):
            with self.assertRaises(d3ox.USBLinkError):
                dev.reopen()
            dev.reopen()
        self.assertEqual(events, [(0xC0, d3ox.STATUS)] * 2)
        self.assertEqual(close.call_args_list, [call(11), call(22)])
        self.assertEqual(release.call_args_list, [call(11, 0), call(22, 0)])
        self.assertEqual(shutdown.call_count, 3)

    def test_retryable_usb_errors(self):
        dev = d3ox.Transport()
        for code in (-1, -4, -7, -10, 4):
            with (
                self.subTest(code=code),
                patch.object(dev.lib, "libusb_control_transfer", return_value=code),
                self.assertRaises(d3ox.USBLinkError),
            ):
                dev.status()
        for op in (d3ox.PAUSE, d3ox.RESUME, d3ox.RESET, d3ox.EXECUTE):
            with (
                self.subTest(op=op),
                patch.object(
                    dev.lib, "libusb_control_transfer", return_value=-1
                ) as send,
                self.assertRaises(d3ox.USBLinkError),
            ):
                dev.request(op)
            send.assert_called_once()


if __name__ == "__main__":
    unittest.main()

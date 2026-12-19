#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack a fixed-address ARM11 image or send it to a 3DOS DSpico loader."""

import argparse
import ctypes as ct
import math
import os
import select
import shlex
import struct
import subprocess
import sys
import time
import zlib
from contextlib import contextmanager
from ctypes.util import find_library
from pathlib import Path
from typing import NamedTuple

MENU = 0x20000000
BOOT = 0x200C0000
BASE = 0x20100000
LIMIT = 127 * 1024 * 1024
SLOTS = {BASE: LIMIT, MENU: BOOT - MENU}
BLOCK = 512
VERSION = 3
HEADER_SIZE = 64 * 1024
ICON_MAGIC = b"D3I1"
ICON_SIDE = 24
ICON_BYTES = 2 * ICON_SIDE**2
PREFIX = struct.Struct("<4sHH5I")
REPORT = struct.Struct("<4s6I")
VID, PID = 0xCAFE, 0x3D05
LIBUSB_ERROR_PIPE = -9
STATUS, BEGIN, EXECUTE = 0x50, 0x51, 0x52
DEBUG_EXECUTE, PAUSE, RESUME, RESET = 0x53, 0x54, 0x55, 0x56
LOG, READ, WRITE, REGS, DISPLAYS = 0x57, 0x58, 0x59, 0x5A, 0x5B
CONSOLE_INFO, CONSOLE_LINE = 0x5C, 0x5D
CONSOLE_REPORT = struct.Struct("<4sHHIIII")
DEBUG_HEADER = b"D3DB\x02\0\0\0"
LOG_SIZE = 4096
RUNNING, PAUSED, STOPPED = 5, 6, 7
COOKIE = 0x3D01
STAGES = (
    "idle",
    "header",
    "loading",
    "verified",
    "rejected",
    "running",
    "paused",
    "stopped",
)


def validate_bss(size, offset, length, base=BASE):
    if offset == length == 0:
        return
    if not (size <= offset < SLOTS[base] and 0 < length <= SLOTS[base] - offset):
        raise ValueError(
            "BSS must follow the payload and fit in the selected image slot"
        )


def read_icon(path):
    """Pack a row-major ARGB1555 bitmap. Four dots denote transparent black."""
    rows = path.read_text(encoding="ascii").splitlines()
    if len(rows) != ICON_SIDE:
        raise ValueError(f"{path} needs {ICON_SIDE} pixel rows")
    icon = bytearray()
    for y, row in enumerate(rows):
        words = row.split()
        if len(words) != ICON_SIDE:
            raise ValueError(f"{path} row {y + 1} needs {ICON_SIDE} pixels")
        for x, word in enumerate(words):
            if word == "....":
                word = "0000"
            if len(word) != 4 or any(c not in "0123456789ABCDEF" for c in word.upper()):
                raise ValueError(f"{path} invalid ARGB1555 pixel at ({x}, {y})")
            icon.extend(struct.pack("<H", int(word, 16)))
    return bytes(icon)


def pack(body, *, bss_size=0, bss_offset=None, base=BASE, icon=None):
    if base not in SLOTS or not 4 <= len(body) <= SLOTS[base]:
        raise ValueError("Expected a valid menu or application load address and size")
    if body[:4] in (b"\x7fELF", b"3DOX", b"FIRM"):
        raise ValueError("Input must be a flat ARM11 binary")
    if bss_offset is None:
        bss_offset = len(body) if bss_size else 0
    validate_bss(len(body), bss_offset, bss_size, base)
    prefix = PREFIX.pack(
        b"3DOX",
        VERSION,
        HEADER_SIZE // BLOCK,
        base,
        base,
        len(body),
        int(base == MENU),
        zlib.crc32(body),
    )
    prefix += struct.pack("<II", bss_offset, bss_size)
    header = prefix + struct.pack("<I", zlib.crc32(prefix))
    if icon is not None:
        if len(icon) != ICON_BYTES:
            raise ValueError("Invalid 3DOX icon")
        header += ICON_MAGIC + struct.pack("<I", zlib.crc32(icon))
        header = header.ljust(BLOCK, b"\0") + icon
    return header.ljust(HEADER_SIZE, b"\0") + body


def parse_header(data):
    if len(data) < HEADER_SIZE:
        raise ValueError("Truncated 3DOX header")
    magic, ver, hdr, addr, entry, size, flags, crc = PREFIX.unpack_from(data)
    if (
        (magic, ver, hdr) != (b"3DOX", VERSION, HEADER_SIZE // BLOCK)
        or addr not in SLOTS
        or entry != addr
        or flags != int(addr == MENU)
    ):
        raise ValueError("Unsupported 3DOX format or address")
    offset, length, hcrc = struct.unpack_from("<III", data, 28)
    reserved = 40
    if data[40:44] == ICON_MAGIC:
        reserved = 48
        icon = data[BLOCK : BLOCK + ICON_BYTES]
        if zlib.crc32(icon) != struct.unpack_from("<I", data, 44)[0]:
            raise ValueError("Invalid 3DOX icon or icon CRC")
    if any(data[reserved:BLOCK]) or zlib.crc32(data[:36]) != hcrc:
        raise ValueError("Invalid reserved bytes or header CRC")
    if size + HEADER_SIZE != len(data) or not 4 <= size <= SLOTS[addr]:
        raise ValueError("Invalid 3DOX payload length")
    validate_bss(size, offset, length, addr)
    return size, crc, offset, length


def image_base(data):
    parse_header(data)
    return struct.unpack_from("<I", data, 8)[0]


def check(data):
    size, crc, _, _ = parse_header(data)
    if zlib.crc32(memoryview(data)[HEADER_SIZE:]) != crc:
        raise ValueError("3DOX payload CRC mismatch")
    return size, crc


def elf_layout(path):
    """Read the final output .bss, excluding alignment gaps and .noinit."""
    data = path.read_bytes()
    if (
        len(data) < 52
        or data[:6] != b"\x7fELF\x01\x01"
        or struct.unpack_from("<HH", data, 16) != (2, 40)
    ):
        raise ValueError("Expected a little-endian ARM ELF32 executable")
    entry, _, table = struct.unpack_from("<III", data, 24)
    stride, count, strings = struct.unpack_from("<HHH", data, 46)
    if (
        entry not in SLOTS
        or stride != 40
        or not 0 < strings < count
        or table + count * stride > len(data)
    ):
        raise ValueError("Bad ELF entry point or section table")
    names, size = struct.unpack_from("<II", data, table + strings * stride + 16)
    if names + size > len(data):
        raise ValueError("Truncated ELF section names")
    labels = data[names : names + size]
    for i in range(count):
        label, kind, flags, address, _, nbytes = struct.unpack_from(
            "<6I", data, table + i * stride
        )
        if labels[label : label + 5] == b".bss\0":
            if kind != 8 or flags & 3 != 3:
                raise ValueError("Expected a writable, allocated NOBITS .bss")
            return (entry, address - entry, nbytes) if nbytes else (entry, 0, 0)
    return entry, 0, 0


def elf_bss(path):
    return elf_layout(path)[1:]


def read_file(path):
    if path.stat().st_size > LIMIT + HEADER_SIZE:
        raise ValueError("File is too large")
    return path.read_bytes()


def usb_access_error(sysfs=Path("/sys/bus/usb/devices"), nodes=Path("/dev/bus/usb")):
    """Distinguish a Linux access failure from missing USB passthrough."""
    for device in sysfs.glob("*/idVendor"):
        base = device.parent
        try:
            if (
                int(device.read_text(), 16) != VID
                or int((base / "idProduct").read_text(), 16) != PID
            ):
                continue
            bus = int((base / "busnum").read_text())
            address = int((base / "devnum").read_text())
            node = nodes / f"{bus:03d}" / f"{address:03d}"
            if node.exists() and not os.access(node, os.R_OK | os.W_OK):
                return PermissionError(
                    f"3DOS detected but read/write access is missing for {node}. "
                    "On Debian, check plugdev membership and run 'make install-udev' "
                    "from the 3DOS source tree."
                )
        except (OSError, ValueError):
            # The device may have disappeared during enumeration.
            continue
    return OSError(
        "3DOS device cafe:3d05 unavailable. Check USB passthrough, permissions and the top screen."
    )


class Transport:
    """libusb 1.0 with no Python package dependencies."""

    def __init__(self):
        name = find_library("usb-1.0")
        if not name:
            raise OSError("Install libusb-1.0 to talk to the device")
        lib = self.lib = ct.CDLL(name)
        ptr, integer = ct.c_void_p, ct.c_int
        byte, short = ct.c_uint8, ct.c_uint16
        lib.libusb_init.argtypes = [ct.POINTER(ptr)]
        lib.libusb_exit.argtypes = [ptr]
        lib.libusb_exit.restype = None
        lib.libusb_open_device_with_vid_pid.argtypes = [ptr, short, short]
        lib.libusb_open_device_with_vid_pid.restype = ptr
        lib.libusb_close.argtypes = [ptr]
        lib.libusb_close.restype = None
        lib.libusb_claim_interface.argtypes = [ptr, integer]
        lib.libusb_release_interface.argtypes = [ptr, integer]
        lib.libusb_get_configuration.argtypes = [ptr, ct.POINTER(integer)]
        lib.libusb_set_configuration.argtypes = [ptr, integer]
        lib.libusb_control_transfer.argtypes = [
            ptr,
            byte,
            byte,
            short,
            short,
            ptr,
            short,
            ct.c_uint,
        ]
        lib.libusb_bulk_transfer.argtypes = [
            ptr,
            byte,
            ptr,
            integer,
            ct.POINTER(integer),
            ct.c_uint,
        ]
        lib.libusb_error_name.argtypes = [integer]
        lib.libusb_error_name.restype = ct.c_char_p
        self.ctx = ptr()
        self.handle = None
        self.claimed = False

    def _check(self, rc):
        if rc < 0:
            raise OSError(self.lib.libusb_error_name(rc).decode())
        return rc

    def __enter__(self):
        self._check(self.lib.libusb_init(ct.byref(self.ctx)))
        try:
            self.handle = self.lib.libusb_open_device_with_vid_pid(self.ctx, VID, PID)
            if not self.handle:
                raise usb_access_error()
            config = ct.c_int()
            self._check(
                self.lib.libusb_get_configuration(self.handle, ct.byref(config))
            )
            if config.value != 1:
                self._check(self.lib.libusb_set_configuration(self.handle, 1))
            self._check(self.lib.libusb_claim_interface(self.handle, 0))
            self.claimed = True
            self.status()  # Require a matching device signature before sending any data.
            return self
        except BaseException:
            self.__exit__(None, None, None)
            raise

    def __exit__(self, *exc):
        if self.claimed:
            self.lib.libusb_release_interface(self.handle, 0)
        if self.handle:
            self.lib.libusb_close(self.handle)
        self.lib.libusb_exit(self.ctx)

    def control(self, op, address=COOKIE, length=0, payload=None):
        n = length if payload is None else len(payload)
        if n > 64 or not 0 <= address <= 0xFFFFFFFF:
            raise ValueError("Bad control packet")
        inbound = payload is None and n != 0
        data = ct.create_string_buffer(n if payload is None else payload, n)
        got = self.lib.libusb_control_transfer(
            self.handle,
            0xC0 if inbound else 0x40,
            op,
            address & 0xFFFF,
            address >> 16,
            data,
            n,
            3000,
        )
        if got == LIBUSB_ERROR_PIPE and op != STATUS:
            # Older monitors block local SD access after an EP0 stall until
            # the next SETUP. Clear it promptly with a read-only request,
            # even if the caller exits. Never replay the original command.
            try:
                self.status()
            except OSError:
                pass
        self._check(got)
        if got != n:
            raise OSError(f"Short control transfer ({got}/{n})")
        return data.raw

    def request(self, op):
        return self.control(op, length=REPORT.size if op == STATUS else 0)

    def status(self):
        sig, ver, stage, err, done, size, crc = REPORT.unpack(self.request(STATUS))
        if sig != b"3DOS" or ver != 1 or stage >= len(STAGES):
            raise OSError("Unknown USB device or protocol version")
        return stage, err, done, size, crc

    def write(self, data):
        count = ct.c_int()
        self._check(
            self.lib.libusb_bulk_transfer(
                self.handle, 1, data, len(data), ct.byref(count), 10000
            )
        )
        if count.value != len(data):
            raise OSError(f"Short bulk transfer ({count.value}/{len(data)})")


def describe(status):
    stage, err, done, size, crc = status
    if stage >= RUNNING:
        return f"{STAGES[stage]}  image {size} bytes  CRC32 {crc:08x}  log {done} bytes  stop {err:02x}"
    return f"{STAGES[stage]}  {done}/{size} bytes  CRC32 {crc:08x}  error {err:02x}"


def wait_for(dev, stage, minimum=0):
    deadline = time.monotonic() + 5
    while True:
        state = dev.status()
        if state[0] == stage and state[2] >= minimum:
            return state
        if state[0] in (4, STOPPED) or time.monotonic() >= deadline:
            raise OSError(describe(state))
        time.sleep(0.01)


def upload(dev, data, run=True, *, debug=False):
    size, crc = check(data)
    if debug and data[HEADER_SIZE + 32 : HEADER_SIZE + 40] != DEBUG_HEADER:
        raise ValueError("Rebuild the application with D3_DEBUG=1")
    status = dev.status()
    if status[:2] == (STOPPED, 5):
        # A normal exit shows the USB loader but preserves the debug log
        # until the host supplies a verified replacement.
        status = reset(dev)
    stage = status[0]
    if stage >= RUNNING:
        raise OSError("An app is active. Use reload to replace it.")
    if stage in (1, 2):
        # End any incomplete 512-byte OUT request left by a stopped sender.
        dev.write(b"")
    dev.request(BEGIN)
    # Only the boot descriptor crosses USB. The icon and padding stay on the host.
    dev.write(data[:BLOCK])
    wait_for(dev, 2)
    for i in range(HEADER_SIZE, len(data), 16384):
        chunk = data[i : i + 16384]
        dev.write(chunk + bytes(-len(chunk) % BLOCK))
    state = wait_for(dev, 3, size)
    if state != (3, 0, size, size, crc):
        raise OSError("Device verification mismatch: " + describe(state))
    if run:
        if debug:
            return debug_start(dev, size, crc)
        dev.request(EXECUTE)
    return state


def debug_start(dev, size, crc):
    dev.request(DEBUG_EXECUTE)
    state = dev.status()
    if state[0] < RUNNING or state[3:] != (size, crc):
        raise OSError("SDK did not confirm the expected image: " + describe(state))
    return state


def reset(dev):
    status = dev.status()
    if status[0] >= RUNNING:
        dev.request(RESET)
        return wait_for(dev, 0)
    return status


def reload_app(dev, image):
    # Never abandon a working session for an invalid local file.
    check(image)
    if image[HEADER_SIZE + 32 : HEADER_SIZE + 40] != DEBUG_HEADER:
        raise ValueError("Rebuild the application with D3_DEBUG=1")
    reset(dev)
    return upload(dev, image, debug=True)


def session(dev):
    state = dev.status()
    if state[0] < RUNNING:
        raise OSError("No debug session. Use reload with a debug-enabled image.")
    return state


def change_pause(dev, pause):
    state = session(dev)
    if state[0] == STOPPED:
        if pause:
            return state
        raise OSError("The application stopped. Use reset or reload.")
    stage = PAUSED if pause else RUNNING
    if state[0] != stage:
        dev.request(PAUSE if pause else RESUME)
        state = wait_for(dev, stage)
    return state


@contextmanager
def halted(dev):
    """Preserve an explicit pause while taking a consistent snapshot."""
    resume = session(dev)[0] == RUNNING
    if resume:
        change_pause(dev, True)
    try:
        yield
    finally:
        if resume and dev.status()[0] == PAUSED:
            change_pause(dev, False)


def check_region(address, length):
    if length <= 0 or not any(
        start <= address and address + length <= end
        for start, end in [(BASE, BASE + LIMIT), (MENU, BOOT), (0x18000000, 0x18600000)]
    ):
        raise ValueError("Use a nonempty range within application FCRAM or VRAM")


def fetch(dev, op, address, length):
    return b"".join(
        dev.control(op, (address + i) & 0xFFFFFFFF, min(64, length - i))
        for i in range(0, length, 64)
    )


def read_memory(dev, address, length):
    check_region(address, length)
    with halted(dev):
        return fetch(dev, READ, address, length)


def write_memory(dev, address, data):
    check_region(address, len(data))
    with halted(dev):
        for i in range(0, len(data), 64):
            block = data[i : i + 64]
            dev.control(WRITE, address + i, payload=block)
            if dev.control(READ, address + i, len(block)) != block:
                raise OSError(f"Readback failed at {address + i:#x}")


def logs(dev, cursor=None):
    return read_log(dev, session(dev)[2], cursor)


def read_log(dev, end, cursor=None):
    if cursor is None or (end < cursor and (end - cursor) & 0xFFFFFFFF > LOG_SIZE):
        cursor = max(0, end - LOG_SIZE)
    count = min((end - cursor) & 0xFFFFFFFF, LOG_SIZE)
    return end, fetch(dev, LOG, (end - count) & 0xFFFFFFFF, count)


class ConsoleInfo(NamedTuple):
    limit: int
    capacity: int
    accepted: int
    consumed: int
    generation: int
    flags: int


def console_info(dev):
    data = dev.control(CONSOLE_INFO, COOKIE, CONSOLE_REPORT.size)
    magic, *values = CONSOLE_REPORT.unpack(data)
    info = ConsoleInfo(*values)
    if magic != b"D3C1" or not 0 < info.limit <= 64 or not info.capacity:
        raise OSError("Unsupported SDK console")
    return info


def send_line(dev, line, timeout=0.0):
    """Submit one complete command. Never retry a possibly delivered command."""
    if not math.isfinite(timeout) or timeout < 0:
        raise ValueError("The command timeout must be finite and nonnegative")
    payload = line.encode("utf-8")
    if not 1 <= len(payload) <= 64 or any(ch in payload for ch in (0, 10, 13)):
        raise ValueError("A command must be one line of 1 to 64 UTF-8 bytes")
    before = session(dev)
    if before[0] != RUNNING:
        raise OSError("Resume the application before sending commands")
    info = console_info(dev)
    if info.flags & 1:
        raise OSError("SD operation in progress. Wait for it to finish.")
    if len(payload) > info.limit:
        raise ValueError(f"This device accepts at most {info.limit} bytes")
    if (info.accepted - info.consumed) & 0xFFFFFFFF >= info.capacity:
        raise OSError(
            "Console queue full. Check whether the app calls d3_debug_readline."
        )
    dev.control(CONSOLE_LINE, payload=payload)
    if timeout > 0:
        deadline = time.monotonic() + timeout
        while True:
            current = console_info(dev)
            if current.generation != info.generation:
                return True
            if current.consumed == (info.accepted + 1) & 0xFFFFFFFF:
                if not current.flags:
                    return False
                # A command can return from main without another foreground poll.
                if current.flags == 2:
                    stage, cause, *_ = dev.status()
                    if stage == STOPPED:
                        if cause == 5:
                            return False
                        raise OSError(
                            f"Application stopped during command (cause {cause})"
                        )
            if time.monotonic() >= deadline:
                if current.flags & 1:
                    raise OSError("Command sent. SD operation is still in progress.")
                if current.flags & 2:
                    raise OSError(
                        "Command read. Waiting for the next application poll."
                    )
                raise OSError("Command sent, but the application has not read it yet")
            time.sleep(0.01)
    return False


class DebugConsole:
    """One libusb owner for commands, log streaming and image changes."""

    def __init__(self, dev):
        self.dev = dev
        self.path = None
        self.image = None
        self.cursor = None
        self.identity = None
        self.parser = argparse.ArgumentParser(prog=":")
        actions = self.parser.add_subparsers(dest="action", required=True)
        actions.add_parser("status")
        debug_actions(actions, interactive=True)

    def load(self, path=None, *, restart=False):
        path = path or self.path
        if path is None:
            raise ValueError("Use :reload FILE first")
        image = self.image if restart else read_file(path)
        state = reload_app(self.dev, image)
        self.path, self.image = path, image
        self.cursor = None
        print(describe(state), flush=True)

    def drain(self, retry=True):
        state = self.dev.status()
        identity = (state[0], state[3], state[4])
        if self.identity != identity:
            if self.identity is None or self.identity[1:] != identity[1:]:
                self.cursor = None
            self.identity = identity
            print(
                f"[{STAGES[state[0]]}] {state[3]} bytes, CRC {state[4]:08x}",
                file=sys.stderr,
            )
        if state[0] < RUNNING:
            self.cursor = None
            return
        if self.cursor is not None and (state[2] - self.cursor) & 0xFFFFFFFF > LOG_SIZE:
            print("[old log bytes overwritten]", file=sys.stderr)
        try:
            self.cursor, data = read_log(self.dev, state[2], self.cursor)
        except OSError:
            # A rapid log producer or an SD launch can invalidate this range
            # between Status and Read Log. Never repeat an outgoing command.
            if not retry:
                raise
            return self.drain(retry=False)
        if data:
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()

    def process(self, line):
        if not line:
            return True
        if not line.startswith(":") or line.startswith("::"):
            if send_line(
                self.dev, line[1:] if line.startswith("::") else line, timeout=2
            ):
                self.cursor = None
            return True
        words = shlex.split(line[1:])
        if not words or words[0] == "help":
            print(
                "Plain text goes to the application. Use :: for a leading colon.\n"
                ":status  :pause  :resume  :regs [--elf FILE]  :screen top|bottom|right FILE\n"
                ":read ADDRESS LENGTH  :write ADDRESS --hex BYTES  :reset\n"
                ":ls [REMOTE]  :push LOCAL REMOTE  :pull REMOTE LOCAL  (replace the active app)\n"
                ":reload [FILE]  :restart  :quit",
                flush=True,
            )
        elif words == ["quit"]:
            return False
        elif words == ["restart"]:
            self.load(restart=True)
        elif words == ["reload"]:
            self.load()
        else:
            try:
                args = self.parser.parse_args(words)
            except SystemExit:
                return True
            if args.action == "reload":
                self.load(args.image)
            elif args.action == "status":
                print(describe(self.dev.status()), flush=True)
            else:
                debug_command(self.dev, args)
        return True

    def run(self, path=None):
        if path:
            self.load(path)
        print(
            "3DOS console. :help lists host commands. :quit detaches.", file=sys.stderr
        )
        pending = bytearray()
        while True:
            self.drain()
            if not select.select([sys.stdin], [], [], 0.1)[0]:
                continue
            chunk = os.read(sys.stdin.fileno(), 4096)
            pending += chunk
            if not chunk and pending:
                pending += b"\n"
            while b"\n" in pending:
                raw, _, pending = pending.partition(b"\n")
                try:
                    if not self.process(raw.rstrip(b"\r").decode("utf-8")):
                        return
                except (ValueError, OSError) as error:
                    print(f"3dos: {error}", file=sys.stderr)
                self.drain()
            if not chunk:
                return


def show_regs(dev, elf):
    with halted(dev):
        raw = fetch(dev, REGS, 0, 72)
    psr, sp, lr, cause, *regs = struct.unpack("<18I", raw)
    pc = regs.pop()
    print(f"PC {pc:08x}   SP {sp:08x}   LR {lr:08x}   CPSR {psr:08x}   stop {cause}")
    for start in range(0, len(regs), 4):
        print(
            "  ".join(
                f"r{start + i:<2} {v:08x}"
                for i, v in enumerate(regs[start : start + 4])
            )
        )
    if elf:
        tool = (
            Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM"))
            / "bin/arm-none-eabi-addr2line"
        )
        proc = subprocess.run([tool, "-afe", elf, hex(pc), hex(lr & ~1)], check=False)
        if proc.returncode:
            raise OSError("Could not resolve these addresses")


def rgb_png(pixels, width):
    """Serialize a rotated LCD RGB565 buffer as a top-left RGB PNG."""

    def chunk(name, data):
        return (
            struct.pack(">I", len(data))
            + name
            + data
            + struct.pack(">I", zlib.crc32(name + data))
        )

    if len(pixels) != width * 240 * 2:
        raise ValueError("Invalid framebuffer byte count")
    raw = bytearray()
    for y in range(240):
        raw.append(0)
        for x in range(width):
            (p,) = struct.unpack_from("<H", pixels, (x * 240 + 239 - y) * 2)
            raw.extend(
                (
                    (p >> 11) * 255 // 31,
                    ((p >> 5) & 63) * 255 // 63,
                    (p & 31) * 255 // 31,
                )
            )
    header = struct.pack(">II5B", width, 240, 8, 2, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def capture(dev, screen):
    with halted(dev):
        try:
            report = dev.control(DISPLAYS, COOKIE, 16)
        except OSError as error:
            if str(error) not in ("LIBUSB_ERROR_PIPE", "USB stall"):
                raise
            # Earlier monitors report only the 400x240 and 320x240 pages.
            report = dev.control(DISPLAYS, COOKIE, 8) + struct.pack("<II", 0, 400)
        top, bottom, right, top_width = struct.unpack("<4I", report)
        if screen == 2 and not right:
            raise OSError("No active right-eye framebuffer")
        address = (top, bottom, right)[screen]
        width = (top_width, 320, 400)[screen]
        if screen == 0 and width not in (400, 800):
            raise OSError("Invalid top-screen width")
        length = width * 240 * 2
        try:
            check_region(address, length)
        except ValueError as error:
            raise OSError("No active RGB565 framebuffer") from error
        pixels = fetch(dev, READ, address, length)
    return rgb_png(pixels, width)


def number(value):
    return int(value, 0)


def debug_actions(actions, interactive=False):
    p = actions.add_parser(
        "ls", help="List the console SD using transfer.3dox (replaces the app)"
    )
    p.add_argument("remote", nargs="?", default="/")
    for action in ("push", "pull"):
        p = actions.add_parser(
            action, help="Transfer via the console SD helper (replaces the app)"
        )
        if action == "push":
            p.add_argument("local", type=Path)
        p.add_argument("remote")
        if action == "pull":
            p.add_argument("local", type=Path)
        p.add_argument(
            "--force", action="store_true", help="Replace an existing destination file"
        )
    for name in ("pause", "resume", "reset"):
        actions.add_parser(
            name,
            help={
                "pause": "Stop the app and mute audio",
                "resume": "Resume a paused app",
                "reset": "Abandon the app and return to USB Ready",
            }[name],
        )
    p = actions.add_parser(
        "reload", help="Validate, reset and start a new USB debug session"
    )
    p.add_argument("image", type=Path)
    if not interactive:
        p = actions.add_parser("logs", help="Show the last 4096 bytes of debug output")
        p.add_argument("-f", "--follow", action="store_true")
        p = actions.add_parser(
            "console",
            help="Attach to the live USB console, optionally loading an image",
        )
        p.add_argument("image", nargs="?", type=Path)
        p = actions.add_parser(
            "command", help="Send one line to the running application"
        )
        p.add_argument("line")
        p.add_argument(
            "--wait",
            type=float,
            default=1.0,
            help="Wait for the next application poll or launch, zero to only enqueue",
        )
    p = actions.add_parser("regs", help="Show ARM11 registers at a pause or exception")
    p.add_argument("--elf", type=Path)
    p = actions.add_parser("read", help="Read application memory or VRAM")
    p.add_argument("address", type=number)
    p.add_argument("length", type=number)
    p.add_argument("-o", "--output", type=Path)
    p = actions.add_parser("write", help="Write bytes and verify by readback")
    p.add_argument("address", type=number)
    source = p.add_mutually_exclusive_group(required=True)
    source.add_argument("--hex", dest="hex_bytes")
    source.add_argument("--file", type=Path)
    p = actions.add_parser("screen", help="Capture a debug screen to PNG")
    p.add_argument("screen", choices=["top", "bottom", "right"])
    p.add_argument("output", type=Path)


def debug_command(dev, args):
    if args.action in ("push", "pull", "ls"):
        import transfer

        transfer.command(dev, args)
    elif args.action == "console":
        DebugConsole(dev).run(args.image)
    elif args.action == "command":
        before = session(dev)
        replaced = send_line(dev, args.line, args.wait)
        if args.wait > 0:
            after = session(dev)
            cursor = None if replaced or after[3:] != before[3:] else before[2]
            _, data = read_log(dev, after[2], cursor)
            sys.stdout.buffer.write(data)
    elif args.action == "reset":
        print(describe(reset(dev)))
    elif args.action in ("pause", "resume"):
        print(describe(change_pause(dev, args.action == "pause")))
    elif args.action == "reload":
        print(describe(reload_app(dev, read_file(args.image))))
    elif args.action == "read":
        data = read_memory(dev, args.address, args.length)
        if args.output:
            args.output.write_bytes(data)
        else:
            for i in range(0, len(data), 16):
                print(f"{args.address + i:08x}  {data[i : i + 16].hex(' ')}")
    elif args.action == "write":
        data = read_file(args.file) if args.file else bytes.fromhex(args.hex_bytes)
        write_memory(dev, args.address, data)
        print(f"Verified {len(data)} bytes at {args.address:#x}")
    elif args.action == "regs":
        show_regs(dev, args.elf)
    elif args.action == "screen":
        args.output.write_bytes(
            capture(dev, ("top", "bottom", "right").index(args.screen))
        )
    elif args.action == "logs":
        cursor = None
        while True:
            cursor, data = logs(dev, cursor)
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
            if not args.follow:
                return
            time.sleep(0.1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    p = actions.add_parser("pack", help="Wrap a flat fixed-address ARM binary")
    p.add_argument("binary", type=Path)
    p.add_argument(
        "--menu",
        action="store_true",
        help="Raw menu linked at 0x20000000 (ELF mode infers the address)",
    )
    p.add_argument("output", type=Path)
    p.add_argument(
        "--icon",
        type=Path,
        help="24x24 text bitmap (defaults to OUTPUT with a .icon suffix)",
    )
    p.add_argument(
        "--bss-from-elf",
        type=Path,
        help="Read .bss from the corresponding linked ARM ELF",
    )
    p.add_argument(
        "--bss-offset",
        type=lambda n: int(n, 0),
        help="Byte offset from the load address",
    )
    p.add_argument(
        "--bss-size",
        type=lambda n: int(n, 0),
        help="BSS bytes, immediately after the payload unless offset is supplied",
    )
    actions.add_parser(
        "info", help="Verify an image and show its file and memory layout"
    ).add_argument("image", type=Path)
    actions.add_parser("status", help="Query the USB loader")
    actions.add_parser("run", help="Launch an already verified image")
    p = actions.add_parser("send", help="Upload, verify and launch")
    p.add_argument("image", type=Path)
    p.add_argument("--no-run", action="store_true")
    debug_actions(actions)
    args = parser.parse_args()
    if args.action == "pack":
        if args.binary.resolve() == args.output.resolve():
            raise ValueError("Input and output must differ")
        base = MENU if args.menu else BASE
        offset, length = args.bss_offset, args.bss_size
        if args.bss_from_elf:
            if offset is not None or length is not None:
                parser.error("Choose the ELF or explicit BSS parameters")
            if args.bss_from_elf.resolve() == args.output.resolve():
                raise ValueError("Output would overwrite the linked ELF")
            base, offset, length = elf_layout(args.bss_from_elf)
            if args.menu and base != MENU:
                raise ValueError("The linked ELF is not a menu")
        icon = args.icon or args.output.with_suffix(".icon")
        if icon.resolve() == args.output.resolve():
            raise ValueError("Output would overwrite the icon")
        data = pack(
            read_file(args.binary),
            bss_size=length or 0,
            bss_offset=offset,
            base=base,
            icon=read_icon(icon) if args.icon or icon.is_file() else None,
        )
        args.output.write_bytes(data)
        print(f"{args.output}  {len(data)} bytes")
        return
    if args.action in ("info", "send"):
        data = read_file(args.image)
        size, crc = check(data)
        base = image_base(data)
        print(f"{args.image}  3DOX v{VERSION}  {len(data)} bytes")
        print(f"Header {HEADER_SIZE} bytes  Payload offset {HEADER_SIZE:#x}")
        print(f"Payload {size} bytes at {base:#x}  CRC32 {crc:08x}")
        _, _, offset, length = parse_header(data)
        print(f"BSS {length} bytes at {base + offset:#x}" if length else "BSS 0 bytes")
        if data[40:44] == ICON_MAGIC:
            print("Icon 24x24, ARGB1555")
        if args.action == "info":
            return
    with Transport() as dev:
        if args.action == "send":
            state = upload(dev, data, not args.no_run)
            print(describe(state))
            if not args.no_run:
                print("Launch acknowledged")
        elif args.action == "status":
            print(describe(dev.status()))
        elif args.action == "run":
            if dev.status()[0] != 3:
                raise OSError("No verified image to launch")
            dev.request(EXECUTE)
            print("Launch acknowledged")
        else:
            debug_command(dev, args)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(130)
    except (OSError, ValueError) as error:
        sys.exit(f"3dos: {error}")

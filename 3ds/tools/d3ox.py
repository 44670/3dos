#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack a fixed-address ARM11 image or send it to a 3DOS DSpico loader."""

import argparse
import csv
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
from collections import Counter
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
VERSION = 4
HEADER_SIZE = 64 * 1024
RESOURCES = struct.Struct("<4sIII")
RESOURCE = struct.Struct("<32sIIII")
MAX_RESOURCES = 1024
ICON_MAGIC = b"D3I1"
ICON_SIDE = 24
ICON_BYTES = 2 * ICON_SIDE**2
PREFIX = struct.Struct("<4sHH7I")
TARGET = 0x100
EM_ARM = 40
PLATFORM_3DS = 0x03D5
TABLE = 0x30
SEGMENT = struct.Struct("<5I")
MAX_SEGMENTS = 8
R, RX, RW = 4, 5, 6  # ELF PF_R, PF_R | PF_X, PF_R | PF_W
NOINIT = RW | 0x00100000  # 3DOX reservation in the ELF OS-specific flag range
REPORT = struct.Struct("<4s6I")
VID, PID = 0xCAFE, 0x3D05
LIBUSB_ERROR_IO, LIBUSB_ERROR_NO_DEVICE = -1, -4
LIBUSB_ERROR_TIMEOUT, LIBUSB_ERROR_INTERRUPTED = -7, -10
LIBUSB_ERROR_PIPE = -9
STATUS, BEGIN, EXECUTE = 0x50, 0x51, 0x52
DEBUG_EXECUTE, PAUSE, RESUME, RESET = 0x53, 0x54, 0x55, 0x56
LOG, READ, WRITE, REGS, DISPLAYS = 0x57, 0x58, 0x59, 0x5A, 0x5B
CONSOLE_INFO, CONSOLE_LINE, PATCH_RO, BARRIER = 0x5C, 0x5D, 0x5E, 0x5F
PROFILE, STALL_PROFILE = 0x60, 0x61
CONSOLE_REPORT = struct.Struct("<4sHHIIII")
PROFILE_REPORT = struct.Struct("<4s9I")
PROFILE_ROW = struct.Struct("<8I")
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


class Segment(NamedTuple):
    offset: int
    address: int
    file_size: int
    memory_size: int
    flags: int

    def contents(self, data):
        return data[self.offset : self.offset + self.file_size]


class Header(NamedTuple):
    base: int
    size: int
    crc: int
    segments: tuple[Segment, ...]

    @property
    def memory_end(self):
        last = self.segments[-1]
        return last.address + last.memory_size


def descriptor_crc(data):
    return zlib.crc32(data[40:BLOCK], zlib.crc32(data[:36]))


def validate_segments(header):
    base, size, _, segments = header
    if base not in SLOTS or not 4 <= size <= SLOTS[base]:
        raise ValueError("Invalid 3DOX address or payload length")
    if not 1 <= len(segments) <= MAX_SEGMENTS:
        raise ValueError("Invalid 3DOX segment count")
    first = segments[0]
    if first.address != base or first.flags != RX or first.file_size < 4:
        raise ValueError("Entry must start the executable segment")
    cursor = HEADER_SIZE
    end = base
    for seg in segments:
        if (
            seg.flags not in (RX, R, RW, NOINIT)
            or seg.address < end
            or seg.memory_size <= 0
            or seg.address + seg.memory_size > base + SLOTS[base]
            or not 0 <= seg.file_size <= seg.memory_size
            or (seg.flags in (R, RX) and seg.memory_size != seg.file_size)
            or (seg.flags == NOINIT and seg.file_size != 0)
        ):
            raise ValueError("Invalid 3DOX segment bounds or flags")
        if seg.file_size:
            if seg.offset != (cursor + BLOCK - 1) & -BLOCK:
                raise ValueError("Invalid 3DOX segment file offset")
            cursor = seg.offset + seg.file_size
        elif seg.offset:
            raise ValueError("A zero-fill segment has no file offset")
        end = seg.address + seg.memory_size
    if cursor != HEADER_SIZE + size:
        raise ValueError("Segments do not cover the 3DOX file")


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


def pack_segments(base, parts, icon=None):
    """Parts are (load address, initial bytes, memory size, ELF flags)."""
    body = bytearray()
    segments = []
    for address, data, memory_size, flags in parts:
        offset = 0
        if data:
            body.extend(bytes(-len(body) % BLOCK))
            offset = HEADER_SIZE + len(body)
            body.extend(data)
        segments.append(Segment(offset, address, len(data), memory_size, flags))
    crc = zlib.crc32(body)
    validate_segments(Header(base, len(body), crc, tuple(segments)))
    header = bytearray(HEADER_SIZE)
    PREFIX.pack_into(
        header,
        0,
        b"3DOX",
        VERSION,
        HEADER_SIZE // BLOCK,
        base,
        base,
        len(body),
        int(base == MENU),
        crc,
        len(segments),
        SEGMENT.size,
    )
    for i, seg in enumerate(segments):
        SEGMENT.pack_into(header, TABLE + i * SEGMENT.size, *seg)
    struct.pack_into("<II", header, TARGET, EM_ARM, PLATFORM_3DS)
    if icon is not None:
        if len(icon) != ICON_BYTES:
            raise ValueError("Invalid 3DOX icon")
        struct.pack_into("<4sI", header, 40, ICON_MAGIC, zlib.crc32(icon))
        header[BLOCK : BLOCK + ICON_BYTES] = icon
    struct.pack_into("<I", header, 36, descriptor_crc(header))
    return bytes(header + body)


def pack(body, *, bss_size=0, bss_offset=None, base=BASE, icon=None):
    """Pack a raw executable with an optional, exact zero-fill range."""
    if body[:4] in (b"\x7fELF", b"3DOX", b"FIRM"):
        raise ValueError("Input must be a flat ARM11 binary")
    parts = [(base, body, len(body), RX)]
    if bss_size:
        offset = len(body) if bss_offset is None else bss_offset
        parts.append((base + offset, b"", bss_size, RW))
    elif bss_offset:
        raise ValueError("Empty BSS must have zero offset")
    return pack_segments(base, parts, icon)


def parse_header(data):
    if len(data) < HEADER_SIZE:
        raise ValueError("Truncated 3DOX header")
    magic, ver, hdr, base, entry, size, role, crc, count, stride = PREFIX.unpack_from(
        data
    )
    if (
        (magic, ver, hdr) != (b"3DOX", VERSION, HEADER_SIZE // BLOCK)
        or entry != base
        or role != int(base == MENU)
        or not 1 <= count <= MAX_SEGMENTS
        or stride != SEGMENT.size
    ):
        raise ValueError("Unsupported 3DOX format or address")
    if struct.unpack_from("<II", data, TARGET) != (EM_ARM, PLATFORM_3DS):
        raise ValueError("Unsupported architecture or platform")
    if (
        descriptor_crc(data) != struct.unpack_from("<I", data, 36)[0]
        or any(data[TABLE + count * stride : TARGET])
        or any(data[TARGET + 8 : BLOCK])
    ):
        raise ValueError("Invalid reserved bytes or descriptor CRC")
    if data[40:44] == ICON_MAGIC:
        icon = data[BLOCK : BLOCK + ICON_BYTES]
        if zlib.crc32(icon) != struct.unpack_from("<I", data, 44)[0]:
            raise ValueError("Invalid 3DOX icon CRC")
    elif any(data[40:48]):
        raise ValueError("Invalid 3DOX icon descriptor")
    if size + HEADER_SIZE > len(data):
        raise ValueError("Invalid 3DOX payload length")
    segments = tuple(
        Segment(*SEGMENT.unpack_from(data, TABLE + i * stride)) for i in range(count)
    )
    header = Header(base, size, crc, segments)
    validate_segments(header)
    return header


def resources(data):
    """List the ResourceFS behind the payload as {name: (offset, size)}."""
    start = HEADER_SIZE + parse_header(data).size
    start += -start % BLOCK
    if start >= len(data):
        return {}
    magic, count, crc, reserved = RESOURCES.unpack_from(data, start)
    entries = data[start + RESOURCES.size :][: count * RESOURCE.size]
    if magic != b"D3RS" or reserved or zlib.crc32(entries) != crc:
        raise ValueError("Invalid ResourceFS directory")
    found = {}
    for name, offset, size, crc, _ in RESOURCE.iter_unpack(entries):
        if offset + size > len(data) or zlib.crc32(data[offset : offset + size]) != crc:
            raise ValueError("Invalid ResourceFS entry")
        found[name.rstrip(b"\0").decode()] = (offset, size)
    return found


def add_resources(data, files):
    """Append (name, bytes) pairs. Every file starts at a sector of its own."""
    if resources(data):
        raise ValueError("The 3DOX already has a ResourceFS")
    names = [name.encode() for name, _ in files]
    if len(set(names)) != len(names) or len(names) > MAX_RESOURCES:
        raise ValueError("Resource names must be unique")
    out = bytearray(data[: HEADER_SIZE + parse_header(data).size])
    out.extend(bytes(-len(out) % BLOCK))
    offset = len(out) + RESOURCES.size + len(files) * RESOURCE.size
    entries, body = bytearray(), bytearray()
    for name, (_, blob) in zip(names, files):
        if not name or len(name) > 31 or b"/" in name:
            raise ValueError(f"Invalid resource name {name!r}")
        body.extend(bytes(-(offset + len(body)) % BLOCK))
        entries.extend(
            RESOURCE.pack(name, offset + len(body), len(blob), zlib.crc32(blob), 0)
        )
        body.extend(blob)
    out.extend(RESOURCES.pack(b"D3RS", len(files), zlib.crc32(entries), 0))
    return bytes(out + entries + body)


def read_resources(args):
    files = []
    for arg in args:
        name, _, path = arg.partition("=")
        files.append((name, read_file(Path(path or name))))
    return files


def image_base(data):
    return parse_header(data).base


def check(data):
    header = parse_header(data)
    cursor = HEADER_SIZE
    for seg in header.segments:
        if seg.file_size:
            if any(data[cursor : seg.offset]):
                raise ValueError("Nonzero segment padding")
            cursor = seg.offset + seg.file_size
    if (
        zlib.crc32(memoryview(data)[HEADER_SIZE : HEADER_SIZE + header.size])
        != header.crc
    ):
        raise ValueError("3DOX payload CRC mismatch")
    return header.size, header.crc


def elf_layout(path, binary=None):
    """Map PT_LOAD bytes at their VMAs and distinguish BSS from reservations."""
    data = path.read_bytes()
    if (
        len(data) < 52
        or data[:7] != b"\x7fELF\x01\x01\x01"
        or struct.unpack_from("<HH", data, 16) != (2, EM_ARM)
    ):
        raise ValueError("Expected a little-endian ARM ELF32 executable")
    entry, phoff, shoff = struct.unpack_from("<III", data, 24)
    phsize, phnum, shsize, shnum, strings = struct.unpack_from("<5H", data, 42)
    if (
        entry not in SLOTS
        or phsize != 32
        or not phnum
        or phoff + phnum * phsize > len(data)
        or shsize != 40
        or not 0 < strings < shnum
        or shoff + shnum * shsize > len(data)
    ):
        raise ValueError("Bad ELF entry point or tables")
    parts = []
    binary_end = 0
    for i in range(phnum):
        kind, pos, address, load, size, mem, flags, _ = struct.unpack_from(
            "<8I", data, phoff + i * phsize
        )
        if kind != 1 or not size:
            continue
        if pos + size > len(data) or size > mem:
            raise ValueError("Invalid ELF load segment")
        initial = data[pos : pos + size]
        # objcopy uses the physical load address. The v4 loader uses the
        # linked virtual address, with no initializer copy in startup.
        start = load - entry
        if binary is not None and (
            start < 0 or binary[start : start + size] != initial
        ):
            raise ValueError("Flat binary does not match ELF")
        binary_end = max(binary_end, start + size)
        parts.append((address, initial, size, flags))
    if binary is not None and len(binary) != binary_end:
        raise ValueError("Flat binary length does not match ELF")
    names, size = struct.unpack_from("<II", data, shoff + strings * shsize + 16)
    if names + size > len(data):
        raise ValueError("Truncated ELF section names")
    labels = data[names : names + size]
    for i in range(shnum):
        label, kind, flags, address, _, size = struct.unpack_from(
            "<6I", data, shoff + i * shsize
        )
        if not size:
            continue
        name = labels[label : label + 8]
        if name.startswith((b".bss\0", b".bss.")):
            mode = RW
        elif name.startswith((b".noinit\0", b".noinit.")):
            mode = NOINIT
        else:
            continue
        if kind != 8 or flags & 3 != 3:
            raise ValueError("Expected writable, allocated NOBITS for BSS or NOINIT")
        parts.append((address, b"", size, mode))
    parts.sort(key=lambda p: p[0])
    return entry, parts


def read_file(path):
    if path.stat().st_size > LIMIT + HEADER_SIZE:
        raise ValueError("File is too large")
    return path.read_bytes()


class USBLinkError(OSError):
    """The USB link may recover after re-enumeration."""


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
    return USBLinkError(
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
        if rc in (
            LIBUSB_ERROR_IO,
            LIBUSB_ERROR_NO_DEVICE,
            LIBUSB_ERROR_TIMEOUT,
            LIBUSB_ERROR_INTERRUPTED,
        ):
            raise USBLinkError(self.lib.libusb_error_name(rc).decode())
        if rc < 0:
            raise OSError(self.lib.libusb_error_name(rc).decode())
        return rc

    def __enter__(self):
        self._open()
        return self

    def _open(self):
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
        except BaseException:
            self.close()
            raise

    def __exit__(self, *exc):
        self.close()

    def close(self):
        if not self.ctx:
            return
        if self.claimed:
            self.lib.libusb_release_interface(self.handle, 0)
            self.claimed = False
        if self.handle:
            self.lib.libusb_close(self.handle)
            self.handle = None
        self.lib.libusb_exit(self.ctx)
        self.ctx = ct.c_void_p()

    def reopen(self):
        self.close()
        self._open()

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
            error = USBLinkError if inbound and op in (STATUS, LOG) else OSError
            raise error(f"Short control transfer ({got}/{n})")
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


def debug_capable(image):
    first = parse_header(image).segments[0]
    return (
        first.file_size >= 40
        and image[HEADER_SIZE + 32 : HEADER_SIZE + 40] == DEBUG_HEADER
    )


def upload(dev, data, run=True, *, debug=False):
    size, crc = check(data)
    if debug and not debug_capable(data):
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
    # A ResourceFS stays on the card, too.
    data = data[: HEADER_SIZE + size]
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
    if not debug_capable(image):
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
def halted(dev, *, resume_on_error=True):
    """Preserve an explicit pause while taking a consistent snapshot."""
    resume = session(dev)[0] == RUNNING
    if resume:
        change_pause(dev, True)
    try:
        yield
    except BaseException:
        resume = resume and resume_on_error
        raise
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


def write_memory(dev, address, data, *, unlock_ro=False):
    check_region(address, len(data))
    # Never restart code after an interrupted or unverifiable patch.
    with halted(dev, resume_on_error=not unlock_ro):
        if unlock_ro:
            try:
                start, end = struct.unpack("<II", dev.control(PATCH_RO, COOKIE, 8))
            except OSError as error:
                if str(error) not in ("LIBUSB_ERROR_PIPE", "USB stall"):
                    raise
                raise OSError(
                    "Read-only patches require an updated 3dos.firm and SDK image"
                ) from error
            if not start <= address < address + len(data) <= end:
                raise ValueError(
                    f"--unlock-ro requires active code or constants in [{start:#x}, {end:#x})"
                )
        pos = 0
        while pos < len(data):
            target = address + pos
            limit = min(64, 4096 - (target & 4095)) if unlock_ro else 64
            block = data[pos : pos + limit]
            dev.control(PATCH_RO if unlock_ro else WRITE, target, payload=block)
            if dev.control(READ, target, len(block)) != block:
                raise OSError(f"Readback failed at {target:#x}")
            pos += len(block)


def logs(dev, cursor=None):
    return read_log(dev, session(dev)[2], cursor)


def read_log(dev, end, cursor=None):
    if cursor is None or (end < cursor and (end - cursor) & 0xFFFFFFFF > LOG_SIZE):
        cursor = max(0, end - LOG_SIZE)
    count = min((end - cursor) & 0xFFFFFFFF, LOG_SIZE)
    return end, fetch(dev, LOG, (end - count) & 0xFFFFFFFF, count)


def read_session_log(dev, expected, cursor, reconnect=0):
    """Read from a known image. Only retry status and log reads."""
    if not math.isfinite(reconnect) or reconnect < 0:
        raise ValueError("The reconnect interval must be finite and nonnegative")
    deadline = None
    while True:
        try:
            if deadline is not None:
                dev.reopen()
            state = dev.status()
            if state[0] < RUNNING or state[3:] != expected:
                raise OSError("The USB debug image changed")
            if cursor is not None and (state[2] - cursor) & 0xFFFFFFFF > LOG_SIZE:
                raise OSError("USB debug log overflow or cursor reset")
            # A failed multi-packet read leaves the caller's cursor untouched.
            _, data = read_log(dev, state[2], cursor)
        except USBLinkError as error:
            if not reconnect:
                raise
            if deadline is None:
                deadline = time.monotonic() + reconnect
                print(
                    f"USB read interrupted ({error}). Waiting for cafe:3d05.",
                    file=sys.stderr,
                    flush=True,
                )
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"USB log reconnect timed out ({error})") from error
            time.sleep(min(0.25, remaining))
            continue
        if deadline is not None:
            print(
                "USB debug image verified. Continuing the log.",
                file=sys.stderr,
                flush=True,
            )
        return state, data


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
                ":status  :pause  :resume  :regs [--elf FILE]  :barrier  :screen top|bottom|right FILE\n"
                ":profile [--stall] [--elf FILE] [-o FILE.csv]\n"
                ":read ADDRESS LENGTH  :write ADDRESS --hex BYTES [--unlock-ro]  :reset\n"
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


def addr2line():
    return (
        Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM"))
        / "bin/arm-none-eabi-addr2line"
    )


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
        proc = subprocess.run(
            [addr2line(), "-afe", elf, hex(pc), hex(lr & ~1)], check=False
        )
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


class BarrierSample(NamedTuple):
    time_us: int
    mask: int
    latch: int
    pins: int


class BarrierReport(NamedTuple):
    state: str
    pwm: int
    enabled: bool
    samples: tuple[BarrierSample, ...]


def barrier_report(dev):
    data = dev.control(BARRIER, COOKIE, 64)
    state, pwm, enabled, count = struct.unpack_from("<4I", data)
    states = ("off", "arming", "failed", "suspended", "active")
    if state >= len(states) or count > 4 or enabled > 1:
        raise OSError("Invalid barrier report")
    samples = tuple(
        BarrierSample(*struct.unpack_from("<IIHH", data, 16 + i * 12))
        for i in range(count)
    )
    return BarrierReport(states[state], pwm, bool(enabled), samples)


def capture_barrier(dev):
    """Leave the game running. A debugger pause disables the expander."""
    session(dev)
    dev.request(BARRIER)
    deadline = time.monotonic() + 0.5
    while True:
        report = barrier_report(dev)
        if report.state != "active" or len(report.samples) == 4:
            return report
        if time.monotonic() >= deadline:
            raise OSError("No complete barrier trace from PPI 30")
        time.sleep(0.01)


def show_barrier(dev):
    report = capture_barrier(dev)
    print(
        f"Barrier {report.state}  PWM {report.pwm:#x}  GPIO3.11 {int(report.enabled)}"
    )
    previous = None
    for time_us, mask, latch, pins in report.samples:
        delta = "-" if previous is None else str((time_us - previous) & 0xFFFFFFFF)
        print(
            f"{time_us:10d} us  delta {delta:>5}  mask {mask:04x}  latch {latch:04x}  pins {pins:04x}"
        )
        previous = time_us


class ProfileInfo(NamedTuple):
    generation: int
    serial: int
    count: int
    period_us: int
    stall_us: int
    max_tick_us: int
    max_input_us: int
    stalls: int
    exit_requested: int


class ProfileSample(NamedTuple):
    time_us: int
    pc: int
    lr: int
    sp: int
    thread: int
    input_age_us: int | None
    yield_age_us: int | None
    net_poll_age_us: int | None


def profile_info(dev, op):
    data = dev.control(op, COOKIE, PROFILE_REPORT.size)
    if len(data) != PROFILE_REPORT.size or data[:4] != b"D3P1":
        raise OSError("Unknown USB profile format")
    info = ProfileInfo(*PROFILE_REPORT.unpack(data)[1:])
    if (
        info.count > 128
        or not info.period_us
        or not info.stall_us
        or info.exit_requested > 1
    ):
        raise OSError("Invalid USB profile report")
    return info


def read_profile(dev, *, stall=False):
    """Read an immutable bank without stopping the application or its timer."""
    session(dev)
    op = STALL_PROFILE if stall else PROFILE
    try:
        if not stall:
            dev.request(PROFILE)
        info = profile_info(dev, op)
    except USBLinkError:
        raise
    except OSError as error:
        raise OSError(
            f"{error}. Profiling requires an updated FIRM, D3_DEBUG=1 and an available debug timer"
        ) from error
    rows = []
    for start in range(0, info.count, 2):
        size = min(2, info.count - start) * PROFILE_ROW.size
        data = dev.control(op, start, size)
        if len(data) != size:
            raise OSError("Short USB profile packet")
        for *fields, a, b, c in PROFILE_ROW.iter_unpack(data):
            ages = (None if n == 0xFFFFFFFF else n for n in (a, b, c))
            rows.append(ProfileSample(*fields, *ages))
    # A new stall or a handoff can replace the snapshot between packets.
    # Session maxima may advance without invalidating the recorded rows.
    if profile_info(dev, op)[:3] != info[:3]:
        raise OSError("Profile changed while reading. Capture it again.")
    return info, rows


def profile_symbols(elf, rows):
    if not elf or not rows:
        return {}
    addresses = sorted({r.pc & ~1 for r in rows})
    proc = subprocess.run(
        [addr2line(), "-Cfe", elf],
        check=False,
        input="".join(f"{pc:#x}\n" for pc in addresses),
        text=True,
        stdout=subprocess.PIPE,
    )
    lines = proc.stdout.splitlines()
    if proc.returncode or len(lines) != 2 * len(addresses):
        raise OSError("Could not resolve profile addresses")
    return dict(zip(addresses, zip(lines[::2], lines[1::2])))


def show_profile(dev, args):
    if args.elf and args.output and args.elf.resolve() == args.output.resolve():
        raise ValueError("Output would overwrite the linked ELF")
    info, rows = read_profile(dev, stall=args.stall)
    kind = "Stall" if args.stall else "Live"
    print(f"{kind} #{info.serial}  {info.count} samples  period {info.period_us} us")
    print(
        f"Session peaks  input gap {info.max_input_us} us  tick gap {info.max_tick_us} us  "
        f"stalls {info.stalls} (>= {info.stall_us} us)"
    )
    if info.exit_requested:
        print("Foreground exit requested")
    symbols = profile_symbols(args.elf, rows)
    if args.output:
        # Even an empty capture replaces a previous trace with a fresh header.
        with args.output.open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream)
            writer.writerow((*ProfileSample._fields, "function", "source"))
            for row in rows:
                location = symbols.get(row.pc & ~1, ("", ""))
                registers = (hex(row.pc), hex(row.lr), hex(row.sp))
                writer.writerow((row.time_us, *registers, *row[4:], *location))
    if not rows:
        if args.stall and not info.stalls:
            print("No input stall recorded")
        else:
            print("No timer samples recorded")
        return
    last = rows[-1]
    print(
        f"Last  PC {last.pc:08x}  LR {last.lr:08x}  SP {last.sp:08x}  thread {last.thread}"
    )
    peaks = [
        max((a for a in ages if a is not None), default="-")
        for ages in zip(*(r[5:] for r in rows))
    ]
    print(f"Peak age (us)  input {peaks[0]}  yield {peaks[1]}  net poll {peaks[2]}")
    hits = Counter()
    for row in rows:
        name, _ = symbols.get(row.pc & ~1, ("??", ""))
        hits[name if name != "??" else f"{row.pc:#010x}"] += 1
    for name, n in hits.most_common(10):
        label = name if len(name) <= 110 else name[:107] + "..."
        print(f"{n:4d}  {n / len(rows):6.1%}  {label}")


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
        p.add_argument(
            "--reconnect",
            type=float,
            metavar="SECONDS",
            default=0,
            help="Retry interrupted log reads for this long, requiring the same image and a continuous log",
        )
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
    actions.add_parser(
        "barrier", help="Sample four New 3DS barrier phases without pausing"
    )
    p = actions.add_parser(
        "profile", help="Inspect core 0 samples from a USB debug build"
    )
    p.add_argument("--stall", action="store_true", help="Read the last input stall")
    p.add_argument(
        "--elf", type=Path, help="Resolve PCs with the matching application ELF"
    )
    p.add_argument(
        "-o", "--output", type=Path, help="Save chronological samples as CSV"
    )
    p = actions.add_parser("regs", help="Show ARM11 registers at a pause or exception")
    p.add_argument("--elf", type=Path)
    p = actions.add_parser("read", help="Read application memory or VRAM")
    p.add_argument("address", type=number)
    p.add_argument("length", type=number)
    p.add_argument("-o", "--output", type=Path)
    p = actions.add_parser("write", help="Write bytes and verify by readback")
    p.add_argument("address", type=number)
    p.add_argument(
        "--unlock-ro",
        action="store_true",
        help="Patch only the active image's code or constants for this write. Errors keep the app paused.",
    )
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
        write_memory(dev, args.address, data, unlock_ro=args.unlock_ro)
        print(f"Verified {len(data)} bytes at {args.address:#x}")
    elif args.action == "barrier":
        show_barrier(dev)
    elif args.action == "profile":
        show_profile(dev, args)
    elif args.action == "regs":
        show_regs(dev, args.elf)
    elif args.action == "screen":
        args.output.write_bytes(
            capture(dev, ("top", "bottom", "right").index(args.screen))
        )
    elif args.action == "logs":
        cursor = None
        expected = session(dev)[3:] if args.reconnect else None
        while True:
            if expected is None:
                cursor, data = logs(dev, cursor)
            else:
                state, data = read_session_log(dev, expected, cursor, args.reconnect)
                cursor = state[2]
            if data:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
            if not args.follow:
                return
            time.sleep(0.1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    p = actions.add_parser(
        "bundle",
        help="Add a ResourceFS to a finished 3DOX, for example other 3DOX files",
    )
    p.add_argument("image", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("resource", nargs="+", metavar="NAME=FILE")
    p = actions.add_parser("pack", help="Wrap a flat fixed-address ARM binary")
    p.add_argument(
        "--resource",
        action="append",
        metavar="NAME=FILE",
        help="Add a file to the ResourceFS behind the program",
    )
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
        help="Read segment addresses, flags and .bss from the matching ARM ELF",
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
    if args.action == "logs" and (
        not math.isfinite(args.reconnect) or args.reconnect < 0
    ):
        parser.error("--reconnect requires a finite nonnegative interval")
    if args.action == "bundle":
        data = add_resources(read_file(args.image), read_resources(args.resource))
        args.output.write_bytes(data)
        print(f"{args.output}  {len(data)} bytes")
        return
    if args.action == "pack":
        if args.binary.resolve() == args.output.resolve():
            raise ValueError("Input and output must differ")
        icon = args.icon or args.output.with_suffix(".icon")
        if icon.resolve() == args.output.resolve():
            raise ValueError("Output would overwrite the icon")
        bitmap = read_icon(icon) if args.icon or icon.is_file() else None
        if args.bss_from_elf:
            if args.bss_offset is not None or args.bss_size is not None:
                parser.error("Choose the ELF or explicit BSS parameters")
            if args.bss_from_elf.resolve() == args.output.resolve():
                raise ValueError("Output would overwrite the linked ELF")
            base, parts = elf_layout(args.bss_from_elf, read_file(args.binary))
            if args.menu and base != MENU:
                raise ValueError("The linked ELF is not a menu")
            data = pack_segments(base, parts, bitmap)
        else:
            data = pack(
                read_file(args.binary),
                bss_size=args.bss_size or 0,
                bss_offset=args.bss_offset,
                base=MENU if args.menu else BASE,
                icon=bitmap,
            )
        if args.resource:
            data = add_resources(data, read_resources(args.resource))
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
        print(f"EM_ARM ({EM_ARM})  Platform 3DS ({PLATFORM_3DS:#06x})")
        header = parse_header(data)
        print(
            f"Static RAM [{base:#010x}, {header.memory_end:#010x})  {header.memory_end - base} bytes"
        )
        for seg in header.segments:
            flags = {R: "R", RX: "RX", RW: "RW", NOINIT: "NOINIT"}[seg.flags]
            if not seg.file_size and seg.flags == RW:
                flags = "BSS"
            print(
                f"{flags:6s}  file {seg.offset:#010x} + {seg.file_size:#x}  RAM {seg.address:#010x} + {seg.memory_size:#x}"
            )
        if data[40:44] == ICON_MAGIC:
            print("Icon 24x24, ARGB1555")
        for name, (offset, size) in resources(data).items():
            print(f"RESFS   file {offset:#010x} + {size:#x}  {name}")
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

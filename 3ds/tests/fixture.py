# SPDX-License-Identifier: GPL-3.0-only
"""Run the packaged ARM code, modeling only the peripherals and the USB host."""

import ctypes
import struct
from collections import deque
from pathlib import Path

import d3ox
from unicorn import UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_MODE_ARM, UC_PROT_ALL, Uc, UcError
from unicorn.arm_const import (
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_CPU_ARM_11MPCORE,
    UC_CPU_ARM_946,
)

MENU_BASE = 0x20000000
BOOT = 0x200C0000
BASE = 0x20100000
SCREEN = 0x18300000
BOTTOM = 0x18346500
BUILD = Path(__file__).resolve().parents[2] / "build"


def u32(x):
    return struct.pack("<I", x)


def word(uc, addr):
    return int.from_bytes(uc.mem_read(addr, 4), "little")


def fat_card(menu=None, *, partition=2048, fat32=True, files=None):
    """Sparse in-memory FAT16/32 with two-sector clusters and fragmented VFAT files."""
    sectors = {}
    count = 180000 if fat32 else 24000
    if partition:
        mbr = bytearray(512)
        struct.pack_into(
            "<B3xB3xII", mbr, 446, 0, 0x0C if fat32 else 6, partition, count
        )
        mbr[510:] = b"\x55\xaa"
        sectors[0] = mbr
    bpb = bytearray(512)
    bpb[:11] = b"\xeb\x58\x90MSDOS5.0"
    reserved = 32 if fat32 else 1
    fat_size = 768 if fat32 else 64
    struct.pack_into(
        "<HBHBHHBH",
        bpb,
        11,
        512,
        2,
        reserved,
        1,
        0 if fat32 else 512,
        0 if fat32 else count,
        0xF8,
        0 if fat32 else fat_size,
    )
    struct.pack_into("<II", bpb, 28, partition, count if fat32 else 0)
    if fat32:
        struct.pack_into("<IHHIHH", bpb, 36, fat_size, 0, 0, 2, 1, 6)
        bpb[82:90] = b"FAT32   "
    else:
        bpb[54:62] = b"FAT16   "
    bpb[510:] = b"\x55\xaa"
    sectors[partition] = bpb
    fat = partition + reserved
    root = fat + fat_size
    data = root if fat32 else root + 32

    def allocate(cluster, successor=None):
        width = 4 if fat32 else 2
        sector, pos = divmod(cluster * width, 512)
        page = sectors.setdefault(fat + sector, bytearray(512))
        value = successor if successor is not None else (1 << (8 * width)) - 1
        page[pos : pos + width] = value.to_bytes(width, "little")
        return data + (cluster - 2) * 2

    allocate(0, 0xFFFFFF8 if fat32 else 0xFFF8)
    allocate(1)
    allocate(2)
    subdir = allocate(3)
    entry = bytearray(512)
    struct.pack_into("<11sB14xH", entry, 0, b"3DOS       ", 0x10, 3)
    sectors[root] = entry
    items = {} if menu is None else {"menu.3dox": menu}
    items.update(files or {})
    cluster = 4

    def populate(sector, children):
        nonlocal cluster
        # Nested dictionaries model folders. Keep directory data in a single
        # cluster and fragment file bodies, including the 64 KiB header gap.
        page = bytearray(1024)
        pos = 0
        for index, (filename, contents) in enumerate(children.items()):
            folder = isinstance(contents, dict)
            stem, dot, ext = filename.upper().rpartition(".")
            if not dot:
                stem, ext = ext, ""
            suffix = f"~{index + 1}"
            alias = stem[: 8 - len(suffix)] + suffix
            short = (
                (alias.ljust(8) + ext[:3].ljust(3))
                .encode("ascii", "replace")
                .replace(b"?", b"_")
            )
            checksum = 0
            for b in short:
                checksum = (((checksum >> 1) | (checksum << 7)) + b) & 0xFF
            name = filename.encode("utf-16le")
            slots = (len(name) + 25) // 26
            assert 1 <= slots <= 3 and pos + 32 * (slots + 1) <= len(page)
            if len(name) % 26:
                name = (name + b"\0\0").ljust(26 * slots, b"\xff")
            for seq in range(slots, 0, -1):
                part = name[26 * (seq - 1) : 26 * seq]
                struct.pack_into(
                    "<B10sBBB12sH4s",
                    page,
                    pos,
                    seq | (0x40 if seq == slots else 0),
                    part[:10],
                    0x0F,
                    0,
                    checksum,
                    part[10:22],
                    0,
                    part[22:],
                )
                pos += 32
            struct.pack_into(
                "<11sB14xHI",
                page,
                pos,
                short,
                0x10 if folder else 0x20,
                cluster if folder or contents else 0,
                0 if folder else len(contents),
            )
            pos += 32
            if folder:
                child = allocate(cluster)
                cluster += 3
                populate(child, contents)
                continue
            for i in range(0, len(contents), 1024):
                start = allocate(
                    cluster, cluster + 3 if i + 1024 < len(contents) else None
                )
                for n in [0, 1]:
                    off = i + n * 512
                    sectors[start + n] = contents[off : off + 512].ljust(512, b"\0")
                cluster += 3
        sectors[sector] = page[:512]
        sectors[sector + 1] = page[512:]

    populate(subdir, items)
    return sectors


class Tmio:
    def __init__(self, sectors, sdsc=False):
        self.disk = sectors
        self.sdsc = sdsc
        self.regs = bytearray(4096)
        self.fifo = deque()
        self.cmds = []
        self.reads = []
        self.writes = []
        self.writable = True
        self.csd = 0
        self.tx = bytearray()
        self.remaining = 0
        self.programming = 0
        self.busy_polls = 0
        self.fail_write = None
        self.write_status = 0x900
        self.awaiting_status = False
        self.hang = False
        self.fail_sector = None

    def write(self, uc, off, size, val, ctx):
        assert size == 2
        if off == 0x30:
            assert self.remaining and not self.regs[0x1F] & 2
            self.tx.extend(val.to_bytes(2, "little"))
            if len(self.tx) == 512:
                self.disk[self.tx_sector] = self.tx
                self.tx = bytearray()
                self.tx_sector += 1
                self.remaining -= 1
                self.regs[28:32] = u32(1 | (1 << 25 if self.remaining else 4))
                if not self.remaining:
                    self.programming = self.busy_polls
                    self.awaiting_status = True
            return
        if off in (0x1C, 0x1E):
            addr = int.from_bytes(self.regs[off : off + 2], "little")
            val &= addr
        self.regs[off : off + 2] = val.to_bytes(2, "little")
        if off == 0xE0 and not val:
            self.fifo.clear()
            self.tx.clear()
            self.remaining = 0
            self.awaiting_status = False
            self.regs[28:32] = bytes(4)
        if off != 0:
            return
        arg = struct.unpack_from("<I", self.regs, 4)[0]
        self.cmds.append((val, arg))
        if self.hang:
            return
        assert not self.awaiting_status or val == 0x40D, "CMD13 expected after write"
        response = 0
        status = 1
        if self.disk is None or (self.sdsc and val == 0x408):
            status |= 1 << 22
        elif val == 0x408:
            response = 0x1AA
        elif val == 0x769:
            assert (arg >> 30) == (not self.sdsc)
            response = 0x80300000 if self.sdsc else 0xC0300000
        elif val == 0x403:
            response = 0x12340000
        elif val == 0x609:
            response = self.csd
        elif val == 0x40D:
            assert arg == 0x12340000
            if self.programming:
                response = 7 << 9
                self.programming -= 1
            else:
                response = self.write_status if self.awaiting_status else 0x900
                self.awaiting_status = False
        elif val in (0x1C11, 0x3C12, 0x0C18, 0x2C19):
            count = struct.unpack_from("<H", self.regs, 10)[0]
            assert 1 <= count <= 32 and (count > 1) == bool(val & 0x2000)
            assert self.regs[8:10] == (b"\0\1" if count > 1 else bytes(2))
            assert self.regs[2:4] == bytes(2)
            assert self.regs[38:40] == b"\0\x02"
            assert not self.fifo
            if self.sdsc:
                assert arg % 512 == 0
                arg //= 512
            writing = not val & 0x1000
            (self.writes if writing else self.reads).append((arg, count))
            fail = self.fail_write if writing else self.fail_sector
            if fail in range(arg, arg + count):
                status |= 1 << 17  # controller CRC error
            elif writing:
                assert self.writable and not self.csd & 0x30 and not self.remaining
                self.tx_sector = arg
                self.remaining = count
                status |= 1 << 25
            else:
                for i in range(count):
                    self.fifo.extend(
                        struct.unpack("<256H", self.disk.get(arg + i, bytes(512)))
                    )
                status |= 1 << 24
            response = 0x900
        else:
            assert val in (0x300, 0x437, 0x602, 0x507, 0x410, 0x446), hex(val)
        self.regs[12:16] = u32(response)
        self.regs[28:32] = u32(status)

    def read(self, uc, off, size, ctx):
        assert size == 2
        if off == 0x1C and self.disk is not None:
            return (
                int.from_bytes(self.regs[28:30], "little") | 0x20 | (self.writable << 7)
            )
        if off == 0x30:
            value = self.fifo.popleft()
            if len(self.fifo) % 256 == 0:
                self.regs[28:32] = u32(1 | (1 << 24 if self.fifo else 4))
            return value
        return int.from_bytes(self.regs[off : off + 2], "little")


# Captured from the independent Linux DSpico key routines for the synthetic
# progression in Console and game code 0x54455354. No console dumps are used.
SECURE_ID = "db46d279f41a99f7"
SCRAMBLER = "3175fe613993217f"
GAME = "dafe0f4dd99ebd25"
FIRST_CMD = (
    "6dd69121c871f96a",
    "c8d3b9734871cedb",
    "20d4f9074871e75a",
    "f7d2416cc871c50b",
    "92d1695e4871d6bb",
    "8bd1a152c871d24b",
    "e3d2e166c871c3cb",
    "d1d3717fc871ca2b",
)


class Pico:
    """Model the card bus, event words and full-speed endpoint transfers."""

    def __init__(self, selector=3):
        self.events = deque()
        self.fifo = deque()
        self.regs = bytearray(4096)
        self.writing = None
        self.staged_in = None
        self.response = None
        self.armed = False
        self.commands = []
        self.control = []
        self.connected = False
        self.stall = False
        self.finished = False
        self.hold_ack = False
        self.busy_reads = 0
        self.idle = False
        self.stop_on_idle = True
        self.control_data = None
        self.hang = False
        self.id = 0x800000C2
        self.id_overrides = {}
        self.probe_replies = deque()
        self.probe_retries = 0
        self.link_checks = 0
        self.selector = selector
        self.addr = 0

    def handshake(self, i, cmd, cnt):
        head = bytearray(512)
        head[12:16] = u32(0x54455354)
        head[0x13] = self.selector
        head[0x64:0x68] = u32(0x001808F8)
        commands = [
            ("9f", b""),
            ("90", u32(self.id)),
            ("00", head),
            ("3c", b""),
            (SECURE_ID, b""),
            (SECURE_ID, u32(0xFFFFFFFF)),
            (SECURE_ID, b""),
            (SECURE_ID, u32(self.id)),
            (SCRAMBLER, b""),
            (SCRAMBLER, b""),
            (GAME, b""),
            (GAME, b""),
            (FIRST_CMD[self.selector], b""),
            ("b8", u32(self.id)),
        ]
        expected, data = commands[i]
        assert cmd.hex() == expected.ljust(16, "0"), (i, cmd.hex(), expected)
        if 4 <= i < 12:
            assert cnt & 0x003F1FFF == 0x001808F8, hex(cnt)
        if i in (1, 7, 13):
            data = u32(self.id_overrides.get(i, self.id))
            if i == 1 and self.probe_replies:
                data = u32(self.probe_replies.popleft())
            if i == 1 and data in (u32(0), u32(0xFFFFFFFF)):
                self.probe_retries += 1
        return data

    def start(self, uc, cmd, val):
        i = len(self.commands) - 2 * self.probe_retries
        self.commands.append(cmd)
        if i < 14:
            return self.handshake(i, cmd, val)
        op, sub, ep, arg = cmd[:4]
        length = int.from_bytes(cmd[4:], "big")
        if op == 0xB8:
            self.link_checks += 1
            return u32(self.id)
        if op == 0xEB:
            return u32(self.events.popleft() if self.events else 0)
        if op == 0xEA:
            if ep == 0:
                return self.control_data.ljust(512, b"\0")
            assert ep == 1
            return self.host_data
        if op == 0xE9:
            assert (sub, ep, arg) == (0, 128, 0) and 0 <= length <= 64
            assert self.staged_in is None
            assert val >> 30 == 3
            self.writing = bytearray()
            self.length = length
            return None
        assert op == 0xE8, cmd.hex()
        self.control.append((sub, ep, arg, length))
        if sub == 1:
            assert self.control == [(1, 0, 0, 0)]
        elif sub == 2:
            self.events.append(0x30000080)  # SET_ADDRESS ZLP
        elif sub == 12:
            self.addr = ep
        elif sub == 4:
            self.connected = True
        elif sub == 5:
            self.connected = False
        elif sub == 13:
            assert (ep, arg, length) == (1, 2, 64)
        elif sub == 16:
            if ep == 1:
                assert length == 512 and not self.armed
                self.armed = True
            elif ep == 128:
                assert arg == 0 and len(self.staged_in) == length
                self.response = self.staged_in
                self.staged_in = None
                if length or not self.hold_ack:
                    self.events.append(0x30000080 | (length << 8))
            elif ep == 0 and length:
                assert 0 < length <= 64 and self.control_data is not None
                self.events.append(0x30000000 | (len(self.control_data) << 8))
            else:
                assert ep == 0 and length == 0
                self.events.append(0x30000000)
        elif sub == 9:
            self.stall = True
        elif sub == 10:
            self.stall = False
        elif sub == 8:
            self.armed = False
        elif sub == 0x12:
            self.finished = True
        else:
            assert sub == 0x11
        return b""

    def write(self, uc, off, size, val, ctx):
        if off == 28:
            assert size == 4 and self.writing is not None
            self.writing.extend(u32(val))
            if len(self.writing) == 512:
                assert not any(self.writing[self.length :])
                self.staged_in = bytes(self.writing[: self.length])
                self.writing = None
            return
        self.regs[off : off + size] = val.to_bytes(size, "little")
        if off != 4 or not (val & 0x80000000):
            return
        assert self.regs[:2] == b"\0\x80" and val & 0x20000000
        assert not self.fifo and self.writing is None
        cmd = bytes(self.regs[8:16])
        if (
            cmd[0] == 0xEB
            and len(self.commands) >= 14
            and self.connected
            and not self.events
            and self.stop_on_idle
        ):
            # Unicorn retries the MMIO instruction on resume. Do not consume it.
            self.idle = True
            uc.emu_stop()
            return
        data = self.start(uc, cmd, val)
        count = {0: 0, 1: 512, 7: 4}[(val >> 24) & 7]
        if data is not None:
            assert len(data) == count
            self.fifo.extend(v[0] for v in struct.iter_unpack("<I", data))
        else:
            assert count == 512

    def read(self, uc, off, size, ctx):
        if off == 4:
            if self.hang:
                self.busy_reads += 1
                return 1 << 31
            return 0x80800000 if self.fifo or self.writing is not None else 0
        if off == 28:
            return self.fifo.popleft()
        return int.from_bytes(self.regs[off : off + size], "little")


class Mcu:
    """ARM11 I2C2, including the read-to-clear MCU latch and final ACK/STOP."""

    def __init__(self):
        self.model = 0
        self.mask = 0xA5
        self.events = 0
        self.event_reads = 0
        self.raw_bytes = 0
        # A fixed calendar keeps replays independent of the host time zone.
        self.rtc = bytes.fromhex("00 00 12 01 28 12 26")
        self.rtc_index = 0
        self.slider = None
        self.writes = []
        self.nacks = 0
        self.data = 0
        self.control = 0
        self.request = []

    def press(self):
        self.events |= ~self.mask & 1

    def read(self, uc, offset, size, context):
        assert size == 1 and offset in (0, 1)
        if offset == 1:
            return 0x80 if self.model is None else self.control
        return self.data

    def write(self, uc, offset, size, value, context):
        if offset in (2, 4):
            assert size == 2 and value == (2 if offset == 2 else 5 << 8)
            return
        assert size == 1 and offset in (0, 1)
        if offset == 0:
            self.data = value
            return
        if value == 0x85:  # STOP after a NACK
            self.request.clear()
            self.control = 0
            return
        if self.nacks:
            self.nacks -= 1
            self.control = 0
            return
        if value & 0x20:
            reg = self.request[1]
            assert self.request == [0x4A, reg, 0x4B]
            if reg == 0x7F:
                index = self.raw_bytes % 19
                self.raw_bytes += 1
                self.data = self.model if index == 9 else 0
                assert value == (0xA1 if index == 18 else 0xB0)
            elif reg == 0x08:
                assert value == 0xA1 and self.slider is not None
                self.data = self.slider
            elif reg == 0x30:
                assert value == (0xA1 if self.rtc_index == 6 else 0xB0)
                self.data = self.rtc[self.rtc_index]
                self.rtc_index += 1
            else:
                assert value == 0xA1 and reg in (0x10, 0x18)
                if reg == 0x10:
                    self.event_reads += 1
                    self.data, self.events = self.events, 0
                else:
                    self.data = self.mask
            self.control = 0
        elif value == 0x81:
            assert self.request[0] == 0x4A and len(self.request) == 2
            reg = self.request[1]
            assert reg in (0x18, 0x22, 0x20)
            self.writes.append((reg, self.data))
            if reg == 0x18:
                self.mask = self.data
            if reg == 0x20:
                uc.emu_stop()
            self.control = 0x10
        else:
            assert value == (0x80 if len(self.request) == 1 else 0x82)
            if not self.request:
                self.rtc_index = 0
            self.request.append(self.data)
            self.control = 0x10
        if value & 1:
            self.request.clear()


class Console:
    def __init__(
        self, disk=None, sdsc=False, selector=3, card_power=0, firm="3dos.firm"
    ):
        self.mailbox = (ctypes.c_uint8 * (BASE - BOOT))()
        self.a9 = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.a11 = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.a9.ctl_set_cpu_model(UC_CPU_ARM_946)
        self.a11.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE)
        self.sd = Tmio(disk, sdsc)
        self.pico = Pico(selector)
        self.mcu = Mcu()
        self.stopped_on_error = False
        self.ticks = 0
        self.insert_after = None
        self.power_requests = 0
        self.parked = False
        self.pxi_requests = []
        self.irq_enable = 0
        self.irq_pending = 0
        self.ignore_pxi = False
        self.a9.mem_map(0x08000000, 0x100000)
        self.a9.mem_map(0x01FF8000, 0x8000)
        self.a9.mem_map(0x10000000, 4096)
        self.a9.mmio_map(0x10001000, 4096, self.irq_read, None, self.irq_write, None)
        self.a9.mem_map(0x10008000, 4096)
        self.a9.mem_write(0x10000020, b"\xcb\x02")  # TMIO1, card off
        self.a9.mem_write(0x1000000C, b"\x13\x01")
        self.a9.mem_write(0x10000010, bytes([card_power]))
        self.a9.mem_write(
            0x01FFE428,
            b"".join(
                u32((0x12345678 + i * 0x9E3779B9) & 0xFFFFFFFF) for i in range(1042)
            ),
        )
        self.a9.mem_write(
            0x01FFA000,
            struct.pack(
                "<8I",
                0,
                0x01FFA008,
                SCREEN,
                SCREEN,
                BOTTOM,
                SCREEN + 0x100000,
                SCREEN + 0x100000,
                BOTTOM + 0x100000,
            ),
        )
        self.a9.reg_write(UC_ARM_REG_R0, 2)
        self.a9.reg_write(UC_ARM_REG_R1, 0x01FFA000)
        self.a9.reg_write(UC_ARM_REG_R2, 0x4BEEF)
        # No AXI WRAM is mapped on either CPU. Every accidental access traps.
        self.a11.mem_map(MENU_BASE, BOOT - MENU_BASE)
        self.a11.mem_map(BASE, 0x28000000 - BASE)
        self.a11.mem_map(0x10140000, 0x2000)
        self.a11.mmio_map(0x10144000, 4096, self.mcu.read, None, self.mcu.write, None)
        self.a11.mem_map(0x10400000, 4096)
        self.a11.mem_map(0x10202000, 4096)
        for duty in (0x10202240, 0x10202A40):
            self.a11.mem_write(duty, u32(95) + u32(0x1023E))
        self.a11.mem_map(0x18000000, 0x600000)
        self.a11.mem_write(BASE, b"\xa5" * 65536)
        self.a11.mem_write(0x27FFF000, b"\xa5" * 4096)
        for uc in [self.a9, self.a11]:
            uc.mem_map_ptr(
                BOOT, len(self.mailbox), UC_PROT_ALL, ctypes.addressof(self.mailbox)
            )
        self.a11.mmio_map(0x10100000, 4096, self.sd.read, None, self.sd.write, None)
        self.a11.mmio_map(0x10163000, 4096, None, None, self.pxi, None)
        self.a11.mmio_map(0x10164000, 4096, self.pico.read, None, self.pico.write, None)
        self.a11.mmio_map(0x17E00000, 4096, self.timer, None, lambda *args: None, None)
        self.a11.hook_add(UC_HOOK_MEM_READ, self.sync, None, BOOT, BOOT + 3)
        data = (BUILD / firm).read_bytes()
        for i, uc in enumerate([self.a9, self.a11]):
            off, addr, length = struct.unpack_from("<III", data, 64 + 48 * i)
            uc.mem_write(addr, data[off : off + length])
            uc.reg_write(UC_ARM_REG_PC, struct.unpack_from("<I", data, 12 - 4 * i)[0])
        self.sync()

    def timer(self, uc, off, size, ctx):
        if off == 4 and size == 4:
            return 0  # One emulated ARM11. No secondary boot mailbox.
        assert off == 0x604 and size == 4
        if self.mailbox[56] and not self.stopped_on_error:
            # The terminal error screen now waits for POWER.
            self.stopped_on_error = True
            uc.emu_stop()
        self.ticks = (self.ticks + 500) & 0xFFFFFFFF
        return self.ticks ^ 0xFFFFFFFF

    def irq_read(self, uc, off, size, ctx):
        assert off == 4 and size == 4
        return self.irq_pending

    def irq_write(self, uc, off, size, value, ctx):
        assert off in (0, 4) and size == 4
        if off:
            self.irq_pending &= ~value
        else:
            self.irq_enable = value

    def pxi(self, uc, off, size, value, ctx):
        assert (off, size, value) == (3, 1, 0x40)
        assert self.parked and self.irq_enable == 1 << 12
        assert self.a9.mem_read(0x10008003, 1) == b"\x80"
        self.pxi_requests.append(self.mailbox[0])
        if not self.ignore_pxi:
            self.irq_pending |= 1 << 12
            self.sync(wake=True)
            assert not self.irq_pending

    def sync(self, *args, wake=False):
        # A shared memory read cannot release a sleeping ARM9.
        if self.parked and not wake:
            return
        if self.mailbox[0] in (0, 2, 4, 6, 10):
            old = self.mailbox[0]
            if old == 2:
                if self.insert_after == self.power_requests:
                    self.a9.mem_write(0x10000010, bytes(1))
                self.power_requests += 1
            for _ in range(60):
                self.a9.emu_start(
                    self.a9.reg_read(UC_ARM_REG_PC), 0x08100000, count=50000
                )
                if self.mailbox[0] != old:
                    self.parked |= self.mailbox[0] == 7
                    return
            raise AssertionError(f"ARM9 did not respond to {old}")

    def pc(self):
        return self.a11.reg_read(UC_ARM_REG_PC)

    def run(self):
        self.pico.idle = False
        try:
            self.a11.ctl_exits_enabled(True)
            self.a11.ctl_set_exits([BASE, MENU_BASE])
            try:
                self.a11.emu_start(self.pc(), BASE, timeout=10_000_000)
            finally:
                self.a11.ctl_exits_enabled(False)
                if self.pc() in (MENU_BASE, BASE):
                    # Drop the temporary exit block before executing that
                    # instruction as a normal application entry.
                    self.a11.ctl_remove_cache(self.pc(), self.pc() + 4)
        except UcError as e:
            raise AssertionError(
                f"{e} PC={self.pc():08x} card={len(self.pico.commands)} "
                f"SD={self.sd.cmds[-4:]} mailbox={bytes(self.mailbox[:24]).hex()}"
            ) from e
        assert self.pc() in (BASE, MENU_BASE) or self.pico.idle or self.error, hex(
            self.pc()
        )

    @property
    def error(self):
        return word(self.a11, BOOT + 56)

    @property
    def sd_error(self):
        return word(self.a11, BOOT + 60)

    def setup(self, kind, req, value=0, index=0, length=0):
        pico = self.pico
        pico.response = None
        pico.events.extend(
            [
                0x40000000 | ((kind >> 7) << 29) | (length << 16) | index,
                0x80000000 | ((kind & 127) << 24) | (req << 16) | value,
            ]
        )
        self.run()
        if pico.stall:
            raise OSError("USB stall")
        return pico.response

    def enumerate(self):
        assert self.pico.connected
        self.pico.armed = False
        self.pico.events.append(0x80000001)
        device = self.setup(0x80, 6, 0x100, 0, 64)
        assert len(device) == 18
        assert struct.unpack_from("<HH", device, 8) == (d3ox.VID, d3ox.PID)
        self.setup(0, 5, 42)
        assert self.pico.addr == 42
        assert len(self.setup(0x80, 6, 0x200, 0, 9)) == 9
        cfg = self.setup(0x80, 6, 0x200, 0, 255)
        assert len(cfg) == 25 and cfg[-7:] == bytes([7, 5, 1, 2, 64, 0, 0])
        assert (
            self.setup(0x80, 6, 0x302, 0x409, 255)[2:].decode("utf-16le")
            == "3DOS USB Loader"
        )
        self.setup(0, 9, 1)
        assert self.setup(0x80, 8, 0, 0, 1) == b"\1"

    def request(self, op):
        if op == d3ox.STATUS:
            return self.setup(0xC0, op, d3ox.COOKIE, 0, d3ox.REPORT.size)
        return self.setup(0x40, op, d3ox.COOKIE)

    def status(self):
        return d3ox.Transport.status(self)

    def write(self, data):
        for pos in range(0, max(1, len(data)), 512):
            assert self.pico.armed
            self.pico.armed = False
            self.pico.host_data = data[pos : pos + 512]
            self.pico.events.append(0xB0000001 | (len(self.pico.host_data) << 8))
            self.run()

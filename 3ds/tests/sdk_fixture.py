# SPDX-License-Identifier: GPL-3.0-only
"""Model the application-side 3DS peripherals while executing the actual SDK."""

import os
import struct
import subprocess
from pathlib import Path

import d3ox
from fixture import BUILD, Console, fat_card, word
from unicorn import UC_HOOK_MEM_WRITE, UcError
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_SPSR,
)


def half(uc, addr):
    return int.from_bytes(uc.mem_read(addr, 2), "little")


def symbols(name):
    tool = (
        Path(os.environ.get("DEVKITARM", "/opt/devkitpro/devkitARM"))
        / "bin/arm-none-eabi-nm"
    )
    lines = subprocess.check_output([tool, BUILD / (name + ".elf")], text=True)
    return {
        line[-1]: int(line[0], 16)
        for row in lines.splitlines()
        if len(line := row.split()) == 3
    }


class SpiCodec:
    """NSPI block lengths and chip-select boundaries are part of the contract."""

    def __init__(self, *, stalled=False, dac=True):
        self.stalled = stalled
        self.dac = dac
        self.page = 0
        self.regs = bytearray(65536)
        self.writes = []
        self.tx = bytearray()
        self.remaining = 0
        self.direction = 0
        self.received = 0
        self.fifo_reads = 0
        self.startup_block = False
        self.delay_startup = False
        self.drained = 0
        self.stop_at = 0
        self.aborts = 0
        self.pen(None)

    def pen(self, pos, circle=(0, 0)):
        x, y = pos if pos is not None else (0x1FFF, 0x1FFF)
        samples = [x] * 5 + [y] * 5 + [2048 + circle[1]] * 8 + [2048 - circle[0]] * 8
        self.regs[0xFB01:0xFB35] = struct.pack(">26H", *samples)

    def write(self, uc, off, size, value, ctx):
        if off == 4:
            assert value == 0
            if self.stalled:
                self.aborts += 1
                return
            assert self.remaining == 0
            if self.tx and self.tx[0] & 1 == 0:
                reg = self.tx[0] >> 1
                if reg == 0:
                    assert len(self.tx) == 2
                    self.page = self.tx[1]
                else:
                    assert 1 < len(self.tx) <= 129 - reg
                    i = self.page * 256 + reg
                    self.regs[i : i + len(self.tx) - 1] = self.tx[1:]
                    self.writes.append((self.page, reg, bytes(self.tx[1:])))
                    if i == 0x6401:
                        self.page = 0
                        self.startup_block = True
                    if i == 0x6726:
                        # The FIFO status bit cannot be latched by a read-modify-write.
                        self.regs[i] &= ~2
                    if i == 0x6477 and self.tx[1] & 0x0C == 0x0C:
                        self.regs[0x6426] = 0xCC
                    if i == 0x6476 and self.tx[1] & 0xC0 and self.dac:
                        self.regs[0x6425] = 0x88
            self.tx.clear()
        elif off == 8:
            assert size == 4 and value and not self.remaining
            self.remaining = value
        elif off == 0:
            assert size == 4 and value in (0xA005, 0x8005) and self.remaining
            self.direction = value
            if value == 0x8005:
                assert len(self.tx) == 1 and self.tx[0] & 1
                self.received = self.page * 256 + (self.tx[0] >> 1)
                if self.received == 0xFB01:
                    assert self.remaining == 52
                    if self.startup_block:
                        # A partial pre-reset ADC block precedes the first scan.
                        # Keep simulator sample breakpoints on complete reports.
                        self.received = 0xFE00
                        self.regs[0xFE00:0xFE34] = b"\x7f\xff" * 26
                        self.startup_block = False
                        self.drained += 1
                    else:
                        self.fifo_reads += 1
        elif off == 12:
            assert size == 4 and self.direction == 0xA005 and self.remaining > 0
            n = min(4, self.remaining)
            self.tx += value.to_bytes(4, "little")[:n]
            self.remaining -= n
        else:
            assert off in (0x18, 0x1C), hex(off)

    def read(self, uc, off, size, ctx):
        if off == 0:
            # The final NSPI busy check is safe to replay. Keys and all ADC
            # bytes for this sample have already been read by the guest.
            if self.stop_at and self.fifo_reads == self.stop_at and not self.remaining:
                self.stop_at = 0
                uc.emu_stop()
            return 0x8000 if self.stalled or self.remaining else 0
        if off == 16:
            return int(self.stalled)
        assert (
            off == 12 and size == 4 and self.direction == 0x8005 and self.remaining > 0
        )
        n = min(4, self.remaining)
        result = int.from_bytes(self.regs[self.received : self.received + n], "little")
        if self.received == 0x6726 and self.delay_startup:
            result |= 2
        self.received += n
        self.remaining -= n
        return result


PAGE_BYTES = (800 + 320) * 240 * 2
FB_BASE = 0x28000000 - 2 * PAGE_BYTES


def pages(index):
    bottom = FB_BASE + index * PAGE_BYTES
    return [bottom + 320 * 240 * 2, bottom]


class Display:
    def __init__(self, console, *, stalled=False):
        self.console = console
        self.regs = bytearray(4096)
        self.stalled = stalled
        self.frames = []
        self.gpu = False
        self.last_width = 0
        self.last_stereo = False
        self.stop_at = 0
        self.swap_tick = {0x400: 0, 0x500: 0}
        for port in (0x400, 0x500):
            struct.pack_into(
                "<II",
                self.regs,
                port + 0x70,
                0x80341 if port == 0x400 else 0x80301,
                0x10501,
            )
            struct.pack_into("<I", self.regs, port + 0x90, 720)

    def reg(self, off):
        return struct.unpack_from("<I", self.regs, off)[0]

    def latch(self, port):
        if not self.stalled and self.console.ticks // 16667 > self.swap_tick[port]:
            self.regs[port + 0x7C] = (self.reg(port + 0x78) & 1) << 4

    def read(self, uc, off, size, ctx):
        assert size == 4
        if off in (0x454, 0x554, 0x47C, 0x57C):
            # Unicorn replays an interrupted MMIO instruction on resume.
            # Stop during the first scanline read, after both swap writes.
            if self.stop_at and self.stop_at == len(self.frames):
                self.stop_at = 0
                uc.emu_stop()
            if off in (0x47C, 0x57C):
                self.latch(off - 0x7C)
                return self.reg(off)
            total = self.reg(off - 0x30) or 413
            return 0 if self.stalled else self.console.ticks % 16667 * total // 16667
        return self.reg(off)

    def write(self, uc, off, size, value, ctx):
        assert size == 4
        if off in (0x478, 0x578):
            self.latch(off - 0x78)
            self.swap_tick[off - 0x78] = self.console.ticks // 16667
        struct.pack_into("<I", self.regs, off, value)
        # The DMA size is shared by both slots, even before the next swap.
        # Publishing an FCRAM address with size 3 can black out that LCD.
        if off & 0xF00 in (0x400, 0x500) and off & 255 in (
            0x68,
            0x6C,
            0x70,
            0x94,
            0x98,
        ):
            port = off & 0xF00
            if self.reg(port + 0x70) & 0x300 == 0x300:
                slots = (0x68, 0x6C, 0x94, 0x98) if port == 0x400 else (0x68, 0x6C)
                assert all(self.reg(port + slot) < 0x20000000 for slot in slots)
        # CPU drawing must never start a PICA memory fill.
        if not self.gpu:
            assert not (off in (0x1C, 0x2C) and value & 1)
        if off == 0x578 and value & 0x70000:
            assert value == self.reg(0x478)
            pages = []
            for port in (0x400, 0x500):
                addr = self.reg(port + 0x68 + (value & 1) * 4)
                assert self.reg(port + 0x70) & 0x307 == 0x102
                assert self.reg(port + 0x90) == 480
                pages.append(addr)
            # The monitor can restore its own LCD mode after main returns.
            self.last_width = self.reg(0x45C) & 0xFFFF
            self.last_stereo = bool(self.reg(0x470) & 0x20)
            self.frames.append(pages)


class ExtraHid:
    """New 3DS I2C3 report stream and active-low change indicator."""

    def __init__(self, uc):
        self.uc = uc
        self.control = self.data = self.index = self.reads = 0
        self.nack = False
        self.report = b"\x80\0\0\0\xff\0\0"
        uc.mmio_map(0x10148000, 4096, self.read, None, self.write, None)

    def ready(self, pending):
        port = 0x10147020
        value = half(self.uc, port)
        self.uc.mem_write(port, struct.pack("<H", (value & ~1) | int(not pending)))

    def set(self, x, y, zl=False, zr=False):
        # Inverse of the diagonal sensor projection.
        a, b = y + x, y - x
        buttons = int(zl) << 2 | int(zr) << 1
        report = struct.pack(
            "<BBBBBbb",
            0x80,
            buttons,
            0,
            0,
            0xFF,
            max(-128, min(127, a)),
            max(-128, min(127, b)),
        )
        if self.report != report:
            self.report = report
            self.ready(True)

    def read(self, uc, offset, size, context):
        assert size == 1 and offset in (0, 1)
        return self.control if offset else self.data

    def write(self, uc, offset, size, value, context):
        assert half(uc, 0x10140FFC) & 7 == 7
        if offset in (2, 4):
            assert size == 2 and value == (2 if offset == 2 else 5 << 8)
        elif offset == 0:
            assert size == 1 and value == 0x55
        elif value == 0x82:
            self.index = 0
            self.reads += 1
            self.control = 0 if self.nack else 0x10
        elif value == 0x85:
            self.control = 0
        else:
            assert value == (0xA1 if self.index == 6 else 0xB0)
            self.data = self.report[self.index]
            self.index += 1
            self.control = 0
            if self.index == 7:
                self.ready(False)


class Expander:
    """New 3DS I2C1 output ports and direction readback."""

    def __init__(self):
        self.config = 0xFFFF
        self.data = self.control = 0
        self.request = []
        self.outputs = []
        self.nack = False
        self.deliver = True
        self.awaiting_irq = False
        self.accesses = 0
        self.reads = []
        self.latch = 0xFFFF

    def gpio(self, uc, kind, addr, size, value, ctx):
        self.awaiting_irq = bool(value & 0x800)
        if not self.awaiting_irq:
            self.request.clear()
            self.config = self.latch = 0xFFFF

    def check(self, uc):
        self.accesses += 1
        assert uc.reg_read(UC_ARM_REG_CPSR) & 0xDF == 0xD2
        assert uc.cpr_read(15, 0, 3, 0, 0, 0, False) == 0x11

    def read(self, uc, offset, size, context):
        self.check(uc)
        assert size == 1 and offset in (0, 1)
        return self.control if offset else self.data

    def write(self, uc, offset, size, value, context):
        self.check(uc)
        assert half(uc, 0x10147022) & half(uc, 0x10147020) & 0x800
        if offset in (2, 4):
            assert size == 2 and value == (2 if offset == 2 else 5 << 8)
            return
        assert size == 1 and offset in (0, 1)
        if offset == 0:
            self.data = value
            return
        if value == 0x85 or self.nack:
            self.request.clear()
            self.control = 0
            return
        if value & 0x20:
            reg = self.request[1]
            assert self.request[:3] == [0x40, reg, 0x41] and reg in (0, 2, 6)
            assert value == (0xB0 if len(self.request) == 3 else 0xA1)
            if value == 0xA1:
                self.reads.append(reg)
            result = self.config if reg == 6 else self.latch
            self.data = (result >> (8 * (len(self.request) - 3))) & 255
            self.control = 0
        else:
            assert value in (0x80, 0x81, 0x82)
            self.control = 0x10
        self.request.append(self.data)
        if value == 0x81:
            address, reg, lo, hi = self.request
            assert address == 0x40 and reg in (2, 6)
            word = lo | (hi << 8)
            if reg == 6:
                self.config = word
            else:
                assert word == 0 or self.config == 0
                self.latch = word
                self.outputs.append(word)
        if value & 1:
            self.request.clear()


class CSND:
    """Model the SDK's PCM16 one-shot completion on the simulated clock."""

    CLOCK = 67_027_964
    FIRST = 0x400
    STRIDE = 32

    def __init__(self, console):
        self.console = console
        self.regs = bytearray(4096)
        self.deadlines = {}
        self.started = self.completed = 0
        self.last = console.ticks
        self.elapsed = 0

    def update(self):
        now = self.console.ticks
        self.elapsed += (now - self.last) & 0xFFFFFFFF
        self.last = now
        for offset, deadline in tuple(self.deadlines.items()):
            if self.elapsed >= deadline:
                self.regs[offset + 1] &= 0x3F  # Clear ENABLE and PLAY.
                del self.deadlines[offset]
                self.completed += 1

    def read(self, uc, offset, size, context):
        self.update()
        return int.from_bytes(self.regs[offset : offset + size], "little")

    def write(self, uc, offset, size, value, context):
        self.update()
        self.regs[offset : offset + size] = value.to_bytes(size, "little")
        if not self.FIRST <= offset < self.FIRST + 32 * self.STRIDE:
            return
        channel = offset - (offset - self.FIRST) % self.STRIDE
        if offset >= channel + 2:
            return
        self.deadlines.pop(channel, None)
        control, timer = struct.unpack_from("<HH", self.regs, channel)
        # An enabled, playing PCM16 one-shot. Loops and tones need an
        # explicit stop. The length register counts bytes, not samples.
        if control & 0xFC00 != 0xD800:
            return
        length = struct.unpack_from("<I", self.regs, channel + 16)[0]
        cycles = (length // 2) * (65536 - timer)
        duration = (cycles * 1_000_000 + self.CLOCK - 1) // self.CLOCK
        self.deadlines[channel] = self.elapsed + duration
        self.started += 1


class App(Console):
    def __init__(
        self,
        name="hello",
        *,
        image=None,
        usb=False,
        debug=False,
        spi_stall=False,
        dac=True,
        video_stall=False,
        disk=None,
        firm="3dos.firm",
    ):
        usb = usb or debug
        if image is None:
            image = (BUILD / (name + ".3dox")).read_bytes()
        self.entering = self.running = False
        if disk is None:
            disk = fat_card(None if usb else image)
        # Boot through the real no-card fallback. A test card can contain
        # a valid menu, so insert it only after reaching the USB loader.
        super().__init__(None if usb else disk, firm=firm)
        # Include the entire BSS and following .noinit even when the linker
        # moves them past the first 64 KiB seeded by the loader fixture.
        header = d3ox.parse_header(image)
        base = header.base
        for seg in header.segments:
            if seg.memory_size > seg.file_size:
                start = seg.address + seg.file_size
                length = seg.memory_size - seg.file_size
                self.a11.mem_write(
                    start, b"\xa5" * min(length + 256, base + d3ox.SLOTS[base] - start)
                )
        self.run()
        if usb:
            self.enumerate()
            assert self.sd.cmds == [(0x300, 0)] and not self.sd.reads
            assert self.sd.regs[0x24:0x26] == bytes(2)
            self.sd.cmds.clear()  # Trace commands to the inserted card.
            self.sd.disk = disk
            d3ox.upload(self, image, not debug)
            if debug:
                self.request(d3ox.DEBUG_EXECUTE)
        assert self.pc() == base
        self.running = True
        self.aux = bytearray(4096)
        self.spi = SpiCodec(stalled=spi_stall, dac=dac)
        self.display = Display(self, stalled=video_stall)
        uc = self.a11
        # Back the optional SDK scratch region only after boot. Keep the
        # final page inaccessible. test_mp checks the actual MMU descriptors.
        uc.mem_map(0x1FF80000, 508 * 1024)
        self.csnd = CSND(self)
        uc.mmio_map(0x10103000, 4096, self.csnd.read, None, self.csnd.write, None)
        uc.mem_map(0x10145000, 0x3000)
        uc.mmio_map(0x10142000, 4096, self.spi_read, None, self.spi_write, None)
        uc.mem_map(0x17E01000, 4096)
        uc.mem_unmap(0x17E00000, 4096)
        uc.mmio_map(0x17E00000, 4096, self.timer, None, self.timer_write, None)
        uc.mem_unmap(0x10400000, 4096)
        uc.mmio_map(0x10400000, 4096, self.display.read, None, self.display.write, None)
        self.extra = ExtraHid(uc)
        self.expander = Expander()
        uc.hook_add(UC_HOOK_MEM_WRITE, self.expander.gpio, None, 0x10147020, 0x10147020)
        uc.mmio_map(
            0x10161000, 4096, self.expander.read, None, self.expander.write, None
        )
        self.keys(0)

    def timer_irq(self):
        u = self.a11
        cpsr = u.reg_read(UC_ARM_REG_CPSR)
        assert not cpsr & 0x80
        pc = self.pc()
        u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x92)
        u.reg_write(UC_ARM_REG_SPSR, cpsr)
        u.reg_write(UC_ARM_REG_LR, pc + 4)
        u.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
        struct.pack_into("<I", self.aux, 0x10C, 30)

    def spi_read(self, uc, off, size, ctx):
        return self.spi.read(uc, off - 0x800, size, ctx)

    def spi_write(self, uc, off, size, value, ctx):
        self.spi.write(uc, off - 0x800, size, value, ctx)

    def timer(self, uc, off, size, ctx):
        if off == 0:
            return 0x1FFE
        if off != 0x604 and self.running:
            return int.from_bytes(self.aux[off : off + size], "little")
        if (
            self.running
            and self.expander.awaiting_irq
            and self.expander.deliver
            and self.aux[0x628] & 15 == 7
            and not uc.reg_read(UC_ARM_REG_CPSR) & 0x80
        ):
            # Deliver the first timer event during the non-destructive
            # counter read in the bounded panel startup wait.
            self.expander.awaiting_irq = False
            self.timer_irq()
        return super().timer(uc, off, size, ctx)

    def timer_write(self, uc, off, size, value, ctx):
        self.aux[off : off + size] = value.to_bytes(size, "little")

    def setup(self, kind, req, value=0, index=0, length=0):
        self.entering = kind == 0x40 and req in (d3ox.EXECUTE, d3ox.DEBUG_EXECUTE)
        try:
            return super().setup(kind, req, value, index, length)
        finally:
            self.entering = False

    def run(self):
        if not self.running or self.entering:
            return super().run()
        self.pico.idle = False
        self.pico.stop_on_idle = True
        self.display.stop_at = 0
        try:
            # A busy application can execute millions of instructions between
            # two polls. Stop on the USB event or the host timeout only.
            self.a11.emu_start(self.pc(), 0x28000000, timeout=4_000_000)
        except UcError as error:
            raise AssertionError(f"USB monitor at {self.pc():08x}: {error}") from error
        assert self.pico.idle, f"no event poll at {self.pc():08x}"

    def control(self, op, address=d3ox.COOKIE, length=0, payload=None):
        self.pico.control_data = payload
        size = length if payload is None else len(payload)
        reply = self.setup(
            0xC0 if length else 0x40, op, address & 0xFFFF, address >> 16, size
        )
        if length:
            assert reply is not None and len(reply) == length
        return reply

    def keys(self, mask):
        self.a11.mem_write(0x10146000, struct.pack("<H", 0xFFFF ^ mask))

    def frame(self):
        before = len(self.display.frames)
        self.pico.stop_on_idle = False
        self.display.stop_at = before + 1
        try:
            self.a11.emu_start(
                self.pc(), 0x28000000, timeout=5_000_000, count=15_000_000
            )
        except UcError as error:
            raise AssertionError(f"ARM11 at {self.pc():08x}: {error}") from error
        assert len(self.display.frames) == before + 1, (
            f"no frame at {self.pc():08x}, LCD fill {word(self.a11, 0x10202204):08x}"
        )
        return self.display.frames[-1]

    def pixel(self, screen, x, y):
        address = self.display.frames[-1][screen] + (x * 240 + 239 - y) * 2
        return int.from_bytes(self.a11.mem_read(address, 2), "little")

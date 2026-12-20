# SPDX-License-Identifier: GPL-3.0-only
"""New 3DS clock transition and cache register model."""

import struct

import d3ox
from fixture import BUILD, u32, word
from sdk_fixture import half
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_PC

SOC = 0x10140FFC
MODE = 0x10141300
LGR = MODE + 4
GICD = 0x17E01000
PL310 = 0x17E10000
INV_LINE = 0x770
CTRL, SYNC, INV, CLEAN_LINE, CLEAN, FLUSH = 0x100, 0x730, 0x77C, 0x7B0, 0x7BC, 0x7FC


class Power:
    """Emulate only clock acknowledgement and completed cache operations."""

    def __init__(
        self,
        m,
        name="hello",
        *,
        image=None,
        soc=7,
        status=0xF0,
        mode=0,
        ack=0x8005,
        cache_id=0x410000C9,
        enabled=0,
    ):
        self.m = m
        self.ack = ack
        self.waits = 0
        self.cache_id = cache_id
        self.ctrl = enabled
        self.writes = []
        self.pending = None
        self.pdn_writes = []
        m.aux[8] = status
        u = m.a11
        u.mem_write(SOC, struct.pack("<H", soc))
        u.mem_write(MODE, u32(mode))
        u.mem_write(LGR, u32(0x101 if mode == 5 else 0))
        u.mmio_map(PL310, 4096, self.read, None, self.write, None)
        u.hook_add(UC_HOOK_MEM_WRITE, self.pdn, None, MODE, MODE + 0x13)

        # WFI is the only instruction that must be resumed externally.
        if image is None:
            image = (BUILD / (name + ".3dox")).read_bytes()
        base = d3ox.image_base(image)
        binary = d3ox.parse_header(image).segments[0].contents(image)
        for offset in range(0, len(binary) - 3, 4):
            if binary[offset : offset + 4] == b"\x03\xf0\x20\xe3":
                pc = base + offset
                u.hook_add(UC_HOOK_CODE, self.wfi, None, pc, pc)

    def pdn(self, u, kind, addr, size, value, ctx):
        assert addr in (MODE, LGR) and size == 2
        self.pdn_writes.append((addr, value))

    def wfi(self, u, pc, size, ctx):
        assert half(u, MODE) in (1, 5) and half(u, LGR) & 0x101 == 0x101
        assert u.reg_read(UC_ARM_REG_CPSR) & 0x80
        assert word(u, GICD + 0x108) == 1 << 24
        assert word(u, GICD + 0x858) & 0xFF == 1
        runtime = self.reg(0x608) & 7 == 3
        if runtime:
            assert not self.ctrl
            assert word(u, GICD + 0x100) == 1 << 30
            assert self.reg(0x628) & 15 == 7
        else:
            assert half(u, MODE) == 5
            assert word(u, GICD + 0x100) == 1 << 29
            assert self.reg(0x600) == 50000
            assert self.reg(0x608) == (133 << 8) | 5
        self.waits += 1
        if self.ack is None:
            self.m.aux[0x62C if runtime else 0x60C] = 1
        else:
            u.mem_write(MODE, struct.pack("<H", self.ack))
        u.reg_write(UC_ARM_REG_PC, pc + 4)

    def reg(self, off):
        return struct.unpack_from("<I", self.m.aux, off)[0]

    def read(self, u, off, size, ctx):
        assert size == 4 and half(u, MODE) & 7 == 5 and half(u, LGR) & 0x100
        if self.pending is not None:
            reg, bits = self.pending
            assert off == reg
            self.pending = (reg, 0) if bits else None
            return bits
        return {0: self.cache_id, CTRL: self.ctrl, 0x104: 0x02090000}[off]

    def write(self, u, off, size, value, ctx):
        assert size == 4 and self.pending is None
        self.writes.append((off, value))
        if off == CTRL:
            assert value in (0, 1)
            self.ctrl = value
        elif off in (INV, CLEAN, FLUSH):
            assert u.reg_read(UC_ARM_REG_CPSR) & 0x80
            assert value == 0xFFFF
            self.pending = (off, value)
        elif off == SYNC:
            assert value == 0
            self.pending = (off, 1)
        else:
            assert off in (CLEAN_LINE, INV_LINE) and self.ctrl and value % 32 == 0

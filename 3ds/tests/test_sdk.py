# SPDX-License-Identifier: GPL-3.0-only
"""End-to-end checks for the actual ARM11 C applications and Rust runtime."""

import ctypes as ct
import gc
import struct
import unittest
import zlib

import d3ox
from fixture import BASE, BOOT, BUILD, MENU_BASE, Console, word
from sdk_fixture import FB_BASE, App, half, pages, symbols
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_FPEXC,
    UC_ARM_REG_FPSCR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_SP,
    UC_ARM_REG_SPSR,
)

KEYS = (BUILD / "hello.3dox").read_bytes()
API = (BUILD / "api.3dox").read_bytes()
CSND = 0x10103000


class HostStub:
    """Exercise ctypes packing as well as the physical NTR command path."""

    def __init__(self, m):
        self.m = m

    def libusb_control_transfer(self, h, kind, op, val, idx, buf, size, timeout):
        self.m.pico.control_data = ct.string_at(buf, size) if kind == 0x40 else None
        reply = self.m.setup(kind, op, val, idx, size)
        if kind == 0xC0:
            ct.memmove(buf, reply, len(reply))
            return len(reply)
        return size

    def libusb_bulk_transfer(self, h, ep, data, size, received, timeout):
        assert ep == 1 and len(data) == size
        self.m.write(data)
        ct.cast(received, ct.POINTER(ct.c_int)).contents.value = size
        return 0


def open_piano(m):
    m.keys(1)
    m.frame()
    m.keys(0)
    m.frame()


class SdkTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_runfast_at_sdk_entry(self):
        for name, debug in (("api", False), ("hello", True)):
            with self.subTest(name=name):
                app = App(name, debug=debug)
                # Simulate a previous image leaving non-default VFP state.
                cpu = app.a11
                cpu.reg_write(UC_ARM_REG_FPSCR, 0x00C0001F)
                cpu.reg_write(UC_ARM_REG_FPEXC, 0)
                cpu.emu_start(app.pc(), symbols(name)["__d3_init"], count=100)
                self.assertEqual(app.pc(), symbols(name)["__d3_init"])
                self.assertEqual(cpu.reg_read(UC_ARM_REG_FPEXC), 0x40000000)
                self.assertEqual(cpu.reg_read(UC_ARM_REG_FPSCR), 0x03000000)

    def test_c_release_abi(self):
        m = App("api")
        m.keys(1)
        m.spi.pen((100, 3000), (420, -900))
        m.frame()
        self.assertEqual(
            m.pixel(0, 0, 0), 0, "Failure at line shown in 3ds/tests/api.c"
        )
        self.assertEqual(m.pixel(0, 1, 0), 0x07E0)
        self.assertEqual(m.pixel(0, 399, 0), 0x9999)
        self.assertEqual(m.pixel(0, 3, 5), 0x9876)
        self.assertEqual(m.pixel(0, 4, 11), 0x8888)
        self.assertEqual(m.pixel(0, 0, 239), 0x7777)
        self.assertEqual(m.pixel(1, 0, 0), 4)
        self.assertEqual(m.pixel(1, 1, 0), 0x3333)
        self.assertEqual(m.pixel(1, 5, 6), 0xAAA1)
        self.assertEqual(m.pixel(1, 100, 22), 0xABCD)
        self.assertEqual(half(m.a11, CSND), 0x8000)
        ch = CSND + 0x7E0
        self.assertEqual(half(m.a11, ch), 0xD440)
        self.assertEqual(word(m.a11, ch + 4), 0x80000000)
        self.assertEqual(word(m.a11, ch + 16), 16)
        self.assertEqual(word(m.a11, ch + 12), word(m.a11, ch + 20))
        m.a11.emu_start(m.pc(), 0x28000000, count=50000)
        self.assertEqual(half(m.a11, CSND + 2), 1)
        self.assertEqual(half(m.a11, ch), 0)
        self.assertNotIn(
            d3ox.DEBUG_HEADER, API[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 40]
        )

    def test_mapping_and_swap(self):
        m = App()
        self.assertEqual(m.frame(), pages(1))
        self.assertEqual(m.frame(), pages(0))
        self.assertEqual(m.frame(), pages(1))
        self.assertEqual(m.spi.drained, 1)
        self.assertEqual(m.spi.fifo_reads, 3)
        self.assertFalse(m.pico.commands)
        u = m.a11
        self.assertEqual(u.cpr_read(15, 0, 1, 0, 0, 0, False) & 0xC03805, 0xC03805)
        ttbr = u.cpr_read(15, 0, 2, 0, 0, 0, False) & ~0x3FFF
        layout = symbols("hello")
        self.assertEqual(ttbr, layout["__d3_l1"])
        for section, attr in [
            (0x102, 0x10416),
            (0x17E, 0x10416),
            (0x180, 0x11412),
            (0x202, 0x1140E),
            (0x27F, 0x1140E),
        ]:
            self.assertEqual(word(u, ttbr + 4 * section), (section << 20) | attr)
        desc = word(u, ttbr + 4 * 0x201)
        if layout["__d3_small_pages"]:
            self.assertEqual(desc & 1023, 1)
            table = desc & ~1023
            self.assertTrue(ttbr + 16384 <= table <= layout["__d3_private_end"] - 1024)
            for i in range(256):
                address = BASE + i * 4096
                flags = 0x65E if address < layout["__d3_ro_end"] else 0x45E
                self.assertEqual(word(u, table + 4 * i), address | flags, hex(address))
        else:
            self.assertEqual(desc, BASE | 0x1940E)
        self.assertEqual(word(u, ttbr), 0)
        self.assertEqual(word(u, ttbr + 4 * 0x1FF), 0)
        self.assertEqual(word(u, ttbr + 4 * 0x280), 0)
        self.assertTrue(u.reg_read(UC_ARM_REG_CPSR) & 0x80)
        self.assertTrue(BASE < u.reg_read(UC_ARM_REG_SP) < FB_BASE)

    def test_separate_mcu_and_barrier_domains(self):
        for debug in (False, True):
            with self.subTest(debug=debug):
                m = App(debug=debug)
                u = m.a11
                m.frame()
                table = symbols("hello")["__d3_l1"]
                end = symbols("hello")["__d3_private_end"]
                for slot, attr in ((0x101, 1), (0xF00, 0x21), (0xF01, 0x41)):
                    entry = word(u, table + 4 * slot)
                    self.assertEqual(entry & 1023, attr)
                    base = entry & ~1023
                    self.assertTrue(table <= base <= end - 1024)
                    for i in range(256):
                        mapped = {
                            0x101: i not in (0x44, 0x60, 0x61),
                            0xF00: i == 0x44,
                            0xF01: i == 0x61,
                        }[slot]
                        expected = 0x10100417 + 4096 * i if mapped else 0
                        self.assertEqual(word(u, base + 4 * i), expected, hex(i))
                self.assertEqual(u.cpr_read(15, 0, 3, 0, 0, 0, False), 1)
                if debug:
                    self.assertEqual(d3ox.reset(m)[0], 0)

    def test_codec_and_pcm(self):
        m = App(usb=True)
        open_piano(m)
        m.spi.pen((1400, 2890))
        m.frame()
        self.assertTrue(m.pico.finished)
        self.assertEqual(half(m.a11, 0x101401C0) & 2, 2)
        self.assertEqual(word(m.a11, 0x10145000), 0xE000C800)
        self.assertEqual(m.spi.regs[0x6724:0x6728], bytes([0x18, 0x53, 0xEC, 0x11]))
        self.assertEqual(m.spi.regs[0x6445] & 0x30, 0x20)
        self.assertEqual(m.spi.regs[0x0C02:0x0C06], struct.pack(">hh", 32767, -27535))
        self.assertEqual(m.spi.regs[0x0A0C:0x0A10], struct.pack(">hh", -12959, -8785))
        self.assertEqual(half(m.a11, CSND + 2), 0xC000)
        ch = CSND + 0x400
        self.assertEqual(half(m.a11, ch), 0xD840)
        self.assertEqual(word(m.a11, ch + 16), 16000)
        rate = 67027964 / (65536 - half(m.a11, ch + 2))
        self.assertAlmostEqual(rate / 40, 329.6, delta=0.1)
        data = word(m.a11, ch + 12)
        self.assertEqual(data & 31, 0)
        waveform = struct.unpack("<8000h", m.a11.mem_read(data, 16000))
        self.assertGreater(max(waveform), 12000)
        self.assertLess(min(waveform), -12000)
        self.assertEqual(waveform[-1], 0)
        self.assertLess(max(waveform[-800:]), max(waveform[:800]) // 20)
        self.assertEqual(m.pixel(1, 98, 170), 0x4F57)
        m.keys(2)
        m.frame()
        self.assertEqual(half(m.a11, ch), 0)
        m.a11.mem_write(0x10147010, b"\1")
        m.frame()
        self.assertEqual(m.spi.regs[0x6445] & 0x30, 0x20)
        m.ticks += 75000
        m.frame()
        self.assertEqual(m.spi.regs[0x6445] & 0x30, 0x30)

    def test_keys_touch_and_tone(self):
        m = App()
        open_piano(m)
        m.keys(1 | 0x400)
        m.frame()
        tone = CSND + 0x500
        self.assertEqual(half(m.a11, tone), 0xF003)
        prior = half(m.a11, tone + 2)
        m.frame()
        self.assertEqual(half(m.a11, tone + 2), prior)
        m.keys(1 | 16)
        m.frame()
        self.assertGreater(half(m.a11, tone + 2), prior)
        m.keys(0)
        m.frame()
        self.assertEqual(half(m.a11, tone), 0)
        m.keys(8)
        m.spi.pen((1400, 2890), (-360, 230))
        m.frame()
        self.assertEqual(m.pixel(1, 109, 169), 0xFE8C)
        m.keys(0)
        m.spi.pen(None)
        m.frame()
        self.assertNotEqual(m.pixel(1, 109, 169), 0xFE8C)

    def test_bounded_failures(self):
        for options in [{"dac": False}, {"spi_stall": True, "video_stall": True}]:
            with self.subTest(options=options):
                m = App(**options)
                m.keys(1)
                m.frame()
                self.assertEqual(half(m.a11, CSND + 2), 1)
                self.assertEqual(half(m.a11, CSND + 0x400), 0)
                self.assertEqual(m.spi.fifo_reads, int(not options.get("spi_stall")))
                m.keys(8)
                m.frame()
                self.assertNotEqual(m.pixel(0, 20, 52), 0)
                if options.get("spi_stall"):
                    self.assertGreater(m.spi.aborts, 0)
                del m
                gc.collect()

    def test_nonzero_core_traps_before_writing_hardware(self):
        sym = symbols("api")
        for cpu in [1, 2, 3]:
            m = App("api")
            m.frame()
            u = m.a11
            saved = word(u, CSND)

            # Unicorn exposes a fixed MPIDR. Supply an alternate value only
            # at the MRC sites, leaving the actual ARM guard and panic path.
            def simulate_mpidr(uc, pc, size, user, cpu=cpu):
                instr = word(uc, pc)
                if instr & 0xFFFF0FFF == 0xEE100FB0:
                    uc.reg_write(UC_ARM_REG_R0 + ((instr >> 12) & 15), cpu)
                    uc.reg_write(UC_ARM_REG_PC, pc + 4)

            # Both the entry point and panic code can link beyond 64 KiB.
            u.hook_add(
                UC_HOOK_CODE, simulate_mpidr, None, BASE, sym["__d3_rom_end"] - 1
            )
            u.reg_write(UC_ARM_REG_R0, 0)
            u.emu_start(sym["d3_audio_master"], 0x28000000, count=1000)
            self.assertEqual(word(u, sym["D3_PANIC"] + 4 * cpu), 1)
            self.assertEqual(word(u, CSND), saved)
            del m
            gc.collect()

    def test_debug_control_ack_and_rejection(self):
        m = Console()
        m.run()
        m.enumerate()
        d3ox.upload(m, API, False)
        with self.assertRaises(OSError):
            m.request(d3ox.DEBUG_EXECUTE)
        self.assertEqual(m.status()[0], 3)
        d3ox.upload(m, KEYS, False)
        m.pico.hold_ack = True
        m.request(d3ox.DEBUG_EXECUTE)
        self.assertNotEqual(m.pc(), BASE)
        m.pico.hold_ack = False
        m.pico.events.append(0x30000080)
        m.run()
        self.assertEqual(m.pc(), BASE)
        self.assertTrue(m.pico.connected)
        self.assertEqual(m.a11.reg_read(UC_ARM_REG_R4), BOOT + 0x1020)
        self.assertEqual(m.a11.reg_read(UC_ARM_REG_R5), d3ox.check(KEYS)[1])

    def test_debug_session_through_libusb(self):
        m = App(debug=True)
        dev = d3ox.Transport()
        dev.lib = HostStub(m)
        open_piano(m)
        self.assertEqual(dev.status()[0], d3ox.RUNNING)
        cursor, data = d3ox.logs(dev)
        self.assertIn(b"Pocket Keys", data)
        sampled = m.spi.fifo_reads
        m.keys(1)
        m.frame()
        if m.spi.fifo_reads == sampled:
            # An EP0 polling boundary can fall after the input scan.
            m.frame()
        self.assertIn(b"Pluck C4", d3ox.logs(dev, cursor)[1])
        self.assertEqual(d3ox.change_pause(dev, True)[0], d3ox.PAUSED)
        self.assertEqual(half(m.a11, CSND + 2), 0xC001)
        self.assertEqual(
            d3ox.read_memory(dev, BASE, 143),
            KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 143],
        )
        blob = bytes(range(255)) + b"!"
        d3ox.write_memory(dev, BASE + 0x1FFFF1, blob)
        self.assertEqual(d3ox.read_memory(dev, BASE + 0x1FFFF1, len(blob)), blob)
        self.assertEqual(dev.status()[0], d3ox.PAUSED)
        params = struct.unpack("<18I", d3ox.fetch(dev, d3ox.REGS, 0, 72))
        self.assertTrue(BASE <= params[-1] < BASE + len(KEYS))
        self.assertEqual(d3ox.change_pause(dev, False)[0], d3ox.RUNNING)
        self.assertEqual(half(m.a11, CSND + 2), 0xC000)
        self.assertEqual(d3ox.read_memory(dev, BASE + 0x1FFFF1, len(blob)), blob)
        self.assertEqual(dev.status()[0], d3ox.RUNNING)
        with self.assertRaises(ValueError):
            d3ox.reload_app(dev, KEYS[:-2])
        with self.assertRaises(ValueError):
            d3ox.reload_app(dev, API)
        self.assertEqual(dev.status()[0], d3ox.RUNNING)
        for _ in range(3):
            state = d3ox.reload_app(dev, KEYS)
            self.assertEqual(state[0], d3ox.RUNNING)
            self.assertEqual(state[3:], d3ox.check(KEYS))
            self.assertEqual(d3ox.read_memory(dev, BASE + 0x1FFFF1, len(blob)), blob)
        self.assertEqual(d3ox.reset(dev), (0, 0, 0, 0, 0))
        self.assertEqual(word(m.a11, 0x10400568), 0x18346500)
        self.assertEqual(word(m.a11, 0x10400490), 720)
        self.assertEqual(sum(entry[0] == 1 for entry in m.pico.control), 1)
        self.assertFalse(m.pico.finished)
        self.assertEqual(d3ox.upload(dev, API)[0], 3)
        self.assertTrue(m.pico.finished)
        self.assertFalse(m.pico.connected)

    def test_debug_permissions_and_bus_reset(self):
        m = App(debug=True)
        m.frame()
        with self.assertRaises(OSError):
            m.control(d3ox.WRITE, BASE + 0x200000, payload=b"!")
        self.assertEqual(m.status()[0], d3ox.RUNNING)
        d3ox.change_pause(m, True)
        l1 = symbols("hello")["__d3_l1"]
        data = symbols("hello")["__d3_ro_end"]
        self.assertEqual(
            d3ox.read_memory(m, BASE, 4), KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 4]
        )
        initial = d3ox.read_memory(m, data, 4)
        for addr in [
            0,
            0x10000000,
            0x10146000,
            0x185FFFFF,
            0x18600000,
            0x1FF80000,
            MENU_BASE,
            BOOT,
            BOOT + 0x1020,
            BASE - 1,
            BASE,
            data - 1,
            0x27FFFFFF,
            0xFFFFFFFF,
            l1 - 1,
            l1,
            l1 + 0x3FFF,
            l1 + 0x4000,
        ]:
            with self.subTest(addr=addr), self.assertRaises(OSError):
                m.control(d3ox.WRITE, addr, payload=b"ABCD")
        self.assertEqual(d3ox.read_memory(m, data, 4), initial)
        d3ox.write_memory(m, data, b"data")
        self.assertEqual(d3ox.read_memory(m, data, 4), b"data")
        d3ox.write_memory(m, data, initial)
        for addr in [0, 0x10103000, 0x17FFFFFF, 0x185FFFFF, 0x27FFFFFF, 0xFFFFFFFF]:
            with self.assertRaises(ValueError):
                d3ox.read_memory(m, addr, 4)
            with self.assertRaises(OSError):
                m.control(d3ox.READ, addr, 4)
        d3ox.write_memory(m, 0x185FFFFE, b"XY")
        self.assertEqual(d3ox.read_memory(m, 0x185FFFFE, 2), b"XY")
        m.pico.hold_ack = True
        m.request(d3ox.RESET)
        m.pico.hold_ack = False
        m.enumerate()
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_one_shot_rom_patch_restores_mapping_permissions(self):
        for name, base in [("hello", BASE), ("menu", MENU_BASE)]:
            with self.subTest(name=name):
                m = App(name, debug=True)
                m.frame()
                u = m.a11
                layout = symbols(name)
                entry = layout["__d3_l1"] + 4 * (base >> 20)
                if name == "menu" or layout["__d3_small_pages"]:
                    entry = word(u, entry) & ~1023
                expected = bytes(u.mem_read(entry, 8))
                addr = base + 4093
                blob = bytes(range(127))
                old = d3ox.read_memory(m, addr, len(blob))
                with self.assertRaises(OSError):
                    m.control(d3ox.PATCH_RO, base, payload=b"!")
                d3ox.change_pause(m, True)
                # Neither a rejected setup nor a short data phase opens a page.
                with self.assertRaises(OSError):
                    m.control(d3ox.PATCH_RO, addr, payload=b"1234")
                m.pico.control_data = b"x"
                with self.assertRaises(OSError):
                    m.setup(0x40, d3ox.PATCH_RO, 0, base >> 16, 4)
                self.assertEqual(u.mem_read(entry, 8), expected)
                d3ox.write_memory(m, addr, blob, unlock_ro=True)
                self.assertEqual(d3ox.read_memory(m, addr, len(blob)), blob)
                self.assertEqual(u.mem_read(entry, 8), expected)
                self.assertEqual(m.status()[0], d3ox.PAUSED)
                with self.assertRaises(OSError):
                    m.control(d3ox.WRITE, addr, payload=b"!")
                d3ox.write_memory(m, addr, old, unlock_ro=True)
                d3ox.change_pause(m, False)
                m.frame()
                self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_rom_patch_checks_the_whole_range_before_writing(self):
        m = App(debug=True)
        m.frame()
        layout = symbols("hello")
        end = layout["__d3_rom_end"]
        original = d3ox.read_memory(m, end - 80, 80)
        with self.assertRaisesRegex(ValueError, "--unlock-ro"):
            d3ox.write_memory(m, end - 80, bytes(81), unlock_ro=True)
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(d3ox.read_memory(m, end - 80, 80), original)
        for addr in (
            MENU_BASE,
            BOOT,
            BOOT + 0x1020,
            0x200E0000,
            end,
            layout["__d3_ro_end"],
            layout["__d3_l1"],
            0x18000000,
            0xFFFFFFFF,
        ):
            with self.subTest(addr=addr), self.assertRaises(OSError):
                m.control(d3ox.PATCH_RO, addr, payload=b"abcd")
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_irq_context_and_resume(self):
        m = App(debug=True)
        m.frame()
        u = m.a11
        self.assertEqual(word(u, 0x17E01100), 1 << 30)
        self.assertEqual(m.aux[0x628] & 15, 7)
        saved = [u.reg_read(UC_ARM_REG_R0 + i) for i in range(13)]
        cpsr = u.reg_read(UC_ARM_REG_CPSR)
        sp = u.reg_read(UC_ARM_REG_SP)
        lr = u.reg_read(UC_ARM_REG_LR)
        pc = m.pc()
        self.assertEqual(cpsr & 0x80, 0)
        # Deliver PPI 30 through the real high vector with the usual IRQ banks.
        u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x92)
        u.reg_write(UC_ARM_REG_SPSR, cpsr)
        u.reg_write(UC_ARM_REG_LR, pc + 4)
        u.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
        self.assertEqual(u.reg_read(UC_ARM_REG_SP), 0x200F0000)
        struct.pack_into("<I", m.aux, 0x10C, 30)
        m.request(d3ox.PAUSE)
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(
            struct.unpack("<18I", d3ox.fetch(m, d3ox.REGS, 0, 72)),
            (cpsr, sp, lr, 0, *saved, pc),
        )
        self.assertEqual(struct.unpack_from("<I", m.aux, 0x110)[0], 30)
        self.assertEqual(d3ox.change_pause(m, False)[0], d3ox.RUNNING)
        m.frame()
        self.assertEqual(u.reg_read(UC_ARM_REG_CPSR) & 0x9F, 0x13)
        d3ox.reset(m)
        self.assertEqual(word(u, 0x17E01000), 0)
        self.assertEqual(m.aux[0x628], 0)
        self.assertEqual(u.cpr_read(15, 0, 1, 0, 0, 0, False) & 5, 0)

    def test_debug_cartridge_timeout_backoff(self):
        m = App(debug=True)
        m.frame()
        m.pico.hang = True
        m.frame()
        retries = m.pico.busy_reads
        self.assertGreater(retries, 0)
        m.frame()
        self.assertEqual(m.pico.busy_reads, retries)
        m.pico.hang = False
        m.ticks += 100_001
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_debug_event_gap_discards_stale_reset_ack(self):
        m = App(debug=True)
        m.frame()
        d3ox.change_pause(m, True)
        m.pico.hold_ack = True
        m.request(d3ox.RESET)
        m.pico.hold_ack = False
        m.pico.events.extend([0xFFFFFFFF, 0xB0000080])
        m.run()
        self.assertEqual(m.status()[0], d3ox.PAUSED)
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_existing_watchdog_is_not_reprogrammed(self):
        m = App(debug=True)
        m.aux[0x628] = 9
        m.frame()
        self.assertIn(b"polling only", d3ox.logs(m)[1])
        self.assertTrue(m.a11.reg_read(UC_ARM_REG_CPSR) & 0x80)
        self.assertEqual(d3ox.change_pause(m, True)[0], d3ox.PAUSED)
        self.assertEqual(d3ox.change_pause(m, False)[0], d3ox.RUNNING)
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual(m.aux[0x628], 9)
        self.assertEqual(word(m.a11, 0x17E01100), 0)

    def test_blank_adc_packet_does_not_create_touch(self):
        m = App()
        m.keys(8)
        m.spi.regs[0xFB01:0xFB35] = bytes(52)
        m.frame()
        self.assertNotEqual(m.pixel(1, 0, 0), 0xFE8C)
        m.keys(0)
        m.spi.pen((0, 0))
        m.frame()
        self.assertEqual(m.pixel(1, 0, 0), 0xFE8C)

    def test_debug_log_wrap(self):
        m = App(debug=True)
        m.frame()
        u = m.a11
        saved = u.context_save()
        text = bytes(range(32, 127)) * 48
        arg = BASE + 0x300000
        u.mem_write(arg, text + b"\0")
        u.reg_write(UC_ARM_REG_R0, arg)
        u.reg_write(UC_ARM_REG_LR, arg + 8192)
        u.emu_start(symbols("hello")["d3_debug_log"], arg + 8192, count=2_000_000)
        self.assertEqual(m.pc(), arg + 8192)
        u.context_restore(saved)
        end, log = d3ox.logs(m)
        self.assertEqual(log, text[-4096:])
        self.assertEqual(d3ox.logs(m, end), (end, b""))

    def test_fault_remains_debuggable(self):
        m = App(debug=True)
        m.frame()
        u = m.a11
        pc = m.pc()
        cpsr = u.reg_read(UC_ARM_REG_CPSR)
        # Inject a synchronous fault while the protected domain is open.
        u.cpr_write(15, 0, 3, 0, 0, 0, False, 5)
        u.reg_write(UC_ARM_REG_CPSR, (cpsr & ~31) | 0x97)
        u.reg_write(UC_ARM_REG_SPSR, cpsr)
        u.reg_write(UC_ARM_REG_LR, pc + 8)
        u.reg_write(UC_ARM_REG_PC, 0xFFFF0010)
        u.emu_start(m.pc(), symbols("arm11")["__d3_fault"], count=64)
        self.assertEqual(m.pc(), symbols("arm11")["__d3_fault"])
        self.assertEqual(u.cpr_read(15, 0, 3, 0, 0, 0, False), 1)
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 3))
        self.assertEqual(word(u, 0x10202204), 0x010000CC)
        self.assertEqual(word(u, 0x10202A04), 0x010000CC)
        with self.assertRaises(OSError):
            d3ox.upload(m, KEYS)
        self.assertEqual(m.status()[:2], (d3ox.STOPPED, 3))
        self.assertEqual(int.from_bytes(d3ox.fetch(m, d3ox.REGS, 68, 4), "little"), pc)
        self.assertEqual(
            d3ox.read_memory(m, BASE, 8), KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 8]
        )
        with self.assertRaises(OSError):
            d3ox.change_pause(m, False)
        self.assertEqual(d3ox.reload_app(m, KEYS)[0], d3ox.RUNNING)

    def test_screen_capture(self):
        m = App(debug=True)
        m.frame()
        open_piano(m)
        data = d3ox.capture(m, 1)
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack_from(">II", data, 16), (320, 240))
        self.assertEqual(data[37:41], b"IDAT")
        raw = zlib.decompress(data[41 : 41 + int.from_bytes(data[33:37], "big")])
        self.assertEqual(len(raw), 240 * (1 + 320 * 3))
        self.assertEqual(
            raw[100 * 961 + 1 + 20 * 3 : 100 * 961 + 4 + 20 * 3], bytes([255, 246, 230])
        )
        self.assertEqual(m.status()[0], d3ox.RUNNING)

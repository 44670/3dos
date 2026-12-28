# SPDX-License-Identifier: GPL-3.0-only
"""Boot the actual SD download on an empty console, with no sibling project."""

import hashlib
import os
import struct
import tempfile
import unittest
import zipfile
from collections import deque
from pathlib import Path

import d3ox
import release
import wifi_release
from fixture import BASE, BOOT, MENU_BASE, fat_card, u32, word
from power_fixture import Power
from sdk_fixture import App, pages
from unicorn import UC_HOOK_MEM_WRITE

FIRM = "luma/payloads/3dos.firm"
MENU = "3dos/menu.3dox"
KEYS = "3dos/hello.3dox"
RACE = "3dos/race.3dox"
PLAYER = "3dos/subsystems/wemu.3dox"
GAMES = "3dos/games/windows/README.txt"
WINMINE = "3dos/games/windows/demos/winmine.exe"


def frame(m, key=0):
    m.keys(key)
    m.pico.stop_on_idle = False
    target = len(m.display.frames) + 1
    m.display.stop_at = target
    m.a11.emu_start(m.pc(), 0x28000000, timeout=30_000_000)
    assert len(m.display.frames) == target and not m.display.stop_at, hex(m.pc())


def launch(m):
    # A large image can show several menu progress frames before handoff.
    # Wait for the first frame drawn with the application's own page table.
    for step in range(64):
        frame(m, 1 if step == 0 else 0)
        l1 = m.a11.cpr_read(15, 0, 2, 0, 0, 0, False) & ~0x3FFF
        if BASE <= l1 < BASE + d3ox.LIMIT:
            return l1
    raise AssertionError("The menu did not hand off to the application")


class ReleaseTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with zipfile.ZipFile(release.OUTPUT) as archive:
            assert archive.testzip() is None
            cls.files = {name: archive.read(name) for name in archive.namelist()}
            assert len(cls.files) == len(archive.namelist())

    def test_exact_layout_and_notices(self):
        files = self.files
        self.assertCountEqual(
            files,
            (
                FIRM,
                MENU,
                KEYS,
                RACE,
                PLAYER,
                GAMES,
                WINMINE,
                wifi_release.SETTINGS,
                wifi_release.LIBRARY,
                "3dos/README.txt",
                "3dos/COPYING.txt",
                "3dos/fonts/mono12.bin",
                "3dos/fonts/NOTICES.txt",
            ),
        )
        self.assertIn(files["3dos/fonts/mono12.bin"], files[PLAYER])
        self.assertIn(files["3dos/fonts/NOTICES.txt"], files["3dos/COPYING.txt"])
        self.assertEqual(
            hashlib.sha256(files[WINMINE]).hexdigest(), release.WINMINE_HASH
        )
        self.assertIn(b"winmine.exe", files[GAMES])
        self.assertIn(b"race.3dox", files["3dos/README.txt"])
        image = wifi_release.firmware(wifi_release.FIRMWARE, verify=True)
        adapter = files[wifi_release.LIBRARY]
        self.assertTrue(adapter.startswith(b"!<arch>\n"))
        self.assertEqual(adapter.count(image), 1)
        self.assertEqual(files[wifi_release.SETTINGS].count(image), 1)
        self.assertIn(b"d3_3ds_wifi_set_tx_rate", adapter)
        self.assertNotIn(b"WiFi password", adapter)
        self.assertNotIn(image, files[MENU])
        self.assertIn(b"libd3wifi.a", files["3dos/README.txt"])
        for name in (MENU, KEYS, RACE, PLAYER, wifi_release.SETTINGS):
            image = files[name]
            d3ox.check(image)
            self.assertEqual(
                d3ox.image_base(image), MENU_BASE if name == MENU else BASE
            )
            self.assertNotIn(b"/.rustup/toolchains/", image)
            self.assertNotIn(str(Path.cwd()).encode(), image)
            if name not in (MENU, wifi_release.SETTINGS):
                self.assertEqual(image[40:44], d3ox.ICON_MAGIC)
        # The travel wave table is generated at launch. Keep it out of
        # the payload and the BSS clear, but include it in the RAM budget.
        reservation = d3ox.parse_header(files[RACE]).segments[-1]
        self.assertEqual(reservation.flags, d3ox.NOINIT)
        self.assertGreater(reservation.memory_size, 0)
        firm = files[FIRM]
        self.assertEqual(firm[:4], b"FIRM")
        self.assertEqual(
            struct.unpack_from("<II", firm, 8), (BOOT + 0x1400, 0x08008000)
        )
        for i in (0, 1):
            start, _, n, _, digest = struct.unpack_from("<4I32s", firm, 64 + i * 48)
            self.assertEqual(hashlib.sha256(firm[start : start + n]).digest(), digest)
        copying = files["3dos/COPYING.txt"]
        self.assertIn(b"Exozone Racing", copying)
        for name in ("LICENSES/GPL-3.0.txt", "vendor/reactos/README.md"):
            self.assertIn(Path(name).read_bytes(), copying)
        self.assertIn(b"GNU LESSER GENERAL PUBLIC LICENSE", copying)
        self.assertIn(b"Apache License", copying)
        for crate in ("encoding_rs", "typed-path", "sha2", "dlmalloc", "smoltcp"):
            self.assertIn(f"https://crates.io/crates/{crate}/".encode(), copying)
        self.assertIn(
            b"https://github.com/44670/3dos/releases", files["3dos/README.txt"]
        )
        self.assertIn(b"https://github.com/44670/wemu", copying)
        for name in ("3dos-source.zip", "wemu-source.zip"):
            self.assertNotIn(name.encode(), copying + files["3dos/README.txt"])
        for name in ("mono12.bin", "NOTICES.txt"):
            self.assertEqual(
                Path("vendor/fusion-pixel", name).read_bytes(),
                files["3dos/fonts/" + name],
            )

    def boot(self):
        # Use the archive's exact files, including ignored distribution materials.
        files = self.files
        tree = {}
        for name, contents in files.items():
            if name == FIRM:
                continue
            path = Path(name).relative_to("3dos")
            dest = tree
            for part in path.parts[:-1]:
                dest = dest.setdefault(part, {})
            dest[path.name] = contents
        with tempfile.TemporaryDirectory(dir="tmp") as tmp:
            firm = Path(tmp).resolve() / "3dos.firm"
            firm.write_bytes(files[FIRM])
            return App("menu", image=files[MENU], disk=fat_card(files=tree), firm=firm)

    def test_browser_race_and_return(self):
        m = self.boot()
        m.mcu.slider = 180
        m.display.gpu = True
        m.a11.mem_map(0x10401000, 4096)
        m.a11.mem_write(0x10141200, u32(0x1007F))

        # Complete fills, transfers and command lists immediately. The ARM
        # model verifies launch and scanout ownership, without drawing pixels.
        engines = {0x1C: 26, 0x2C: 27, 0xC18: 30, 0x1000: 31, 0x18F0: 31}

        def complete(uc, access, addr, size, value, ctx):
            engine = engines.get(addr - 0x10400000)
            if engine is not None:
                mask = 1 << engine
                pending = m.display.reg(0x34)
                m.display.regs[0x34:0x38] = u32(
                    pending | mask if value else pending & ~mask
                )

        m.a11.hook_add(UC_HOOK_MEM_WRITE, complete, None, 0x1040001C, 0x104018F0)
        # Move past games, subsystems and hello to race.
        for key in (0, 128, 0, 128, 0, 128):
            frame(m, key)
        l1 = launch(m)
        frame(m)
        self.assertEqual(m.a11.mem_read(BASE, 64), self.files[RACE][0x10000:0x10040])
        # The default maps all 127 sections directly. A compact build can
        # split only the section straddling the protection boundary.
        code, data = d3ox.parse_header(self.files[RACE]).segments[:2]
        section = 1 << 20
        align = 4096 if os.environ.get("D3_SMALL_PAGES") == "1" else section
        self.assertEqual(
            data.address, (code.address + code.file_size + align - 1) & -align
        )
        for addr in range(BASE, BASE + d3ox.LIMIT, section):
            desc = word(m.a11, l1 + 4 * (addr >> 20))
            if addr < data.address < addr + section:
                self.assertEqual(desc & 1023, 1)
                entry = (desc & ~1023) + 4 * ((data.address - addr) >> 12)
                self.assertEqual(word(m.a11, entry - 4), (data.address - 4096) | 0x65E)
                self.assertEqual(word(m.a11, entry), data.address | 0x45E)
            else:
                attrs = 0x1940E if addr < data.address else 0x1140E
                self.assertEqual(desc, addr | attrs)
        self.assertTrue(m.display.last_stereo)
        self.assertTrue(
            all(0x18000000 <= page < 0x18600000 for page in m.display.frames[-1])
        )
        frame(m, 4)  # SELECT returns through the SDK.
        self.assertFalse(m.display.last_stereo)
        self.assertEqual(m.display.frames[-1], pages(1))
        self.assertEqual(word(m.a11, 0x200E001C), 2)
        focus = word(m.a11, 0x200E0024)
        self.assertEqual(m.a11.mem_read(focus, 16), b"/3dos/race.3dox\0")
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_cold_browser_piano_subsystem_and_usb(self):
        files = self.files
        m = self.boot()
        m.mcu.model = 4
        power = Power(m, image=files[MENU])
        power.writes = deque(maxlen=0)
        frame(m)
        self.assertFalse(m.pico.commands)
        # The initial selection is games. Advance through subsystems to hello.
        frame(m, 128)
        frame(m)
        frame(m, 128)
        launch(m)
        self.assertEqual(m.a11.mem_read(BASE, 64), files[KEYS][0x10000:0x10040])
        frame(m)
        frame(m, 1)  # Piano is the first demo.
        frame(m)
        frame(m, 1)
        self.assertEqual(word(m.a11, 0x10103400) & 0xFFFF, 0xD840)
        frame(m, 4)
        self.assertEqual(m.a11.mem_read(MENU_BASE, 64), files[MENU][0x10000:0x10040])
        frame(m, 64)  # subsystems
        frame(m, 1)
        frame(m)
        # A directly selected subsystem waits for a path. Returning to the
        # browser restores its selection without starting the wide display.
        for _ in range(2):
            launch(m)
            self.assertEqual(m.a11.mem_read(BASE, 64), files[PLAYER][0x10000:0x10040])
            self.assertEqual(m.display.reg(0x45C) & 0xFFFF, 400)
            self.assertEqual(m.mcu.raw_bytes, 0)
            self.assertEqual(word(m.a11, 0x200E0000 + 28), 1)
            reads = len(m.sd.reads)
            frame(m)
            self.assertEqual(len(m.sd.reads), reads)
            # The lower screen offers a return button.
            self.assertEqual(m.pixel(1, 32, 170), 0x1126)
            frame(m, 2)
            self.assertEqual(m.display.reg(0x45C) & 0xFFFF, 400)
            self.assertEqual(word(m.a11, 0x200E0000 + 28), 2)
        self.assertFalse(m.pico.commands or m.sd.writes)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        for key in (8, 128, 1):
            frame(m, key)
        m.keys(0)
        m.run()
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        self.assertEqual(d3ox.reload_app(m, files[KEYS])[3:], d3ox.check(files[KEYS]))
        frame(m)
        reads = len(m.sd.reads)
        m.keys(4)  # A direct USB launch exits to the loader even with a menu installed.
        # USB polling can precede the next button sample and the return from main.
        self.assertEqual(d3ox.wait_for(m, d3ox.STOPPED)[:2], (d3ox.STOPPED, 5))
        self.assertIn(b"Application exited", d3ox.logs(m)[1])
        self.assertEqual(m.display.reg(0x470), 0x80341)
        self.assertEqual(len(m.sd.reads), reads)
        self.assertEqual(d3ox.reset(m)[0], 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)

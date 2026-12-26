# SPDX-License-Identifier: GPL-3.0-only
"""Drive the browser, settings panel and SD-to-USB transition on both ARM cores."""

import gc
import unittest
from pathlib import Path

import d3ox
from fixture import BASE, BOOT, fat_card, u32, word
from power_fixture import CLEAN_LINE, CTRL, INV_LINE, Power
from sdk_fixture import App
from test_switch import KEYS, MENU, NAMES, PATH, SCRATCH, args, call, execute, menu
from unicorn import UC_HOOK_MEM_WRITE

A, B, SELECT, START = 1, 2, 4, 8
RIGHT, LEFT, UP, DOWN, X = 16, 32, 64, 128, 1024
LIGHTS = (0x10202240, 0x10202A40)
GATE = BOOT + 80
WEMU = b"/3dos/subsystems/wemu.3dox"
BROWSER = b"/3dos/menu.3dox"


def step(m, key=0, *, touch=None):
    m.keys(key)
    m.spi.pen(
        (round(touch[0] * 4095 / 319), round(touch[1] * 4095 / 239)) if touch else None
    )
    m.frame()


def screen(m, lcd=1):
    return bytes(m.a11.mem_read(m.display.frames[-1][lcd], (320 if lcd else 400) * 480))


def lights(m):
    return [word(m.a11, address) for address in LIGHTS]


def make_menu(files):
    m = App("menu", disk=fat_card(MENU, files=files))
    step(m)
    return m


def launch_pair(files, paths, *, debug=False):
    # Start a separate caller over USB with the real menu on its SD.
    m = App("hello", usb=True, disk=fat_card(MENU, files=files), debug=debug)
    step(m)
    execute(m, BROWSER, paths, owner="hello", success=True)
    step(m)
    return m


class MenuTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_utf8_menu_pixels_cache_launch_and_return(self):
        font = Path("vendor/fusion-pixel/mono12.bin").read_bytes()
        # The first two glyphs need the SD file, the rest are resident.
        stem = "\U00030021힣中遊あ"
        name = stem + ".3dox"
        m = make_menu({"fonts": {"mono12.bin": font}, name: KEYS})
        reads = list(m.sd.reads)
        step(m, DOWN)
        step(m)
        self.assertEqual(m.sd.reads, reads)
        self.assertEqual(word(m.a11, NAMES["FatFs"]), 0)
        for i, ch in enumerate(stem):
            offset = next(
                n
                for n in range(0, len(font), 21)
                if int.from_bytes(font[n : n + 3], "big") >> 1 == ord(ch)
            )
            bits = int.from_bytes(font[offset + 3 : offset + 21], "big")
            for y in range(12):
                for x in range(12):
                    lit = bits >> (143 - 12 * y - x) & 1
                    pixel = m.pixel(1, 54 + 24 * i + 2 * x, 73 + 2 * y)
                    self.assertEqual(pixel == 0xFFBC, bool(lit), (ch, x, y))
        path = ("/3dos/" + name).encode()
        self.assertEqual(call(m, "d3_list_apps", SCRATCH, 1), 1)
        self.assertEqual(m.a11.mem_read(SCRATCH, len(path) + 1), path + b"\0")
        step(m, A)
        self.assertEqual(args(m.a11), [path])
        step(m, SELECT)
        self.assertEqual(args(m.a11), [BROWSER, path])
        step(m)
        step(m, A)
        self.assertEqual(args(m.a11), [path])
        self.assertFalse(m.sd.writes)

    def test_resident_glyphs_and_missing_font(self):
        m = make_menu({})
        codes = [ord(c) for c in "あ中한"]
        m.a11.mem_write(SCRATCH, b"".join(map(u32, codes)))
        out = SCRATCH + 32
        reads = list(m.sd.reads)
        self.assertEqual(call(m, "d3_3ds_load_glyphs", SCRATCH, out, len(codes)), 1)
        self.assertEqual(m.sd.reads, reads)
        self.assertEqual(m.a11.mem_read(out + 26, 1), b"\x0c")
        self.assertEqual(m.a11.mem_read(out + 26 + 8, 2), b"\xfe\x0f")
        m.a11.mem_write(SCRATCH, u32(0xD7A3))
        self.assertEqual(call(m, "d3_3ds_load_glyphs", SCRATCH, out, 1), 0)
        self.assertEqual(m.a11.mem_read(out + 2, 4), b"\xff\x0f\x01\x08")
        self.assertEqual(word(m.a11, NAMES["FatFs"]), 0)

    def test_page_changes_reuse_sd_glyphs(self):
        font = Path("vendor/fusion-pixel/mono12.bin").read_bytes()
        names = {f"{i}힣": {} for i in range(6)}
        m = make_menu({"fonts": {"mono12.bin": font}, "games": names})
        step(m, A)
        step(m)
        before = screen(m)
        reads = list(m.sd.reads)
        step(m, RIGHT)
        self.assertNotEqual(screen(m), before)
        step(m, LEFT)
        self.assertEqual(screen(m), before)
        # One mount per page for the icon scan. No glyph data reads.
        self.assertTrue(m.sd.reads[len(reads) :])
        self.assertTrue(all(n == 1 for _, n in m.sd.reads[len(reads) :]))

    def test_two_paths_launch_then_return_once_without_passing_extra_args(self):
        target = b"/3dos/Games/First Game.3DOX"
        after = b"/3dos/My Launcher.3dox"
        files = {"Games": {"First Game.3DOX": KEYS}, "My Launcher.3dox": KEYS}
        for debug in (False, True):
            with self.subTest(debug=debug):
                m = launch_pair(files, [target, after], debug=debug)
                self.assertEqual(args(m.a11), [target])
                step(m, SELECT)
                self.assertEqual(args(m.a11), [after])
                step(m)
                step(m, SELECT)
                self.assertEqual(args(m.a11), [BROWSER, after])
                step(m)
                step(m, A)
                self.assertEqual(args(m.a11), [after])
                self.assertFalse(m.sd.writes)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_explicit_focus_cancels_a_pending_return(self):
        other = b"/3dos/Other.3dox"
        files = {"hello.3dox": KEYS, "Other.3dox": KEYS}
        m = launch_pair(files, [PATH, other])
        self.assertEqual(args(m.a11), [PATH])
        execute(m, BROWSER, [b"keys"], owner="hello", success=True)
        step(m)
        self.assertEqual(args(m.a11), [BROWSER, b"keys"])
        step(m, A)
        self.assertEqual(args(m.a11), [PATH])
        step(m, SELECT)
        self.assertEqual(args(m.a11), [BROWSER, PATH])

    def test_same_image_can_run_twice_without_looping(self):
        for after in (PATH, BROWSER):
            with self.subTest(after=after):
                m = launch_pair({"hello.3dox": KEYS}, [PATH, after])
                self.assertEqual(args(m.a11), [PATH])
                step(m, SELECT)
                if after == PATH:
                    self.assertEqual(args(m.a11), [PATH])
                    step(m)
                    step(m, SELECT)
                self.assertEqual(args(m.a11), [BROWSER, PATH])

    def test_bad_forward_launch_falls_back_to_the_browser(self):
        other = b"/3dos/Other.3dox"
        for pair in (
            [PATH, b"relative.3dox"],
            [b"/3dos/missing.3dox", PATH],
            [PATH, b"/3dos/missing.3dox"],
            [PATH, other],
        ):
            with self.subTest(pair=pair):
                files = {"hello.3dox": KEYS, "Other.3dox": b"bad"}
                m = launch_pair(files, pair)
                if pair == [PATH, other]:
                    self.assertEqual(args(m.a11), [PATH])
                    step(m, SELECT)
                    self.assertEqual(args(m.a11), [BROWSER, PATH])
                else:
                    self.assertEqual(args(m.a11), [BROWSER, *pair])
                step(m)
                step(m, A)
                self.assertEqual(args(m.a11), [PATH])
                step(m, SELECT)
                self.assertEqual(args(m.a11), [BROWSER, PATH])
                self.assertFalse(m.sd.writes)

    def test_held_chainloader_buttons_leave_the_browser_visible(self):
        m = menu()
        step(m, A | START)
        before = screen(m)
        step(m, A | START)
        step(m)
        self.assertEqual(screen(m), before)
        self.assertFalse(m.pxi_requests or m.pico.commands)
        self.assertEqual(word(m.a11, 0x200E0000), 0)
        step(m, START)
        self.assertNotEqual(screen(m), before)

    def test_directory_api_and_usb_respect_the_sd_guard(self):
        m = menu()
        step(m)
        directory, path, out = SCRATCH, SCRATCH + 32, SCRATCH + 64
        m.a11.mem_write(directory, b"/3dos\0")
        m.a11.mem_write(path, PATH + b"\0")
        m.a11.mem_write(out, b"!" * 208)
        reads = list(m.sd.reads)
        self.assertEqual(call(m, "d3_read_dir", 0, out, 1), -1)
        self.assertEqual(call(m, "d3_read_dir", directory, 0, 1), -2)
        self.assertEqual(call(m, "d3_read_dir", directory, out, -1), -2)
        self.assertEqual(call(m, "d3_metadata", 0, out), -1)
        self.assertEqual(call(m, "d3_metadata", path, 0), -2)
        self.assertEqual(call(m, "d3_with_mount", 0, 0), -2)
        busy = next(addr for key, addr in NAMES.items() if key.endswith("SD_BUSY"))
        m.a11.mem_write(busy, b"\1")
        self.assertEqual(call(m, "d3_read_dir", directory, out, 1), -12)
        self.assertEqual(call(m, "d3_metadata", path, out), -12)
        self.assertEqual(call(m, "d3_read_icon", path, out), -12)
        self.assertEqual(call(m, "d3_3ds_enter_usb_debug"), -12)
        m.a11.mem_write(busy, b"\0")
        self.assertFalse(m.pxi_requests or m.pico.commands)
        self.assertEqual(m.sd.reads, reads)
        self.assertEqual(m.a11.mem_read(out, 208), b"!" * 208)
        self.assertEqual(call(m, "d3_read_dir", directory, 0, 0), 2)
        self.assertEqual(call(m, "d3_read_dir", directory, out, 1), 2)
        self.assertEqual(word(m.a11, out), len(MENU))
        self.assertEqual(call(m, "d3_metadata", path, out), 0)
        self.assertEqual(word(m.a11, out), len(KEYS))
        self.assertEqual(m.a11.mem_read(out + 5, 11), b"hello.3dox\0")
        self.assertEqual(m.a11.mem_read(out + 104, 104), b"!" * 104)
        self.assertEqual(word(m.a11, NAMES["FatFs"]), 0)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_root_app_folder_and_icon_share_one_mount(self):
        m = make_menu({"Piano": {"Piano.3DOX": KEYS, "data.bin": b"assets"}})
        self.assertEqual(m.sd.cmds.count((0x300, 0)), 2)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(word(m.a11, NAMES["FatFs"]), 0)
        self.assertFalse(m.sd.writes)
        # Pixel (2, 2) in the icon is visible on both screens.
        c = int.from_bytes(KEYS[512 + 100 : 512 + 102], "little")
        self.assertTrue(c & 0x8000)
        rgb = ((c & 0x7FE0) << 1) | ((c >> 4) & 32) | (c & 31)
        self.assertEqual(m.pixel(1, 24, 41), rgb)
        self.assertEqual(m.pixel(0, 40, 93), rgb)
        self.assertEqual(m.pixel(1, 22, 39), m.pixel(1, 21, 39))
        reads = list(m.sd.reads)
        for key in (0, START, LEFT, RIGHT, B, 0):
            step(m, key)
        self.assertEqual(m.sd.reads, reads)
        step(m, A)
        self.assertEqual(args(m.a11), [b"/3dos/Piano/Piano.3dox"])
        # Launch and the application's independent stick calibration lookup.
        self.assertEqual(m.sd.cmds.count((0x300, 0)), 4)
        self.assertEqual(
            m.a11.mem_read(BASE, 32), KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 32]
        )

    def test_nested_exe_uses_the_chosen_path_as_one_argument(self):
        # A debug-capable 3DOX stands in for the subsystem at the handoff.
        path = b"/3dos/games/windows/Two words/Game/PLAY NOW.ExE"
        files = {
            "games": {
                "windows": {
                    "Two words": {
                        "Game": {
                            "other.exe": b"ignored",
                            "PLAY NOW.ExE": b"selected",
                            "PLAY NOW.wemu.aot": b"not a browser entry",
                        }
                    }
                }
            },
            "subsystems": {"wemu.3dox": KEYS},
        }
        m = make_menu(files)
        for _ in range(4):
            step(m, A)
            step(m)
        step(m, DOWN)
        before = screen(m)
        step(m, START)
        step(m, B)
        self.assertEqual(screen(m), before)
        step(m, X)
        self.assertEqual(screen(m), before)
        step(m, touch=(123, 84))
        self.assertEqual(args(m.a11), [WEMU, path])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        m.a11.mem_write(SCRATCH, path + b"\0")
        m.a11.mem_write(SCRATCH + 256, u32(SCRATCH))
        call(m, "d3_return_to_menu", 1, SCRATCH + 256, owner="hello", success=True)
        step(m)
        self.assertEqual(screen(m), before)
        step(m, A)
        self.assertEqual(args(m.a11), [WEMU, path])
        self.assertFalse(m.sd.writes)

    def test_local_player_supplies_the_icon_and_handles_every_sibling_exe(self):
        m = make_menu(
            {
                "games": {
                    "one.exe": b"one",
                    "Two words.EXE": b"two",
                    "Wemu.3DOX": KEYS,
                },
                "subsystems": {"wemu.3dox": b"bad default"},
            }
        )
        step(m, A)
        step(m)
        color = int.from_bytes(KEYS[612:614], "little")
        rgb = ((color & 0x7FE0) << 1) | ((color >> 4) & 32) | (color & 31)
        self.assertEqual(m.pixel(1, 24, 41), rgb)
        step(m, DOWN)
        self.assertEqual(m.pixel(0, 40, 93), rgb)
        step(m, A)
        self.assertEqual(
            args(m.a11),
            [b"/3dos/games/Wemu.3DOX", b"/3dos/games/Two words.EXE"],
        )
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))

    def test_bad_local_player_does_not_fall_through_or_affect_a_subfolder(self):
        m = make_menu(
            {
                "games": {
                    "nested": {"B.exe": b"two"},
                    "A.exe": b"one",
                    "wemu.3dox": b"damaged",
                },
                "subsystems": {"wemu.3dox": KEYS},
            }
        )
        step(m, A)
        step(m, DOWN)
        before = screen(m, 0)
        step(m, A)
        self.assertNotEqual(screen(m, 0), before)
        self.assertEqual(word(m.a11, 0x200E0000), 0)
        for key in (UP, A, 0, A):
            step(m, key)
        self.assertEqual(args(m.a11), [WEMU, b"/3dos/games/nested/B.exe"])

    def test_folder_without_matching_app_and_parent_cursor(self):
        m = make_menu({"A": {}, "B": {"Other.3dox": KEYS}, "Z.3dox": KEYS})
        step(m, DOWN)
        root = screen(m)
        step(m, A)
        self.assertNotEqual(screen(m), root)
        step(m, B)
        self.assertEqual(screen(m), root)
        step(m)
        step(m, B)
        step(m)
        sd_root = screen(m)
        self.assertNotEqual(sd_root, root)
        step(m, B)
        self.assertEqual(screen(m), sd_root)
        step(m, A)
        step(m, DOWN)
        step(m, A)
        step(m)
        step(m, A)
        self.assertEqual(args(m.a11), [b"/3DOS/B/Other.3dox"])

    def test_missing_subsystem_stays_in_browser_and_paging_reads_once(self):
        files = {f"Program {i}.exe": b"PE" for i in range(8)}
        last = "Z" * 27 + ".3dox"
        files[last] = KEYS
        m = make_menu(files)
        before = screen(m, 0)
        step(m, A)
        self.assertNotEqual(screen(m, 0), before)
        self.assertEqual(word(m.a11, 0x200E0000), 0)
        self.assertFalse(m.pico.commands)
        mounts = m.sd.cmds.count((0x300, 0))
        step(m, touch=(280, 220))
        for _ in range(3):
            step(m)
            step(m, DOWN)
        self.assertEqual(m.sd.cmds.count((0x300, 0)), mounts + 1)
        step(m, A)
        self.assertEqual(args(m.a11), [b"/3dos/" + last.encode()])

    def test_settings_do_not_write_until_adjusted_and_never_probe_on_drag(self):
        m = menu()
        step(m)
        writes = []
        self.assertEqual(lights(m), [55, 119])
        for addr in LIGHTS:
            m.a11.hook_add(
                UC_HOOK_MEM_WRITE,
                lambda u, t, a, s, v, c: writes.append(v),
                None,
                addr,
                addr + 7,
            )
        home = screen(m)
        step(m, START)
        step(m, START)
        self.assertFalse(writes)
        self.assertEqual(call(m, "d3_brightness"), 50)
        self.assertNotEqual(screen(m), home)
        step(m, LEFT)
        self.assertEqual(lights(m), [44, 95])
        step(m, RIGHT)
        self.assertEqual(lights(m), [55, 119])
        step(m, touch=(40, 86))
        self.assertEqual(lights(m), [15, 32])
        step(m, touch=(280, 140))
        self.assertEqual(lights(m), [143, 310])
        step(m, touch=(160, 87))
        self.assertEqual(lights(m), [55, 119])
        step(m)
        step(m, START)
        self.assertEqual(screen(m), home)
        self.assertFalse(m.pxi_requests or m.pico.commands)
        self.assertFalse(m.sd.writes)  # Back to the original level.
        self.assertTrue(all(15 <= v <= 310 for v in writes))

    def test_brightness_is_saved_on_close_and_restored_on_boot(self):
        for close in (B, START, (264, 20)):
            with self.subTest(close=close):
                m = menu()
                step(m)
                step(m, START)
                step(m, touch=(165, 86))
                step(m, touch=(280, 86))
                step(m)
                self.assertEqual(lights(m), [143, 310])
                self.assertFalse(m.sd.writes)
                if isinstance(close, tuple):
                    step(m, touch=close)
                else:
                    step(m, close)
                self.assertTrue(m.sd.writes)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                reboot = App("menu", disk=m.sd.disk)
                step(reboot)
                self.assertEqual(call(reboot, "d3_brightness"), 100)
                self.assertEqual(lights(reboot), [143, 310])
                self.assertFalse(reboot.sd.writes)

    def test_brightness_preserves_unrelated_settings(self):
        config = b"# Panel\r\nbrightness = 100  # Day\r\n[game]\r\nbrightness = 81\r\n"
        m = make_menu({"settings.toml": config})
        self.assertEqual(lights(m), [143, 310])
        step(m, START)
        step(m, touch=(40, 86))
        step(m)
        step(m, B)
        expected = config.replace(b"100", b"0")
        m.a11.mem_write(SCRATCH, b"/3dos/settings.toml\0")
        dest = SCRATCH + 256
        self.assertEqual(call(m, "d3_read_file", SCRATCH, dest, 256), len(expected))
        self.assertEqual(m.a11.mem_read(dest, len(expected)), expected)
        reboot = App("menu", disk=m.sd.disk)
        step(reboot)
        self.assertEqual(lights(reboot), [15, 32])

    def test_brightness_keeps_invalid_or_protected_files_intact(self):
        for config, level in (
            (b"brightness = 101\n", 50),
            (b"brightness = 60\nbrightness = 70\n", 50),
            (b'notes = """\nbrightness = 81\n"""\n', 50),
            (b"brightness = 90\n" + b"#" * 4096, 50),
            (b"brightness = 30\n", 30),
        ):
            with self.subTest(level=level, size=len(config)):
                m = make_menu({"settings.toml": config})
                self.assertEqual(call(m, "d3_brightness"), level)
                m.sd.writable = level != 30
                for key in (START, RIGHT, B):
                    step(m, key)
                self.assertFalse(m.sd.writes)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                self.assertTrue(word(m.a11, NAMES["message"]))

    def test_brightness_is_saved_before_sd_handoff(self):
        m = menu()
        for key in (0, START, RIGHT, DOWN, 0, DOWN, A):
            step(m, key)
        self.assertEqual(args(m.a11), [PATH, b"inputs"])
        self.assertTrue(m.sd.writes)
        self.assertEqual(lights(m), [68, 147])
        reboot = App("menu", disk=m.sd.disk)
        step(reboot)
        self.assertEqual(call(reboot, "d3_brightness"), 60)

    def test_wifi_settings_handoff_and_return(self):
        for tapped in (True, False):
            with self.subTest(tapped=tapped):
                m = make_menu({"__sys": {"wifi.3dox": KEYS}, "hello.3dox": KEYS})
                self.assertEqual(word(m.a11, NAMES["count"]), 1)
                step(m, START)
                if tapped:
                    step(m, touch=(150, 185))
                else:
                    for key in (UP, 0, UP, A):
                        step(m, key)
                path = b"/3dos/__sys/wifi.3dox"
                self.assertEqual(args(m.a11), [path])
                step(m, SELECT)
                self.assertEqual(args(m.a11), [BROWSER, path])
                step(m)
                step(m, A)
                self.assertEqual(args(m.a11), [path])
                self.assertFalse(m.sd.writes)

    def test_missing_wifi_helper_keeps_settings_open(self):
        m = menu()
        step(m)
        step(m, START)
        step(m, touch=(150, 185))
        self.assertTrue(word(m.a11, NAMES["message"]))
        step(m, B)
        step(m, A)
        self.assertEqual(args(m.a11), [PATH])
        self.assertFalse(m.sd.writes)

    def test_debug_handoff_dims_again_without_overwriting_the_saved_level(self):
        m = menu(debug=True)
        step(m)
        self.assertEqual(lights(m), [13, 13])
        step(m, START)
        step(m, touch=(280, 86))
        step(m)
        step(m, B)
        self.assertTrue(m.sd.writes)
        step(m)
        step(m, A)
        step(m)
        step(m, A)
        self.assertEqual(args(m.a11), [PATH])
        self.assertEqual(lights(m), [13, 13])
        reboot = App("menu", disk=m.sd.disk)
        step(reboot)
        self.assertEqual(lights(reboot), [143, 310])

    def test_failed_probe_keeps_menu_and_allows_retry(self):
        m = menu()
        m.a9.mem_write(0x10000010, b"\1")
        for key in (0, START, LEFT, DOWN, A, 0):
            step(m, key)
        self.assertEqual(m.pxi_requests, [2])
        self.assertFalse(m.pico.commands)
        self.assertEqual(lights(m), [44, 95])
        self.assertEqual(word(m.a11, GATE), BOOT + 0x1020)
        self.assertEqual(m.error, 0)
        m.a9.mem_write(0x10000010, b"\0")
        step(m)  # Let the browser sample the release after its status frame.
        step(m, A)
        m.keys(0)
        m.run()
        self.assertEqual(m.pxi_requests, [2, 2, 4, 6])
        self.assertEqual(lights(m), [44, 95])
        m.enumerate()
        self.assertEqual(lights(m), [13, 13])

    def test_bad_id_timeout_and_unavailable_firm_do_not_start_usb(self):
        for case, expected in (
            ("id", 0x53),
            ("timeout", 0x43),
            ("event", 0x57),
            ("old", -14),
        ):
            with self.subTest(case=case):
                m = menu()
                step(m)
                if case == "id":
                    m.pico.id = 0x11223344
                elif case == "timeout":
                    m.ignore_pxi = True
                elif case == "event":
                    m.pico.events.extend([0xFFFFFFFF] * 5)
                else:
                    m.a11.mem_write(GATE, bytes(4))
                self.assertEqual(call(m, "d3_3ds_enter_usb_debug"), expected)
                self.assertFalse(m.pico.control)
                self.assertEqual(m.error, 0)
                step(m, A)
                self.assertEqual(args(m.a11), [PATH])

    def test_menu_wakes_arm9_then_enters_usb_once_on_new_3ds(self):
        m = menu()
        power = Power(m, "menu")
        step(m)
        step(m, START)
        step(m, DOWN)
        self.assertFalse(m.pxi_requests or m.pico.commands)
        # A single bad event reply must not reinitialize the card or USB.
        m.pico.events.append(0xFFFFFFFF)
        step(m, A)
        m.keys(0)
        power.writes.clear()
        m.run()
        self.assertTrue(m.pico.connected)
        self.assertEqual(m.pxi_requests, [2, 4, 6])
        self.assertEqual((m.mailbox[0], m.irq_enable, m.irq_pending), (7, 0, 0))
        self.assertEqual(word(m.a11, GATE), 0)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        for line in (BOOT, BOOT + 32):
            self.assertEqual(power.writes.count((CLEAN_LINE, line)), 3)
            self.assertGreaterEqual(power.writes.count((INV_LINE, line)), 3)
        self.assertEqual(power.writes[-1], (CTRL, 0))
        m.enumerate()
        self.assertEqual(m.status(), (0, 0, 0, 0, 0))
        for image in (KEYS, MENU):
            self.assertEqual(d3ox.reload_app(m, image)[3:], d3ox.check(image))
            step(m)
        self.assertEqual(call(m, "d3_3ds_enter_usb_debug"), -14)
        self.assertEqual(d3ox.reset(m)[0], 0)
        self.assertEqual(sum(cmd[0] == 1 for cmd in m.pico.control), 1)
        self.assertEqual(m.pxi_requests, [2, 4, 6])

# SPDX-License-Identifier: GPL-3.0-only
"""Exercise real TOML associations and the subsystem picker on ARM11."""

import gc
import unittest

from fixture import BASE, fat_card, word
from test_menu import DOWN, LEFT, RIGHT, WEMU, A, B, X, make_menu, screen, step
from test_switch import KEYS, MENU, NAMES, SCRATCH, args, call

CONFIG = b"""# Installed beside ps1.3dox
extensions = [
    "cue", 'chd', # The list may span several lines.
    "CUE",
]
path = "games/ps1"
"""
PS1 = b"/3dos/subsystems/ps1.3dox"


def player(name, config=CONFIG):
    return {name + ".3dox": KEYS, name + ".toml": config}


def open_folder(m):
    step(m, A)
    step(m)


def assert_idle(m):
    assert word(m.a11, NAMES["FatFs"]) == 0
    assert m.sd.regs[0x24:0x26] == bytes(2)
    assert not m.sd.writes


class SubsystemTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_utf8_manifest_preference_and_game_argument(self):
        folder = "遊戲"
        title = "存档-日本語-한국어.cue"
        systems = {
            **player("other"),
            **player("模擬器", f'path="games/{folder}"\nextensions=["cue"]'.encode()),
        }
        m = make_menu({"games": {folder: {title: b"cue"}}, "subsystems": systems})
        open_folder(m)
        open_folder(m)
        step(m, A)
        step(m)
        step(m, A)
        self.assertEqual(
            args(m.a11),
            [
                "/3dos/subsystems/模擬器.3dox".encode(),
                f"/3dos/games/{folder}/{title}".encode(),
            ],
        )
        assert_idle(m)

    def test_unique_extensions_work_outside_the_preferred_folder(self):
        paths = {"disc 1.CuE": b"cue", "Disc 2.chd": b"chd", "unused.bin": b"data"}
        for index, name in enumerate(("disc 1.CuE", "Disc 2.chd")):
            m = make_menu({"games": paths, "subsystems": player("ps1")})
            open_folder(m)
            if index:
                step(m, DOWN)
            assert_idle(m)
            step(m, A)
            self.assertEqual(args(m.a11), [PS1, b"/3dos/games/" + name.encode()])
            assert_idle(m)

    def test_picker_prefers_longest_directory_prefix_but_waits_for_the_user(self):
        systems = {
            **player("arcade", b'path="games"\nextensions=["cue"]'),
            **player("ps1"),
            **player("other", b'path="games/ps"\nextensions=["cue"]'),
        }
        for accept, name in ((True, "ps1"), (False, "arcade")):
            m = make_menu(
                {
                    "games": {"PS1": {"Title": {"Game.cue": b"cue"}}},
                    "subsystems": systems,
                }
            )
            for _ in range(3):
                open_folder(m)
            before = screen(m)
            reads = list(m.sd.reads)
            step(m, A)
            self.assertNotEqual(screen(m), before)
            self.assertEqual(word(m.a11, 0x200E0000), 0)
            step(m, DOWN)
            step(m, B)
            self.assertEqual(screen(m), before)
            step(m, A)
            step(m)
            self.assertEqual(m.sd.reads, reads)
            if accept:
                step(m, A)
            else:
                step(m, touch=(111, 80))
            self.assertEqual(
                args(m.a11),
                [
                    f"/3dos/subsystems/{name}.3dox".encode(),
                    b"/3dos/games/PS1/Title/Game.cue",
                ],
            )
            assert_idle(m)

    def test_paging_and_local_override_follow_the_selected_system(self):
        systems = {}
        for i in range(7):
            systems.update(player("emu" + str(i)))
        m = make_menu(
            {
                "games": {"A.cue": b"cue", "Emu5.3DOX": KEYS},
                "subsystems": systems,
            }
        )
        open_folder(m)
        step(m, A)
        page = screen(m)
        step(m, RIGHT)
        self.assertNotEqual(screen(m), page)
        step(m, LEFT)
        self.assertEqual(screen(m), page)
        step(m, touch=(271, 222))
        step(m)
        step(m, A)
        self.assertEqual(args(m.a11), [b"/3dos/games/Emu5.3DOX", b"/3dos/games/A.cue"])
        assert_idle(m)

    def test_wemu_is_builtin_and_a_toml_file_cannot_replace_it(self):
        alternate = player("alt", b'path="games/other"\nextensions=["exe"]')
        systems = {
            "wemu.3dox": KEYS,
            "wemu.toml": b'path="games/other"\nextensions=["bin"]',
            **alternate,
        }
        m = make_menu({"games": {"windows": {"A.exe": b"PE"}}, "subsystems": systems})
        open_folder(m)
        open_folder(m)
        step(m, A)
        self.assertEqual(word(m.a11, 0x200E0000), 0)
        step(m)
        step(m, A)
        self.assertEqual(args(m.a11), [WEMU, b"/3dos/games/windows/A.exe"])

    def test_invalid_overlong_and_missing_images_do_not_claim_files(self):
        configs = [
            b'path="../outside"',
            b'path="games/ps1"\npath="other"',
            b'path="games/ps1"\nextra=1',
            b'path="games/ps1"\0ignored',
            b'path="games/ps1"' + b" " * 2048,
            b'path="/games/ps1"',
        ]
        systems = {"missing.toml": CONFIG}
        for i, path in enumerate(configs):
            systems.update(player(str(i), b'extensions=["cue"]\n' + path))
        systems.update(player("bad", b'path="games"\nextensions="cue"'))
        m = make_menu(
            {"games": {"A.cue": b"cue", "Z.3dox": KEYS}, "subsystems": systems}
        )
        open_folder(m)
        step(m, A)
        self.assertEqual(args(m.a11), [b"/3dos/games/Z.3dox"])
        self.assertEqual(m.a11.mem_read(BASE, 4), KEYS[65536:65540])
        assert_idle(m)

    def test_refresh_reloads_bindings_and_does_not_leak_file_handles(self):
        games = {"CD.cue": b"cue"}
        m = make_menu({"games": games})
        open_folder(m)
        m.sd.disk = fat_card(MENU, files={"games": games, "subsystems": player("ps1")})
        step(m, X)
        assert_idle(m)
        path = b"/3dos/subsystems/ps1.toml\0"
        buf = SCRATCH + 256
        m.a11.mem_write(SCRATCH, path)
        m.a11.mem_write(buf, b"!")
        self.assertEqual(call(m, "d3_read_file", SCRATCH, buf, len(CONFIG) - 1), -2)
        self.assertEqual(m.a11.mem_read(buf, 1), b"!")
        self.assertEqual(
            call(m, "d3_read_file", SCRATCH, buf, len(CONFIG)), len(CONFIG)
        )
        self.assertEqual(m.a11.mem_read(buf, len(CONFIG)), CONFIG)
        assert_idle(m)
        step(m, A)
        self.assertEqual(args(m.a11), [PS1, b"/3dos/games/CD.cue"])

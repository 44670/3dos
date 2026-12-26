# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the installed SDK's optional Wi-Fi build and the 3DOX entry points."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import d3ox
from d3sim import Simulator
from fixture import fat_card, word
from sdk_fixture import symbols


class WirelessAppTests(unittest.TestCase):
    def check_settings(self, image):
        def step(sim, key=0, point=None, frames=1):
            sim.input(keys=key, touch=point)
            sim.run(frames=frames)

        def tap(sim, x, y):
            step(sim, point=(x, y))
            step(sim)

        def type_digits(sim):
            for i in range(8):
                tap(sim, 20 + i * 31, 44)

        card = fat_card(files={"__sys": {"wifi.seed": bytes(range(64))}})
        names = symbols(str(image.resolve().with_suffix("")))
        with Simulator(image) as sim:
            sim.machine.sd.disk = card
            step(sim, frames=13)
            self.assertIn(b"count=6 saved=0", sim.log)
            self.assertFalse(sim.machine.sd.writes)
            tap(sim, 187, 14)
            self.assertEqual(word(sim.machine.a11, names["selected"]), 5)
            tap(sim, 137, 14)
            self.assertEqual(word(sim.machine.a11, names["selected"]), 0)
            tap(sim, 142, 83)
            self.assertIn(b"WiFi password", sim.log)
            tap(sim, 200, 218)  # Reject a short passphrase before writing.
            self.assertFalse(sim.machine.sd.writes)
            type_digits(sim)
            step(sim, 8, frames=4)
            self.assertIn(b"passed and saved", sim.log)
            self.assertTrue(sim.machine.sd.writes)
            self.assertNotIn(b"12345678", sim.log)
            card = sim.machine.sd.disk
        # A rejected edit must leave the original network usable after restart.
        with Simulator(image) as sim:
            sim.machine.sd.disk = card
            step(sim, frames=13)
            tap(sim, 236, 221)
            tap(sim, 132, 102)
            type_digits(sim)
            tap(sim, 268, 44)
            step(sim, 8, frames=4)
            self.assertIn(b"WiFi test failed", sim.log)
            self.assertNotIn(b"123456789", sim.log)
            card = sim.machine.sd.disk
        with Simulator(image) as sim:
            sim.machine.sd.disk = card
            step(sim, frames=13)
            self.assertIn(b"count=6 saved=1", sim.log)
            step(sim, 1)
            step(sim)
            self.assertIn(b"WiFi saved profile", sim.log)
            step(sim, 1, frames=4)
            self.assertIn(b"passed and saved", sim.log)
            step(sim)
            step(sim, 1)
            step(sim)
            tap(sim, 236, 221)
            tap(sim, 132, 155)
            self.assertIn(b"confirm forget", sim.log)
            step(sim, 2)
            step(sim)
            self.assertNotIn(b"profile removed", sim.log)
            tap(sim, 132, 155)
            tap(sim, 132, 87)
            self.assertIn(b"profile removed", sim.log)
            card = sim.machine.sd.disk
        with Simulator(image) as sim:
            sim.machine.sd.disk = card
            step(sim, frames=13)
            self.assertIn(b"count=6 saved=0", sim.log)
            sim.machine.sd.writable = False
            tap(sim, 142, 83)
            type_digits(sim)
            step(sim, 8, frames=4)
            self.assertIn(b"WiFi test failed", sim.log)
            self.assertFalse(sim.machine.sd.writes)
        for files in (
            {},
            {"wifi.seed": bytes(64)},
            {"wifi.seed": bytes(range(63))},
            {"wifi.seed": bytes(range(65))},
            {"wifi.seed": bytes(range(64)), "wifi.dat": b"D3W1" + bytes(99)},
            {"wifi.seed": bytes(range(64)), "wifi.dat": b"D3W1" + bytes([255]) * 100},
        ):
            with self.subTest(files=tuple(files)), Simulator(image) as sim:
                sim.machine.sd.disk = fat_card(files={"__sys": files})
                step(sim, frames=13)
                tap(sim, 142, 83)
                type_digits(sim)
                step(sim, 8, frames=4)
                self.assertIn(b"WiFi test failed", sim.log)
                self.assertFalse(sim.machine.sd.writes)

    def test_switch_modes_in_the_same_app_directory(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            app = Path(folder)
            shutil.copyfile("3ds/tests/wifi.c", app / "main.c")
            (app / "Makefile").write_text(
                "D3_APP := wireless\n"
                "D3_DEBUG := 1\n"
                "D3_CFLAGS := -Werror -I$(D3_SDK)\n"
                "include $(D3_SDK)/3dos.mk\n"
            )
            image = app / "build/wireless.3dox"
            env = os.environ.copy()
            for var in ("MAKEFLAGS", "MAKEOVERRIDES", "MFLAGS", "D3_WIRELESS"):
                env.pop(var, None)

            def build(*flags):
                command = [
                    "make",
                    "-sj4",
                    "d3app",
                    f"D3_SDK={Path('build/sdk').resolve()}",
                    *flags,
                ]
                subprocess.run(command, cwd=app, env=env, check=True)
                return image.read_bytes()

            baseline = build("D3_WIRELESS_ROOT=missing", "D3_WIFI_DEPS=missing")
            self.assertFalse((app / "build/wireless-wifi").exists())
            enabled = build("D3_WIRELESS=wifi")
            self.assertNotEqual(baseline, enabled)
            stopped = symbols(str(image.resolve().with_suffix("")))["stops"]
            with Simulator(image) as sim:
                sim.run()
                self.assertIn(b"TCP poll passed", sim.log)
                self.assertIn(b"Failed handoff kept the session", sim.log)
                self.assertEqual(word(sim.machine.a11, stopped), 2)
                self.assertEqual(sim.state[:2], (d3ox.STOPPED, 5))
            with Simulator(image) as sim:
                sim.machine.sd.disk = fat_card(Path("build/menu.3dox").read_bytes())
                sim.run(frames=1)
                self.assertIn(b"3DOS menu ready", sim.log)
                self.assertNotIn(b"Failed handoff", sim.log)
                self.assertEqual(word(sim.machine.a11, stopped), 2)
            self.assertEqual(build("D3_WIRELESS=none"), baseline)
            self.assertEqual(build("D3_WIRELESS=wifi"), enabled)
            self.assertEqual(build(), baseline)
            with Simulator(image) as sim:
                sim.run()
                self.assertIn(b"Wireless disabled", sim.log)
                self.assertEqual(sim.state[:2], (d3ox.STOPPED, 5))
            setup = Path("build/sdk/wireless/wifi/setup/main.c").resolve()
            adapter = Path("3ds/tests/wifi_settings.c").resolve()
            build(
                "D3_WIRELESS=wifi",
                "D3_APP=settings",
                "D3_WIFI_BUILD=build/wireless-wifi",
                f"D3_SOURCES={setup} {adapter}",
            )
            self.check_settings(app / "build/settings.3dox")


if __name__ == "__main__":
    unittest.main()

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


class WirelessAppTests(unittest.TestCase):
    def test_switch_modes_in_the_same_app_directory(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            app = Path(folder)
            shutil.copyfile("3ds/tests/wifi.c", app / "main.c")
            (app / "Makefile").write_text(
                "D3_APP := wireless\n"
                "D3_DEBUG := 1\n"
                "D3_CFLAGS := -Werror\n"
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
            with Simulator(image) as sim:
                sim.run()
                self.assertIn(b"TCP poll passed", sim.log)
                self.assertEqual(sim.state[:2], (d3ox.STOPPED, 5))
            self.assertEqual(build("D3_WIRELESS=none"), baseline)
            self.assertEqual(build("D3_WIRELESS=wifi"), enabled)
            self.assertEqual(build(), baseline)
            with Simulator(image) as sim:
                sim.run()
                self.assertIn(b"Wireless disabled", sim.log)
                self.assertEqual(sim.state[:2], (d3ox.STOPPED, 5))


if __name__ == "__main__":
    unittest.main()

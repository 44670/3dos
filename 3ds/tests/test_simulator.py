# SPDX-License-Identifier: GPL-3.0-only
"""Public simulator API. No app ELF, physical USB connection or mounted card."""

import gc
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import d3ox
from d3sim import Simulator
from fixture import BUILD, fat_card


def dimensions(png):
    return struct.unpack_from(">II", png, 16)


class SimulatorTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir="tmp")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def tearDown(self):
        gc.collect()

    def test_standalone_cli_without_symbols_or_devkit(self):
        app = self.root / "Keyboard.test.3dox"
        shutil.copyfile(BUILD / "hello.3dox", app)
        out = self.root / "screens"
        command = [
            sys.executable,
            "3ds/tools/d3sim.py",
            str(app),
            "--frames",
            "2",
            "--keys",
            "0x8",
            "--touch",
            "109",
            "169",
            "--circle",
            "-360",
            "230",
            "--new-3ds",
            "--cstick",
            "80",
            "0",
            "--zl",
            "--out-dir",
            str(out),
        ]
        subprocess.run(command, capture_output=True, check=True)
        self.assertIn("Input monitor", (out / "debug.log").read_text())
        report = json.loads((out / "sim.json").read_text())
        self.assertEqual(report["frames"], 2)
        self.assertTrue(report["new_3ds"])
        self.assertEqual(report["stop"], "frame")
        self.assertEqual(
            report["app_sha256"], hashlib.sha256(app.read_bytes()).hexdigest()
        )
        for name, width in (("top", 400), ("bottom", 320)):
            png = (out / f"{name}.png").read_bytes()
            self.assertEqual(dimensions(png), (width, 240))
            self.assertEqual(report["screens"][name], hashlib.sha256(png).hexdigest())
        self.assertNotEqual(
            subprocess.run(command, capture_output=True, check=False).returncode, 0
        )

    def test_pcm_completion_stop_repeat_and_clock_wrap(self):
        with Simulator(BUILD / "hello.3dox") as sim:
            m = sim.machine
            base = 0x10103400

            def start(channel, mode):
                register = base + 32 * channel
                m.a11.mem_write(register + 2, struct.pack("<H", 65536 - 1520))
                m.a11.mem_write(register + 16, struct.pack("<I", 2048))
                m.a11.mem_write(register, struct.pack("<H", mode))

            def status(channel):
                return int.from_bytes(m.a11.mem_read(base + 32 * channel, 2), "little")

            m.ticks = 0xFFFFF000
            start(0, 0xD840)
            start(1, 0xD440)  # Loop.
            start(8, 0xF003)  # Tone.
            start(31, 0xD840)
            m.ticks = (m.ticks + 12000) & 0xFFFFFFFF
            start(31, 0xD840)  # Replace a voice before its first deadline.
            m.ticks += 11221
            self.assertEqual(status(0), 0xD840)
            m.ticks += 1
            self.assertEqual(status(0), 0x1840)
            self.assertEqual(status(31), 0xD840)
            m.a11.mem_write(base + 31 * 32, bytes(2))
            m.ticks += 100000
            self.assertEqual(status(31), 0)
            self.assertEqual(status(1), 0xD440)
            self.assertEqual(status(8), 0xF003)
            report = sim.save(self.root / "sound")
            self.assertEqual((report["pcm_started"], report["pcm_completed"]), (3, 1))

    def test_input_and_frame_boundaries(self):
        with Simulator(BUILD / "hello.3dox") as sim:
            with self.assertRaises(ValueError):
                sim.input(touch=(320, 0))
            with self.assertRaises(ValueError):
                sim.input(zl=True)
            with self.assertRaises(ValueError):
                sim.input(cstick=(0, 32))
            sim.input(keys=8, touch=(109, 169), circle=(-360, 230))
            sim.run(frames=1)
            self.assertEqual(sim.machine.pixel(1, 109, 169), 0xFE8C)
            sim.input()
            sim.run(frames=2)
            self.assertEqual(len(sim.machine.display.frames), 3)
            self.assertNotEqual(sim.machine.pixel(1, 109, 169), 0xFE8C)

    def test_new_inputs_latch_with_the_other_controls(self):
        with Simulator(BUILD / "hello.3dox", new_3ds=True) as sim:
            with self.assertRaises(ValueError):
                sim.input(cstick=(128, 0))
            sim.input(keys=8, cstick=(100, 0), zl=True)
            sim.run(samples=1)
            sim.input(cstick=(0, 100), zr=True)
            sim.run(frames=1)
            gold = 0xFE8C
            self.assertEqual(sim.machine.pixel(0, 185, 160), gold)
            self.assertEqual(sim.machine.pixel(0, 28, 196), gold)
            self.assertNotEqual(sim.machine.pixel(0, 120, 196), gold)
            sim.run(frames=2)
            self.assertEqual(sim.machine.pixel(0, 172, 147), gold)
            self.assertNotEqual(sim.machine.pixel(0, 28, 196), gold)
            self.assertEqual(sim.machine.pixel(0, 120, 196), gold)

    def test_input_boundary_preserves_the_latched_sample(self):
        with Simulator(BUILD / "hello.3dox") as sim:
            with self.assertRaises(ValueError):
                sim.run(frames=1, samples=1)
            sim.input(keys=8, touch=(109, 169))
            sim.run(samples=1)
            self.assertEqual(sim.stop, "sample")
            self.assertEqual(sim.machine.spi.remaining, 0)
            sim.input()
            sim.run(frames=1)
            self.assertEqual(sim.machine.pixel(1, 109, 169), 0xFE8C)
            sim.run(samples=2)
            self.assertEqual(sim.machine.spi.fifo_reads, 3)
            self.assertNotEqual(sim.machine.pixel(1, 109, 169), 0xFE8C)

    def test_cooperative_debug_commands(self):
        with Simulator(BUILD / "hello.3dox") as sim:
            with self.assertRaises(RuntimeError):
                sim.command("state")
            sim.run(samples=2)
            self.assertIn(b"Demos", sim.command("state"))
            self.assertIn(b"Input accepted", sim.command("press A"))
            self.assertIn(b"Keyboard", sim.command("state"))
            self.assertIn(b"Input accepted", sim.command("press START"))
            self.assertIn(b"Inputs", sim.command("state"))
            sim.run(samples=1)

    def test_hello_orbit(self):
        with Simulator(BUILD / "hello.3dox") as sim:
            sim.input(touch=(115, 115))
            sim.run(frames=1)
            eyes = sim.screens()
            self.assertNotEqual(eyes["top"], eyes["right"])
            sim.input(keys=1)
            sim.run(frames=1)
            sim.input(touch=(40, 115))  # Zero eye separation.
            sim.run(frames=1)
            eyes = sim.screens()
            self.assertEqual(eyes["top"], eyes["right"])
            sim.input(keys=2)
            sim.run(frames=1)
            self.assertNotIn("right", sim.screens())

    def test_new_3ds_orbit_controls(self):
        with Simulator(BUILD / "hello.3dox", new_3ds=True) as sim:

            def frame(**inputs):
                sim.input(**inputs)
                sim.run(frames=1)

            frame(touch=(115, 115))
            frame(keys=1)  # Freeze both cameras.
            orbit = sim.screens()
            self.assertNotEqual(orbit["top"], orbit["right"])
            frame(keys=8)  # START shows different letters to each eye.
            chart = sim.screens()
            self.assertNotEqual(chart["top"], chart["right"])
            self.assertNotEqual(chart["top"], orbit["top"])
            frame(keys=8)  # Holding the button keeps the chart visible.
            self.assertEqual(sim.screens(), chart)
            frame()
            frame(keys=8)
            self.assertEqual(sim.screens(), orbit)
            frame(keys=1024)
            self.assertEqual(sim.screens(), chart)
            frame(touch=(40, 149))
            frame(touch=(280, 149))
            self.assertIn(b"Barrier 00\nBarrier 11", sim.log)
            frame()
            frame(touch=(260, 120))
            self.assertIn(b"Barrier fixed", sim.log)
            frame(keys=1024)
            self.assertEqual(sim.screens()["top"], orbit["top"])
            frame(touch=(40, 82))
            flat = sim.screens()
            self.assertEqual(flat["top"], flat["right"])
            frame(keys=2)
            self.assertNotIn("right", sim.screens())

    def test_wide_and_stereo(self):
        with Simulator(BUILD / "display.3dox") as sim:
            sim.run(frames=1)
            d3ox.send_line(sim.machine, "wide")
            sim.run(frames=1)
            self.assertEqual(dimensions(sim.screens()["top"]), (800, 240))
            d3ox.send_line(sim.machine, "stereo")
            sim.run(frames=1)
            frames = sim.screens()
            self.assertEqual(dimensions(frames["right"]), (400, 240))
            self.assertNotEqual(frames["right"], frames["top"])
            d3ox.send_line(sim.machine, "quit")
            sim.run()
            self.assertEqual(sim.machine.display.reg(0x470), 0x80341)
            self.assertEqual(sim.screens(), frames)

    def test_disposable_card_and_application_exit(self):
        card = self.root / "test.img"
        with card.open("wb") as stream:
            stream.truncate((2048 + 24000) * 512)
            # USB must still launch the requested app when the card has a menu.
            menu = (BUILD / "menu.3dox").read_bytes()
            for index, sector in fat_card(menu, fat32=False).items():
                stream.seek(index * 512)
                stream.write(sector)
        before = hashlib.sha256(card.read_bytes()).digest()
        with Simulator(BUILD / "sdk_memory.3dox", card=card) as sim:
            sim.run()
            self.assertIn(b"Page mappings passed", sim.log)
            self.assertIn(b"File resize passed", sim.log)
            self.assertTrue(sim.machine.sd.disk.changed)
            self.assertEqual(sim.state[:2], (d3ox.STOPPED, 5))
            self.assertEqual(sim.screens(), {})
            with self.assertRaises(RuntimeError):
                sim.run()
        self.assertEqual(hashlib.sha256(card.read_bytes()).digest(), before)

    def test_timeout_cannot_resume_and_release_needs_a_frame(self):
        with Simulator(BUILD / "api.3dox") as sim:
            with self.assertRaisesRegex(ValueError, "frames"):
                sim.run()
            sim.run(frames=1)
        with Simulator(BUILD / "hello.3dox") as sim:
            with self.assertRaises(TimeoutError):
                sim.run(timeout=0.03)
            with self.assertRaises(RuntimeError):
                sim.run(frames=1)

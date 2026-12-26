# SPDX-License-Identifier: GPL-3.0-only
"""Check the two source distributions and the packages a recipient can copy."""

import json
import os
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

import d3ox
import kit

BUILD = Path("build")


class DistributionTests(unittest.TestCase):
    def test_optional_wireless_sources_stay_in_the_development_kit(self):
        files = {f"wireless/{name}" for name in kit.WIRELESS}
        self.assertEqual(len(files), len(kit.WIRELESS))
        for name in (
            "d3_net.h",
            "d3_tcp.h",
            "d3_udp.h",
            "src/datagram.rs",
            "tests/datagram.h",
            "d3_wifi.h",
            "adapter.h",
            "saved.c",
            "status.c",
        ):
            self.assertIn(f"wireless/wifi/{name}", files)
        self.assertIn("wireless/firmware/station.c", files)
        with (
            zipfile.ZipFile(BUILD / "3dos-source.zip") as source,
            zipfile.ZipFile(BUILD / "3dos-kit.zip") as dev,
        ):
            for name in files:
                self.assertNotIn(Path(name).suffix, {".bin", ".elf", ".o", ".a"})
                data = Path("3ds", name).read_bytes()
                self.assertEqual(source.read("3dos/3ds/" + name), data)
                self.assertEqual((BUILD / "sdk" / name).read_bytes(), data)
                self.assertEqual(dev.read("3dos/build/sdk/" + name), data)
            for name in ("wifi/Makefile", "wifi/main.c", "menu/wifi/Makefile"):
                path = Path("3ds/examples", name)
                for archive in (source, dev):
                    self.assertEqual(
                        archive.read("3dos/" + str(path)), path.read_bytes()
                    )
        for name in ("3dos-portable.zip", "3dos-sd.zip"):
            with zipfile.ZipFile(BUILD / name) as archive:
                self.assertFalse(any("/wireless/" in f for f in archive.namelist()))
        excluded = {
            "wifi.dat",
            "wifi.seed",
            "libd3wifi.a",
            "libd3wifi-settings.a",
            "wifi.3dox",
            "wifi-status.3dox",
        }
        for kind in ("source", "kit", "portable", "sd"):
            with zipfile.ZipFile(BUILD / f"3dos-{kind}.zip") as archive:
                self.assertFalse(
                    excluded.intersection(Path(f).name for f in archive.namelist())
                )

    def test_default_workspace_builds_only_the_shared_sdk(self):
        metadata = json.loads(
            subprocess.check_output(
                [
                    "cargo",
                    "metadata",
                    "--no-deps",
                    "--format-version=1",
                    "--locked",
                    "--offline",
                ]
            )
        )
        packages = {pkg["name"]: pkg for pkg in metadata["packages"]}
        core = packages["three-dos-core"]
        self.assertEqual(Path(core["manifest_path"]), Path("sdk/Cargo.toml").resolve())
        self.assertEqual(metadata["workspace_default_members"], [core["id"]])
        self.assertEqual(core["dependencies"], [])

    def test_usb_permission_diagnostic_matches_only_the_loader(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            root = Path(folder)
            device = root / "sys/2-2"
            node = root / "usb/002/036"
            device.mkdir(parents=True)
            node.parent.mkdir(parents=True)
            node.touch()
            (device / "busnum").write_text("2\n")
            (device / "devnum").write_text("36\n")
            (device / "idVendor").write_text("cafe\n")
            (device / "idProduct").write_text("3d05\n")

            def error():
                return d3ox.usb_access_error(root / "sys", root / "usb")

            with patch("d3ox.os.access", return_value=False):
                denied = error()
                self.assertIsInstance(denied, PermissionError)
                self.assertIn(str(node), str(denied))
                self.assertIn("make install-udev", str(denied))
                (device / "idProduct").write_text("0003\n")
                self.assertNotIsInstance(error(), PermissionError)
                (device / "idProduct").unlink()
                self.assertNotIsInstance(error(), PermissionError)

    def test_portable_archive_is_standalone(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            with zipfile.ZipFile(BUILD / "3dos-portable.zip") as archive:
                self.assertEqual(
                    sorted(archive.namelist()),
                    sorted("3dos-portable/" + name for name in kit.portable_files()),
                )
                archive.extractall(folder)
            root = Path(folder).resolve() / "3dos-portable"
            for name in ("LICENSES/MIT.txt", "LICENSES/GPL-3.0.txt"):
                self.assertEqual((root / name).read_bytes(), Path(name).read_bytes())
            for source in (
                "include/3dos_core.h",
                "include/3dos_input.h",
                "include/3dos.h",
            ):
                self.assertEqual(
                    (root / source).read_bytes(), (BUILD / "sdk" / source).read_bytes()
                )
            for path in root.rglob("*"):
                if path.is_file() and path.suffix in {".h", ".c", ".rs"}:
                    self.assertIn(
                        "SPDX-License-Identifier: MIT OR GPL-3.0-only",
                        path.read_text().splitlines()[0],
                    )
            env = dict(
                os.environ,
                CARGO_HOME=str(root.parent / "cache"),
                CARGO_TARGET_DIR=str(root.parent / "output"),
            )
            for var in ("RUSTFLAGS", "DEVKITARM", "DEVKITPRO"):
                env.pop(var, None)
            metadata = subprocess.check_output(
                ["cargo", "metadata", "--format-version", "1", "--offline", "--locked"],
                cwd=root,
                env=env,
            )
            packages = json.loads(metadata)["packages"]
            self.assertEqual(len(packages), 1)
            self.assertEqual(packages[0]["license"], "MIT OR GPL-3.0-only")
            self.assertEqual(packages[0]["dependencies"], [])
            subprocess.run(
                ["cargo", "build", "--quiet", "--offline", "--locked"],
                cwd=root,
                env=env,
                check=True,
            )

    def test_portable_archive_rejects_wrong_grant(self):
        with tempfile.TemporaryDirectory(dir="tmp") as folder:
            root = Path(folder)
            (root / "src").mkdir()
            with patch.object(kit, "CORE", root):
                for tag in [
                    "// SPDX-License-Identifier: GPL-3.0-only",
                    "// no license",
                ]:
                    (root / "src/lib.rs").write_text(tag + "\n")
                    with self.assertRaisesRegex(ValueError, "dual license"):
                        kit.portable_files()

    def test_sdk_has_matching_source_and_sd_archives_omit_it(self):
        source = BUILD / "3dos-source.zip"
        copying = (BUILD / "sdk/COPYING.txt").read_bytes()
        self.assertIn(Path("LICENSES/GPL-3.0.txt").read_bytes(), copying)
        self.assertIn(Path("vendor/fusion-pixel/NOTICES.txt").read_bytes(), copying)
        bitmap = Path("vendor/fusion-pixel/mono12.bin").read_bytes()
        self.assertIn(bitmap, (BUILD / "sdk/lib/lib3dos.a").read_bytes())
        for app in ("hello", "menu", "transfer"):
            self.assertNotIn(bitmap, (BUILD / f"{app}.3dox").read_bytes())
        self.assertEqual(
            (BUILD / "sdk/3dos-source.zip").read_bytes(), source.read_bytes()
        )
        with zipfile.ZipFile(source) as archive:
            self.assertNotIn(
                "3dos/vendor/reactos/demos/winmine.exe", archive.namelist()
            )
            self.assertNotIn("3dos/vendor/reactos/source.tar.xz", archive.namelist())
            for filename in (
                ".github/workflows/build.yml",
                "LICENSE",
                "3ds/sdk/NOTICE.md",
                "AGENTS.md",
                "3ds/docs/BUILD_AND_TEST.md",
                "docs/SDK_GENERAL_GUIDE.md",
                "docs/3DS_GPU_NOTES.md",
                "docs/3DS_SAFEGUARDS.md",
                "3ds/docs/SDK_3DS_GUIDE.md",
                "3ds/docs/SUBSYSTEMS.md",
                "3ds/docs/USB_DEBUG.md",
                "3ds/docs/new3ds-barrier.html",
                "3ds/RELEASING.md",
                "Makefile",
                "Cargo.toml",
                "Cargo.lock",
                "sdk/Cargo.toml",
                "sdk/Cargo.lock",
                "sdk/include/3dos_core.h",
                "sdk/include/3dos_input.h",
                "sdk/src/pad.rs",
                "3ds/sdk/src/extra.rs",
                "3ds/sdk/src/gpu.rs",
                "3ds/tests/test_input.py",
                "3ds/examples/controls.h",
                "3ds/sdk/include/3dos.h",
                "3ds/Cargo.toml",
                "3ds/Cargo.lock",
                "3ds/build.rs",
                "3ds/targets.mk",
                "3ds/sdk/Cargo.toml",
                "3ds/vendor/fatfs/ff.c",
                "vendor/fusion-pixel/mono12.bin",
                "vendor/fusion-pixel/NOTICES.txt",
                "vendor/fusion-pixel/README.md",
                "tools/pack_font.py",
                "3ds/tools/d3sim.py",
                "3ds/tests/README.md",
                "3ds/tests/fixture.py",
                "3ds/tests/sdk_fixture.py",
                "3ds/tests/power_fixture.py",
                "3ds/tests/test_simulator.py",
                "3ds/sdk/src/pixel_font.rs",
                "3ds/sdk/src/mmu.rs",
                "3ds/sdk/src/codec.rs",
                "sdk/src/draw.rs",
                "3ds/tools/firm.py",
                "3ds/tools/99-3dos.rules",
                "3ds/sdk/handoff.S",
                "3ds/sdk/src/exec.rs",
                "3ds/sdk/src/fs.rs",
                "3ds/sdk/src/newlib.c",
                "3ds/sdk/src/performance.rs",
                "3ds/sdk/src/panel.rs",
                "3ds/sdk/src/rotate.rs",
                "3ds/sdk/examples/read.rs",
                "3ds/sdk/examples/display.rs",
                "3ds/sdk/examples/transfer.rs",
                "3ds/tools/transfer.py",
                "3ds/tests/fbbench.c",
                "3ds/boot/arm11/tmio.rs",
                "3ds/boot/arm11/debug/vectors.S",
                "3ds/boot/arm11/debug/usb.rs",
                "3ds/examples/menu/main.c",
                "3ds/examples/menu/settings.c",
                "3ds/examples/menu/settings.h",
                "3ds/examples/keys/main.c",
                "3ds/examples/keys/orbit.c",
                "3ds/examples/keys/orbit.h",
            ):
                self.assertEqual(
                    archive.read("3dos/" + filename), Path(filename).read_bytes()
                )
            for entry in archive.namelist():
                name = Path(entry).relative_to("3dos")
                self.assertFalse(
                    set(name.parts) & {"build", "tmp", "target", "refs", ".git"}
                )
                self.assertEqual(archive.read(entry), name.read_bytes(), str(name))
        for variant in ("", "-hello", "-demo", "-menu"):
            with zipfile.ZipFile(BUILD / f"3dos{variant}-sd.zip") as sd:
                self.assertFalse(any(n.endswith(".zip") for n in sd.namelist()))
                self.assertEqual(sd.read("3dos/COPYING.txt"), copying)
                self.assertEqual(
                    [name for name in sd.namelist() if name.endswith(".firm")],
                    ["luma/payloads/3dos.firm"],
                )
                self.assertEqual(
                    sd.read("luma/payloads/3dos.firm"),
                    (BUILD / "3dos.firm").read_bytes(),
                )
                self.assertNotIn("boot.firm", sd.namelist())
                if variant:
                    app = variant[1:]
                    self.assertEqual(
                        sd.read("3dos/menu.3dox"),
                        (BUILD / (app + ".3dox")).read_bytes(),
                    )
                else:
                    self.assertNotIn("3dos/menu.3dox", sd.namelist())
                if variant == "-menu":
                    self.assertEqual(sd.read("3dos/fonts/mono12.bin"), bitmap)
                    self.assertIn(sd.read("3dos/fonts/NOTICES.txt"), copying)
                    self.assertNotIn("3dos/loader.bin", sd.namelist())
                    self.assertEqual(
                        sd.read("3dos/hello.3dox"), (BUILD / "hello.3dox").read_bytes()
                    )

    def test_kit_binaries_omit_local_build_paths(self):
        with zipfile.ZipFile(BUILD / "3dos-kit.zip") as archive:
            for name in archive.namelist():
                if Path(name).suffix in {".firm", ".3dox", ".a", ".o"}:
                    with self.subTest(name=name):
                        data = archive.read(name)
                        for path in (os.fsencode(Path.cwd()), b"/.rustup/toolchains/"):
                            self.assertEqual(data.find(path), -1, os.fsdecode(path))

    def test_kit_licenses_and_nested_artifacts(self):
        with zipfile.ZipFile(BUILD / "3dos-kit.zip") as archive:
            self.assertEqual(
                [name for name in archive.namelist() if name.endswith(".firm")],
                ["3dos/build/3dos.firm"],
            )
            general, console = kit.GUIDES
            for guide, other in ((general, console), (console, general)):
                self.assertEqual(archive.read(f"3dos/{guide}"), guide.read_bytes())
                installed = archive.read(f"3dos/build/sdk/{guide.name}")
                self.assertEqual(installed, (BUILD / "sdk" / guide.name).read_bytes())
                self.assertIn(f"](../../{other})".encode(), installed)
            for filename in ("3ds/Cargo.toml", "3ds/sdk/Cargo.toml"):
                self.assertIn(
                    b'license = "GPL-3.0-only"', archive.read("3dos/" + filename)
                )
            self.assertIn(
                b'license = "MIT OR GPL-3.0-only"', archive.read("3dos/sdk/Cargo.toml")
            )
            for filename in (
                "3dos-portable.zip",
                "3dos-sd.zip",
                "3dos-hello-sd.zip",
                "3dos-menu-sd.zip",
                "3dos-demo-sd.zip",
                "3dos.firm",
                "menu.3dox",
                "read.3dox",
                "display.3dox",
                "transfer.3dox",
                "sdk/include/3dos_core.h",
                "sdk/include/3dos_input.h",
                "sdk/include/3dos.h",
                "sdk/tools/transfer.py",
                "sdk/tools/transfer.3dox",
                "sdk/lib/lib3dos.a",
                "sdk/lib/lib3dos-debug.a",
                "sdk/3dos-source.zip",
            ):
                self.assertEqual(
                    archive.read("3dos/build/" + filename),
                    (BUILD / filename).read_bytes(),
                )

# SPDX-License-Identifier: GPL-3.0-only
"""Check the two source distributions and the packages a recipient can copy."""

import hashlib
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
            with patch.object(kit, "PORTABLE", root):
                for tag in [
                    "// SPDX-License-Identifier: GPL-3.0-only",
                    "// no license",
                ]:
                    (root / "src/lib.rs").write_text(tag + "\n")
                    with self.assertRaisesRegex(ValueError, "dual license"):
                        kit.portable_files()

    def test_3ds_archives_include_matching_sources(self):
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
                "sdk/NOTICE.md",
                "AGENTS.md",
                "docs/BUILD_AND_TEST.md",
                "docs/SDK_GENERAL_GUIDE.md",
                "docs/SDK_3DS_GUIDE.md",
                "docs/SUBSYSTEMS.md",
                "docs/USB_DEBUG.md",
                "docs/new3ds-barrier.html",
                "RELEASING.md",
                "Makefile",
                "sdk/Cargo.lock",
                "vendor/fatfs/ff.c",
                "vendor/fusion-pixel/mono12.bin",
                "vendor/fusion-pixel/NOTICES.txt",
                "vendor/fusion-pixel/README.md",
                "tools/pack_font.py",
                "tools/d3sim.py",
                "tests/README.md",
                "tests/fixture.py",
                "tests/sdk_fixture.py",
                "tests/power_fixture.py",
                "tests/test_simulator.py",
                "sdk/src/pixel_font.rs",
                "sdk/src/mmu.rs",
                "sdk/src/codec.rs",
                "sdk/portable/src/draw.rs",
                "tools/firm.py",
                "tools/99-3dos.rules",
                "sdk/handoff.S",
                "sdk/src/exec.rs",
                "sdk/src/fs.rs",
                "sdk/src/newlib.c",
                "sdk/src/performance.rs",
                "sdk/src/panel.rs",
                "sdk/src/rotate.rs",
                "sdk/examples/read.rs",
                "sdk/examples/display.rs",
                "sdk/examples/transfer.rs",
                "tools/transfer.py",
                "tests/fbbench.c",
                "boot/arm11/tmio.rs",
                "boot/arm11/debug/vectors.S",
                "boot/arm11/debug/usb.rs",
                "examples/menu/main.c",
                "examples/keys/main.c",
                "examples/keys/orbit.c",
                "examples/keys/orbit.h",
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
        expected = hashlib.sha256(source.read_bytes()).digest()
        for variant in ("", "-hello", "-demo", "-menu", "-dev"):
            with zipfile.ZipFile(BUILD / f"3dos{variant}-sd.zip") as sd:
                self.assertEqual(
                    hashlib.sha256(sd.read("3dos/3dos-source.zip")).digest(), expected
                )
                self.assertEqual(sd.read("3dos/COPYING.txt"), copying)
                firm = "3dos-usb.firm" if variant == "-dev" else "3dos.firm"
                self.assertEqual(
                    sd.read("luma/payloads/" + firm),
                    (BUILD / firm).read_bytes(),
                )
                self.assertNotIn("boot.firm", sd.namelist())
                if variant == "-dev":
                    self.assertCountEqual(
                        sd.namelist(),
                        [
                            "luma/payloads/3dos-usb.firm",
                            "3dos/COPYING.txt",
                            "3dos/3dos-source.zip",
                        ],
                    )
                elif variant:
                    app = variant[1:]
                    self.assertEqual(
                        sd.read("3dos/menu.3dox"),
                        (BUILD / (app + ".3dox")).read_bytes(),
                    )
                else:
                    self.assertNotIn("3dos/menu.3dox", sd.namelist())
                if variant == "-menu":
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
            for name, other in (
                ("SDK_GENERAL_GUIDE.md", "SDK_3DS_GUIDE.md"),
                ("SDK_3DS_GUIDE.md", "SDK_GENERAL_GUIDE.md"),
            ):
                guide = Path("docs") / name
                self.assertEqual(archive.read(f"3dos/{guide}"), guide.read_bytes())
                installed = archive.read(f"3dos/build/sdk/{name}")
                self.assertEqual(installed, (BUILD / "sdk" / name).read_bytes())
                self.assertIn(f"](../../docs/{other})".encode(), installed)
            for filename in ("Cargo.toml", "sdk/Cargo.toml"):
                self.assertIn(
                    b'license = "GPL-3.0-only"', archive.read("3dos/" + filename)
                )
            for filename in (
                "3dos-portable.zip",
                "3dos-sd.zip",
                "3dos-hello-sd.zip",
                "3dos-menu-sd.zip",
                "3dos-dev-sd.zip",
                "3dos-usb.firm",
                "menu.3dox",
                "read.3dox",
                "display.3dox",
                "transfer.3dox",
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

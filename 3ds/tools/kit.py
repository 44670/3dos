# SPDX-License-Identifier: GPL-3.0-only
"""Build deterministic archives with explicit source and license boundaries."""

import argparse
import io
import posixpath
import re
import zipfile
from pathlib import Path

CORE = Path("sdk")
GUIDES = (Path("docs/SDK_GENERAL_GUIDE.md"), Path("3ds/docs/SDK_3DS_GUIDE.md"))
DUAL = "MIT OR GPL-3.0-only"
SHARED = {
    "include/3dos_core.h": CORE / "include/3dos_core.h",
    "include/3dos_input.h": CORE / "include/3dos_input.h",
    "include/3dos.h": Path("3ds/sdk/include/3dos.h"),
    "examples/controls.h": Path("3ds/examples/controls.h"),
    "examples/keys/main.c": Path("3ds/examples/keys/main.c"),
    "examples/keys/orbit.c": Path("3ds/examples/keys/orbit.c"),
    "examples/keys/orbit.h": Path("3ds/examples/keys/orbit.h"),
}
TEXTS = ("LICENSES/MIT.txt", "LICENSES/GPL-3.0.txt")
# Ship reviewed wireless sources in the development kit. Generated files
# and local dependencies are never inputs to this list.
WIRELESS = (
    "README.md",
    "radio.h",
    "ar6014/Makefile",
    "ar6014/boot.h",
    "ar6014/connection.h",
    "ar6014/driver.h",
    "ar6014/factory.c",
    "ar6014/factory.h",
    "ar6014/fcs.h",
    "ar6014/image.S",
    "ar6014/rates.h",
    "ar6014/saved.c",
    "ar6014/sdio.h",
    "ar6014/session.h",
    "ar6014/settings.c",
    "firmware/Makefile",
    "firmware/chip.h",
    "firmware/entry.S",
    "firmware/firmware.c",
    "firmware/layout.h",
    "firmware/rates.h",
    "firmware/transmit.c",
    "firmware/exchange.h",
    "firmware/station.c",
    "firmware/station.ld",
    "wifi/Cargo.lock",
    "wifi/Cargo.toml",
    "wifi/README.md",
    "wifi/adapter.h",
    "wifi/d3_net.h",
    "wifi/d3_tcp.h",
    "wifi/d3_udp.h",
    "wifi/d3_wifi.h",
    "wifi/netif.h",
    "wifi/port.mk",
    "wifi/port/entropy.h",
    "wifi/port/os.c",
    "wifi/port/mbed_config.h",
    "wifi/port/seed.h",
    "wifi/port/sys/uio.h",
    "wifi/port/target.h",
    "wifi/protection.c",
    "wifi/protection.h",
    "wifi/saved.c",
    "wifi/security.c",
    "wifi/security.h",
    "wifi/setup/main.c",
    "wifi/setup/profile.h",
    "wifi/setup/setup.h",
    "wifi/src/connect.rs",
    "wifi/src/datagram.rs",
    "wifi/src/device.rs",
    "wifi/src/lib.rs",
    "wifi/src/poll.rs",
    "wifi/station.c",
    "wifi/station.h",
    "wifi/status.c",
    "wifi/tests/ap.c",
    "wifi/tests/ap.h",
    "wifi/tests/arm.c",
    "wifi/tests/arm_tcp.c",
    "wifi/tests/client.h",
    "wifi/tests/datagram.h",
    "wifi/tests/entry.S",
    "wifi/tests/rsn.c",
    "wifi/tests/tcp.c",
    "wifi/timers.c",
    "wireless.mk",
)
SDK_FILES = (
    *(f"sdk/wireless/{name}" for name in WIRELESS),
    "sdk/3dos.mk",
    *(f"sdk/{guide.name}" for guide in GUIDES),
    "sdk/include/3dos.h",
    "sdk/include/3dos_core.h",
    "sdk/include/3dos_input.h",
    "sdk/tools/d3ox.py",
    "sdk/tools/transfer.py",
    "sdk/tools/transfer.3dox",
    "sdk/lib/3dos.ld",
    "sdk/lib/crt0.o",
    "sdk/lib/crt0-debug.o",
    "sdk/lib/lib3dos.a",
    "sdk/lib/lib3dos-debug.a",
    "sdk/3dos-source.zip",
    "sdk/COPYING.txt",
)


def source_files():
    """List project inputs from a checkout or an extracted source archive."""
    files = {
        Path(name)
        for name in (
            ".github/workflows/build.yml",
            ".gitignore",
            "AGENTS.md",
            "LICENSE",
            "README.md",
            "Makefile",
            "Cargo.toml",
            "Cargo.lock",
            "sdk/Cargo.toml",
            "sdk/Cargo.lock",
            "sdk/README.md",
            *GUIDES,
            "docs/3DS_GPU_NOTES.md",
            "docs/3DS_SAFEGUARDS.md",
            "tools/pack_font.py",
            "vendor/fusion-pixel/README.md",
            "vendor/fusion-pixel/NOTICES.txt",
            "vendor/fusion-pixel/mono12.bin",
            "vendor/reactos/README.md",
            "3ds/Cargo.toml",
            "3ds/Cargo.lock",
            "3ds/build.rs",
            "3ds/targets.mk",
            "3ds/BOOT.md",
            "3ds/RELEASING.md",
            "3ds/docs/BUILD_AND_TEST.md",
            "3ds/docs/SUBSYSTEMS.md",
            "3ds/docs/USB_DEBUG.md",
            "3ds/docs/new3ds-barrier.html",
            "3ds/tools/99-3dos.rules",
            "3ds/sdk/Cargo.toml",
            "3ds/sdk/build.rs",
            "3ds/sdk/3dos.ld",
            "3ds/sdk/3dos.mk",
            "3ds/sdk/crt0.S",
            "3ds/sdk/handoff.S",
            "3ds/sdk/README.md",
            "3ds/sdk/NOTICE.md",
            "3ds/examples/demo.S",
            "3ds/examples/demo.ld",
            "3ds/examples/keys/Makefile",
            "3ds/examples/keys/hello.icon",
            "3ds/examples/menu/Makefile",
            "3ds/examples/menu/main.c",
            "3ds/examples/menu/labels.c",
            "3ds/examples/menu/labels.h",
            "3ds/examples/menu/settings.c",
            "3ds/examples/menu/settings.h",
            "3ds/examples/menu/sticks.c",
            "3ds/examples/menu/sticks.h",
            "3ds/examples/menu/subsystems.c",
            "3ds/examples/menu/subsystems.h",
            "3ds/examples/menu/wifi/Makefile",
            "3ds/examples/wifi/Makefile",
            "3ds/examples/wifi/main.c",
        )
    }
    files.update(SHARED.values())
    files.update(Path("3ds/wireless") / name for name in WIRELESS)
    race = Path("3ds/examples/race")
    patterns = ("Makefile", "README.md", "*.c", "*.h", "*.S", "*.icon", "*.pica")
    for pattern in (*patterns, "art/*.py", "tests/*.c"):
        files.update(race.glob(pattern))
    for folder in (
        "LICENSES",
        "sdk/src",
        "3ds/boot",
        "3ds/tests",
        "3ds/tools",
        "3ds/sdk/src",
        "3ds/sdk/examples",
        "3ds/vendor/fatfs",
    ):
        files.update(
            path
            for path in Path(folder).rglob("*")
            if path.is_file()
            and path.suffix in {".S", ".rs", ".c", ".h", ".ld", ".py", ".md", ".txt"}
        )
    return {p.as_posix(): p for p in files}


def portable_files():
    """Only standalone sources with an explicit dual grant cross this boundary."""
    files = {name: Path(name) for name in TEXTS}
    files.update(SHARED)
    for name in ("Cargo.toml", "Cargo.lock", "README.md"):
        files[name] = CORE / name
    for path in (CORE / "src").rglob("*.rs"):
        files[path.relative_to(CORE).as_posix()] = path
    for path in files.values():
        if path.suffix in {".rs", ".c", ".h"}:
            header = path.read_text().splitlines()[0]
            if header not in (
                f"// SPDX-License-Identifier: {DUAL}",
                f"/* SPDX-License-Identifier: {DUAL} */",
            ):
                raise ValueError(f"Missing dual license declaration on {path}")
    return files


def read_source(src):
    if src.is_symlink() or not src.resolve().is_relative_to(Path.cwd()):
        raise ValueError(f"External package input: {src}")
    return src.read_bytes()


def archive(root, files):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as out:
        for name, src in sorted(files.items()):
            entry = zipfile.ZipInfo(f"{root}/{name}")
            entry.compress_type = zipfile.ZIP_DEFLATED
            mode = 0o100755 if name.endswith(("/d3ox.py", "/firm.py")) else 0o100644
            entry.external_attr = mode << 16
            out.writestr(entry, read_source(src))
    return buf.getvalue()


def notices():
    """License text shared by the SDK and the source-free SD packages."""
    return b"\n\n".join(
        [
            b"3DOS project and build instructions\nhttps://github.com/44670/3dos",
            Path("LICENSE").read_bytes(),
            *(p.read_bytes() for p in sorted(Path("LICENSES").glob("*.txt"))),
            Path("3ds/sdk/NOTICE.md").read_bytes(),
            Path("vendor/fusion-pixel/NOTICES.txt").read_bytes(),
        ]
    )


def sdk_guide(guide):
    """Keep relative links working in the kit's build/sdk copies."""

    def link(match):
        target = posixpath.normpath(f"../../{guide.parent.as_posix()}/{match[1]}")
        return f"]({target})"

    return re.sub(
        r"\]\((?!https?://|#)([^)]+)\)", link, guide.read_text(encoding="utf-8")
    )


def install_wireless(sdk):
    for name in WIRELESS:
        data = read_source(Path("3ds/wireless") / name)
        target = sdk / "wireless" / name
        if not target.is_file() or target.read_bytes() != data:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--source", action="store_true")
    options.add_argument("--portable", action="store_true")
    args = parser.parse_args()
    out = args.directory
    out.mkdir(exist_ok=True, parents=True)
    if args.source:
        bundle = {
            "3dos-source.zip": archive("3dos", source_files()),
            "COPYING.txt": notices(),
        }
        (out / "sdk").mkdir(exist_ok=True)
        install_wireless(out / "sdk")
        for name, data in bundle.items():
            (out / "sdk" / name).write_bytes(data)
        for guide in GUIDES:
            (out / "sdk" / guide.name).write_text(sdk_guide(guide), encoding="utf-8")
        (out / "3dos-source.zip").write_bytes(bundle["3dos-source.zip"])
        return
    if args.portable:
        dst = out / "3dos-portable.zip"
        data = archive("3dos-portable", portable_files())
    else:
        files = source_files()
        for name in (
            "3dos.firm",
            "demo.3dox",
            "hello.3dox",
            "menu.3dox",
            "read.3dox",
            "display.3dox",
            "transfer.3dox",
            "3dos-sd.zip",
            "3dos-demo-sd.zip",
            "3dos-hello-sd.zip",
            "3dos-menu-sd.zip",
            "3dos-portable.zip",
            *SDK_FILES,
        ):
            files[f"build/{name}"] = out / name
        dst = out / "3dos-kit.zip"
        data = archive("3dos", files)
    dst.write_bytes(data)
    print(dst)


if __name__ == "__main__":
    main()

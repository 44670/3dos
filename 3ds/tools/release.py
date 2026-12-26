# SPDX-License-Identifier: GPL-3.0-only
"""Build the copy-to-SD release from two matching source snapshots."""

import argparse
import hashlib
import io
import json
import os
import subprocess
import tarfile
import tempfile
import tomllib
import zipfile
from pathlib import Path, PurePosixPath

import d3ox
import kit
import wifi_release

OUTPUT = Path("build/3dos-3ds-copy-to-sd.zip")
PLAYER = "3dos/subsystems/wemu.3dox"
WINMINE = "3dos/games/windows/demos/winmine.exe"
# Unmodified i386 WineMine from the ReactOS 0.4.15 LiveCD.
WINMINE_HASH = "a5fc91839cd7e78859383169425db3b58caed54aa971ef8073b3061eab383441"
WINMINE_SOURCE_HASH = "7cd3f7cd0197c57e5a0063c0395ddb44f424bbc20c877eb8691f52086fb15ae3"
WEMU_INPUTS = (
    "3ds/Cargo.toml",
    "3ds/Cargo.lock",
    "3ds/Makefile",
    "3ds/wemu.icon",
    "LICENSE",
    "tools/compile_app_db.py",
    "tools/gen_hle_stubs.py",
)
INSTALL = b"""3DOS for Nintendo 3DS

Extract the ZIP at the root of the console SD card. Merge folders and
keep the existing boot.firm. Hold START at power-on and choose 3dos.firm in
Luma3DS. The file browser starts in /3dos at brightness 50. A USB debug
connection dims both screens.

Use the D-pad and A or tap a row. B goes up. X refreshes. Press START for
brightness, DSpico USB debugging, the input monitor or stick calibration.
Only connect USB debugging to a trusted computer.

On a New 3DS with an AR6014, choose START > Wi-Fi to set up a 2.4 GHz
WPA2 or WPA3 Personal network. The radio turns off on exit. Keep wifi.dat
and wifi.seed on your card. The saved password is in clear text.
Before the first connection on a new card, run this once from the SD root
on a computer with Python 3. Existing seeds must be preserved.

python3 -c 'import secrets; open("3dos/__sys/wifi.seed", "xb").write(secrets.token_bytes(64))'

For app development, copy 3dos/__sys/libd3wifi.a to build/sdk/lib/ in the
matching 3DOS checkout after make sdk. Set D3_WIRELESS=wifi in the app.
No Xtensa tools are required to link the library.

Open hello.3dox for Piano, 3D Orbit and the input monitor. Y returns to the
demo list. SELECT returns to the file browser. In 3D Orbit, tilt with the
Circle Pad, pause with A and adjust depth with L/R or the touch slider.
In stereo, START or X toggles the left/right eye chart. On New 3DS and
New 3DS XL use the lower slider or Left/Right for barrier positions 0-11.
Tap Fixed to restore the default. A 2DS shows the scene in 2D.

Open race.3dox for Exozone Racing. Steer with the Circle Pad or D-pad.
Hold A to accelerate, B to brake and press R to boost. START pauses,
X restarts and SELECT returns to the browser. Adjust 3D with the slider.

Press POWER briefly to shut down. Keep the SD card inserted while the
screens show "Shutting down..." and wait for the power light to go out.
If "SD sync unconfirmed" appears, a save may be incomplete. Press POWER
again to confirm shutdown.

Open games/windows/demos/winmine.exe to play ReactOS WineMine. Press A to
continue in interpreter mode. Use L/R for left/right clicks. START opens
the player menu. SELECT toggles the keyboard.

The browser has built-in EXE support for wemu. A trusted wemu.3dox beside the
EXE overrides /3dos/subsystems/wemu.3dox. For third-party subsystems,
install a matching .3dox and .toml in /3dos/subsystems and press X.
If several match, choose a subsystem or press B to cancel.
See games/windows/README.txt. No commercial games or native AOT modules
are included. Use only trusted programs, modules and SD cards.

The browser accepts UTF-8 names including Chinese, Japanese and Korean.
Keep /3dos/fonts/mono12.bin with the matching menu for CJK display.
Keep 3dos.firm and the 3DOX v4 files together when upgrading.
For matching 3DOS and wemu sources, open this version's release notes at
https://github.com/44670/3dos/releases
See COPYING.txt for licensing and credits.
"""
GAMES = b"""Windows games for wemu

Open demos/winmine.exe for ReactOS WineMine. Left-click to reveal a cell
and right-click to flag a mine.
The player draws a pointer unless the guest hides it.

Put each game and its data in a separate folder here. For example, use
rich4/Game/rich4.exe and rich4/Media/ with your own files. Choose the EXE
in the 3DOS browser. The browser accepts UTF-8 paths up to 255 bytes
and 32 UTF-16 units per component. For legacy Windows programs that expect
a specific code page, ASCII folder names are the safest choice.

Opening wemu.3dox directly displays instructions. Open the EXE instead.
Without a usable .wemu.aot file, press A or tap to run the slower
interpreter, or B to go back. Use only trusted 3DOX and AOT files.

Press START to pause, switch the lower screen between touchpad, keyboard
and direct play, or exit. SELECT toggles the keyboard. In direct play,
touch the game to click or drag.

Move the mouse with the Circle Pad or slide on the touchpad. The C-stick
on New 3DS gives finer control. Tap or press L to left-click. R is a
right click. A, B and X send Enter, Escape and Space. The D-pad sends
arrow keys. Y toggles zoom. START and SELECT together exit immediately.
Compatibility is limited. The player does not output game audio.
"""


def archive(files):
    """Use fixed ZIP metadata and refuse unsafe or colliding SD names."""
    buf = io.BytesIO()
    names = set()
    with zipfile.ZipFile(buf, "w") as output:
        for name, data in sorted(files.items()):
            path = PurePosixPath(name)
            if (
                path.is_absolute()
                or ".." in path.parts
                or path.as_posix() != name
                or not path.parts
                or "\\" in name
                or ":" in name
                or name.casefold() in names
            ):
                raise ValueError(f"Invalid archive path {name!r}")
            names.add(name.casefold())
            entry = zipfile.ZipInfo(name)
            entry.external_attr = 0o100644 << 16
            output.writestr(entry, data, zipfile.ZIP_DEFLATED)
    return buf.getvalue()


def player_sources(root, rev):
    """Use only the public inputs for the freestanding 3DS crate."""
    root = root.resolve(strict=True)
    if (root / ".git").exists():
        commit = subprocess.check_output(
            [
                "git",
                "-C",
                root,
                "rev-parse",
                "--verify",
                "--end-of-options",
                rev + "^{commit}",
            ],
            text=True,
        ).strip()
        print(f"Using committed wemu sources at {commit}", flush=True)
        data = subprocess.check_output(
            [
                "git",
                "-C",
                root,
                "archive",
                "--format=zip",
                commit,
                "--",
                *WEMU_INPUTS,
                "src",
                "app_db",
            ]
        )
        with zipfile.ZipFile(io.BytesIO(data)) as source:
            return {
                name: source.read(name)
                for name in source.namelist()
                if name in WEMU_INPUTS
                or (name.startswith("src/") and name.endswith(".rs"))
                or (name.startswith("app_db/") and name.endswith(".md"))
            }
    if rev != "HEAD":
        raise ValueError("WEMU_REV requires a wemu Git checkout")
    print("Using the extracted wemu source snapshot", flush=True)
    paths = [root / name for name in WEMU_INPUTS]
    paths.extend((root / "src").rglob("*.rs"))
    paths.extend((root / "app_db").rglob("*.md"))
    files = {}
    for path in paths:
        if path.is_symlink() or not path.resolve().is_relative_to(root):
            raise ValueError(f"External wemu source path {path}")
        files[path.relative_to(root).as_posix()] = path.read_bytes()
    return files


def dependency_notices(cargo, nightly):
    """Verify locked crates and collect their licenses without bundling code."""
    lock = tomllib.loads((cargo / "Cargo.lock").read_text())
    hashes = {
        (p["name"], p["version"]): p["checksum"]
        for p in lock["package"]
        if "source" in p
    }
    metadata = json.loads(
        subprocess.check_output(
            [
                "cargo",
                "+" + nightly,
                "metadata",
                "--locked",
                "--format-version",
                "1",
                "--filter-platform",
                "armv6-none-eabihf",
            ],
            cwd=cargo,
        )
    )
    notices = []
    for package in metadata["packages"]:
        if not package["source"]:
            continue
        name, version = package["name"], package["version"]
        folder = Path(package["manifest_path"]).parent
        registry = folder.parent
        filename = f"{name}-{version}.crate"
        blob = (registry.parents[1] / "cache" / registry.name / filename).read_bytes()
        if hashlib.sha256(blob).hexdigest() != hashes[name, version]:
            raise ValueError(f"Crate checksum mismatch for {filename}")
        notices.append(
            f"{name} {version}    {package['license']}\n"
            f"https://crates.io/crates/{name}/{version}\n".encode()
        )
        for path in sorted(folder.iterdir()):
            if path.is_file() and path.name.upper().startswith(
                ("LICENSE", "NOTICE", "COPYRIGHT")
            ):
                notices.append(path.read_bytes())
    return b"\n".join(notices)


def player_workspace(stage, sources):
    # Cargo hashes paths outside a workspace into crate IDs. Keep the SDK
    # and player relative to one root so staging paths cannot reorder code.
    manifest = tomllib.loads(sources["3ds/Cargo.toml"].decode())
    profile = manifest["profile"]["release"]
    workspace = (
        '[workspace]\nresolver = "2"\n'
        'members = ["wemu/3ds", "3dos/3ds/sdk", "3dos/sdk"]\n'
        'exclude = ["3dos"]\n\n[profile.release]\n'
    )
    workspace += "".join(
        f"{key} = {json.dumps(value)}\n" for key, value in profile.items()
    )
    (stage / "Cargo.toml").write_text(workspace)
    (stage / "Cargo.lock").write_bytes(sources["3ds/Cargo.lock"])


def build(root, rev, nightly):
    game = kit.read_source(Path("vendor/reactos/demos/winmine.exe"))
    if hashlib.sha256(game).hexdigest() != WINMINE_HASH:
        raise ValueError("ReactOS WineMine checksum mismatch")
    source = kit.read_source(Path("vendor/reactos/source.tar.xz"))
    if hashlib.sha256(source).hexdigest() != WINMINE_SOURCE_HASH:
        raise ValueError("ReactOS WineMine source checksum mismatch")
    with tarfile.open(fileobj=io.BytesIO(source), mode="r:xz") as archive_file:
        lgpl = archive_file.extractfile("reactos/COPYING.LIB").read()
    sources = player_sources(root, rev)
    with tempfile.TemporaryDirectory(prefix="release-", dir="tmp") as tmp:
        stage = Path(tmp).resolve()
        for name, src in kit.source_files().items():
            target = stage / "3dos" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(kit.read_source(src))
        player = stage / "wemu"
        for name, data in sources.items():
            target = player / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)

        # Keep unrelated local SDK builds and developer artifacts out of the ZIP.
        env = os.environ.copy()
        for var in (
            "MAKEFLAGS",
            "MFLAGS",
            "MAKEOVERRIDES",
            "RUSTFLAGS",
            "CARGO_ENCODED_RUSTFLAGS",
        ):
            env.pop(var, None)
        make = ["make", "-s", "-j2", "NIGHTLY=" + nightly]
        subprocess.run(
            [
                *make,
                "build/3dos.firm",
                "build/menu.3dox",
                "build/hello.3dox",
                "race",
                "sdk",
            ],
            cwd=stage / "3dos",
            env=env,
            check=True,
        )
        wifi_files, wifi_notices = wifi_release.build(
            stage / "3dos", make, env, nightly, dependency_notices
        )
        player_workspace(stage, sources)
        subprocess.run(
            [*make, "CARGO=cargo +" + nightly, "CARGO_FLAGS=--locked", "all"],
            cwd=player / "3ds",
            env=env,
            check=True,
        )
        copying = b"\n\n".join(
            [
                kit.notices(),
                (
                    b"Exozone Racing for Nintendo 3DS (GPL-3.0-only)\n"
                    b"libctru contributors: https://github.com/devkitPro/libctru\n"
                    b"citro3d by fincs: https://github.com/devkitPro/citro3d\n"
                    b"zlib by Jean-loup Gailly and Mark Adler: https://zlib.net/"
                ),
                (stage / "3dos/vendor/reactos/README.md").read_bytes(),
                lgpl,
                (
                    b"wemu for Nintendo 3DS\nhttps://github.com/44670/wemu\n"
                    b"The linked player is distributed under GPL-3.0-only. "
                    b"The wemu source retains its Apache 2.0 license."
                ),
                sources["LICENSE"],
                dependency_notices(player / "3ds", nightly),
                wifi_notices,
            ]
        )
        base = stage / "3dos"
        out = base / "build"
        font = base / "vendor/fusion-pixel"
        files = {
            **wifi_files,
            WINMINE: game,
            "luma/payloads/3dos.firm": (out / "3dos.firm").read_bytes(),
            "3dos/menu.3dox": (out / "menu.3dox").read_bytes(),
            "3dos/hello.3dox": (out / "hello.3dox").read_bytes(),
            "3dos/race.3dox": (out / "race.3dox").read_bytes(),
            PLAYER: (player / "3ds/build/wemu.3dox").read_bytes(),
            "3dos/fonts/mono12.bin": (font / "mono12.bin").read_bytes(),
            "3dos/fonts/NOTICES.txt": (font / "NOTICES.txt").read_bytes(),
            "3dos/README.txt": INSTALL,
            "3dos/games/windows/README.txt": GAMES,
            "3dos/COPYING.txt": copying,
        }
        for name, image in files.items():
            if name.endswith(".3dox"):
                d3ox.check(image)
                expected = d3ox.MENU if name == "3dos/menu.3dox" else d3ox.BASE
                if d3ox.image_base(image) != expected:
                    raise ValueError(f"Wrong image slot for {name}")
        return archive(files)


def main():
    sibling = Path("../wemu-public-git")
    if not sibling.is_dir():
        sibling = Path("../wemu")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wemu", type=Path, default=sibling)
    parser.add_argument("--rev", default="HEAD")
    parser.add_argument("--nightly", default="nightly")
    args = parser.parse_args()
    Path("tmp").mkdir(exist_ok=True)
    OUTPUT.parent.mkdir(exist_ok=True)
    data = build(args.wemu, args.rev, args.nightly)
    with tempfile.NamedTemporaryFile(dir=OUTPUT.parent, delete=False) as out:
        out.write(data)
    staged = Path(out.name)
    staged.chmod(0o644)
    staged.replace(OUTPUT)
    print(f"{hashlib.sha256(data).hexdigest()}  {OUTPUT}")


if __name__ == "__main__":
    main()

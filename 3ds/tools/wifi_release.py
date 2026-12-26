# SPDX-License-Identifier: GPL-3.0-only
"""Build the Wi-Fi settings app and the matching ARM application library."""

import argparse
import hashlib
import subprocess
import tarfile
import tempfile
from pathlib import Path

import d3ox
import kit

SETTINGS = "3dos/__sys/wifi.3dox"
LIBRARY = "3dos/__sys/libd3wifi.a"
CACHE = Path("build/wireless")
FIRMWARE = Path("3ds/wireless/firmware")
INPUTS = tuple(sorted(Path(p).name for p in kit.WIRELESS if p.startswith("firmware/")))
SOURCES = {
    "wpa": (
        "https://w1.fi/releases/wpa_supplicant-2.12.2.tar.gz",
        "69355cba5418b1beefbb0ab1dee8516ad863b19abab942b22535b6cd113012c5",
    ),
    "wolf": (
        "https://codeload.github.com/wolfSSL/wolfssl/tar.gz/e45c9bb894c69176b7c1b8c45aa04fbe258a3370",
        "3d8496849697add041fd45bcc5302d959a5478a44e7a884444fe3a9e8decab37",
    ),
    "mbedtls": (
        "https://codeload.github.com/Mbed-TLS/mbedtls/tar.gz/refs/tags/v2.28.8",
        "4fef7de0d8d542510d726d643350acb3cdb9dc76ad45611b59c9aa08372b4213",
    ),
}


def manifest(source, image):
    digest = hashlib.sha256()
    for name in INPUTS:
        digest.update(name.encode() + b"\0")
        digest.update(hashlib.sha256((source / name).read_bytes()).digest())
    if not image or len(image) > 0x2D00 or len(image) % 4:
        raise ValueError("Invalid Wi-Fi image size")
    return (
        f"{hashlib.sha256(image).hexdigest()}  wifi.bin\n{digest.hexdigest()}  inputs\n"
    )


def firmware(source, *, rebuild=False, verify=False):
    binary = CACHE / "wifi.bin"
    stamp = CACHE / "wifi.sha256"
    if not rebuild and binary.is_file() and stamp.is_file():
        image = binary.read_bytes()
        if stamp.read_text() == manifest(source, image):
            return image
    if verify:
        raise ValueError("Wi-Fi firmware cache missing or inconsistent")
    CACHE.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=CACHE) as folder:
        out = Path(folder).resolve()
        subprocess.run(["make", "-s", "-C", source, f"FW_OUT={out}"], check=True)
        image = (out / "wifi.bin").read_bytes()
        check = manifest(source, image)
        (out / "wifi.bin").replace(binary)
        stamp.write_text(check)
        return image


def dependency(name, root):
    url, expected = SOURCES[name]
    folder = CACHE / "downloads"
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f"{name}.tar.gz"
    if not path.is_file():
        with tempfile.NamedTemporaryFile(dir=folder, delete=False) as tmp:
            target = Path(tmp.name)
        try:
            subprocess.run(
                [
                    "curl",
                    "--fail",
                    "--location",
                    "--retry",
                    "3",
                    "--proto",
                    "=https",
                    "--output",
                    target,
                    url,
                ],
                check=True,
            )
            if hashlib.sha256(target.read_bytes()).hexdigest() != expected:
                raise ValueError(f"Invalid {name} archive")
            target.replace(path)
        finally:
            target.unlink(missing_ok=True)
    if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
        raise ValueError(f"Checksum mismatch for {path}")
    dest = root / name
    dest.mkdir()
    with tarfile.open(path, "r:gz") as archive:
        archive.extractall(dest, filter="data")
    (directory,) = dest.iterdir()
    return directory


def build(base, make, env, nightly, dependency_notices):
    root = base / "build/wireless"
    root.mkdir(parents=True)
    image = firmware(base / FIRMWARE, verify=env.get("D3_WIFI_VERIFY_CACHE") == "1")
    binary = root / "xtensa/wifi.bin"
    binary.parent.mkdir()
    binary.write_bytes(image)
    wpa, wolf, mbed = (dependency(name, root) for name in SOURCES)
    driver = root / "driver"
    stack = root / "stack"
    sdk = base / "build/sdk"
    platform = base / "3ds/wireless/ar6014"

    def run(*args):
        subprocess.run([*make, *args], cwd=base, env=env, check=True)

    # Use only the staged sources, including the SDK consumed by both examples.
    common = [f"D3_SDK={sdk}", f"MBEDTLS={mbed}", f"HOSTAP={wpa}", f"WOLF={wolf}"]
    adapters = ["-C", platform, f"OUT={driver}", f"IMAGE={binary}", *common]
    run(*adapters, "all")
    run(
        "-C",
        "3ds/examples/menu/wifi",
        *common,
        f"D3_WIFI_BUILD={stack}",
        f"D3_WIFI_SETTINGS_ADAPTER={driver}/libd3wifi-settings.a",
        f"D3_OUT={root}/settings",
        "d3app",
    )
    run(*adapters, f"STACK={stack}", "prebuilt")
    library = driver / "sd/libd3wifi.a"
    # Exercise exactly the path available to application developers.
    run(
        "-C",
        "3ds/examples/wifi",
        f"D3_SDK={sdk}",
        f"D3_WIFI_LIB={library}",
        f"D3_OUT={root}/client",
        "D3_WIFI_DEPS=missing",
        "d3app",
    )
    client = (root / "client/wifi-status.3dox").read_bytes()
    d3ox.check(client)
    files = {
        SETTINGS: (root / "settings/wifi.3dox").read_bytes(),
        LIBRARY: library.read_bytes(),
    }
    if binary.read_bytes() != image or b"WiFi password" in files[LIBRARY]:
        raise ValueError("Unexpected input to the application library")
    for output in [*files.values(), client]:
        if output.count(image) != 1 or str(base).encode() in output:
            raise ValueError("Inconsistent Wi-Fi release build")
    notices = b"\n\n".join(
        [
            b"3DOS Wi-Fi for Nintendo 3DS (GPL-3.0-only)",
            *(
                f"{name} source {url}\nSHA-256 {digest}".encode()
                for name, (url, digest) in SOURCES.items()
            ),
            (wpa / "README").read_bytes(),
            (wolf / "LICENSING").read_bytes(),
            (mbed / "LICENSE").read_bytes(),
            dependency_notices(sdk / "wireless/wifi", nightly),
        ]
    )
    return files, notices


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--compile", action="store_true")
    mode.add_argument("--verify", action="store_true")
    options = parser.parse_args()
    artifact = firmware(FIRMWARE, rebuild=options.compile, verify=options.verify)
    print(
        f"Wi-Fi firmware {len(artifact)} bytes, SHA-256 {hashlib.sha256(artifact).hexdigest()}"
    )

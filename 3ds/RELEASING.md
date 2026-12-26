# Releasing 3DOS for Nintendo 3DS

Publish **`3dos-3ds-copy-to-sd.zip`** as the only installable download. It installs the SD-first Luma payload, file browser, Hello 3DOS, Exozone Racing, wemu, ReactOS WineMine and the 12 px bitmap font. [Installation and controls](../README.md#quick-start) belong in the release notes alongside the ZIP checksum, supported hardware and known limitations. Steam Deck is a planned platform.

## Build on GitHub

Choose **Actions → Build and release SD ZIP → Run workflow**. The [manual workflow](../.github/workflows/build.yml) runs `make check-release`, then publishes the tested ZIP as the latest [GitHub Release](https://github.com/44670/3dos/releases). The ZIP is also available under **Artifacts**. The workflow caches the 3DS toolchain, Rust with `rust-src`, Unicorn, NumPy and SciPy by version. A separate cache stores the Cargo index and crate archives. Every run builds and tests a fresh ZIP.

The [Wi-Fi station](wireless/README.md#station-firmware) has a separate cache for the compiled image and its checksum. Only changes to its C or assembly sources, headers, Makefile, linker script or pinned compiler change the key. On a miss, including after cache eviction, the workflow downloads and verifies the Xtensa toolchain and rebuilds the image. Every run checks the image size and checksum. The cache covers the complete image, including the assembly entry point. The build verifies and unpacks [pinned Wi-Fi dependencies](tools/wifi_release.py), builds both ARM drivers, links a client using only the prebuilt library and checks the embedded firmware in all three outputs. The ZIP contains `3dos/__sys/wifi.3dox` and `3dos/__sys/libd3wifi.a`. Each SD card retains its own profile and seed.

Tags use the commit's UTC year and month followed by the first eight characters of its SHA, for example `v26.12-c26712dd`. Rerunning the same commit leaves an existing release unchanged. When updating wemu, push its public commit first and update the pinned `ref` in the workflow.

## Build locally

Use the [build toolchain](docs/BUILD_AND_TEST.md#building), Python 3.11.4 or later and the [simulator dependencies](docs/BUILD_AND_TEST.md#verification). For a fresh release build, install curl, autoconf, automake and libtool. Follow the [station firmware instructions](wireless/README.md#station-firmware) for the Xtensa compiler. Application developers can [use the SD ZIP directly](wireless/README.md#build-an-application-without-xtensa). Run these commands in the 3DOS source tree.

```sh
make -j2 test
make check-release
sha256sum build/3dos-3ds-copy-to-sd.zip
```

The [packager](tools/release.py) snapshots the current 3DOS tree and the committed ARM build inputs from [wemu](https://github.com/44670/wemu). In a Git checkout it prefers `../wemu-public-git` when available. Otherwise it uses `../wemu`. Use `WEMU=/path/to/checkout` to select a different tree or `WEMU_REV=<commit>` to override `HEAD`. Record both tested revisions before tagging.

`make release` builds the ZIP without the simulator checks. `make check-release` also verifies the FIRM section hashes, v4 images, dependency checksums, file list and notices. It boots the archived FIRM against the archived SD files, plays a note in Hello 3DOS, launches and exits Exozone Racing, returns from the wemu EXE prompt, enters USB Debug and reloads an application. The simulator acknowledges GPU commands without rasterizing them. Check game visuals and frame times on a console.

## Rebuild a release

Download the **3DOS and WineMine** and **wemu** sources linked in the release notes. Extract them into sibling directories named `3dos` and `wemu-public-git`. Follow the [build instructions](docs/BUILD_AND_TEST.md#building) and run `make -C 3dos release`. The workflow records the compiler versions. Cargo uses the locked dependencies and may need network access on the first build.

## Verify and publish

1. Inspect the file list. Extraction must merge `luma/` and `3dos/` at the console SD root. Preserve `/boot.firm`. The only payload is `luma/payloads/3dos.firm`. Exclude commercial games, saves, traces, RAM samples, AOT modules and unrelated PC binaries.
2. Keep `COPYING.txt` in the SD ZIP. Link both matching source revisions in the release notes.
3. On available hardware, check Luma cold boot, SD browsing, brightness, application return, DSpico detection with and without a cartridge, USB reload and a game selected by EXE. Clearly distinguish hardware coverage from simulation. Record any untested models and paths.
4. Run the workflow on the tested commit and compare the downloaded ZIP's SHA-256 with the release notes.

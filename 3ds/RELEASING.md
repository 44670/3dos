# Releasing 3DOS for Nintendo 3DS

Publish **`3dos-3ds-copy-to-sd.zip`** as the only download. It installs the SD-first Luma payload, file browser, Hello 3DOS, wemu, ReactOS WineMine and the 12 px bitmap font. [Installation and controls](../README.md#quick-start) belong in the release notes alongside the ZIP checksum, supported hardware and known limitations. Steam Deck is a planned platform.

## Build on GitHub

Choose **Actions → Build and release SD ZIP → Run workflow**. The [manual workflow](../.github/workflows/build.yml) runs `make check-release`, then publishes the tested ZIP as the latest [GitHub Release](https://github.com/44670/3dos/releases). The ZIP is also available under **Artifacts**.

Tags use the commit's UTC year and month followed by the first eight characters of its SHA, for example `v26.12-c26712dd`. Rerunning the same commit leaves an existing release unchanged. When updating wemu, push its public commit first and update the pinned `ref` in the workflow.

## Build locally

Use the [build toolchain](docs/BUILD_AND_TEST.md#building), Python 3.11 or later and the [simulator dependencies](docs/BUILD_AND_TEST.md#verification). Run these commands in the 3DOS source tree.

```sh
make -j2 test
make check-release
sha256sum build/3dos-3ds-copy-to-sd.zip
```

The [packager](tools/release.py) snapshots the current 3DOS tree and the committed ARM build inputs from [wemu](https://github.com/44670/wemu). In a Git checkout it prefers `../wemu-public-git` when available. Otherwise it uses `../wemu`, including when rebuilding an extracted download. Use `WEMU=/path/to/checkout` to select a different tree or `WEMU_REV=<commit>` to override `HEAD`. Record both tested revisions before tagging.

`make release` builds the ZIP without the simulator checks. `make check-release` also verifies the FIRM section hashes, v3 images, source archives, dependency checksums and notices. It boots the archived FIRM against the archived SD files, plays a note in Hello 3DOS, returns from the wemu EXE prompt, enters USB Debug and reloads an application. The other archives built by `make test` are local development and test outputs.

## Rebuild from the download

Extract `3dos/3dos-source.zip` and `3dos/wemu-source.zip` into the same empty folder. The 3DOS sources already include [WineMine](../vendor/reactos/README.md).

```sh
make -C 3dos release
```

## Verify and publish

1. Inspect the file list. Extraction must merge `luma/` and `3dos/` at the console SD root. Preserve `/boot.firm`. The only payload is `luma/payloads/3dos.firm`. Exclude commercial games, saves, traces, RAM samples, AOT modules and unrelated PC binaries.
2. Keep `COPYING.txt` and both source archives with the binaries.
3. On available hardware, check Luma cold boot, SD browsing, brightness, application return, DSpico detection with and without a cartridge, USB reload and a game selected by EXE. Clearly distinguish hardware coverage from simulation. Record any untested models and paths.
4. Run the workflow on the tested commit and compare the downloaded ZIP's SHA-256 with the release notes.

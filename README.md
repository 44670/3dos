# 3DOS

**3DOS is a library OS optimized for game consoles. It gives applications direct access to the hardware.**

Use 3DOS [subsystems](3ds/docs/SUBSYSTEMS.md) to port existing applications from Windows and other platforms to your console. Extend a subsystem with new APIs or build your own.

Nintendo 3DS is the first supported platform. **Steam Deck is planned.**

## How it works

- **Perf-maxxing with direct hardware access.** Spread work across all available CPU cores, control the full memory map and program GPU registers directly. On 3DS, you can keep frequently used data in [low-latency scratchpad memory](3ds/docs/SDK_3DS_GUIDE.md#scratchpad-memory).
- **One application at a time.** Your game links the SDK into its executable and takes exclusive control at launch. No background processes compete for memory or CPU time.
- **One OS core, many subsystems.** Each subsystem links the same 3DOS core and provides the APIs its applications expect. The bundled [**wemu**](https://github.com/44670/wemu) subsystem runs x86 code and handles Win32 calls so you can play Windows games like WineMine on a 3DS.
- **Designed for recursive self-improvement (RSI).** [USB debugging](3ds/docs/USB_DEBUG.md) speeds up game development by letting AI agents iterate on real hardware without human intervention. An agent can reset the app, transfer files, load new code, capture screenshots and diagnose crashes, then patch the code and test again.

## Quick start

1. Download [**`3dos-3ds-copy-to-sd.zip`**](https://github.com/44670/3dos/releases/latest/download/3dos-3ds-copy-to-sd.zip). Use a FAT32 console SD card with Luma3DS installed.
2. Extract the ZIP at the **root of the console SD card**. Merge the `luma` and `3dos` directories. Leave the existing `/boot.firm` in place. The archive includes `/luma/payloads/3dos.firm` and `/3dos/menu.3dox`.
3. Hold **START** while powering on. Choose **3dos.firm** if Luma shows the chainloader menu.
4. The file browser opens at `/3dos`. Open [**`race.3dox`**](3ds/examples/race/README.md) for Exozone Racing. Hold **A** to accelerate, steer with the Circle Pad and press **R** to boost. **SELECT** returns to the browser.

Open `hello.3dox` to try **Piano**, **3D Orbit** or **Input monitor**.

Press **POWER** briefly to shut down.

## Guides

The shared [SDK](sdk/README.md) builds with `cargo build` or `make`. Run `make 3ds` for the [Nintendo 3DS backend](3ds/docs/BUILD_AND_TEST.md).

- [Run Windows games or add a subsystem](3ds/docs/SUBSYSTEMS.md)
- [General SDK guide](docs/SDK_GENERAL_GUIDE.md) — Portable game code, input and rendering
- [Nintendo 3DS SDK guide](3ds/docs/SDK_3DS_GUIDE.md) — Build a 3DOX, try the demos and tune performance
- [Debug over USB and transfer files](3ds/docs/USB_DEBUG.md)
- [Build and test 3DOS](3ds/docs/BUILD_AND_TEST.md)

## License

3DOS offers its [platform-independent code](LICENSE) under either MIT or GPLv3 and its 3DS-specific code under GPLv3 only.

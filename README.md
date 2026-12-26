# Disclaimer

**Run only software you trust.** 3DOS apps run without a sandbox. As with CIA and 3DSX homebrew, malicious code can permanently damage your 3DS.

The SDK’s [hardware safeguards](docs/3DS_SAFEGUARDS.md) restrict when and how apps can read from or write to critical hardware. They reduce the risk of accidental damage from software bugs or mistakes by AI agents. Just like in CIA and 3DSX homebrew, malicious code can bypass these safeguards in several ways, including by replacing files on your SD card.

3DOS is provided “as is” without warranty of any kind. **Use it at your own risk.**

# 免责声明

**只运行你信任的软件。** 3DOS 不提供沙箱隔离。无论是 3DOS 应用还是 CIA、3DSX 自制软件，其中的恶意代码都可能对你的 3DS 造成永久性损害。

SDK 的[硬件保护措施](docs/3DS_SAFEGUARDS.md)限制了应用读写关键硬件的时机和方式，有助于降低软件缺陷或 AI 智能体误操作造成硬件损坏的风险。和 CIA、3DSX 自制软件一样，恶意代码可以通过替换 SD 卡上的文件等方式绕过这类保护措施。

3DOS 按原样提供，不作任何形式的保证。**使用风险由你自行承担。**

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
- [Wi-Fi setup and application development](3ds/wireless/README.md) — Use **START → Wi-Fi** on New 3DS and link the prebuilt library from the SD ZIP without Xtensa
- [Build and test 3DOS](3ds/docs/BUILD_AND_TEST.md)

## License

3DOS offers its [platform-independent code](LICENSE) under either MIT or GPLv3 and its 3DS-specific code under GPLv3 only.

# Application subsystems

A subsystem is a 3DOX application that runs software from another platform. The [3DOS browser](../../README.md#quick-start) chooses a subsystem when you open a file. Keep the programs in `/3dos/subsystems/` and game data in `/3dos/games/<platform>/`.

## Windows games

The bundled [**wemu**](https://github.com/44670/wemu) subsystem runs 32-bit Windows games. Open **games → windows → demos → winmine.exe** and press **A** to play WineMine in interpreter mode. Left-click a square to reveal it or right-click to place a flag. The top screen shows an arrow unless the guest hides its cursor.

Place each additional game in its own folder under `/3dos/games/windows/`. For example, use the following layout for your own copy of Rich4.

```text
/3dos/subsystems/wemu.3dox
/3dos/games/windows/rich4/Game/rich4.exe
/3dos/games/windows/rich4/Game/rich4.wemu.aot    (optional)
/3dos/games/windows/rich4/Media/
```

Select an EXE in the browser to pass its absolute SD path to wemu. This works outside the default games folder too. For Rich4, App DB mounts the executable directory as C and the sibling `Media` directory as D. Opening `wemu.3dox` directly prompts you to select an EXE in the menu. Place a trusted `wemu.3dox` beside the EXE to use a different build for every EXE in that directory. The browser marks this choice as `LOCAL SUBSYSTEM`.

Press **START** to pause and choose **Touchpad**, **Keyboard**, **Game on lower screen** or **Exit game**. In the lower-screen view, touch the picture to click or drag. **SELECT** toggles the keyboard and returns to the previous view.

| Control | Action |
| --- | --- |
| Circle Pad or slide on the touchpad | Move the mouse |
| C-stick on New 3DS | Move the pointer slowly |
| Tap, or tap then hold and slide | Left-click or drag |
| L / R | Left / right mouse button |
| A / B / X | Enter / Escape / Space |
| D-pad / Y | Arrow keys / toggle zoom |
| START + SELECT | Exit immediately |

If no EXE was selected or the game fails, press B or tap the prompt. Compatibility is limited and game audio is unavailable in wemu.

An ahead-of-time (AOT) module lets wemu run compiled ARM code. If the module is missing or rejected, wemu shows how to build one on a computer. Press A or tap to continue with the slower interpreter. B goes back. A valid AOT file skips this prompt.

Use only trusted images, games and modules. A matching `<exe-stem>.wemu.aot` runs native ARM code. Checksums detect mismatches and corruption but cannot authenticate a publisher.

## Add a subsystem

The browser knows wemu and `.exe` files without a configuration file. For a third-party subsystem, copy the program and a matching TOML file into `/3dos/subsystems/`. For example, pair `ps1.3dox` with `ps1.toml` containing the following two fields.

```toml
path = "games/ps1"
extensions = ["cue", "chd"]
```

Press **X** to refresh. A single matching subsystem opens the file anywhere on the SD card. When several support its extension, choose one with Up / Down and A, or tap its name. The longest matching folder under `/3dos` appears first, including its subfolders. B cancels. A visible `ps1.3dox` in the selected file's own directory overrides the installed binary for that folder. The menu displays an error if the local image fails validation.

The menu passes the absolute file path as `argv[1]`. See the [manifest limits and launch contract](../sdk/README.md#subsystem-associations). The PS1 configuration is an example. Only wemu ships with 3DOS.

## Launch and return

The menu loads an application directly at `0x20100000`. The return path loads the menu directly at `0x20000000`. The SDK flushes stdio, checks the target range, verifies the payload, closes all files, unmounts the volume and stops the SD controller before jumping. Failure leaves the caller running. To switch between applications on SD, go through the menu. The [SDK guide](../sdk/README.md#switching-applications) describes both calls. [USB `reload`](USB_DEBUG.md#test-the-usb-route) can replace either image from the host.

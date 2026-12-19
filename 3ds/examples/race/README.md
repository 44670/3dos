# Exozone Racing

Tidelock is a three-lap sprint above an ice ocean. Race four rivals through spillways, climb past the sky rays and dive into Sunport. Each lap covers 2,048 m. The game generates its models, textures, animations and music from source and needs no separate data files.

## Build

Use devkitARM, libctru, citro3d, picasso, 3DS zlib, GNU Make 4.3 or newer and Python 3 with NumPy and SciPy. From the repository root run

```sh
make race
```

Copy `build/race.3dox` to `/3dos/` or use `make -C 3ds/examples/race usb` with a connected debug loader. Set `ART_PYTHON` to select the Python interpreter for texture generation. Run `make -C 3ds/examples/race check` for a native test of the controls, three laps and sound cues.

## Drive

- Steer with the Circle Pad or D-pad. Hold A for full power and B to brake.
- Follow another craft to charge the meter. Cross cyan arrows for a speed burst and extra charge. R spends half a meter on a boost.
- START pauses or resumes. Press Y while paused to toggle the music. X restarts with manual controls. SELECT returns to the file browser or the direct USB debug session.
- The depth slider controls stereo. At zero the game uses 800 × 240 where available. A 2DS uses 400 × 240. The lower screen stays black.

## USB console

Send `auto` to race three laps on autopilot or `race` to restart with manual controls. Use `hold` and `run` to freeze and resume the simulation. A distance from `0` to `2047` selects a fixed camera test with the starting grid moved to that point. Use `exit` to return to the loader.

The console prints cumulative frame timings in microseconds from the green light. `render` includes input, simulation, command generation, both eyes and display transfers up to the LCD wait. `dt` includes the wait. A frame interval above 22 ms counts as a miss. Capturing screens pauses the CPU and affects the measurement.

## Rendering

The renderer uses [libctru](https://github.com/devkitPro/libctru) and [citro3d](https://github.com/devkitPro/citro3d) by fincs and contributors for PICA commands, shaders and matrices. [zlib](https://zlib.net/) decompresses the generated assets.

The game selects 268 MHz with L2 off and uses core 0. The authoring tools precompute visible index ranges for every 16 m of road. At launch, the game expands them in FCRAM and bakes 64 poses each for the ocean and the sky rays. Both eyes share a reflection pass. While PICA draws the first eye, the CPU builds the second command list. The display pages, track vertices, render targets and textures use common VRAM. See the [GPU notes](../../../docs/3DS_GPU_NOTES.md) for hardware measurements.

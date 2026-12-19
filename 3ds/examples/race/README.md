# Exozone Racing

Race four rivals over three laps of Tidelock, a 3,072 m circuit above an ice ocean. Climb past the sky rays, dive into a flooded ice cavern and chase the trains through Sunport. The game generates its models, textures, animations and music from source and needs no separate data files.

## Build

Use devkitARM, libctru, citro3d, picasso, 3DS zlib, GNU Make 4.3 or newer and Python 3 with NumPy and SciPy. From the repository root run

```sh
make race
```

Copy `build/race.3dox` to `/3dos/` or use `make -C 3ds/examples/race usb` with a connected debug loader. Set `ART_PYTHON` to select the Python interpreter for texture generation. Run `make -C 3ds/examples/race check` for a native test of the controls, three laps and sound cues.

## Drive

- Steer with the Circle Pad or D-pad. Hold A for full power and B to brake.
- Follow another craft to charge the meter. Cross cyan arrows for a speed burst and extra charge. R spends half a meter on a boost.
- Follow the pale line through the 528 m flooded section. Deeper water slows the craft until you boost. The roof breaks open at different points on each lap. Watch for the flash and the wave that follows the impact.
- START pauses or resumes. Press Y while paused to toggle the music. X restarts with manual controls. SELECT returns to the file browser or the direct USB debug session.
- The depth slider controls stereo. At zero the game uses 800 × 240 where available. A 2DS uses 400 × 240. The lower screen stays black.

## USB console

Send `auto` to race three laps on autopilot or `race` to restart with manual controls. Use `hold` and `run` to freeze and resume the simulation. A distance from `0` to `3071` moves the starting grid to that point and freezes the camera. Try `1340` for backlit spray or `1481` for the lantern jellyfish. Use `exit` to leave the race.

The console prints cumulative frame timings in microseconds from the green light. `render` includes input, simulation, command generation, both eyes and display transfers up to the LCD wait. `dt` includes the wait. A frame interval above 22 ms counts as a miss. Capturing screens pauses the CPU and affects the measurement.

## Rendering

The renderer uses [libctru](https://github.com/devkitPro/libctru) and [citro3d](https://github.com/devkitPro/citro3d) by fincs and contributors for PICA commands, shaders and matrices. [zlib](https://zlib.net/) decompresses the generated assets.

The game selects 268 MHz with L2 off and uses core 0. The authoring tools precompute visible index ranges every 16 m. At launch the game expands them in FCRAM and bakes 64 poses each for the ocean, the flood, the rays and the jellyfish. A 32-slot VRAM ring holds the working set of road tiles.

The game also bakes 118 frames for each of nine ice falls. When a roof panel breaks, the CPU writes new colors directly to the affected vertices in VRAM. A rolling wave grid responds to the craft and falling ice.

Both eyes share one reflection pass. PICA combines that reflection with moving caustics on the water. When droplets hit the lens, each eye samples a padded copy of its own tiled color buffer. The HUD is drawn last with up to 18 pixels of crossed disparity. See the [GPU notes](../../../docs/3DS_GPU_NOTES.md) for hardware measurements.

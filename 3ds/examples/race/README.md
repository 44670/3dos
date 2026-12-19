# Exozone Racing

Race four rivals over three laps of Tidelock, a 5,120 m circuit above and below an ice ocean. Fly past sky rays, cross a collapsing ice cavern and dive through a reef beneath a giant glassback. Race between curling waves on the way back to Sunport. The game generates its models, textures, animations and music from source and needs no separate data files.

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
- On the last sea crossing, watch which side curls over the rail. Steer into the current as it hits. A rival further up the track can give you an early warning.
- START pauses or resumes. Press Y while paused to toggle the music. X restarts with manual controls. SELECT returns to the file browser or the direct USB debug session.
- The depth slider controls stereo. At zero the game uses 800 × 240 where available. A 2DS uses 400 × 240. The lower screen stays black.

## USB console

Send `auto` to race three laps on autopilot or `race` to restart with manual controls. Use `hold` and `run` to freeze and resume the simulation. Use `pause` to toggle the pause menu and `exit` to leave the race. A distance from `0` to `5119` moves the grid to that point and freezes the camera. Send `run` to see the water and wildlife react.

| Meters | Landmark |
| ---: | --- |
| 1,296–1,824 | Flood channel, hanging jellyfish and nine ice falls across three laps |
| 1,900–2,650 | Two schools of luminous rays under the aurora |
| 2,970–3,684 | Dive through the coral shelves and pass the glassback |
| 3,904–4,416 | Alternating breakers that sweep all five craft sideways |
| 4,610 | Sunport rail crossing |

The console prints cumulative frame timings in microseconds from the green light. `render` includes input, simulation, command generation, both eyes and display transfers up to the LCD wait. `dt` includes the wait. A frame interval above 22 ms counts as a miss. Capturing screens pauses the CPU and affects the measurement.

## Rendering

The renderer uses [libctru](https://github.com/devkitPro/libctru) and [citro3d](https://github.com/devkitPro/citro3d) by fincs and contributors for PICA commands, shaders and matrices. [zlib](https://zlib.net/) decompresses the generated assets.

The game targets Old 3DS at 268 MHz with L2 off. It uses the common 128 MiB of FCRAM and 6 MiB of VRAM. The authoring tools precompute visible index ranges every 16 m. At launch the game expands them in FCRAM and bakes 64 poses each for the ocean, the flood, the rays and the jellyfish. A 32-slot VRAM ring holds the working set of road tiles.

The game also bakes 118 frames for each of nine ice falls. When a roof panel breaks, the CPU writes new colors directly to the affected vertices in VRAM. A rolling wave grid responds to the craft and falling ice.

The breakers run on the race clock. Core 0 samples the bow and stern of each pontoon, even for offscreen rivals. Relative water velocity and immersion drive drag, sideways motion, roll, lift and yaw.

Core 1 builds 256 wave poses while core 0 prepares the course. During the crossing it computes one tick ahead of PICA. Each impact sends a ripple through the surface and throws a sheet of spray from the center of pressure. The rolling height field, foam and particles use [AXI WRAM](../../docs/SDK_3DS_GUIDE.md#when-axi-helps) when mapped. FCRAM and core 0 can handle the same work if scratch memory or the worker is unavailable.

Both eyes share one reflection pass. PICA combines that reflection with moving caustics on the water. When droplets hit the lens, each eye samples a padded copy of its own tiled color buffer. The HUD is drawn last with up to 18 pixels of crossed disparity. See the [GPU notes](../../../docs/3DS_GPU_NOTES.md) for hardware measurements.

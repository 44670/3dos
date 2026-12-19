# Exozone Racing

Tidelock is a three-lap sprint on a 2,048 m circuit above an ice ocean. The game runs on core 0 at 268 MHz with L2 off. All geometry, lighting, textures and animation are generated from source.

## Build

Use devkitARM, libctru, citro3d, picasso, 3DS zlib, GNU Make 4.3 or newer and Python 3 with NumPy and SciPy. From the repository root run

```sh
make sdk
make -C 3ds/examples/race
```

Set `PYTHON` to the interpreter with NumPy and SciPy. Copy `3ds/examples/race/build/race.3dox` to `/3dos/` or use `make -C 3ds/examples/race usb` with a connected debug loader.

## Drive

- Steer with the Circle Pad or D-pad. Hold A for full power and B to brake.
- Follow another craft to charge the meter. Cross cyan arrows for a speed burst and extra charge. R spends half a meter on a boost.
- START pauses or resumes. X restarts and SELECT leaves the race.
- The depth slider controls stereo. At zero the game uses 800 × 240 where available. A 2DS uses 400 × 240. The lower screen stays black.

## USB console

Send `auto` to race three laps on autopilot or `race` to restart with manual controls. Use `hold` and `run` to freeze and resume the simulation. A distance from `0` to `2047` selects a fixed camera test with the starting grid moved to that point. Use `exit` to return to the loader.

See the [GPU notes](../../../docs/3DS_GPU_NOTES.md) for the hardware measurements.

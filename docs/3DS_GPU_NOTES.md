# 3DS GPU notes

Record the hardware, mode, workload and observed result. Keep emulator findings separate. Replace guesses when a measurement settles the question.

## First draw

- **Write all four lanes of each vertex output.** A projective UV output used XY for ST and Z for Q. With `add uv.xy, r2, r1` followed by `mov uv.z, r2.zzzz`, Azahar rendered the scene but the console never signaled draw completion. Changing only the final mask to `uv.zw` fixed it. Test both a triangle and the full shader.
- To isolate a stall, submit a list containing only FINALIZE, then state, then one draw. End lists on a 16-byte boundary. Give each wait a deadline. The CPU and USB monitor can still work while P3D is stuck.
- On this console, briefly asserting just the geometry and rasterizer resets (bits 2 and 3 low in `0x10141200`) recovered a stalled P3D. Restore the prior control word, reinitialize P3D and reissue all state. Leave the display controllers running.

## Buffers and completion

- P3D renders tiled images. Use PPF to convert them to LCD order. The native top view is 240 × 400 per eye. A 16-bit eye costs 187.5 KiB. Two colors and one reusable D16 depth buffer cost 562.5 KiB.
- `0x10400034` exposes **latched completion**. On our unit bits 26, 27, 30 and 31 tracked PSC0, PSC1, PPF and P3D. Acknowledge the previous operation, observe the bit clear, submit, then wait for it to set. An initial zero alone does not establish idleness.
- Keep the CPU away from live GPU output. Clean cached FCRAM input once for static data and after edits for dynamic data. VRAM is non-cacheable. Preserve the two loader screen pairs at `0x18300000` and `0x18400000`, each 0x7E900 bytes.
- **New 3DS XL, 268 MHz, PL310 disabled.** Two parallel 192,000-byte VRAM fills in opposite banks took 52–53 µs. One 240 × 400 RGB565 VRAM-to-VRAM display transfer took 76 µs. These are isolated samples including polling, with endpoint and guard words checked.
- **Reading the current frame as a texture.** On that XL, PPF raw copy of each tiled RGB565 eye with input dimension zero and output `(16 << 16) | 240` padded each eight-line strip to 256 pixels. After waiting for the copy, sampling the separate 256 × 512 texture at `((240 - y) / 256, 1 - x / 512)` reproduced a 320 × 160 rectangle exactly in both eye captures. Use screen pixel centers for x and y.

### Scanout under load

On the same XL, a fixed stereo view of Tidelock produced identical RGB565 pixels in both alternating page pairs. The top display counter at `0x104000a0` advanced by 51,200 per refresh with P3D idle. With the inherited PSC priorities (`0x1111ef00`, `0x112`) and rendering enabled it advanced by only 50,944–51,008 for 40 consecutive refreshes.

- The [libn3ds DMA priorities](https://github.com/profi200/libn3ds/blob/a3975be4d544a0a60406b9570e504092b43f1ea2/source/arm11/drivers/gfx.c#L154-L165) at `0x10400050/54` (`0x22221200`, `0xff2`) restored the idle average. Reverting reproduced the drop. Cost at the starting line was about 0.05 ms per pair.
- **Use DMA size 1 for RGB565 on both memory types.** [Size 3 is incompatible with FCRAM](https://docs.mikage.app/GPU/External_Registers/#framebuffer-format). Switching it per swap left the XL with a black LCD, zero display reads and intact VRAM screenshots. Set size 1 before publishing any FCRAM address. Ten switches between stereo, wide and mono then kept both counters advancing. Compare against an idle baseline using the same DMA size.

## Stereo

[Azahar tracks three layouts](https://github.com/azahar-emu/azahar/blob/9103e90217ea1ca7252dd03e2cc73d366fe0c91f/src/video_core/right_eye_disabler.h#L16-L40). Games reuse one target, keep separate targets or use different viewports in one larger target. The [modeled rasterizer](https://github.com/azahar-emu/azahar/blob/9103e90217ea1ca7252dd03e2cc73d366fe0c91f/src/video_core/pica/regs_framebuffer.h#L207-L259) has one color and one depth address per draw. A shared allocation or command list does not imply automatic stereo rasterization.

Keep both eyes on the same simulation tick. Share distant reflection work. For matching PNGs, pause once, run `screen top` and `screen right` with [d3ox.py](../3ds/tools/d3ox.py), then resume.

## Pixel cost

New 3DS XL at 268 MHz with L2 off, initial Tidelock scene, two eyes, 256 × 128 shared reflection, 46 draws and 20,664 submitted triangles. Times include list construction, clears, drawing and PPF, excluding the display wait. The observed refresh period was 16.72 ms.

| Per eye | PPF flags | Start line |
| --- | --- | ---: |
| 400 × 240 | `0x00002200` | 7.06 ms |
| 400 × 480 | `0x01002200` | 11.45 ms, first frame |
| 800 × 480 | `0x02002200` | 19.47 ms |

Pack **unscaled** dimensions into both PPF size registers, with the rotated width in the low half. At 800 × 480 this is `(800u << 16) | 480u`. This is supersampling. Both axes are halved in the output.

- Switching the opaque blend factors to ONE/ZERO alone barely changed the 4× result. Disabling `COLORBUFFER_READ` for opaque draws also saved bandwidth.
- **Flush and invalidate the framebuffer before restoring color reads for blending.** Skipping that transition changed 48,321 pixels across 96 left-eye views. With it, every RGB565 pixel matched the always-readable baseline. Native stereo dropped to 6.19 ms at the same starting line.
- **Move hot geometry selectively.** A later Tidelock build moved 920 KiB of track vertices and 55.125 KiB of shared road and sea indices from FCRAM to free VRAM ranges. Over 11 fixed stereo views, 27 frames each, the mean fell from 8.89 to 8.50 ms. All 11 left-eye images matched.

## Tidelock

[Exozone Racing](../3ds/examples/race/README.md) on a New 3DS XL at 268 MHz with L2 off, core 0 only. The New 3DS memory system remains active.

- **Overlap submissions.** Building the second command list while PICA drew the first eye reduced the average over 32 fixed stereo views from 11.38 to 11.07 ms.
- **Use the second sampler.** A 16 KiB L8 panel pattern added to the projected road reflection with signed TEV addition cost 0.074 ms per frame over a 3,834-frame stereo race.
- **Check triangle order on hardware.** Trimming the start of visible ocean rows changed low RGB565 bits in 11 of 32 stereo views. Keeping the start and trimming the end matched all 32 pairs. A separate full-steer comparison found two edge pixels different in one of 256 views with scenery culling enabled.

In the 3,072 m version, a 32-slot VRAM ring holds the near road while FCRAM holds the lap. In the flooded tunnel, omit the hidden ocean and submerged road and fade broad translucent shafts before the camera crosses them. At 1,694 m with five craft in view, the peak of ten stereo frames fell from 20.73 to 12.29 ms when we reduced near-camera overdraw and delayed the outdoor pass.

A three-lap run from the SD menu at 48% depth averaged 10.10 ms with a 14.89 ms peak over 5,772 racing frames. The refresh interval averaged 16.72 ms and none exceeded 22 ms. Timing starts at green and excludes startup. Old 3DS hardware still needs separate measurements.

Register references include the libn3ds [GX layout](https://github.com/profi200/libn3ds/blob/a3975be4d544a0a60406b9570e504092b43f1ea2/include/arm11/drivers/gx.h), [power controls](https://github.com/profi200/libn3ds/blob/a3975be4d544a0a60406b9570e504092b43f1ea2/include/arm11/drivers/pdn.h) and [PICA registers](https://github.com/profi200/libn3ds/blob/a3975be4d544a0a60406b9570e504092b43f1ea2/include/arm11/drivers/gpu_regs.h).

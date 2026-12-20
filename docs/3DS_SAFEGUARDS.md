# 3DS hardware safeguards

3DOS applications run with privileged access to the hardware. The SDK can catch some programming mistakes, but an application can bypass its checks.

## Protected I²C buses

The SDK keeps two I²C controllers in [separate MMU domains](../3ds/BOOT.md#protected-io). Both are normally inaccessible. The driver opens one domain for a single checked transaction, then closes it.

| Controller | Allowed operations |
| --- | --- |
| I²C2, system microcontroller | Read the console model, 3D slider and power button events, enable power button events, and shut down the displays or console. |
| I²C1, New 3DS parallax barrier | Read pin levels, output latches and direction, configure outputs and set the barrier mask. Only the 10 ms timer interrupt uses this bus. |

The [driver](../3ds/boot/arm11/i2c.rs) accepts requests only from core 0. I²C1 also requires IRQ mode. Each request must match the [allowlist](../3ds/boot/arm11/i2c_policy.rs) for the caller’s operation key, register, direction, length and write values. The key helps catch accidental calls. It cannot authenticate the caller.

## Memory and debugging

The SDK maps code, constants and the inactive menu read-only to catch stray CPU writes. Privileged code can change these mappings, and CPU page permissions do not restrict DMA.

Use [USB debugging](../3ds/docs/USB_DEBUG.md) only with a trusted computer. The host can load code and modify memory.

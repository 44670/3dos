#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run an SDK 3DOX through the local ARM9/ARM11 model, without USB hardware."""

import argparse
import hashlib
import json
import math
import os
import sys
import time
from collections import deque
from contextlib import ExitStack
from pathlib import Path

import d3ox

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / "tests"),
    os.getenv("UNICORN_PATH", str(ROOT.parent / "tmp/test-tools")),
]

from fixture import fat_card
from power_fixture import Power
from sdk_fixture import App
from unicorn import UC_HOOK_CODE, UC_QUERY_TIMEOUT, UcError
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2

# Fixed dispatch entry in 3ds/boot/arm11/debug_abi.rs. Observing this gate works
# even for a stripped application with no ELF or symbol table on the host.
GATE, LOG, FAULT = 0x200C1020, 2, 7


class Card:
    """A read-only raw SD image with a private sector overlay for each run."""

    def __init__(self, stream):
        self.stream = stream
        size = stream.seek(0, os.SEEK_END)
        if size < 512 or size % 512:
            raise ValueError("expected a whole number of 512-byte SD sectors")
        self.sectors = size // 512
        self.changed = {}

    def get(self, sector, default):
        if sector in self.changed:
            return self.changed[sector]
        if not 0 <= sector < self.sectors:
            return default
        self.stream.seek(sector * 512)
        data = self.stream.read(512)
        if len(data) != 512:
            raise OSError(f"short backing image read at sector {sector}")
        return data

    def __setitem__(self, sector, data):
        if not 0 <= sector < self.sectors or len(data) != 512:
            raise ValueError(f"invalid SD write at sector {sector}")
        self.changed[sector] = bytes(data)


class Simulator:
    """Boot 3dos.firm through its USB fallback and upload a 3DOX."""

    def __init__(self, app, *, card=None, new_3ds=False):
        if not __debug__:
            raise RuntimeError("the hardware model requires Python assertions")
        app = Path(app).resolve()
        if app.suffix != ".3dox":
            raise ValueError("expected an SDK .3dox application")
        data = d3ox.read_file(app)
        d3ox.check(data)
        self.app_sha256 = hashlib.sha256(data).hexdigest()
        self.debug = (
            data[d3ox.HEADER_SIZE + 32 : d3ox.HEADER_SIZE + 40] == d3ox.DEBUG_HEADER
        )
        self.log = bytearray()
        self.state = None
        self.stop = "entry"
        self.wall = self.cpu = 0.0
        self.finished = False
        with ExitStack() as stack:
            if card is not None:
                disk = Card(stack.enter_context(Path(card).open("rb")))
            else:
                disk = fat_card()
            name = str(app.with_suffix(""))
            self.machine = m = App(
                name,
                image=data,
                usb=True,
                debug=self.debug,
                disk=disk,
            )
            m.mcu.model = 4 if new_3ds else 0
            self.power = Power(m, image=data) if new_3ds else None
            if self.power:
                # Each cache line would otherwise add a permanent trace entry.
                self.power.writes = deque(maxlen=0)
            if self.debug:
                m.a11.hook_add(UC_HOOK_CODE, self._debug, None, GATE, GATE)
            self.files = stack.pop_all()

    def close(self):
        self.files.close()
        self.finished = True

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def _debug(self, uc, pc, size, context):
        op = uc.reg_read(UC_ARM_REG_R0)
        if op == LOG:
            ptr, n = uc.reg_read(UC_ARM_REG_R1), uc.reg_read(UC_ARM_REG_R2)
            if n:
                self.log.extend(uc.mem_read(ptr, n))
        elif op == FAULT:
            # Let the FIRM acknowledge the exit, including the actual SD
            # teardown, then stop before consuming the next empty USB poll.
            self.machine.pico.stop_on_idle = True

    def input(
        self, *, keys=0, touch=None, circle=(0, 0), cstick=(0, 0), zl=False, zr=False
    ):
        """Replace all held inputs. Touch coordinates use lower LCD pixels."""
        if (
            len(circle) != 2
            or not 0 <= keys <= 0xFFF
            or not all(-2047 <= v <= 2047 for v in circle)
        ):
            raise ValueError("expected a 12-bit key mask and signed 12-bit axes")
        if touch is not None:
            x, y = touch
            if not (0 <= x < 320 and 0 <= y < 240):
                raise ValueError("touch position lies outside the lower LCD")
            touch = round(x * 4095 / 319), round(y * 4095 / 239)
        if len(cstick) != 2 or not all(-127 <= v <= 127 for v in cstick):
            raise ValueError("expected C-stick axes in -127..127")
        if not self.power and (any(cstick) or zl or zr):
            raise ValueError("extra inputs require a New 3DS")
        if self.power:
            self.machine.extra.set(*cstick, zl, zr)
        self.machine.keys(keys)
        self.machine.spi.pen(touch, circle)

    def command(self, line, *, timeout=10):
        """Send one debug line and return log bytes emitted while polling."""
        if self.finished or not self.debug or self.stop == "entry":
            raise RuntimeError("commands need a running debug application")
        start = len(self.log)
        wall, cpu = time.monotonic(), time.process_time()
        try:
            d3ox.send_line(self.machine, line, timeout=timeout)
        except AssertionError:
            # The monitor failed to reach a resumable USB poll.
            self.finished = True
            raise
        finally:
            self.wall += time.monotonic() - wall
            self.cpu += time.process_time() - cpu
        return bytes(self.log[start:])

    def run(self, *, frames=None, samples=None, timeout=60):
        """Advance to a presentation, a complete input sample or a debug exit."""
        if self.finished:
            raise RuntimeError("the simulation is no longer resumable")
        if not math.isfinite(timeout) or timeout < 0.000001:
            raise ValueError("timeout must be at least one microsecond")
        if frames is not None and samples is not None:
            raise ValueError("choose one stop condition")
        if frames is None and samples is None and not self.debug:
            raise ValueError(
                "use --frames, --samples or rebuild with D3_DEBUG=1 to observe exit"
            )
        if any(n is not None and n <= 0 for n in (frames, samples)):
            raise ValueError("frame and input counts must be positive")
        m = self.machine
        frame = 0 if frames is None else len(m.display.frames) + frames
        sample = 0 if samples is None else m.spi.fifo_reads + samples
        m.display.stop_at, m.spi.stop_at = frame, sample
        m.pico.stop_on_idle = m.pico.idle = False
        self.finished = True
        wall, cpu = time.monotonic(), time.process_time()
        try:
            # Unicorn can repeat destructive MMIO reads when resumed after a
            # timeout. Only resume at a non-destructive status read.
            m.a11.emu_start(m.pc(), 0x28000000, timeout=int(timeout * 1_000_000))
        except UcError as exc:
            raise RuntimeError(f"ARM11 at {m.pc():08x}: {exc}") from exc
        finally:
            self.wall += time.monotonic() - wall
            self.cpu += time.process_time() - cpu
        if m.a11.query(UC_QUERY_TIMEOUT):
            raise TimeoutError(f"ARM11 timed out at {m.pc():08x}")
        if m.pico.idle:
            self.state = m.status()
            if self.state[:2] != (d3ox.STOPPED, 5):
                raise RuntimeError(f"abnormal ARM exit: {d3ox.describe(self.state)}")
            self.stop = "exit"
            if frame or sample:
                raise RuntimeError("application exited before the requested stop")
        elif frame and not m.display.stop_at and len(m.display.frames) == frame:
            self.stop, self.finished = "frame", False
        elif sample and not m.spi.stop_at and m.spi.fifo_reads == sample:
            self.stop, self.finished = "sample", False
        else:
            raise RuntimeError(f"unexpected ARM11 stop at {m.pc():08x}")

    def screens(self):
        """Return PNGs for the most recently presented RGB565 pages."""
        m = self.machine
        if not m.display.frames:
            return {}
        top, bottom = m.display.frames[-1]
        width = m.display.last_width
        if width not in (400, 800):
            raise ValueError(f"unsupported top LCD width {width}")
        pages = {"top": (top, width), "bottom": (bottom, 320)}
        if m.display.last_stereo:
            pages["right"] = top + 400 * 240 * 2, 400
        return {
            name: d3ox.rgb_png(bytes(m.a11.mem_read(addr, w * 240 * 2)), w)
            for name, (addr, w) in pages.items()
        }

    def save(self, out):
        """Save a checkpoint without advancing the simulated application."""
        out = Path(out)
        out.mkdir(parents=True, exist_ok=False)
        screens = self.screens()
        for name, data in screens.items():
            (out / f"{name}.png").write_bytes(data)
        (out / "debug.log").write_bytes(self.log)
        m = self.machine
        m.csnd.update()
        report = {
            "app_sha256": self.app_sha256,
            "new_3ds": self.power is not None,
            "frames": len(m.display.frames),
            "samples": m.spi.fifo_reads,
            "pcm_started": m.csnd.started,
            "pcm_completed": m.csnd.completed,
            "stop": self.stop,
            "arm11_pc": f"{m.pc():08x}",
            "sd_reads": len(m.sd.reads),
            "sd_writes": len(m.sd.writes),
            "host_wall_s": self.wall,
            "host_cpu_s": self.cpu,
            "screens": {
                name: hashlib.sha256(data).hexdigest() for name, data in screens.items()
            },
        }
        (out / "sim.json").write_text(json.dumps(report, indent=2) + "\n")
        return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument(
        "--card", type=Path, help="raw FAT image with disposable writes"
    )
    stop = parser.add_mutually_exclusive_group()
    stop.add_argument("--frames", type=int, help="stop on presentation N")
    stop.add_argument("--samples", type=int, help="stop after input sample N")
    parser.add_argument(
        "--timeout", type=float, default=60, help="host seconds after upload"
    )
    parser.add_argument(
        "--keys", type=lambda x: int(x, 0), default=0, help="held physical 3DS HID bits"
    )
    parser.add_argument("--touch", type=int, nargs=2, metavar=("X", "Y"))
    parser.add_argument(
        "--circle", type=int, nargs=2, default=(0, 0), metavar=("X", "Y")
    )
    parser.add_argument(
        "--cstick", type=int, nargs=2, default=(0, 0), metavar=("X", "Y")
    )
    parser.add_argument("--zl", action="store_true")
    parser.add_argument("--zr", action="store_true")
    parser.add_argument(
        "--new-3ds",
        action="store_true",
        help="model fast clock and L2 register handshakes",
    )
    parser.add_argument(
        "--out-dir", type=Path, required=True, help="new checkpoint directory"
    )
    args = parser.parse_args()
    if args.out_dir.exists():
        parser.error(f"{args.out_dir} already exists")
    try:
        with Simulator(args.app, card=args.card, new_3ds=args.new_3ds) as sim:
            sim.input(
                keys=args.keys,
                touch=args.touch,
                circle=args.circle,
                cstick=args.cstick,
                zl=args.zl,
                zr=args.zr,
            )
            sim.run(frames=args.frames, samples=args.samples, timeout=args.timeout)
            report = sim.save(args.out_dir)
            print(sim.log.decode(errors="replace"), end="")
            print(json.dumps(report, indent=2))
    except (OSError, ValueError, RuntimeError, UcError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()

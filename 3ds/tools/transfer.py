# SPDX-License-Identifier: GPL-3.0-only
"""Console SD transfers through a single-use, CRC-checked debug application."""

import os
import secrets
import struct
import tempfile
import time
import zlib
from pathlib import Path, PurePosixPath

import d3ox

HEADER = 512
WINDOW = 16 * 1024 * 1024
LIST, PULL, PUSH, MKDIR = range(1, 5)
RECORD = struct.Struct("<4s7I")
ENTRY = struct.Struct("<IB97s2x")


def remote_path(name):
    """Validate without normalizing away any ambiguous FAT path component."""
    if name == "/":
        return name
    name = name.removesuffix("/")
    if (
        not name.startswith("/")
        or len(name.encode("utf-8")) > 255
        or any(
            not 1 <= len(part.encode("utf-16le")) <= 64
            or part.endswith((".", " "))
            or any(c < " " or "\x7f" <= c <= "\x9f" or c in '\\:*?"<>|' for c in part)
            for part in name[1:].split("/")
        )
    ):
        raise ValueError(f"Invalid absolute console SD path: {name!r}")
    return name


def record(op, path, *, data=b"", token=0, offset=0, total=0, replace=False):
    header = RECORD.pack(
        b"D3T1", op, replace, token, offset, total, len(data), zlib.crc32(data)
    )
    return (header + remote_path(path).encode("utf-8")).ljust(HEADER, b"\0") + data


def template():
    here = Path(__file__).resolve()
    image = here.with_suffix(".3dox")
    if not image.is_file():
        image = here.parents[2] / "build" / "transfer.3dox"
    if not image.is_file():
        raise ValueError("Build transfer.3dox with 'make sdk' in the 3DOS source tree")
    data = d3ox.read_file(image)
    d3ox.check(data)
    header = d3ox.parse_header(data)
    if not 3 <= len(header.segments) < d3ox.MAX_SEGMENTS:
        raise ValueError(f"Invalid transfer helper: {image}")
    *files, area, bss = header.segments
    if (
        header.base != d3ox.BASE
        or not d3ox.debug_capable(data)
        or area.flags != d3ox.NOINIT
        or area.memory_size != HEADER + WINDOW
        or bss.flags != d3ox.RW
        or bss.file_size
        or b"D3T1 OK" not in data
    ):
        raise ValueError(f"Invalid transfer helper: {image}")
    parts = [(s.address, s.contents(data), s.memory_size, s.flags) for s in files]
    return parts, area.address, (bss.address, b"", bss.memory_size, bss.flags)


class Transfer:
    def __init__(self, dev):
        self.dev = dev
        self.parts, self.area, self.bss = template()

    def run(self, records):
        payload = b"".join(records)
        if not records or len(payload) > HEADER + WINDOW:
            raise ValueError("Invalid transfer batch size")
        request = self.area, payload, len(payload), d3ox.RW
        # Initialize the request but keep the unused window reserved.
        parts = [*self.parts, request]
        unused = HEADER + WINDOW - len(payload)
        if unused:
            parts.append((self.area + len(payload), b"", unused, d3ox.NOINIT))
        image = d3ox.pack_segments(d3ox.BASE, [*parts, self.bss])
        status = d3ox.reload_app(self.dev, image)
        identity = status[3:]
        deadline = time.monotonic() + 60 + len(records)
        while status[0] == d3ox.RUNNING and time.monotonic() < deadline:
            time.sleep(0.02)
            status = self.dev.status()
        if status[:2] != (d3ox.STOPPED, 5) or status[3:] != identity:
            raise OSError("Transfer interrupted: " + d3ox.describe(status))
        try:
            report = d3ox.logs(self.dev)[1].splitlines()
            fields = next((s.split() for s in report if s.startswith(b"D3T1 ")), [])
            if len(fields) == 4 and fields[1] == b"ERR":
                index = int(fields[2])
                if 0 <= index < len(records):
                    request = records[index]
                    name = request[32:HEADER].split(b"\0", 1)[0].decode("utf-8")
                    error = fields[3].decode("ascii")
                    token = RECORD.unpack_from(request)[3]
                    extra = ""
                    if token and error not in (
                        "AlreadyExists",
                        "ReadOnly",
                        "InvalidPath",
                    ):
                        extra = f" (check {token:08X}.TMP and {token:08X}.BAK in the same directory)"
                    raise OSError(f"{name}: {error}{extra}")
                if index == len(records):
                    error = fields[3].decode("ascii")
                    raise OSError(f"SD teardown after transfer: {error}")
            if len(fields) != 5 or fields[1] != b"OK":
                raise OSError("Missing transfer result")
            length, total, checksum = int(fields[2]), int(fields[3]), int(fields[4], 16)
            if not 0 <= length <= WINDOW or not 0 <= total <= 0xFFFFFFFF:
                raise OSError("Invalid transfer result")
            address = self.area + HEADER
            data = d3ox.fetch(self.dev, d3ox.READ, address, length)
            if len(data) != length or zlib.crc32(data) != checksum:
                raise OSError("USB download CRC mismatch")
            return data, total
        finally:
            # Only release a normally returned helper. A fault or a busy
            # card remains inspectable and is never blindly retried.
            d3ox.reset(self.dev)

    def entries(self, path):
        data, total = self.run([record(LIST, path)])
        if len(data) != total * ENTRY.size:
            raise OSError("Truncated directory listing")
        return [
            (name.split(b"\0", 1)[0].decode("utf-8"), bool(attr & 16), size)
            for size, attr, name in ENTRY.iter_unpack(data)
        ]

    def pull(self, remote, local, replace=False):
        remote = remote_path(remote)
        if remote == "/":
            raise ValueError("Pull expects a file")
        if local.is_dir():
            local = local / PurePosixPath(remote).name
        if not replace and os.path.lexists(local):
            raise FileExistsError(f"{local} exists. Use --force to replace it")
        with tempfile.TemporaryDirectory(dir=local.parent) as tmp:
            staged = Path(tmp) / "download"
            with staged.open("xb") as output:
                offset = total = 0
                while True:
                    data, size = self.run(
                        [record(PULL, remote, offset=offset, total=total)]
                    )
                    if (offset and total != size) or len(data) != min(
                        WINDOW, size - offset
                    ):
                        raise OSError("Inconsistent file length during download")
                    output.write(data)
                    offset += len(data)
                    total = size
                    if offset == total:
                        break
            if replace:
                os.replace(staged, local)
            else:
                os.link(staged, local)
        return total

    def push(self, local, remote, replace=False):
        entries = plan(local, remote)
        batch = []
        length = 0
        sent = 0

        def flush():
            result, count = self.run(batch)
            if result or count != len(batch):
                raise OSError("Incomplete upload")
            batch.clear()

        for request in upload_records(entries, replace):
            if length + len(request) > WINDOW + HEADER:
                flush()
                length = 0
            batch.append(request)
            length += len(request)
            sent += len(request) - HEADER
        if batch:
            flush()
        return sent


def plan(local, remote):
    """Preflight the whole local tree before replacing a live application."""
    append_name = remote.endswith("/")
    remote = remote_path(remote)
    if local.is_symlink() or not (local.is_file() or local.is_dir()):
        raise ValueError(f"Expected a regular file or directory: {local}")
    if local.is_file() and append_name:
        remote = remote_path(remote.rstrip("/") + "/" + local.name)
    target = PurePosixPath(remote)
    entries = [(None, str(p)) for p in reversed(target.parents) if str(p) != "/"]
    seen = set()
    paths = [local]
    if local.is_dir():
        paths.extend(sorted(local.rglob("*")))
    for item in paths:
        name = remote_path(str(target / item.relative_to(local).as_posix()))
        if item.is_symlink() or not (item.is_file() or item.is_dir()):
            raise ValueError(f"Refusing to follow a link or special file: {item}")
        if name.lower() in seen:
            raise ValueError(f"Case-insensitive FAT name collision: {name}")
        seen.add(name.lower())
        if item.is_dir():
            if name != "/":
                entries.append((None, name))
        else:
            if len(name.rsplit("/", 1)[0].encode("utf-8")) + 13 > 255:
                raise ValueError(f"No room for a sibling temporary name: {name}")
            if item.stat().st_size > 0xFFFFFFFF:
                raise ValueError(f"File exceeds the FAT limit: {item}")
            entries.append((item, name))
    return entries


def upload_records(entries, replace):
    for item, name in entries:
        if item is None:
            yield record(MKDIR, name)
            continue
        token = secrets.randbelow(0xFFFFFFFF) + 1
        with item.open("rb") as stream:
            total = os.fstat(stream.fileno()).st_size
            offset = 0
            while True:
                chunk = stream.read(min(WINDOW, total - offset))
                if (
                    len(chunk) != min(WINDOW, total - offset)
                    or total != os.fstat(stream.fileno()).st_size
                ):
                    raise OSError(f"File changed during upload: {item}")
                yield record(
                    PUSH,
                    name,
                    data=chunk,
                    token=token,
                    offset=offset,
                    total=total,
                    replace=replace,
                )
                offset += len(chunk)
                if offset == total:
                    break


def command(dev, args):
    transfer = Transfer(dev)
    if args.action == "ls":
        for name, directory, size in transfer.entries(args.remote):
            print(f"{size:10}  {name}{'/' if directory else ''}")
    elif args.action == "pull":
        size = transfer.pull(args.remote, args.local, args.force)
        print(f"Downloaded and verified {size} bytes")
    else:
        size = transfer.push(args.local, args.remote, args.force)
        print(f"Uploaded and verified {size} bytes")

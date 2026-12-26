# SPDX-License-Identifier: GPL-3.0-only
"""Run direct menu and application launches on an ARM11."""

import ctypes
import gc
import struct
import unittest
import zlib

import d3ox
from fixture import (
    BASE,
    BOOT,
    BOTTOM,
    BUILD,
    MENU_BASE,
    SCREEN,
    Console,
    fat_card,
    u32,
    word,
)
from sdk_fixture import FB_BASE, App, half, pages, symbols
from test_sdk import API, KEYS, HostStub
from unicorn import UC_ERR_EXCEPTION, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UcError
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_SP,
)

MENU = (BUILD / "menu.3dox").read_bytes()
PARAMS = 0x200E0000
SCRATCH = BASE + 0x200000
PATH = b"/3dos/hello.3dox"
NAMES = symbols("menu")


def disk(app=KEYS, **kwargs):
    files = {"hello.3dox": app}
    return fat_card(
        MENU, files={k: v for k, v in files.items() if v is not None}, **kwargs
    )


def menu(*, debug=False, **kwargs):
    return App("menu", disk=disk(**kwargs), debug=debug)


def args(uc):
    argc = word(uc, PARAMS + 28)
    assert 0 < argc <= 32 and word(uc, PARAMS + 32 + 4 * argc) == 0
    result = []
    for i in range(argc):
        p = word(uc, PARAMS + 32 + 4 * i)
        assert PARAMS + 164 <= p < PARAMS + 4096
        result.append(bytes(uc.mem_read(p, PARAMS + 4096 - p)).split(b"\0", 1)[0])
    return result


def call(
    m, fn, *registers, success=False, owner="menu", timeout=5_000_000, count=15_000_000
):
    """Enter a public C function with the SDK initialized and a real stack."""
    u = m.a11
    context = u.context_save()
    m.pico.stop_on_idle = False
    for i, value in enumerate(registers[:4]):
        u.reg_write(UC_ARM_REG_R0 + i, value & 0xFFFFFFFF)
    if len(registers) > 4:
        stack = b"".join(u32(value & 0xFFFFFFFF) for value in registers[4:])
        sp = (u.reg_read(UC_ARM_REG_SP) - len(stack)) & ~7
        u.reg_write(UC_ARM_REG_SP, sp)
        u.mem_write(sp, stack)
    target = BASE if owner == "menu" else MENU_BASE
    end = target if success else SCRATCH + 0x8000
    u.reg_write(UC_ARM_REG_LR, SCRATCH + 0x8000)
    u.emu_start(symbols(owner)[fn], end, timeout=timeout, count=count)
    assert m.pc() == end, (fn, hex(m.pc()))
    if success:
        u.ctl_remove_cache(end, end + 4)
        return
    value = ctypes.c_int32(u.reg_read(UC_ARM_REG_R0)).value
    u.context_restore(context)
    return value


def execute(m, path=PATH, extra=(), **kwargs):
    if path is not None:
        m.a11.mem_write(SCRATCH, path + b"\0")
    dest = SCRATCH + 1024
    for i, arg in enumerate(extra):
        if arg is not None:
            m.a11.mem_write(dest, arg + b"\0")
        m.a11.mem_write(SCRATCH + 512 + 4 * i, u32(dest if arg is not None else 0))
        if arg is not None:
            dest += len(arg) + 1
    return call(
        m,
        "d3_exec",
        SCRATCH if path is not None else 0,
        len(extra),
        SCRATCH + 512,
        **kwargs,
    )


def watch(m, fail=None):
    """Record calls at the actual FatFs boundary, optionally injecting a failure."""
    trace = []
    hooks = []

    def entered(uc, pc, size, name):
        # This trace covers only the launch out of the menu.
        if trace and trace[-1] == "jump":
            return
        trace.append(name)
        if name == "jump":
            assert not m.sd.fifo and m.sd.regs[0x24:0x26] == bytes(2)
            assert not m.sd.regs[0x1F] & 0x40
            assert word(uc, NAMES["FatFs"]) == 0
            assert word(uc, NAMES["file"]) == 0
            assert word(uc, NAMES["directory"]) == 0
        if name == "unmount" and fail == "busy":
            m.sd.regs[0x1F] |= 0x40
        if fail == (name, trace.count(name)):
            uc.reg_write(UC_ARM_REG_R0, 1)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    for name in (
        "begin",
        "open",
        "seek",
        "close",
        "dir_open",
        "dir_next",
        "dir_close",
        "unmount",
        "jump",
    ):
        addr = NAMES["__d3_handoff" if name == "jump" else "d3_volume_" + name]
        hooks.append(m.a11.hook_add(UC_HOOK_CODE, entered, name, addr, addr))
    # Previously compiled blocks may predate these fault injection hooks.
    m.a11.ctl_flush_tb()
    return trace, hooks


class SwitchTests(unittest.TestCase):
    def tearDown(self):
        gc.collect()

    def test_boot_detaches_or_falls_back_to_usb(self):
        boot = symbols("arm11")
        for failed, expected in [
            ("seek", 0x33),
            ("close", 0x36),
            ("unmount", 0x37),
            ("busy", 0x38),
        ]:
            with self.subTest(failed=failed):
                m = Console(disk())
                name = "unmount" if failed == "busy" else failed
                addr = boot["d3_volume_" + name]

                def inject(uc, pc, size, error, m=m):
                    if error == "busy":
                        m.sd.regs[0x1F] |= 0x40
                    else:
                        uc.reg_write(UC_ARM_REG_R0, 1)
                        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

                m.a11.hook_add(UC_HOOK_CODE, inject, failed, addr, addr)
                m.run()
                self.assertEqual(m.sd_error, expected)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                self.assertNotIn(m.pc(), (MENU_BASE, BASE))
                if failed != "unmount":
                    self.assertEqual(word(m.a11, boot["FatFs"]), 0)
                m.enumerate()
                self.assertEqual(m.status(), (0, 0, 0, 0, 0))

    def test_directory_scan_detaches_and_obeys_capacity(self):
        card = fat_card(
            MENU,
            files={
                "notes.txt": b"menu",
                "readme.txt": b"test",
                "my app.3dox": KEYS,
                "test.3DOX": KEYS,
                "hidden.3dox": KEYS,
                "subdir.3dox": b"",
                "sys.3dox": b"",
            },
        )
        page = card[2850]
        for i, flags in [(5, 2), (6, 16), (7, 4)]:
            page[i * 64 + 32 + 11] = flags
        m = App("menu", disk=card)
        m.frame()
        self.assertEqual(call(m, "d3_list_apps", 0, 1), -2)
        self.assertEqual(call(m, "d3_list_apps", 0, 0), 2)
        m.a11.mem_write(SCRATCH, b"!" * 206)
        self.assertEqual(call(m, "d3_list_apps", SCRATCH, 1), 2)
        self.assertEqual(
            m.a11.mem_read(SCRATCH, 206),
            b"/3dos/my app.3dox".ljust(103, b"\0") + b"!" * 103,
        )
        self.assertEqual(call(m, "d3_list_apps", SCRATCH, 2), 2)
        self.assertEqual(word(m.a11, NAMES["FatFs"]), 0)
        self.assertEqual(word(m.a11, NAMES["directory"]), 0)
        self.assertEqual(
            m.a11.mem_read(SCRATCH + 103, 103), b"/3dos/test.3DOX".ljust(103, b"\0")
        )
        for fail, code in [
            (("dir_next", 2), -9),
            (("dir_close", 1), -10),
            (("unmount", 1), -11),
            ("busy", -12),
        ]:
            trace, hooks = watch(m, fail)
            self.assertEqual(call(m, "d3_list_apps", SCRATCH, 2), code)
            self.assertEqual(trace[:2], ["begin", "dir_open"])
            self.assertEqual(trace[-2:], ["dir_close", "unmount"])
            self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
            for hook in hooks:
                m.a11.hook_del(hook)
        m.keys(1 << 10)
        m.frame()
        # The browser puts the folder first. Both file names follow it.
        for key in (1 << 7, 0, 1 << 7, 1):
            m.keys(key)
            m.frame()
        self.assertEqual(args(m.a11), [b"/3dos/test.3DOX"])

    def test_console_lists_and_runs_quoted_path(self):
        m = menu(debug=True)
        m.sd.disk = fat_card(MENU, files={"my app.3dox": KEYS})
        m.frame()
        self.assertFalse(d3ox.send_line(m, "list", 1))
        self.assertTrue(
            d3ox.logs(m)[1].endswith(b"SD applications\n/3dos/my app.3dox\n")
        )
        self.assertFalse(d3ox.send_line(m, 'run "/3dos/my app.3dox', 1))
        self.assertIn(b"Invalid arguments", d3ox.logs(m)[1])
        self.assertTrue(
            d3ox.send_line(m, 'run "/3dos/my app.3dox" inputs "two words" ""', 1)
        )
        self.assertEqual(
            args(m.a11), [b"/3dos/my app.3dox", b"inputs", b"two words", b""]
        )

    def test_sd_round_trip(self):
        m = menu()
        self.assertEqual(m.sd_error, 0)
        boot = symbols("arm11")
        self.assertEqual(word(m.a11, boot["file"]), 0)
        self.assertEqual(word(m.a11, boot["FatFs"]), 0)
        self.assertEqual(m.a11.reg_read(UC_ARM_REG_R0 + 7), 0)
        m.frame()
        trace, hooks = watch(m)
        m.keys(1)
        m.frame()
        self.assertEqual(trace, ["begin", "open", "seek", "close", "unmount", "jump"])
        for hook in hooks:
            m.a11.hook_del(hook)
        self.assertEqual(
            m.a11.mem_read(BASE, 64), KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 64]
        )
        self.assertEqual(args(m.a11), [PATH])
        self.assertEqual(half(m.a11, 0x10103400), 0, "Launch key leaked into child")
        m.keys(0)
        m.frame()
        m.keys(1)
        m.frame()
        self.assertEqual(half(m.a11, 0x10103400), 0, "Selecting Piano played a note")
        m.keys(0)
        m.frame()
        m.keys(1)
        m.frame()
        self.assertEqual(half(m.a11, 0x10103400), 0xD840)
        m.keys(4)
        m.frame()
        self.assertEqual(
            m.a11.mem_read(MENU_BASE, 64),
            MENU[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 64],
        )
        self.assertEqual(args(m.a11), [b"/3dos/menu.3dox", PATH])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertFalse(m.pico.commands)
        # Three loads, two browser scans and one SDK stick profile lookup.
        self.assertEqual(sum(cmd == 0x300 for cmd, _ in m.sd.cmds), 6)

    def test_return_from_main_preserves_browser_selection_and_debug_session(self):
        for debug, extra, focus in [
            (False, [b"unrelated"], PATH),
            (True, [b"/3dos/games/Space Race.cue"], b"/3dos/games/Space Race.cue"),
        ]:
            with self.subTest(debug=debug):
                m = menu(debug=debug)
                m.frame()
                execute(m, extra=extra, success=True)
                u = m.a11
                main = symbols("hello")["main"]
                u.emu_start(m.pc(), main, count=5_000_000)
                self.assertEqual(m.pc(), main)
                argv = u.reg_read(UC_ARM_REG_R1)
                self.assertTrue(u.reg_read(UC_ARM_REG_SP) <= argv < FB_BASE)
                self.assertEqual(word(u, argv + 8), 0)
                text = word(u, argv)
                self.assertEqual(u.mem_read(text, len(PATH) + 1), PATH + b"\0")
                m.frame()
                # C owns argv. Changing it must not change the launch context.
                u.mem_write(argv, bytes(8))
                u.mem_write(text, bytes(64))
                self.assertEqual(args(u), [PATH, *extra])
                m.keys(4)
                m.frame()
                self.assertEqual(args(m.a11), [b"/3dos/menu.3dox", focus])
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                if debug:
                    self.assertEqual(m.status()[3:], d3ox.check(MENU))
                    self.assertEqual(d3ox.reset(m)[0], 0)

    def test_fat_reads_directly_into_each_final_address(self):
        m = menu()
        u = m.a11
        for owner, image, dest in [("menu", KEYS, BASE), ("hello", MENU, MENU_BASE)]:
            m.keys(0)
            m.frame()
            table = symbols(owner)
            reads = []
            copies = []
            detached = []
            parts = [
                (s.address, s.contents(image))
                for s in d3ox.parse_header(image).segments
                if s.file_size
            ]

            def read(uc, pc, size, records):
                records.append((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)))

            def unmount(uc, pc, size, records, expected=parts):
                records.append(
                    all(uc.mem_read(addr, len(data)) == data for addr, data in expected)
                )

            def write(uc, access, address, size, value, records, seen=detached):
                if seen:
                    records.append(address)

            hooks = []
            for func, observer, records in [
                ("d3_volume_read", read, reads),
                ("d3_volume_unmount", unmount, detached),
            ]:
                pc = table[func]
                hooks.append(u.hook_add(UC_HOOK_CODE, observer, records, pc, pc))
            for addr, data in parts:
                hooks.append(
                    u.hook_add(
                        UC_HOOK_MEM_WRITE, write, copies, addr, addr + len(data) - 1
                    )
                )
            u.ctl_flush_tb()
            path = PATH if owner == "menu" else b"/3dos/menu.3dox"
            execute(m, path, success=True, owner=owner)
            self.assertEqual(reads[0][1], 512)
            self.assertEqual(
                [op for op in reads if op[0] in dict(parts)],
                [(addr, len(data)) for addr, data in parts],
            )
            self.assertEqual(detached, [True])
            self.assertFalse(copies, "Payload rewritten after FatFs teardown")
            self.assertEqual(word(u, PARAMS + 4), dest)
            for addr, data in parts:
                self.assertEqual(u.mem_read(addr, len(data)), data)
            for hook in hooks:
                u.hook_del(hook)

    def test_return_rejects_active_slot_before_any_payload_read(self):
        m = menu()
        m.frame()
        execute(m, success=True)
        m.frame()
        old_args = args(m.a11)
        n = len(m.sd.cmds)
        self.assertEqual(execute(m, PATH, owner="hello"), -4)
        self.assertEqual(len(m.sd.cmds), n)
        # An ordinary executable renamed to menu.3dox cannot overwrite us.
        m.sd.disk = fat_card(API)
        self.assertEqual(call(m, "d3_return_to_menu", 0, 0, owner="hello"), -4)
        self.assertEqual(
            m.a11.mem_read(BASE, 64), KEYS[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 64]
        )
        self.assertEqual(args(m.a11), old_args)
        self.assertEqual(word(m.a11, symbols("hello")["FatFs"]), 0)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        m.sd.disk = disk()
        call(m, "d3_return_to_menu", 0, 0, owner="hello", success=True)
        self.assertEqual(args(m.a11), [b"/3dos/menu.3dox"])
        m.frame()

    def test_menu_load_window_closes_after_read_error(self):
        m = App(debug=True, disk=disk())
        m.frame()
        u = m.a11
        names = symbols("hello")
        pages = word(u, names["__d3_l1"] + 4 * 0x200) & ~1023
        seen = []

        def fail(uc, pc, size, ctx):
            if uc.reg_read(UC_ARM_REG_R0) == MENU_BASE:
                seen.append(bytes(uc.mem_read(pages, 1024)))
                uc.reg_write(UC_ARM_REG_R0, 1)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

        read = names["d3_volume_read"]
        u.hook_add(UC_HOOK_CODE, fail, None, read, read)
        u.ctl_flush_tb()
        original = bytes(u.mem_read(pages, 1024))
        self.assertEqual(call(m, "d3_return_to_menu", 0, 0, owner="hello"), -9)
        count = (d3ox.parse_header(MENU).segments[0].file_size + 4095) // 4096
        writable = b"".join(u32(MENU_BASE + i * 4096 + 0x45E) for i in range(count))
        self.assertEqual(seen, [writable + original[count * 4 :]])
        self.assertEqual(u.mem_read(pages, 1024), original)
        self.assertEqual(m.status()[0], d3ox.RUNNING)

    def test_protected_stores_on_arm11(self):
        # A host mem_write bypasses ARM translations. Execute STR r1, [r0].
        boot = symbols("arm11")
        for name, debug in [("menu", False), ("hello", False), ("hello", True)]:
            with self.subTest(name=name, debug=debug):
                m = App(name, debug=debug)
                m.frame()
                u = m.a11
                u.mem_write(SCRATCH, u32(0xE5801000))
                layout = symbols(name)
                end = layout["__d3_ro_end"]
                services = debug or name == "menu"
                for address, allowed in (
                    (MENU_BASE, False),
                    (BOOT - 4, name == "menu"),
                    (BOOT, True),
                    (BOOT + 0x1000, False),
                    (boot["_start"], False),
                    (boot["__firm_ro_end"] - 4, False),
                    (boot["__firm_ro_end"], services),
                    (PARAMS - 4, False),
                    (PARAMS, False),
                    (PARAMS + 4096, True),
                    (BASE - 4, services),
                    (BASE, name == "menu"),
                    (end - 4, False),
                    (end, True),
                ):
                    original = word(u, address)
                    u.reg_write(UC_ARM_REG_R0, address)
                    u.reg_write(UC_ARM_REG_R1, original ^ 1)
                    if allowed:
                        u.emu_start(SCRATCH, SCRATCH + 4, count=1)
                        self.assertEqual(word(u, address), original ^ 1, hex(address))
                        u.mem_write(address, u32(original))
                    else:
                        with self.assertRaises(UcError, msg=hex(address)) as fault:
                            u.emu_start(SCRATCH, SCRATCH + 4, count=1)
                        self.assertEqual(fault.exception.errno, UC_ERR_EXCEPTION)
                        self.assertEqual(word(u, address), original)

    def test_touch_and_alternate_fat(self):
        m = menu(fat32=False, partition=0)
        m.frame()
        m.keys(8)
        m.frame()
        m.keys(0)
        m.spi.pen((1400, 2950))  # Center of the Input monitor row.
        m.frame()
        self.assertEqual(args(m.a11), [PATH, b"inputs"])
        m.spi.pen(None)
        m.keys(4)
        m.frame()
        self.assertEqual(args(m.a11), [b"/3dos/menu.3dox", b"inputs"])
        m.keys(1)
        m.frame()
        self.assertEqual(args(m.a11), [PATH, b"inputs"])

    def test_standalone_entry_and_exact_bss(self):
        payload = b"\xfe\xff\xff\xea" + b"example"
        image = d3ox.pack(payload, bss_offset=19, bss_size=9)
        m = menu(app=image)
        initial = m.a11.cpr_read(15, 0, 1, 0, 0, 0, False)
        m.frame()
        u = m.a11
        before = u.mem_read(BASE, 48)
        extra = [b"", b"two words", b"abc", bytes.fromhex("e6b58be8af95")] + [
            b"arg"
        ] * 27
        execute(m, extra=extra, success=True)
        self.assertEqual(word(u, PARAMS + 4), BASE)
        self.assertEqual(
            u.mem_read(BASE, 48), payload + before[11:19] + bytes(9) + before[28:]
        )
        self.assertEqual(args(u), [PATH, *extra])
        self.assertEqual(
            [u.reg_read(UC_ARM_REG_R0 + i) for i in range(9)],
            [
                SCREEN,
                0,
                len(payload),
                BOTTOM,
                0,
                zlib.crc32(payload),
                int.from_bytes(b"D3AR", "little"),
                32,
                PARAMS + 32,
            ],
        )
        self.assertEqual(u.cpr_read(15, 0, 1, 0, 0, 0, False), initial)
        self.assertEqual(initial & 0x1005, 0x1000)  # I-cache on, MMU and D-cache off
        self.assertEqual(u.reg_read(UC_ARM_REG_SP), BASE)

    def test_full_slot_bss_releases_menu_display_and_recovers_on_error(self):
        # A non-SDK binary can declare BSS inside either menu scanout page.
        payload = b"\xfe\xff\xff\xea"
        location = pages(1)[0] + 13
        image = d3ox.pack(payload, bss_offset=location - BASE, bss_size=9)
        m = menu(app=image)
        m.frame()
        trace, hooks = watch(m, ("close", 1))
        self.assertEqual(execute(m), -10)
        self.assertEqual(trace[-1], "unmount")
        for hook in hooks:
            m.a11.hook_del(hook)
        self.assertEqual(word(m.a11, 0x1040046C), pages(1)[0])
        self.assertEqual(m.frame(), pages(0))
        m.a11.mem_write(location - 1, b"!" * 11)
        execute(m, success=True)
        self.assertEqual(word(m.a11, 0x10400468), SCREEN)
        self.assertEqual(word(m.a11, 0x10400568), BOTTOM)
        self.assertEqual(m.a11.mem_read(location - 1, 11), b"!" + bytes(9) + b"!")

    def test_bad_paths_and_arguments_never_touch_sd(self):
        m = menu()
        m.frame()
        n = len(m.sd.cmds)
        for path in (
            None,
            b"",
            b"hello.3dox",
            b"/",
            b"/x/../hello.3dox",
            b"/a//x.3dox",
            b"/a /x.3dox",
            b"/s:/x.3dox",
            b"/x.3dsx",
            b"/\xfe.3dox",
            b"/" + b"a" * 28 + b".3dox",
            b"/a" * 128 + b".3dox",
        ):
            with self.subTest(path=path):
                self.assertEqual(execute(m, path), -1)
        for extra in ([None], [b"arg"] * 32, [b"x" * 3916]):
            self.assertEqual(execute(m, extra=extra), -2)
        self.assertEqual(call(m, "d3_exec", SCRATCH, -1, 0), -2)
        self.assertEqual(call(m, "d3_exec", SCRATCH, 1, 0), -2)
        self.assertEqual(len(m.sd.cmds), n)

    def test_failed_fat_cleanup_blocks_jump_and_allows_retry(self):
        m = menu()
        m.frame()
        expected = ["begin", "open", "seek", "close", "unmount"]
        for fail, code, log in (
            (("begin", 1), -3, ["begin", "unmount"]),
            (("seek", 1), -9, expected),
            (("close", 1), -10, expected),
            (("unmount", 1), -11, expected),
            ("busy", -12, expected),
        ):
            with self.subTest(fail=fail):
                trace, hooks = watch(m, fail)
                self.assertEqual(execute(m), code)
                self.assertEqual(trace, log)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                self.assertFalse(m.sd.fifo)
                for hook in hooks:
                    m.a11.hook_del(hook)
                self.assertEqual(
                    m.a11.mem_read(MENU_BASE, 64),
                    MENU[d3ox.HEADER_SIZE : d3ox.HEADER_SIZE + 64],
                )
                m.frame()
        m.keys(1)
        m.frame()
        self.assertEqual(args(m.a11), [PATH])

    def test_invalid_images_preserve_caller_and_arguments(self):
        m = menu()
        m.frame()
        m.a11.mem_write(PARAMS, b"\x37" * 4096)
        trace, hooks = watch(m)
        for options, code, closes in (
            ({"app": MENU}, -4, 1),
            ({"app": None}, -6, 0),
            ({"app": KEYS[:511]}, -7, 1),
            ({"app": bytes(512) + KEYS[512:]}, -7, 1),
            ({"app": KEYS[:-1]}, -7, 1),
            ({"app": KEYS[:-1] + bytes([KEYS[-1] ^ 1])}, -7, 1),
        ):
            with self.subTest(code=code, closes=closes):
                trace.clear()
                m.sd.disk = disk(**options)
                self.assertEqual(execute(m), code)
                self.assertEqual(trace[-1], "unmount")
                self.assertEqual(trace.count("close"), closes)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
                self.assertEqual(m.a11.mem_read(PARAMS, 4096), b"\x37" * 4096)
        m.sd.disk = disk()
        trace.clear()
        self.assertEqual(execute(m, b"/3dos/menu.3dox"), -4)
        self.assertFalse(trace)
        for hook in hooks:
            m.a11.hook_del(hook)
        m.frame()

    def test_sector_failure_detaches_and_recovers(self):
        m = menu()
        m.frame()
        trace, _ = watch(m)
        # A late data block of the target, past the menu clusters.
        m.sd.fail_sector = 2852 + 6 * (
            (len(MENU) + 1023) // 1024 + d3ox.HEADER_SIZE // 1024 + 8
        )
        self.assertEqual(execute(m), -9)
        self.assertEqual(trace[-2:], ["close", "unmount"])
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        m.sd.fail_sector = None
        execute(m, success=True)
        self.assertEqual(trace[-3:], ["close", "unmount", "jump"])

    def test_link_ranges_and_boot_gate(self):
        self.assertEqual(d3ox.image_base(MENU), MENU_BASE)
        self.assertEqual(d3ox.image_base(KEYS), BASE)
        self.assertEqual(struct.unpack_from("<I", MENU, 20)[0], 1)
        self.assertEqual(struct.unpack_from("<I", KEYS, 20)[0], 0)
        self.assertEqual(NAMES["__d3_stack"], BOOT)
        self.assertEqual(NAMES["__d3_image_start"], MENU_BASE)
        self.assertEqual(symbols("hello")["__d3_stack"], FB_BASE)
        for table in (NAMES, symbols("hello")):
            self.assertEqual(table["__d3_framebuffers"], FB_BASE)
            self.assertLessEqual(table["__d3_static_end"] + 65536, table["__d3_stack"])
        self.assertEqual(symbols("hello")["__d3_image_start"], BASE)
        boot = symbols("arm11")
        self.assertLessEqual(boot["__end"], PARAMS)
        self.assertEqual(boot["__d3_debug_gate"], BOOT + 0x1020)
        for name in [
            "__d3_irq",
            "__d3_fault",
            "__d3_dispatch",
            "__d3_save_and_poll",
        ]:
            self.assertTrue(BOOT <= boot[name] < PARAMS)
            self.assertNotIn(name, NAMES)
            self.assertNotIn(name, symbols("hello"))

    def test_usb_reset_and_explicit_uploads_do_not_touch_sd(self):
        m = App("hello", debug=True, disk=disk())
        self.assertFalse(m.sd.cmds)
        # Any attempt to initialize or poll the SD controller now faults.
        m.a11.mem_unmap(0x10100000, 4096)
        m.frame()
        for image in (MENU, KEYS):
            self.assertEqual(d3ox.reset(m), (0, 0, 0, 0, 0))
            self.assertEqual(d3ox.reload_app(m, image)[3:], d3ox.check(image))
            m.frame()
        self.assertEqual(d3ox.reset(m), (0, 0, 0, 0, 0))
        self.assertTrue(m.pico.connected)
        self.assertFalse(m.sd.reads)

    def test_usb_menu_and_debug_chain(self):
        m = menu(debug=True)
        self.assertFalse(m.sd.cmds)
        reentry = m.a11.reg_read(UC_ARM_REG_R0 + 4)
        self.assertEqual(reentry, BOOT + 0x1020)
        dev = d3ox.Transport()
        dev.lib = HostStub(m)
        m.frame()
        self.assertIn(b"3DOS menu ready", d3ox.logs(dev)[1])
        for line, app, expected in [
            ("inputs", KEYS, b"Arg inputs"),
            ("state", KEYS, b"Inputs\nVoice pluck"),
            ("menu", MENU, b"3DOS menu ready"),
            ("run /3dos/hello.3dox keys foo bar", KEYS, b"Arg foo\nArg bar"),
            ("tap 112 175", KEYS, b"Pluck E4"),
            ("press START", KEYS, b"Input monitor"),
            ("menu", MENU, b"3DOS menu ready"),
        ]:
            with self.subTest(line=line):
                d3ox.send_line(dev, line, timeout=1)
                m.frame()
                self.assertEqual(dev.status()[3:], d3ox.check(app))
                self.assertIn(expected, d3ox.logs(dev)[1])
                self.assertEqual(word(m.a11, PARAMS + 24), reentry)
                self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(d3ox.reset(dev), (0, 0, 0, 0, 0))
        for app in (KEYS, MENU):
            self.assertEqual(d3ox.reload_app(dev, app)[3:], d3ox.check(app))
        self.assertEqual(sum(item[0] == 1 for item in m.pico.control), 1)
        self.assertTrue(m.pico.connected)

    def test_debugger_keeps_its_code_state_and_stacks_out_of_the_game(self):
        m = menu(debug=True)
        u = m.a11
        boot = symbols("arm11")
        (monitor,) = [addr for name, addr in boot.items() if name.endswith("MONITOR")]
        self.assertTrue(BOOT < monitor < PARAMS)
        samples = []
        for name in ("__d3_dispatch", "__d3_service"):
            pc = boot[name]
            u.hook_add(
                UC_HOOK_CODE,
                lambda uc, pc, size, label: samples.append(
                    (label, uc.reg_read(UC_ARM_REG_SP))
                ),
                name,
                pc,
                pc,
            )
        for owner, line in [("menu", "inputs"), ("hello", "menu")]:
            m.frame()
            table = symbols(owner)
            sp = u.reg_read(UC_ARM_REG_SP)
            if owner == "menu":
                self.assertTrue(table["__d3_static_end"] < sp < BOOT)
            else:
                self.assertTrue(BASE < sp < 0x28000000)
            self.assertEqual(word(u, table["__d3_l1"] + 4 * 0x1FF), 0)
            vector = word(u, table["__d3_vectors_l2"] + 4 * 0xF0)
            self.assertEqual(vector & ~4095, BOOT + 4096)
            self.assertTrue(d3ox.send_line(m, line, 1))
        self.assertEqual(
            {name for name, _ in samples}, {"__d3_service", "__d3_dispatch"}
        )
        for name, sp in samples:
            self.assertTrue(0x200F0000 < sp < BASE, (name, hex(sp)))
        self.assertEqual(d3ox.reset(m)[0], 0)

    def test_debug_refuses_to_drop_monitor(self):
        m = menu(debug=True, app=API)
        m.frame()
        self.assertEqual(execute(m), -13)
        self.assertEqual(m.sd.regs[0x24:0x26], bytes(2))
        self.assertEqual(m.status()[3:], d3ox.check(MENU))
        self.assertEqual(d3ox.reset(m)[0], 0)

# ReactOS WineMine

WineMine is an independent Windows program, distributed without modification
or warranty. Copyright (C) 1996–2025 ReactOS Project and contributors.
WineMine by Joshua Thielen (2000), with contributions from Marcelo Duarte
(2003) and others, is available under LGPL version 2.1 or later. See
`base/applications/games/winmine/rc/Sounds_License.txt` for the CC0 sounds.

The copy of `winmine.exe` matches `reactos/system32/winmine.exe` on the
[ReactOS 0.4.15 LiveCD](https://github.com/reactos/reactos/releases/tag/0.4.15-release),
build [dbb43bbaeb2](https://github.com/reactos/reactos/tree/dbb43bbaeb250e1d0c3f21d139dbe1110d4e0419).
Its SHA-256 is `a5fc91839cd7e78859383169425db3b58caed54aa971ef8073b3061eab383441`.

## Source and rebuild

The SD release includes `3dos/vendor/reactos/source.tar.xz` inside
`3dos/3dos-source.zip`. Extract it to find `reactos/COPYING.LIB`, the
WineMine sources and resources, headers, runtime sources and build rules.
Original notices apply to the supporting files. The archive omits unrelated
operating system modules.

To rebuild in the full ReactOS build environment, check out the revision
above in a directory named `reactos` and extract the archive over it.
In an i386 [RosBE](https://reactos.org/wiki/Build_Environment) shell, run
`./configure.sh` in that tree and then `ninja -C output-MinGW-i386 winmine`.
The SD packager uses the original executable and requires no RosBE or ISO.

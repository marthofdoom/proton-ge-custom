#!/bin/bash
# build_probe.sh - compile isac_probe.exe with the Wine build tree's own PE toolchain (clang + winegcc).
set -eu
T=$(cd "$(dirname "$0")" && pwd); B=$(cd "${WINE_BUILD:-$T/../build}" && pwd); W=$(cd "$T/../ge/wine" && pwd)
export PATH=$T/../work/tcbin:$PATH
cd "$B"
clang -c -o "$T/isac_probe.o" "$T/isac_probe.c" -Iinclude -I"$W/include" -I"$W/include/msvcrt" -D_UCRT -Wall \
    -target x86_64-windows --no-default-config -fno-strict-aliasing -g -O2
L=x86_64-windows
tools/winegcc/winegcc -o "$T/isac_probe.exe" --wine-objdir . -b x86_64-windows -mconsole "$T/isac_probe.o" \
    dlls/ole32/$L/libole32.a libs/uuid/$L/libuuid.a dlls/winecrt0/$L/libwinecrt0.a libs/compiler-rt/$L/libcompiler-rt.a \
    dlls/ucrtbase/$L/libucrtbase.a dlls/kernel32/$L/libkernel32.a dlls/ntdll/$L/libntdll.a --no-default-config
rm -f "$T/isac_probe.o"
ls -la "$T/isac_probe.exe"

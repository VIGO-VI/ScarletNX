#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 the ScarletNX contributors
# A packaged KosmicKrisp links libraries outside the system, and the app must carry them. Each is copied into
# Frameworks and its reference rewritten to @loader_path, because the prefix it came from is not in the app. The
# copies, and the driver that names them, are signed again: install_name_tool replaces the part of a Mach-O that the
# signature covers, and dyld hangs on the driver when it is left unsigned.
set -e
fw="$1"
[ -d "$fw" ] || exit 0
drv="$fw/libvulkan_kosmickrisp.dylib"
[ -f "$drv" ] || exit 0
cd "$fw"
for lib in "$drv" "$fw"/libSPIRV-Tools.dylib; do
    [ -f "$lib" ] || continue
    for dep in $(otool -L "$lib" | tail -n +2 | awk '{print $1}'); do
        case "$dep" in
            /usr/lib/*|/System/*|@loader_path/*|@rpath/*) continue ;;
        esac
        base=$(basename "$dep")
        if [ ! -f "$base" ]; then
            cp "$dep" "$base"
            install_name_tool -id "@loader_path/$base" "$base" 2>/dev/null || true
        fi
        install_name_tool -change "$dep" "@loader_path/$base" "$lib" 2>/dev/null || true
    done
done
for f in "$drv" "$fw"/libSPIRV-Tools.dylib "$fw"/libzstd.1.dylib; do
    [ -f "$f" ] && codesign --force --sign - "$f" >/dev/null 2>&1 || true
done
exit 0

#!/usr/bin/env python3
"""Check the native payload's architecture. Signing is checked separately by apksigner."""
import argparse
import struct
import zipfile

ABIS = {"armeabi-v7a": (1, 40, 52), "arm64-v8a": (2, 183, 64), "x86_64": (2, 62, 64)}


def check(path, abi):
    if abi not in ABIS:
        raise ValueError(f"unsupported ABI: {abi}")
    elf_class, machine, size = ABIS[abi]
    prefix = f"lib/{abi}/"
    required = {prefix + "libmain.so", prefix + "libSDL3.so",
                "AndroidManifest.xml", "assets/assets-manifest.json"}
    with zipfile.ZipFile(path) as apk:
        names = apk.namelist()
        if len(names) != len(set(names)):
            raise ValueError("duplicate ZIP entries")
        missing = required.difference(names)
        if missing:
            raise ValueError("missing APK files: " + ", ".join(sorted(missing)))
        libs = [n for n in names if n.startswith("lib/") and n.endswith(".so")]
        for n in libs:
            if not n.startswith(prefix) or "/" in n[len(prefix):]:
                raise ValueError(f"unexpected ABI/library path: {n}")
            with apk.open(n) as f:
                h = f.read(size)
            if len(h) != size or h[:7] != b"\x7fELF" + bytes((elf_class, 1, 1)):
                raise ValueError(f"invalid ELF header/class: {n}")
            if struct.unpack_from("<HHI", h, 16) != (3, machine, 1):
                raise ValueError(f"incorrect ELF type/machine/version: {n}")
            if struct.unpack_from("<H", h, 40 if elf_class == 1 else 52)[0] != size:
                raise ValueError(f"incorrect ELF header size: {n}")
        bad = apk.testzip()
        if bad:
            raise ValueError(f"corrupt ZIP member: {bad}")
    return len(libs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("apk")
    p.add_argument("abi", choices=ABIS)
    args = p.parse_args()
    try:
        n = check(args.apk, args.abi)
    except (OSError, ValueError, zipfile.BadZipFile, RuntimeError) as e:
        p.exit(1, f"APK validation failed: {e}\n")
    print(f"APK: {args.abi}, {n} ELF shared libraries, expected assets and CRCs verified")


if __name__ == "__main__":
    main()

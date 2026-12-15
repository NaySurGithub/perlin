#!/usr/bin/env python3
"""Check the packaged Windows GUI executable, including its loader/TLS callbacks."""
import os
import pathlib
import subprocess
import sys


def main():
    exe = pathlib.Path(sys.argv[1]).resolve(strict=True)
    env = dict(os.environ, PERLIN_BOOT_TRACE='1')
    # --help reaches main without a window, account login, or GPU initialization.
    # Use a subprocess rather than the shell's asynchronous GUI launch behavior.
    result = subprocess.run([str(exe), '--help'], cwd=exe.parent, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=30, check=False)
    output = result.stdout.decode('utf-8', errors='replace')
    print(output, end='')
    if (result.returncode != 0 or '[boot-trace] main reached' not in output
            or 'Perlin options:' not in output or 'required resource missing' in output):
        raise SystemExit(f'Packaged Perlin boot check failed: exit 0x{result.returncode & 0xFFFFFFFF:08X}')
    print('Packaged Perlin boot check passed')


if __name__ == '__main__':
    main()

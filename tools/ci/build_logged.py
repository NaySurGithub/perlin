#!/usr/bin/env python3
"""Stream a build to the console and retain its complete output on failure."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def diagnostics():
    lines = []
    if sys.platform.startswith("linux"):
        for name in ("/proc/meminfo", "/proc/self/cgroup"):
            try:
                data = Path(name).read_text()
                if name.endswith("meminfo"):
                    data = "\n".join(line for line in data.splitlines() if line.startswith(
                        ("MemTotal:", "MemAvailable:", "SwapTotal:", "SwapFree:")))
                lines.append(f"{name}:\n{data.strip()}")
            except OSError:
                pass
        root = Path("/sys/fs/cgroup")
        try:
            group = next(line[3:] for line in Path("/proc/self/cgroup").read_text().splitlines()
                         if line.startswith("0::"))
            candidate = root / group.lstrip("/")
            if (candidate / "memory.events").is_file():
                root = candidate
        except (OSError, StopIteration):
            pass
        for name in ("memory.max", "memory.current", "memory.peak", "memory.events"):
            try:
                lines.append(f"{root / name}:\n{(root / name).read_text().strip()}")
            except OSError:
                pass
    try:
        lines.append(f"Build filesystem free bytes: {shutil.disk_usage(os.getcwd()).free}")
    except OSError:
        pass
    return ("\n".join(lines) + "\n").encode("utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", required=True, type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("missing build command")
    args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("wb") as log:
        def emit(data):
            log.write(data)
            log.flush()
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()

        emit(b"=== Build resource limits (before) ===\n" + diagnostics())
        try:
            with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as child:
                for line in iter(child.stdout.readline, b""):
                    emit(line)
                status = child.wait()
        except OSError as exc:
            emit(f"Unable to start build: {exc}\n".encode("utf-8"))
            status = 1
        if status:
            emit(b"\n=== Failed build resource limits (after) ===\n" + diagnostics())
        emit(f"\nBuild exit status: {status}\n".encode("utf-8"))
        return status if status >= 0 else 128 - status


if __name__ == "__main__":
    sys.exit(main())

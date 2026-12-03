#!/usr/bin/env python3
"""Offline test of the CMake build/staging contract, not of Box64 emulation.

The fixture uses a tiny native executable in place of upstream Box64 and
simulates the target architecture in CMake. This runs even on x86-64 CI.
The separate ARM64 build job tests actual CPU translation.
"""
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def run(*args):
    subprocess.run([str(a) for a in args], check=True)


with tempfile.TemporaryDirectory(prefix="perlin box64 test ") as tmp:
    base = pathlib.Path(tmp)
    src = base / "source"
    fake = base / "fake box64"
    guest = base / "guest runtime"
    src.mkdir()
    fake.mkdir()
    (guest / "guest-libs").mkdir(parents=True)
    (guest / "licenses").mkdir()
    for name in ("libstdc++.so.6", "libgcc_s.so.1"):
        (guest / "guest-libs" / name).write_text("test guest library")
    (guest / "licenses" / "guest-packages.txt").write_text("test provenance")
    (fake / "LICENSE").write_text("test Box64 license")
    (fake / "main.c").write_text("int main(void) { return 0; }\n")
    (fake / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.19)
project(FakeBox64 C)
add_executable(box64 main.c)
install(CODE "message(FATAL_ERROR \\\"upstream install must never run\\\")")
''')
    (src / "main.c").write_text("int main(void) { return 0; }\n")
    module = ROOT / "cmake" / "PerlinBox64.cmake"
    (src / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.28)
project(TestPrivateBox64 C)
set(CMAKE_SYSTEM_PROCESSOR "${{TEST_CPU}}")
if(TEST_SYSTEM)
    set(CMAKE_SYSTEM_NAME "${{TEST_SYSTEM}}")
endif()
if(TEST_ANDROID)
    set(ANDROID ON)
endif()
add_executable(Perlin main.c)
install(TARGETS Perlin RUNTIME DESTINATION .)
include("{module.as_posix()}")
if(EXPECT_RUNTIME AND NOT TARGET perlin_bds_runtime)
    message(FATAL_ERROR "missing runtime target")
endif()
if(NOT EXPECT_RUNTIME AND TARGET perlin_bds_runtime)
    message(FATAL_ERROR "unexpected runtime target")
endif()
''')
    # Test the default policy, including non-Linux and Android exclusions.
    for cpu, system, android, expect in (
        ("aarch64", "Linux", False, True),
        ("riscv64", "Linux", False, True),
        ("loongarch64", "Linux", False, True),
        ("x86_64", "Linux", False, False),
        ("aarch64", "Linux", True, False),
        ("aarch64", "Darwin", False, False),
        ("aarch64", "FreeBSD", False, False),
    ):
        build = base / f"build-{cpu}-{system}-{android}"
        run("cmake", "-S", src, "-B", build, "-G", "Ninja",
            f"-DTEST_CPU={cpu}", f"-DTEST_SYSTEM={system}",
            f"-DTEST_ANDROID={'ON' if android else 'OFF'}",
            f"-DEXPECT_RUNTIME={'ON' if expect else 'OFF'}",
            f"-DPERLIN_BOX64_SOURCE_DIR={fake}", f"-DPERLIN_BOX64_GUEST_DIR={guest}")
        if cpu != "aarch64" or system != "Linux" or android:
            continue
        run("cmake", "--build", build, "--target", "Perlin")
        dist = base / "install root"
        run("cmake", "--install", build, "--prefix", dist)
        for runtime in (build / "bds-runtime", dist / "bds-runtime"):
            assert os.access(runtime / "box64", os.X_OK)
            run(runtime / "box64")
            assert (runtime / "licenses" / "Box64-LICENSE.txt").read_text() == "test Box64 license"
            assert (runtime / "licenses" / "guest-packages.txt").read_text() == "test provenance"
            assert (runtime / "guest-libs" / "libstdc++.so.6").is_file()
            assert (runtime / "guest-libs" / "libgcc_s.so.1").is_file()
            assert "v0.4.4" in (runtime / "version.txt").read_text()
        # No user-installed emulator, binfmt registration, or global files.
        assert not (dist / "etc").exists()
        assert not (dist / "usr").exists()
print("Box64 CMake staging selftest: ok")

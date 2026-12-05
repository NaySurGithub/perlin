#!/usr/bin/env python3
"""Regression tests for SDK extraction, platform recipes and cache validation."""
import argparse
import importlib.util
import io
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('build_ffmpeg', ROOT / 'tools/ci/build_ffmpeg.py')
ff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ff)


def args(target, arch, **kw):
    base = dict(target=target, arch=arch, cc='cc', ar='ar', ranlib='ranlib',
                nm='', sysroot='/sdk', deployment='15.0', uwp_nasm=True)
    base.update(kw)
    return argparse.Namespace(**base)


def make_tar(path, extra=None):
    root = f'ffmpeg-{ff.VERSION}'
    with tarfile.open(path, 'w:xz') as tf:
        directory = tarfile.TarInfo(root)
        directory.type = tarfile.DIRTYPE
        directory.mode = 0o755
        tf.addfile(directory)
        script = tarfile.TarInfo(f'{root}/configure')
        script.mode = 0o755
        content = b'#!/bin/sh\nexit 0\n'
        script.size = len(content)
        tf.addfile(script, io.BytesIO(content))
        if extra:
            tf.addfile(extra, io.BytesIO(b''))


class ExtractionTests(unittest.TestCase):
    def test_symlinked_temp_ancestor(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            actual = base / 'private-var'
            actual.mkdir()
            alias = base / 'var'
            try:
                alias.symlink_to(actual, target_is_directory=True)
            except (OSError, NotImplementedError):
                self.skipTest('directory symlinks not available on this host')
            dest = alias / 'tmp'
            dest.mkdir()
            archive = base / 'ffmpeg.tar.xz'
            make_tar(archive)
            entry = dest / f'ffmpeg-{ff.VERSION}'
            # This was the exact comparison that failed on macOS.
            self.assertFalse(entry.resolve().is_relative_to(dest))
            src = ff.extract_source(archive, dest)
            self.assertEqual(src, entry.resolve())
            self.assertTrue((src / 'configure').is_file())

    def test_reject_unsafe_entries_before_extraction(self):
        root = f'ffmpeg-{ff.VERSION}'
        cases = [(f'{root}/../../outside', tarfile.REGTYPE), ('/outside', tarfile.REGTYPE),
                 (f'{root}/escape\\outside', tarfile.REGTYPE), ('C:/outside', tarfile.REGTYPE),
                 (f'{root}/sym', tarfile.SYMTYPE), (f'{root}/hard', tarfile.LNKTYPE),
                 (f'{root}/device', tarfile.CHRTYPE), ('unexpected/configure', tarfile.REGTYPE)]
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            for i, (name, kind) in enumerate(cases):
                with self.subTest(name=name):
                    dest = base / str(i)
                    dest.mkdir()
                    entry = tarfile.TarInfo(name)
                    entry.type = kind
                    entry.linkname = '../../outside'
                    archive = base / f'{i}.tar.xz'
                    make_tar(archive, entry)
                    with self.assertRaises(ValueError):
                        ff.extract_source(archive, dest)
                    self.assertEqual(list(dest.iterdir()), [])


class RecipeTests(unittest.TestCase):
    @patch.object(ff.shutil, 'which', return_value='/usr/bin/nasm')
    def test_android_x86_pic_without_legacy_inline_asm(self, _):
        for arch in ('x86_64', 'x86', 'i686'):
            flags, desktop = ff.configuration(args('android', arch))
            self.assertFalse(desktop)
            self.assertIn('--enable-pic', flags)
            self.assertIn('--extra-cflags=-fPIC', flags)
            self.assertIn('--disable-inline-asm', flags)
            if arch != 'i686':
                self.assertNotIn('--disable-x86asm', flags)
            self.assertIn('--enable-mediacodec', flags)

    def test_android_arm_preserves_neon(self):
        for arch in ('arm64-v8a', 'armeabi-v7a'):
            flags, _ = ff.configuration(args('android', arch))
            self.assertIn('--extra-cflags=-fPIC', flags)
            self.assertNotIn('--disable-inline-asm', flags)
            self.assertNotIn('--disable-asm', flags)
            if arch == 'armeabi-v7a':
                self.assertIn('--enable-neon', flags)

    def test_ios_and_web(self):
        flags, desktop = ff.configuration(args('ios', 'arm64'))
        self.assertFalse(desktop)
        self.assertIn('--enable-videotoolbox', flags)
        self.assertIn('--arch=aarch64', flags)
        self.assertIn('--disable-programs', flags)
        self.assertTrue(any('-miphoneos-version-min=15.0' in s for s in flags))
        flags, desktop = ff.configuration(args('web', 'wasm32'))
        self.assertFalse(desktop)
        self.assertIn('--disable-asm', flags)
        self.assertIn('--extra-cflags=-pthread -msimd128', flags)

    def test_uwp_recipe(self):
        flags, desktop = ff.configuration(args('uwp', 'x64'))
        self.assertFalse(desktop)
        for flag in ('--toolchain=msvc', '--target-os=win32', '--arch=x86_64',
                     '--enable-static', '--enable-w32threads', '--disable-programs',
                     '--disable-mediafoundation', '--disable-d3d11va', '--disable-d3d12va',
                     '--disable-network', '--cc=cl.exe', '--ar=lib.exe', '--extra-ldflags=-APPCONTAINER'):
            self.assertIn(flag, flags)
        self.assertNotIn('--enable-pthreads', flags)
        self.assertNotIn('--disable-x86asm', flags)
        self.assertTrue(any('WINAPI_FAMILY=WINAPI_FAMILY_APP' in s and '-MD' in s for s in flags))
        self.assertIn('--disable-x86asm', ff.configuration(args('uwp', 'x64', uwp_nasm=False))[0])

    def test_uwp_package_calls_pinned_builder(self):
        script = (ROOT / 'packaging/xbox/Build-Uwp.ps1').read_text()
        self.assertIn('build_ffmpeg.py" --target uwp --arch x64', script)
        self.assertNotIn('install_ffmpeg_windows.ps1', script)
        self.assertIn('call "$vcvars" x64 store $SdkVersion', script)
        self.assertIn('-DFFMPEG_ROOT="$ffmpeg" -DPERLIN_REQUIRE_FFMPEG=ON', script)
        workflow = (ROOT / '.github/workflows/build.yml').read_text()
        self.assertIn('msys2/setup-msys2@v2', workflow)
        self.assertIn('PERLIN_MSYS2_ROOT: ${{ steps.ffmpeg-msys.outputs.msys2-location }}', workflow)

    @patch.object(ff, 'run')
    def test_android_preflight_links_shared_object(self, run):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d)
            ff.android_shared_link_probe('ndk-clang', build / 'sdk', build)
            cmd = run.call_args.args[0]
            self.assertEqual(cmd[0], 'ndk-clang')
            self.assertIn('-shared', cmd)
            self.assertIn('-Wl,--no-undefined', cmd)
            self.assertIn(build / 'sdk/lib/libswscale.a', cmd)
            self.assertIn('sws_getContext', (build / 'perlin_ffmpeg_link_probe.c').read_text())

    @patch.object(ff, 'run')
    def test_uwp_preflight_links_appcontainer_dll(self, run):
        with tempfile.TemporaryDirectory() as d:
            build = Path(d)
            prefix = build / 'sdk'
            (prefix / 'lib').mkdir(parents=True)
            for lib in ff.LIBS:
                (prefix / 'lib' / f'lib{lib}.a').write_bytes(b'fixture')
            ff.uwp_shared_link_probe(prefix, build)
            cmd = run.call_args.args[0]
            self.assertIn('/LD', cmd)
            self.assertIn('/APPCONTAINER', cmd)
            self.assertIn('WindowsApp.lib', cmd)
            self.assertIn(prefix / 'lib/libswscale.a', cmd)


class CacheTests(unittest.TestCase):
    def test_cache_requires_complete_nonempty_matching_sdk(self):
        with tempfile.TemporaryDirectory() as d:
            prefix = Path(d)
            (prefix / 'include/libavcodec').mkdir(parents=True)
            (prefix / 'lib').mkdir()
            (prefix / 'include/libavcodec/avcodec.h').write_text('header')
            for lib in ff.LIBS:
                (prefix / 'lib' / f'{lib}.lib').write_bytes(b'static lib')
            self.assertFalse(ff.sdk_complete(prefix, False, 'new'))
            marker = prefix / '.complete'
            marker.write_text('old\n')
            self.assertFalse(ff.sdk_complete(prefix, False, 'new'))
            marker.write_text('new\n')
            self.assertTrue(ff.sdk_complete(prefix, False, 'new'))
            self.assertFalse(ff.sdk_complete(prefix, True, 'new'))
            (prefix / 'bin').mkdir()
            (prefix / 'bin/ffmpeg').write_bytes(b'program')
            self.assertTrue(ff.sdk_complete(prefix, True, 'new'))
            (prefix / 'lib/avcodec.lib').write_bytes(b'')
            self.assertFalse(ff.sdk_complete(prefix, False, 'new'))


if __name__ == '__main__':
    unittest.main(verbosity=2)

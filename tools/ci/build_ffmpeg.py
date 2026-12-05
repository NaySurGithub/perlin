#!/usr/bin/env python3
"""Build a small, pinned LGPL FFmpeg SDK once per target/toolchain.

Only the software encoders and local media components needed by Replay Studio
are included. No network protocols or external codec dependency builds.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request

VERSION = '7.1.6'
SOURCE = f'https://ffmpeg.org/releases/ffmpeg-{VERSION}.tar.xz'
ENCODERS = 'mpeg4,mpeg2video,mjpeg,ffv1,prores,prores_ks,dnxhd,huffyuv,ffvhuff,utvideo,qtrle,rawvideo,png,bmp,tiff,gif,apng,exr,aac,pcm_s16le,opus'
MUXERS = 'mp4,mov,matroska,webm,avi,mxf,mpegts,flv,ogg,gif,apng,image2,rawvideo,null,wav'
DECODERS = 'h264,hevc,av1,mpeg4,mpeg2video,vp8,vp9,mjpeg,png,bmp,tiff,gif,webp,apng,ffv1,prores,dnxhd,qtrle,rawvideo,aac,mp3,mp2,flac,vorbis,opus,pcm_s16le,pcm_s24le,pcm_f32le'
DEMUXERS = 'mov,matroska,avi,mpegts,mpegvideo,h264,hevc,av1,image2,png_pipe,jpeg_pipe,webp_pipe,bmp_pipe,gif,apng,mp3,aac,wav,flac,ogg,rawvideo,concat'
FILTERS = 'scale,format,overlay,trim,atrim,setpts,asetpts,adelay,amix,volume,apad,aresample,aformat,anull,null,split,palettegen,paletteuse,tpad,fps,setsar,pad,alimiter,color,anullsrc,abuffer,abuffersink,buffer,buffersink'
LIBS = ('avformat', 'avcodec', 'swscale', 'swresample', 'avutil')


def run(args, **kw):
    print('+', shlex.join(str(x) for x in args), flush=True)
    subprocess.run([str(x) for x in args], check=True, **kw)


def tool_version(cc):
    return subprocess.check_output(shlex.split(cc) + ['--version'], text=True).splitlines()[0]


def configuration(a):
    arch = {'AARCH64': 'aarch64', 'ARM64': 'aarch64', 'amd64': 'x86_64', 'AMD64': 'x86_64', 'x64': 'x86_64', 'arm64': 'aarch64', 'arm64-v8a': 'aarch64', 'armeabi-v7a': 'arm', 'wasm32': 'wasm32'}.get(a.arch, a.arch)
    cc = a.cc or 'cc'
    ar = a.ar or 'ar'
    ranlib = a.ranlib or 'ranlib'
    flags = ['--disable-everything', '--disable-autodetect', '--disable-network', '--disable-doc',
             '--disable-debug', '--disable-avdevice', '--disable-postproc', '--disable-shared', '--enable-static',
             '--enable-pic', '--disable-ffplay', '--disable-ffprobe', '--enable-avformat', '--enable-avcodec',
             '--enable-swscale', '--enable-swresample', '--enable-protocol=file,pipe',
             f'--enable-encoder={ENCODERS}', f'--enable-muxer={MUXERS}',
             '--enable-pthreads', '--disable-stripping']
    if not shutil.which('nasm') or a.target == 'web' or arch not in ('x86_64', 'x86', 'i386'):
        flags += ['--disable-x86asm']
    extra = []
    link = []
    desktop = a.target == 'native'
    if desktop:
        flags += ['--enable-ffmpeg', '--enable-avfilter', f'--enable-filter={FILTERS}',
                  f'--enable-decoder={DECODERS}', f'--enable-demuxer={DEMUXERS}',
                  '--enable-parser=h264,hevc,av1,aac,mpegaudio,mpeg4video,vp8,vp9,opus',
                  '--enable-bsf=aac_adtstoasc,extract_extradata,h264_mp4toannexb,hevc_mp4toannexb',
                  '--enable-indev=lavfi', '--enable-zlib']
        # Keep the small in-tree encoder executable independent of third-party codecs.
        flags.remove('--disable-avdevice')
        flags += ['--enable-avdevice']
        if platform.system() == 'Darwin':
            flags += ['--enable-videotoolbox', '--enable-encoder=h264_videotoolbox,hevc_videotoolbox']
            extra += [f'-mmacosx-version-min={a.deployment or "12.0"}']
            link += extra
    else:
        flags += ['--disable-programs', '--disable-avfilter', '--enable-cross-compile']
        if a.target == 'web':
            arch = 'x86_32'  # generic 32-bit FFmpeg configuration; emcc emits actual wasm
            flags += ['--target-os=none', '--disable-asm', '--disable-inline-asm', '--disable-stripping', '--disable-runtime-cpudetect']
            extra += ['-pthread', '-msimd128']
            link += ['-pthread']
        elif a.target == 'android':
            flags += ['--target-os=android', '--enable-zlib']
            if arch == 'arm':
                flags += ['--cpu=armv7-a', '--enable-neon']
            if a.sysroot:
                flags += [f'--sysroot={a.sysroot}']
            flags += ['--enable-mediacodec', '--enable-jni', '--enable-encoder=h264_mediacodec,hevc_mediacodec']
        elif a.target == 'ios':
            flags += ['--target-os=darwin', '--enable-videotoolbox', '--enable-encoder=h264_videotoolbox,hevc_videotoolbox', '--enable-zlib']
            extra += ['-arch', 'arm64', '-isysroot', a.sysroot, f'-miphoneos-version-min={a.deployment}']
            link += extra
    flags += [f'--arch={arch}', f'--cc={cc}', f'--ar={ar}', f'--ranlib={ranlib}']
    if a.target == 'web':
        flags += [f'--ld={cc}']
    if a.nm:
        flags += [f'--nm={a.nm}']
    if extra:
        flags += ['--extra-cflags=' + shlex.join(extra)]
    if link:
        flags += ['--extra-ldflags=' + shlex.join(link)]
    return flags, desktop


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--cache', required=True, type=Path)
    p.add_argument('--target', required=True, choices=['native', 'web', 'android', 'ios'])
    p.add_argument('--arch', required=True)
    p.add_argument('--cc', default='cc')
    p.add_argument('--ar', default='ar')
    p.add_argument('--ranlib', default='ranlib')
    p.add_argument('--nm', default='')
    p.add_argument('--sysroot', default='')
    p.add_argument('--deployment', default='12.0')
    p.add_argument('--sdk-id', default='')
    p.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 2))
    p.add_argument('--print-prefix', action='store_true')
    a = p.parse_args()
    flags, desktop = configuration(a)
    # Compiler version, platform, SDK, ABI, and exact recipe are part of the key.
    key = hashlib.sha256(json.dumps([VERSION, a.target, a.arch, a.sdk_id, platform.system(),
        tool_version(a.cc), flags, Path(__file__).read_text()], sort_keys=True).encode()).hexdigest()[:20]
    cache = a.cache.resolve()
    prefix = cache / f'{VERSION}-{a.target}-{a.arch}-{key}'
    if a.print_prefix:
        print(prefix)
        return
    required = [prefix / 'include/libavcodec/avcodec.h', *(prefix / 'lib' / f'lib{x}.a' for x in LIBS)]
    if desktop:
        required.append(prefix / 'bin/ffmpeg')
    if all(x.is_file() and x.stat().st_size for x in required) and (prefix / '.complete').is_file():
        print(f'FFmpeg SDK cache hit: {prefix}', flush=True)
        return
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / f'ffmpeg-{VERSION}.tar.xz'
    if not archive.is_file():
        temp = archive.with_suffix('.part')
        try:
            with urllib.request.urlopen(SOURCE, timeout=90) as src, temp.open('wb') as dst:
                shutil.copyfileobj(src, dst)
            temp.replace(archive)
        finally:
            temp.unlink(missing_ok=True)
    make = shutil.which('gmake') or shutil.which('make')
    if not make:
        raise SystemExit('GNU make is required to build FFmpeg')
    # The build tree is disposable; only the finished SDK and source tarball are cached.
    with tempfile.TemporaryDirectory(prefix='perlin-ffmpeg-') as d:
        d = Path(d)
        with tarfile.open(archive, 'r:xz') as tf:
            # Reject path traversal and links outside the archive on older Python versions.
            for entry in tf.getmembers():
                if not (d / entry.name).resolve().is_relative_to(d) or entry.issym() or entry.islnk():
                    raise ValueError(f'Unsafe FFmpeg archive entry: {entry.name}')
            tf.extractall(d)
        src = d / f'ffmpeg-{VERSION}'
        build = d / 'build'
        build.mkdir()
        shutil.rmtree(prefix, ignore_errors=True)
        run(['sh', src / 'configure', f'--prefix={prefix}', '--libdir=' + str(prefix / 'lib'), *flags], cwd=build)
        run([make, '-j' + str(max(1, a.jobs))], cwd=build)
        run([make, 'install'], cwd=build)
        if not all(x.is_file() for x in required):
            raise RuntimeError('Incomplete FFmpeg SDK')
        (prefix / 'licenses').mkdir(exist_ok=True)
        for name in ['COPYING.LGPLv2.1', 'COPYING.LGPLv3', 'LICENSE.md']:
            if (src / name).exists():
                shutil.copy2(src / name, prefix / 'licenses' / name)
        (prefix / 'licenses' / 'SOURCE.txt').write_text(SOURCE + '\n' + shlex.join(flags) + '\n')
        (prefix / '.complete').write_text(key + '\n')


if __name__ == '__main__':
    main()

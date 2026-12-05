#!/usr/bin/env python3
"""Build a small, pinned LGPL FFmpeg SDK once per target/toolchain.

Only the software encoders and local media components needed by Replay Studio
are included. No network protocols or external codec dependency builds.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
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


def extract_source(archive, destination):
    # macOS TMPDIR can contain symlinked ancestors (/var -> /private/var).
    # Canonicalize both sides of the containment check, not just the entry.
    root = destination.resolve()
    expected = f'ffmpeg-{VERSION}'
    with tarfile.open(archive, 'r:xz') as tf:
        entries = tf.getmembers()
        for entry in entries:
            name = PurePosixPath(entry.name)
            if (name.is_absolute() or not name.parts or name.parts[0] != expected
                    or '..' in name.parts or '\\' in entry.name or ':' in entry.name
                    or not (root / entry.name).resolve().is_relative_to(root)
                    or not (entry.isfile() or entry.isdir())):
                raise ValueError(f'Unsafe FFmpeg archive entry: {entry.name}')
        if hasattr(tarfile, 'data_filter'):
            tf.extractall(root, members=entries, filter='data')
        else:
            tf.extractall(root, members=entries)
    if not (root / expected / 'configure').is_file():
        raise ValueError('FFmpeg archive does not contain configure')
    return root / expected


def sdk_files_exist(prefix, desktop):
    def nonempty(path):
        return path.is_file() and path.stat().st_size > 0
    return (nonempty(prefix / 'include/libavcodec/avcodec.h') and
            all(any(nonempty(prefix / 'lib' / name) for name in
                    (f'lib{lib}.a', f'{lib}.lib', f'lib{lib}.lib')) for lib in LIBS) and
            (not desktop or nonempty(prefix / 'bin/ffmpeg')))


def sdk_complete(prefix, desktop, key):
    marker = prefix / '.complete'
    return sdk_files_exist(prefix, desktop) and marker.is_file() and marker.read_text().strip() == key


def write_link_probe(build):
    probe = build / 'perlin_ffmpeg_link_probe.c'
    probe.write_text('''#include <libswscale/swscale.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#ifdef _WIN32
__declspec(dllexport)
#endif
int perlin_ffmpeg_link_probe(void) {
    struct SwsContext *s = sws_getContext(64, 64, AV_PIX_FMT_RGBA,
        64, 64, AV_PIX_FMT_YUV420P, SWS_BILINEAR, 0, 0, 0);
    sws_freeContext(s);
    AVFormatContext *f = 0;
    avformat_alloc_output_context2(&f, 0, "mp4", 0);
    avformat_free_context(f);
    SwrContext *r = swr_alloc();
    swr_free(&r);
    return avcodec_find_encoder(AV_CODEC_ID_MPEG4) != 0;
}
''')
    return probe


def android_shared_link_probe(cc, prefix, build):
    # Linking an executable can accept relocations which a JNI shared library
    # rejects. Exercise the scaler in a real target shared object before
    # marking the SDK reusable, instead of failing after compiling Perlin.
    probe = write_link_probe(build)
    run([cc, '-shared', '-fPIC', '-Wl,--no-undefined', '-Wl,--fatal-warnings', '-Wl,-z,max-page-size=16384',
         '-I' + str(prefix / 'include'), probe, '-o', build / 'libperlin_ffmpeg_probe.so',
         *(prefix / 'lib' / f'lib{lib}.a' for lib in LIBS),
         '-lmediandk', '-landroid', '-llog', '-lm', '-lz', '-ldl', '-latomic'])


def uwp_shared_link_probe(prefix, build):
    probe = write_link_probe(build)
    libraries = [next(p for p in (prefix / 'lib' / name for name in
                     (f'lib{lib}.a', f'{lib}.lib', f'lib{lib}.lib')) if p.is_file()) for lib in LIBS]
    run(['cl.exe', '/nologo', '/TC', '/MD', '/LD', '/DWINAPI_FAMILY=WINAPI_FAMILY_APP',
         '/D_WIN32_WINNT=0x0A00', '/I' + str(prefix / 'include'), probe,
         '/Fo' + str(build / 'perlin_ffmpeg_link_probe.obj'),
         '/Fe' + str(build / 'perlin_ffmpeg_link_probe.dll'), '/link', '/APPCONTAINER',
         *libraries, 'WindowsApp.lib', 'bcrypt.lib', 'mfplat.lib', 'mfuuid.lib', 'ole32.lib', 'dxguid.lib'], cwd=build)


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
    if (not shutil.which('nasm') and a.target != 'uwp') or a.target == 'web' or arch not in ('x86_64', 'x86', 'i386'):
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
            extra += ['-fPIC']
            if arch in ('x86_64', 'x86', 'i386', 'i686'):
                # Legacy swscale MMX inline assembly emits non-PIC references
                # to ff_M24*. Keep separately assembled SIMD enabled.
                flags += ['--disable-inline-asm']
            if arch == 'arm':
                flags += ['--cpu=armv7-a', '--enable-neon']
            if a.sysroot:
                flags += [f'--sysroot={a.sysroot}']
            flags += ['--enable-mediacodec', '--enable-jni', '--enable-encoder=h264_mediacodec,hevc_mediacodec']
        elif a.target == 'ios':
            flags += ['--target-os=darwin', '--enable-videotoolbox', '--enable-encoder=h264_videotoolbox,hevc_videotoolbox', '--enable-zlib']
            extra += ['-arch', 'arm64', '-isysroot', a.sysroot, f'-miphoneos-version-min={a.deployment}']
            link += extra
        elif a.target == 'uwp':
            flags.remove('--enable-pthreads')
            # This SDK is for encoding inside an AppContainer, not desktop
            # hardware decoding/capture. Keep the Win32-specific APIs off.
            flags += ['--toolchain=msvc', '--target-os=win32', '--enable-w32threads',
                      '--disable-pthreads', '--disable-inline-asm', '--disable-mediafoundation',
                      '--disable-d3d11va', '--disable-d3d12va', '--disable-dxva2', '--host-cc=cl.exe']
            if not getattr(a, 'uwp_nasm', False):
                flags += ['--disable-x86asm']
            extra += ['-MD', '-DWINAPI_FAMILY=WINAPI_FAMILY_APP', '-D_WIN32_WINNT=0x0A00']
            link += ['-APPCONTAINER']
            flags += ['--extra-libs=WindowsApp.lib dxguid.lib']
    if a.target == 'uwp':
        flags += [f'--arch={arch}', '--cc=cl.exe', '--ar=lib.exe', '--ranlib=:']
    else:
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
    p.add_argument('--target', required=True, choices=['native', 'web', 'android', 'ios', 'uwp'])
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
    p.add_argument('--msys-root', type=Path, help='MSYS2 installation for WindowsStore builds')
    a = p.parse_args()
    if a.target == 'uwp':
        if platform.system() != 'Windows' or not os.environ.get('VCToolsVersion') or not os.environ.get('WindowsSDKVersion'):
            p.error('UWP requires the WindowsStore vcvarsall environment')
        a.msys_root = a.msys_root or Path(os.environ.get('PERLIN_MSYS2_ROOT', r'C:\msys64'))
        bash = a.msys_root / 'usr/bin/bash.exe'
        if not bash.is_file() or not (a.msys_root / 'usr/bin/make.exe').is_file():
            p.error('Install MSYS2 make/diffutils and set PERLIN_MSYS2_ROOT')
        a.uwp_nasm = bool(shutil.which('nasm') or (a.msys_root / 'mingw64/bin/nasm.exe').is_file())
        compiler = [os.environ['VCToolsVersion'], os.environ['WindowsSDKVersion']]
    else:
        compiler = tool_version(a.cc)
    flags, desktop = configuration(a)
    # Compiler version, platform, SDK, ABI, and exact recipe are part of the key.
    key = hashlib.sha256(json.dumps([VERSION, a.target, a.arch, a.sdk_id, platform.system(),
        compiler, flags, Path(__file__).read_text()], sort_keys=True).encode()).hexdigest()[:20]
    cache = a.cache.resolve()
    prefix = cache / ('x64-perlin-uwp' if a.target == 'uwp' else f'{VERSION}-{a.target}-{a.arch}-{key}')
    if a.print_prefix:
        print(prefix)
        return
    if sdk_complete(prefix, desktop, key):
        print(f'FFmpeg SDK cache hit: {prefix}', flush=True)
        return
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / f'ffmpeg-{VERSION}.tar.xz'
    if not archive.is_file():
        # Separate temporary files allow multiple Android ABIs to configure
        # concurrently without writing into the same incomplete download.
        fd, name = tempfile.mkstemp(prefix=archive.name + '.', suffix='.part', dir=cache)
        os.close(fd)
        temp = Path(name)
        try:
            with urllib.request.urlopen(SOURCE, timeout=90) as src, temp.open('wb') as dst:
                shutil.copyfileobj(src, dst)
            if not archive.is_file():
                try:
                    temp.replace(archive)
                except OSError:
                    if not archive.is_file():
                        raise
        finally:
            temp.unlink(missing_ok=True)
    make = shutil.which('gmake') or shutil.which('make')
    if a.target != 'uwp' and not make:
        raise SystemExit('GNU make is required to build FFmpeg')
    # The build tree is disposable; only the finished SDK and source tarball are cached.
    with tempfile.TemporaryDirectory(prefix='perlin-ffmpeg-', dir=cache if a.target == 'uwp' else None) as d:
        d = Path(d).resolve()
        src = extract_source(archive, d)
        build = d / 'build'
        build.mkdir()
        if prefix.exists():
            shutil.rmtree(prefix)
        try:
            if a.target == 'uwp':
                # Put MSVC's link.exe ahead of MSYS' unrelated POSIX link.
                # Relative source paths avoid MSYS argument conversion issues.
                shell = '''set -eu
vcbin=$(dirname "$(command -v cl.exe)")
export PATH="$vcbin:/usr/bin:/mingw64/bin:$PATH"
command -v cl.exe
command -v link.exe
prefix=$(cygpath -u "$1"); shift
jobs=$1; shift
sh "../ffmpeg-''' + VERSION + '''/configure" --prefix="$prefix" --libdir="$prefix/lib" "$@"
make -r -j"$jobs"
make -r install
'''
                run([bash, '-c', shell, 'perlin-ffmpeg', prefix, max(1, a.jobs), *flags], cwd=build)
            else:
                run(['sh', src / 'configure', f'--prefix={prefix}', '--libdir=' + str(prefix / 'lib'), *flags], cwd=build)
                run([make, '-j' + str(max(1, a.jobs))], cwd=build)
                run([make, 'install'], cwd=build)
        except subprocess.CalledProcessError:
            log = build / 'ffbuild/config.log'
            if log.is_file():
                saved = cache / f'ffmpeg-{a.target}-{a.arch}-config.log'
                shutil.copy2(log, saved)
                print(f'FFmpeg configure log: {saved}', flush=True)
                print('\n'.join(log.read_text(errors='replace').splitlines()[-100:]), flush=True)
            raise
        if not sdk_files_exist(prefix, desktop):
            raise RuntimeError('Incomplete FFmpeg SDK')
        if a.target == 'android' and a.arch in ('x86_64', 'amd64', 'AMD64', 'x64', 'x86', 'i386', 'i686'):
            android_shared_link_probe(a.cc, prefix, build)
        if a.target == 'uwp':
            uwp_shared_link_probe(prefix, build)
        (prefix / 'licenses').mkdir(exist_ok=True)
        for name in ['COPYING.LGPLv2.1', 'COPYING.LGPLv3', 'LICENSE.md']:
            if (src / name).exists():
                shutil.copy2(src / name, prefix / 'licenses' / name)
        (prefix / 'licenses' / 'SOURCE.txt').write_text(SOURCE + '\n' + shlex.join(flags) + '\n')
        (prefix / '.complete').write_text(key + '\n')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Collect only usable packages uploaded by this workflow run.

Raw upload-artifact files are already packages; only the web/symbol folders
are zipped here. Never publish an empty or symbols-only release. Do not reuse
previous nightly binaries for a missing platform (the updater uses one tag).
"""
from pathlib import Path
import argparse
import json
import shutil
import sys
import zipfile

PACKAGE_EXTENSIONS = {'.zip', '.apk', '.ipa', '.AppImage', '.flatpak', '.exe', '.msi', '.dmg', '.deb'}
METADATA = {'downloads.json', 'SHA256SUMS.txt', 'altstore-source.json'}
# Only these workflow-owned names may be pruned from an existing release.
# Hand-attached Perlin-prefixed archives outside this list are not ours.
MANAGED_PACKAGES = {'Perlin.apk', 'Perlin-android-arm32.apk', 'Perlin-android-x64.apk',
                    'Perlin.ipa', 'Perlin.flatpak', 'Perlin-web.zip', 'Perlin-xbox-x64.zip'}
for platform in ('windows-x64', 'windows-arm64', 'linux-x64', 'linux-arm64',
                 'macos-x64', 'macos-arm64', 'freebsd-x64', 'openbsd-x64', 'netbsd-x64'):
    MANAGED_PACKAGES.add(f'Perlin-{platform}.zip')
    MANAGED_PACKAGES.add(f'Perlin-{platform}-symbols.zip')
    if platform.startswith('windows-'):
        MANAGED_PACKAGES.update(f'Perlin-{platform}{suffix}' for suffix in ('-portable.zip', '.msi', '-setup.exe'))
    elif platform.startswith('linux-'):
        MANAGED_PACKAGES.update(f'Perlin-{platform}{suffix}' for suffix in ('.AppImage', '.deb'))
    elif platform.startswith('macos-'):
        MANAGED_PACKAGES.add(f'Perlin-{platform}.dmg')


def is_package(name):
    return name.startswith('Perlin') and Path(name).name == name and Path(name).suffix in PACKAGE_EXTENSIONS


def is_symbols(name):
    return name.startswith('Perlin-') and name.endswith('-symbols.zip')


def managed(name):
    return name in MANAGED_PACKAGES or name in METADATA


def check_package(path):
    if not path.is_file() or not path.stat().st_size:
        raise ValueError(f'empty package: {path.name}')
    if path.suffix in ('.zip', '.apk', '.ipa'):
        # Read the archive directory, not every gigabyte of compressed data.
        # Upload integrity is independently checked by the artifact action.
        with zipfile.ZipFile(path) as z:
            names = [i.filename for i in z.infolist() if not i.is_dir()]
            if not names:
                raise ValueError(f'empty archive: {path.name}')
            if path.suffix == '.zip' and len(names) == 1 and names[0].endswith('.zip'):
                raise ValueError(f'{path.name} only holds another zip')


def collect(packages, folders, out):
    out.mkdir(parents=True, exist_ok=False)
    for p in sorted(packages.rglob('*')):
        if not p.is_file() or not is_package(p.name):
            continue
        check_package(p)
        dst = out / p.name
        if dst.exists():
            raise ValueError(f'duplicate package name: {p.name}')
        shutil.copy2(p, dst)
    for folder in sorted(folders.iterdir()) if folders.exists() else []:
        if not folder.is_dir() or not (folder.name == 'Perlin-web' or is_symbols(folder.name + '.zip')):
            continue
        if not any(p.is_file() for p in folder.rglob('*')):
            raise ValueError(f'empty artifact folder: {folder.name}')
        if folder.name == 'Perlin-web' and not (folder / 'index.html').is_file():
            raise ValueError('web artifact has no index.html')
        dst = out / (folder.name + '.zip')
        if dst.exists():
            raise ValueError(f'duplicate package name: {dst.name}')
        shutil.make_archive(str(dst.with_suffix('')), 'zip', root_dir=folder)
        check_package(dst)
    names = sorted(p.name for p in out.iterdir() if is_package(p.name))
    if not any(not is_symbols(n) for n in names):
        raise ValueError('no usable application packages; preserving the previous release')
    return names


def stale_assets(previous, current):
    """Only remove assets owned by the build workflow, never hand-attached files."""
    return sorted(n for n in previous if managed(n) and n not in current)


def android_downloads(manifest):
    urls = {
        entry['arch']: entry['url']
        for entry in manifest['files']
        if entry['platform'] == 'android' and entry['kind'] == 'apk'
    }
    labels = {
        'arm64': 'Android ARM64 (including Samsung Galaxy S21 FE)',
        'arm32': 'Android ARM32 (32-bit ARM devices)',
        'x64': 'Android x86-64 (Intel or AMD devices)',
    }
    links = [f'- [{label}]({urls[arch]})' for arch, label in labels.items() if arch in urls]
    return ['### Android downloads', '', *links, ''] if links else []


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest='command', required=True)
    gather = sub.add_parser('collect')
    gather.add_argument('packages', type=Path)
    gather.add_argument('folders', type=Path)
    gather.add_argument('release', type=Path)
    stale = sub.add_parser('stale')
    stale.add_argument('release', type=Path)
    stale.add_argument('previous', type=Path, help='JSON from gh release view --json assets')
    args = ap.parse_args()
    try:
        if args.command == 'collect':
            print('\n'.join(collect(args.packages, args.folders, args.release)))
        else:
            previous = json.loads(args.previous.read_text())['assets']
            current = {p.name for p in args.release.iterdir() if p.is_file()}
            for name in stale_assets([a['name'] for a in previous], current):
                print(name)
    except (OSError, ValueError, zipfile.BadZipFile) as e:
        print(f'release collection failed: {e}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

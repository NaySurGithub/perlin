#!/usr/bin/env python3
"""Compile the actual built-in terrain, sky and shadow programs before a full build.

Unlike optional RTX variants in a normal multi-backend build, failures here are fatal.
The output is a small validation pack, NOT a replacement for perlin_shaders.pack.
"""
import argparse
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--slangc', required=True, help='path to the installed slangc executable')
    parser.add_argument('--conduit', type=Path, required=True, help='updated Conduit checkout')
    parser.add_argument('--targets', default='spirv', help='comma-separated native targets (spirv for Vulkan)')
    parser.add_argument('--library-path', help='DXC library directory, if required')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--out', type=Path, default=Path('build/builtin-preflight'))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1] / 'src/shaders/slang'
    packer = args.conduit.resolve() / 'tools/pack_shaders.py'
    if not packer.is_file():
        parser.error(f'no Conduit shader packer: {packer}')
    args.out.mkdir(parents=True, exist_ok=True)
    cmd = [sys.executable, str(packer), '--slangc', args.slangc,
           '-I', str(root), '--slots', str(root / 'texture_slots.json'),
           '--targets', args.targets, '--jobs', str(args.jobs),
           '--cache', str(args.out / 'cache'), '-o', str(args.out / 'validation.pack')]
    if args.library_path:
        cmd += ['--library-path', args.library_path]
    for name in ('vv_terrain_solid', 'vv_terrain_cutout', 'vv_terrain_translucent', 'vv_sky'):
        cmd += ['--variant', f'{name}:_software_rt:PERLIN_SOFTWARE_RT:{args.targets}']
    indexed_targets = ','.join(t for t in args.targets.split(',') if t in ('spirv', 'dxil'))
    if indexed_targets:
        for name in ('vv_terrain_solid', 'vv_terrain_cutout', 'vv_terrain_translucent',
                     'vv_shadow', 'vv_shadow_cutout', 'vv_shadow_glass'):
            cmd += ['--variant', f'{name}:_indexed_atlas:PERLIN_INDEXED_ATLAS:{indexed_targets}']
    cmd += [str(p) for p in sorted((root / 'programs').glob('vv_*.slang'))]
    subprocess.run(cmd, check=True)
    print('Native built-in shader preflight passed. Proceed with the regular full shader pack and client build.')


if __name__ == '__main__':
    main()

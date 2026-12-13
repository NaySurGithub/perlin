#!/usr/bin/env python3
"""Run the native Java shader translator against each supplied shader pack.
Requires the jshader_check executable from a configured Perlin build.
This is compiler/translation validation, not native GPU pipeline execution.
"""
import argparse
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checker', type=Path, help='path to jshader_check executable')
    parser.add_argument('packs', nargs='+', type=Path, help='shader ZIPs or unpacked directories')
    parser.add_argument('--backends', default='spirv,hlsl,msl')
    parser.add_argument('--dimensions', default='world0,world-1,world1')
    parser.add_argument('--out', type=Path, default=Path('shader-preflight'))
    args = parser.parse_args()
    if not args.checker.is_file():
        parser.error('build jshader_check first')
    for p in args.packs:
        if not p.exists():
            parser.error(f'missing shader pack: {p}')
    args.out.mkdir(parents=True, exist_ok=True)
    failures = 0
    for i, pack in enumerate(args.packs):
        output = args.out / f'{i+1:02d}-{pack.stem}.log'
        with output.open('w', encoding='utf-8') as log:
            result = subprocess.run([str(args.checker.resolve()), str(pack.resolve()),
                '-b', args.backends, '-d', args.dimensions], stdout=log, stderr=subprocess.STDOUT)
        failures += result.returncode != 0
        print(f'{pack.name}: exit {result.returncode}; {output}', flush=True)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())

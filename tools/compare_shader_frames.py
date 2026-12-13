#!/usr/bin/env python3
"""Compare paired, lossless screenshots of a shader reference and candidate.
Match scene, camera, time, weather, resolution, exposure and temporal warmup first.
"""
import argparse
import math
from pathlib import Path
from PIL import Image, ImageChops


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('reference', type=Path)
    p.add_argument('candidate', type=Path)
    p.add_argument('--output', type=Path, default=Path('shader-frame-diffs'))
    args = p.parse_args()
    names = sorted({x.name for root in (args.reference, args.candidate)
                    for x in root.glob('*.png')})
    if not names:
        p.error('no PNG screenshots found; use paired captures')
    args.output.mkdir(parents=True, exist_ok=True)
    failed = False
    for name in names:
        a, b = args.reference / name, args.candidate / name
        if not a.is_file() or not b.is_file():
            print(f'{name}: missing pair')
            failed = True
            continue
        with Image.open(a) as ai, Image.open(b) as bi:
            ar, br = ai.convert('RGB'), bi.convert('RGB')
        if ar.size != br.size:
            print(f'{name}: dimension mismatch {ar.size} vs {br.size}')
            failed = True
            continue
        diff = ImageChops.difference(ar, br)
        count = ar.width * ar.height
        channels = diff.split()
        hist = [c.histogram() for c in channels]
        mean = sum(sum(i*n for i,n in enumerate(h)) for h in hist)/(3*count)
        mse = sum(sum(i*i*n for i,n in enumerate(h)) for h in hist)/(3*count)
        psnr = 'infinite' if mse == 0 else f'{10*math.log10(255*255/mse):.2f} dB'
        worst = ImageChops.lighter(ImageChops.lighter(channels[0],channels[1]),channels[2])
        changed = 100*sum(worst.histogram()[25:])/count
        print(f'{name}: MAE={mean:.3f}/255, PSNR={psnr}, pixels >24={changed:.2f}%')
        diff.save(args.output / name)
        worst.point(lambda v: min(255, 4*v)).save(args.output / f'{Path(name).stem}-heat.png')
    return int(failed)


if __name__ == '__main__':
    raise SystemExit(main())

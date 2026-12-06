#!/usr/bin/env python3
"""Compare Perlin renderers on the same offline world and settings. Desktop only.
Use a clean benchmark profile with game assets already installed, not your live profile.
The original profile is never modified. Results are recommendations, not settings changes.
"""
import argparse
import json
import math
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import tempfile

ALIASES = {'d3d12': {'d3d12', 'direct3d12', 'dx12'},
           'd3d11': {'d3d11', 'direct3d11', 'dx11'}, 'vulkan': {'vulkan'},
           'metal': {'metal'}, 'gles': {'gles', 'opengles', 'opengl'}}


def backend_matches(requested, actual):
    key = ''.join(c for c in actual.lower() if c.isalnum())
    return key in ALIASES[requested]


def rank(results, rounds):
    ranked = []
    for backend, reports in results.items():
        if len(reports) != rounds:
            continue
        try:
            low = [r['slowest_1_percent_fps'] for r in reports]
            p99 = [r['frame_ms']['p99'] for r in reports]
            avg = [r['average_fps'] for r in reports]
            if not all(isinstance(v, (int, float)) and math.isfinite(v) and v > 0 for v in low + p99 + avg):
                continue
            if not all(backend_matches(backend, r['renderer']) and r['frames'] >= 120 for r in reports):
                continue
            ranked.append({'renderer': backend, 'slowest_1_percent_fps': statistics.median(low),
                           'p99_ms': statistics.median(p99), 'average_fps': statistics.median(avg)})
        except (KeyError, ValueError, TypeError):
            continue
    return sorted(ranked, key=lambda r: (-r['slowest_1_percent_fps'], r['p99_ms'], -r['average_fps']))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--template', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=Path('renderer-benchmark'))
    parser.add_argument('--renderers', nargs='+', choices=list(ALIASES))
    parser.add_argument('--rounds', type=int, default=2)
    parser.add_argument('--seconds', type=int, default=45)
    parser.add_argument('--warmup', type=int, default=15)
    parser.add_argument('--accept-eula', action='store_true', help='explicitly accept the game EULA for this run')
    args = parser.parse_args()
    if args.rounds < 1 or args.seconds < 10 or args.warmup < 0:
        parser.error('require rounds >= 1, seconds >= 10, warmup >= 0')
    binary, template, output = args.binary.resolve(), args.template.resolve(), args.output.resolve()
    if not binary.is_file() or not template.is_dir() or output.is_relative_to(template):
        parser.error('provide an executable and separate prepared profile and output directory')
    candidates = list(dict.fromkeys(args.renderers or {'Windows': ['d3d12','d3d11','vulkan','gles'],
                      'Darwin': ['metal','gles']}.get(platform.system(), ['vulkan','gles'])))
    output.mkdir(parents=True, exist_ok=True)
    results = {b: [] for b in candidates}
    # Reverse ordering every other round to reduce temperature/order bias.
    for i in range(args.rounds):
        for backend in candidates[::(-1 if i % 2 else 1)]:
            prefix = output / f'{backend}-{i+1}'
            report_path = prefix.with_suffix('.json')
            report_path.unlink(missing_ok=True)
            with tempfile.TemporaryDirectory(prefix='perlin-renderer-bench-') as tmp:
                data = Path(tmp) / 'profile'
                shutil.copytree(template, data, ignore=shutil.ignore_patterns('benchmark-world','benchmarks','perlin.log'))
                settings = data / 'options.json'
                options = json.loads(settings.read_text(encoding='utf-8')) if settings.exists() else {}
                options.update(renderer=backend, vsync=False, maxFps=0, frameGen='off', batterySaver=False,
                               adaptivePerformance=False, lowLatency=False, automaticPerformanceReport=False)
                settings.write_text(json.dumps(options, indent=2), encoding='utf-8')
                command = [str(binary), '--offline', '--name', 'Bench', '--benchmark', str(args.seconds),
                           '--benchmark-warmup', str(args.warmup), '--benchmark-seed', '8675309',
                           '--benchmark-out', str(report_path)]
                if args.accept_eula: command.append('--accept-eula')
                env = dict(os.environ, PERLIN_DATA_DIR=str(data), PERLIN_RENDERER=backend)
                print(f'Benchmarking {backend}, round {i+1}', flush=True)
                try:
                    with prefix.with_suffix('.log').open('w', encoding='utf-8') as log:
                        run = subprocess.run(command, env=env, cwd=binary.parent, stdout=log, stderr=subprocess.STDOUT,
                                             timeout=args.seconds*4+args.warmup+300)
                    if run.returncode == 0 and report_path.exists():
                        report = json.loads(report_path.read_text(encoding='utf-8'))
                        if backend_matches(backend, report.get('renderer','')):
                            results[backend].append(report)
                        else: print(f'Skipping fallback renderer {report.get("renderer")}')
                except (OSError, ValueError, subprocess.TimeoutExpired) as e:
                    print(f'{backend}: {e}')
    ranked = rank(results, args.rounds)
    (output/'ranking.json').write_text(json.dumps(ranked, indent=2), encoding='utf-8')
    for r in ranked:
        print(f"{r['renderer']:8s}  slowest 1% {r['slowest_1_percent_fps']:.1f} FPS  p99 {r['p99_ms']:.2f} ms")
    if not ranked: parser.exit(1, 'No renderer completed every round; see the per-run logs.\n')
    print(f"Recommended for these settings: {ranked[0]['renderer']} (no settings changed)")


if __name__ == '__main__':
    main()

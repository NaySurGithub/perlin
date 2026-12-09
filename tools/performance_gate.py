#!/usr/bin/env python3
"""Compare repeated Perlin benchmark JSON reports without accepting less work as a speedup.

Use the same hardware, driver, copied settings/assets, world seed and camera path.
This gate validates the report fields, not the entire machine or rendering fidelity.
"""
import argparse
import json
import math
from pathlib import Path
from statistics import median

CONFIG = ('platform', 'renderer', 'gpu', 'shader_pack', 'resolution', 'render_scale',
          'render_distance', 'vsync', 'max_fps', 'frame_generation', 'seed', 'path', 'warmup_seconds')
METRICS = (('average_fps', True), ('slowest_1_percent_fps', True),
           ('slowest_0_1_percent_fps', True), ('frame_ms.p99', False))


def value(report, key):
    for part in key.split('.'):
        report = report[part]
    if isinstance(report, bool) or not isinstance(report, (float, int)) or not math.isfinite(report) or report <= 0:
        raise ValueError(f'invalid positive metric {key}')
    return report


def compare(old, new, tolerance=0.05):
    if len(old) != len(new) or len(old) < 3:
        raise ValueError('require at least three reports per build and equal run counts')
    if not math.isfinite(tolerance) or not 0 <= tolerance < 1:
        raise ValueError('invalid tolerance')
    expected = tuple(old[0][key] for key in CONFIG)
    duration = value(old[0], 'seconds')
    for report in old + new:
        if tuple(report[key] for key in CONFIG) != expected:
            raise ValueError('incomparable renderer, GPU, or benchmark settings')
        if report['vsync'] or report['max_fps'] != 0 or report['frame_generation'] != 1 or report['generated_frames'] != 0:
            raise ValueError('disable FPS caps, vsync, and frame generation for throughput tests')
        if duration < 10 or abs(value(report, 'seconds') - duration) > max(1.0, duration * 0.02):
            raise ValueError('incomparable or too-short recorded durations')
        if value(report, 'frames') < 120:
            raise ValueError('too few rendered frames')
        telemetry = report['telemetry']
        if value(telemetry, 'samples') < 1 or any(telemetry[k] != 0 for k in (
                'unfocused_frames', 'resolution_changes', 'shader_not_ready_frames', 'safe_mode_frames')):
            raise ValueError('invalid workload: unfocused, resizing, unfinished shaders, or safe mode')
        if telemetry['min_scale'] != telemetry['max_scale'] or abs(telemetry['min_scale'] - report['render_scale']) > 0.0001:
            raise ValueError('render scale changed')
        if telemetry['min_effective_distance'] != report['render_distance'] or telemetry['min_granted_distance'] != report['render_distance']:
            raise ValueError('render distance reduced or not granted')
    metrics = {}
    passed = True
    for name, higher in METRICS:
        baseline = median(value(r, name) for r in old)
        candidate = median(value(r, name) for r in new)
        regression = (1 - candidate / baseline) if higher else (candidate / baseline - 1)
        good = regression <= tolerance + 1e-12
        passed &= good
        metrics[name] = {'baseline': baseline, 'candidate': candidate, 'regression_percent': regression * 100, 'pass': good}
    # A frame-time improvement is not trustworthy if the candidate substantially
    # underloads terrain. This is a conservative guard, not proof of equal work.
    for key in ('meshed_at_start', 'meshed_at_end'):
        before = median(r['telemetry'][key] for r in old)
        after = median(r['telemetry'][key] for r in new)
        if before <= 0 or after < before * 0.95:
            raise ValueError(f'incomparable meshed terrain workload: {key}')
    return {'pass': passed, 'tolerance_percent': tolerance * 100, 'metrics': metrics}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', nargs='+', type=Path, required=True)
    parser.add_argument('--candidate', nargs='+', type=Path, required=True)
    parser.add_argument('--tolerance', type=float, default=0.05)
    args = parser.parse_args()
    try:
        paths = [p.resolve() for p in args.baseline + args.candidate]
        if len(set(paths)) != len(paths):
            raise ValueError('each report must be a separate file')
        reports = [json.loads(p.read_text(encoding='utf-8')) for p in paths]
        result = compare(reports[:len(args.baseline)], reports[len(args.baseline):], args.tolerance)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(2, f'Invalid benchmark comparison: {error}\n')
    print(json.dumps(result, indent=2))
    return 0 if result['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())

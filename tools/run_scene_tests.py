#!/usr/bin/env python3
"""Run each selected scene in a fresh Perlin process and collect its JSON report."""

import argparse
import csv
import datetime
import json
import os
from pathlib import Path
import subprocess
import sys

SCENES = ("horizon", "flight", "stream", "spin", "warp", "dive", "storm",
          "crowd", "swarm", "items", "armor", "armor32", "labels", "combined")
FIELDS = ("scene", "run", "status", "average_fps", "slowest_1_percent_fps",
          "slowest_0_1_percent_fps", "p50_ms", "p95_ms", "p99_ms", "worst_ms",
          "hitches", "frames", "requested_distance", "min_granted_distance",
          "min_effective_distance", "meshed_at_start", "meshed_at_end", "peak_pending",
          "actors", "mean_drawn", "peak_drawn", "empty_frames", "unfocused_frames",
          "shader_not_ready_frames", "generated_frames", "seed", "renderer", "gpu",
          "frame_workers", "mean_begin_acquire_ms", "mean_selection_ms", "mean_entity_ms",
          "mean_submit_ms", "mean_present_ms", "mean_pacing_ms", "gpu_samples", "mean_gpu_ms",
          "shader_pack", "resolution", "render_scale", "vsync", "max_fps", "report")


def summarize(report, name):
    if report["path"] != name or not report["frames"]:
        raise ValueError("Unexpected scene or no recorded frames")
    test, stats, times = report["scene"], report["telemetry"], report["frame_ms"]
    if not stats["samples"] or not stats["meshed_at_end"]:
        raise ValueError("No submitted terrain samples")
    if test["actors"] and not test["peak_drawn"]:
        raise ValueError("No test actors drawn")
    checks = []
    if test["empty_frames"]:
        checks.append("empty actor frames")
    if stats["unfocused_frames"]:
        checks.append("lost focus")
    if stats["shader_not_ready_frames"]:
        checks.append("shader not ready")
    if stats["resolution_changes"] or stats["min_scale"] != stats["max_scale"]:
        checks.append("resolution changed")
    if min(stats["min_effective_distance"], stats["min_granted_distance"]) < test["requested_distance"]:
        checks.append("distance reduced")
    return dict(report, **stats, **test, p50_ms=times["median"], p95_ms=times["p95"],
                p99_ms=times["p99"], worst_ms=times["worst"], status=", ".join(checks) or "ok")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("client", type=Path, help="Path to the Perlin executable")
    p.add_argument("--scenes", nargs="+", choices=SCENES, default=SCENES)
    p.add_argument("--repeat", type=int, default=1)
    p.add_argument("--output", type=Path, default=Path("scene-results"))
    for key in ("seconds", "warmup", "seed", "distance", "entities"):
        p.add_argument("--" + key, type=int)
    args = p.parse_args()
    exe = args.client.resolve()
    if not exe.is_file() or args.repeat < 1:
        p.error("Provide an existing client executable and a positive repeat count")
    if len(set(args.scenes)) != len(args.scenes):
        p.error("Use --repeat for multiple runs of one scene")
    directory = args.output.resolve() / datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    directory.mkdir(parents=True)
    base = {k: v for k, v in os.environ.items()
            if not k.startswith(("PERLIN_SCENE_TEST", "PERLIN_BENCHMARK_"))}
    for key in ("seconds", "warmup", "seed", "distance", "entities"):
        value = getattr(args, key)
        if value is not None:
            base["PERLIN_SCENE_TEST_" + key.upper()] = str(value)
    failed = False
    print(directory, flush=True)
    with (directory / "summary.csv").open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fieldnames=FIELDS, extrasaction="ignore")
        writer.writeheader()
        for run in range(1, args.repeat + 1):
            for name in args.scenes:
                path = directory / f"{name}-{run}.json"
                env = dict(base, PERLIN_SCENE_TEST=name, PERLIN_SCENE_TEST_OUTPUT=str(path))
                print(f"Running {name} ({run}/{args.repeat})", flush=True)
                try:
                    with path.with_suffix(".log").open("wb") as log:
                        subprocess.run([str(exe)], cwd=exe.parent, env=env, check=True,
                                       stdout=log, stderr=subprocess.STDOUT,
                                       timeout=300 + (args.seconds or 60) + (args.warmup or 15))
                    result = summarize(json.loads(path.read_text(encoding="utf-8")), name)
                except (OSError, subprocess.SubprocessError, KeyError, ValueError, TypeError) as error:
                    failed = True
                    result = {"status": f"failed ({error})"}
                print(result["status"], flush=True)
                result.update(scene=name, run=run, report=path.name)
                writer.writerow(result)
                output.flush()
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())

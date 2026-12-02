package main

import (
	"context"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func config() Config {
	return Config{Seconds: 5, Warmup: 2, RD: 8, Seed: 8675309, Profile: "auto", Size: "1280x720", MeshThreads: -1, CacheMiB: -1, UploadMiB: -1, Timeout: 10, Accept: true, Rounds: 3}
}
func fixture() Report {
	ms := make([]float64, 300)
	for i := range ms {
		ms[i] = 1000. / 60
	}
	return Report{Version: 2, Warmup: 2, Renderer: "Direct3D 12", GPU: "Test GPU", Resolution: []int{1280, 720}, Scale: 1, Distance: 8, Seed: 8675309, Path: "still", Frames: 300, Seconds: 5, Avg: 60, Low1: 60, Low01: 60, FrameGen: 1, FrameTimes: ms, Telemetry: &Telemetry{Samples: 300, Effective: 8, Granted: 8, MinScale: 1, MaxScale: 1}}
}
func TestValidation(t *testing.T) {
	c := config()
	g := fixture()
	if e := valid(&g, c, "d3d12", "still"); e != nil {
		t.Fatal(e)
	}
	cases := []func(*Report){func(r *Report) { r.Renderer = "Vulkan" }, func(r *Report) { r.Seconds = 2 }, func(r *Report) { r.VSync = true }, func(r *Report) { r.Generated = 12 }, func(r *Report) { r.Scale = .7 }, func(r *Report) { r.Telemetry.Unfocused = 1 }, func(r *Report) { r.Telemetry.Effective = 6 }, func(r *Report) { r.Telemetry.Resizes = 1 }, func(r *Report) { r.Telemetry.ShaderNotReady = 1 }, func(r *Report) { r.FrameTimes = r.FrameTimes[:299] }, func(r *Report) { r.Telemetry.Granted = 6 }, func(r *Report) { r.Warmup = 1 }, func(r *Report) { r.FrameTimes[0] = -100 }}
	for i, change := range cases {
		r := fixture()
		change(&r)
		if valid(&r, c, "d3d12", "still") == nil {
			t.Fatalf("case %d wrongly accepted", i)
		}
	}
	g.Version = 1
	g.FrameTimes = nil
	g.Telemetry = nil
	if e := valid(&g, c, "auto", "still"); e != nil {
		t.Fatal(e)
	}
}
func TestReports(t *testing.T) {
	var runs []Run
	for round := 1; round <= 3; round++ {
		for _, name := range []string{"baseline", "candidate"} {
			r := fixture()
			if name == "candidate" {
				r.Avg = 72
				r.Low1 = 66
			}
			runs = append(runs, Run{Build: name, Round: round, Backend: "d3d12", Path: "still", Actual: "d3d12", GPU: "Test GPU", Status: "ok", Report: &r})
		}
	}
	res := Results{Rounds: 3, Runs: runs}
	dir := t.TempDir()
	if e := save(&res, dir); e != nil {
		t.Fatal(e)
	}
	if len(res.Comparisons) != 1 || res.Comparisons[0].FPS < 19.99 || res.Comparisons[0].Low1 < 9.99 {
		t.Fatalf("wrong comparison %+v", res.Comparisons)
	}
	b, e := os.ReadFile(filepath.Join(dir, "report.html"))
	if e != nil || !strings.Contains(string(b), "Frame-time traces") || !strings.Contains(string(b), "polyline points=") {
		t.Fatal("missing chart", e)
	}
	runs[5].Report.Resolution = []int{1920, 1080}
	a := aggregate(runs)
	if a[1].Comparable {
		t.Fatal("accepted inconsistent resolution")
	}
}
func TestRunnerWithMockGame(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("POSIX fixture")
	}
	dir := t.TempDir()
	c := config()
	c.Out = dir
	c.Data = dir
	fake := filepath.Join(dir, "fake-perlin")
	script := `#!/usr/bin/env python3
import json,os,sys
p=os.environ['PERLIN_DATA_DIR'];o=json.load(open(os.path.join(p,'options.json')))
assert o['maxFps']==0 and not o['vsync'] and o['renderer']=='d3d12' and o['frameGen']=='off'
assert '--offline' in sys.argv
arg=lambda a:sys.argv[sys.argv.index(a)+1]
json.dump(dict(version=1,renderer='Direct3D 12',gpu='Mock GPU',shader_pack='',resolution=[1280,720],render_scale=1,render_distance=o['renderDistance'],vsync=False,max_fps=0,frame_generation=1,generated_frames=0,seed=int(arg('--benchmark-seed')),path=arg('--benchmark-path'),warmup_seconds=float(arg('--benchmark-warmup')),frames=300,seconds=float(arg('--benchmark')),average_fps=60,low_1_percent_fps=50,low_0_1_percent_fps=45,frame_ms=dict(p99=20,worst=30)),open(arg('--benchmark-out'),'w'))
open(os.path.join(p,'perlin.log'),'w').write('[net] 5s: example chunks=123\n')
`
	if e := os.WriteFile(fake, []byte(script), 0755); e != nil {
		t.Fatal(e)
	}
	r := runOne(context.Background(), c, fake, "candidate", "hash", "d3d12", "still", 1, 1, filepath.Join(dir, "sample"), filepath.Join(dir, "assets"))
	if r.Status != "ok" || r.Chunks != 123 || r.Report.Avg != 60 {
		t.Fatalf("run failed: %+v", r)
	}
	if _, e := os.Stat(filepath.Join(dir, "run-001-candidate-d3d12-still", "data")); !os.IsNotExist(e) {
		t.Fatal("isolated data not removed")
	}
	if _, e := os.Stat(filepath.Join(dir, "run-001-candidate-d3d12-still", "game.json")); e != nil {
		t.Fatal(e)
	}
}

func TestGPUWorkTelemetry(t *testing.T) {
	r := fixture()
	r.Version = 3
	r.Telemetry.GPUCullFrames = 300
	r.Telemetry.ReusedCullFrames = 200
	r.Telemetry.OcclusionFrames = 50
	r.Telemetry.AsyncCullFrames = 100
	r.Telemetry.TerrainVertexBytes = 1024
	r.Telemetry.PackedVertexBytes = 512
	r.Telemetry.LocalIndexFrames = 300
	r.Telemetry.HizDispatches = 150
	r.Telemetry.LateSkyFrames = 300
	if e := valid(&r, config(), "d3d12", "still"); e != nil {
		t.Fatal(e)
	}
	r.Telemetry.HizDispatches = 201
	if valid(&r, config(), "d3d12", "still") == nil {
		t.Fatal("accepted impossible pyramid dispatch count")
	}
	r.Telemetry.HizDispatches = 150
	r.Telemetry.SafeModeFrames = 1
	if valid(&r, config(), "d3d12", "still") == nil {
		t.Fatal("accepted GPU safe mode")
	}
	r.Telemetry.SafeModeFrames = 0
	r.Telemetry.ReusedCullFrames = 280
	if valid(&r, config(), "d3d12", "still") == nil {
		t.Fatal("accepted impossible GPU counters")
	}
}

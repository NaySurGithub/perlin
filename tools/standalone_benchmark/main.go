package main

import (
	"bufio"
	"context"
	"crypto/sha256"
	"encoding/csv"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"math"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"regexp"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"time"
)

type Config struct {
	Candidate, Baseline, Data, Out, Backends, Paths, Size, Shader, Profile string
	Seconds, Warmup, Rounds, RD, Timeout                                   int
	MeshThreads, CacheMiB, UploadMiB                                       int
	ProfileStages                                                          bool
	Seed                                                                   uint64
	Accept, Keep, Interactive                                              bool
}
type FrameMS struct{ Best, Median, P95, P99, Worst float64 }
type Telemetry struct {
	Samples            int     `json:"samples"`
	Unfocused          int     `json:"unfocused_frames"`
	Resizes            int     `json:"resolution_changes"`
	ShaderNotReady     int     `json:"shader_not_ready_frames"`
	Effective          int     `json:"min_effective_distance"`
	Granted            int     `json:"min_granted_distance"`
	MinScale           float64 `json:"min_scale"`
	MaxScale           float64 `json:"max_scale"`
	MeshedStart        int     `json:"meshed_at_start"`
	MeshedEnd          int     `json:"meshed_at_end"`
	PeakPending        int     `json:"peak_pending"`
	GPUCullFrames      int     `json:"gpu_cull_frames"`
	OcclusionFrames    int     `json:"occlusion_frames"`
	ReusedCullFrames   int     `json:"reused_cull_frames"`
	AsyncCullFrames    int     `json:"async_cull_frames"`
	SafeModeFrames     int     `json:"safe_mode_frames"`
	LocalIndexFrames   int     `json:"local_index_frames"`
	LateSkyFrames      int     `json:"late_sky_frames"`
	BloomMaskedFrames  int     `json:"bloom_masked_frames"`
	HizDispatches      int     `json:"hiz_dispatches"`
	NearFirstFrames    int     `json:"near_first_frames"`
	TerrainVertexBytes uint64  `json:"terrain_vertex_bytes"`
	TerrainIndexBytes  uint64  `json:"terrain_index_bytes"`
	PackedVertexBytes  uint64  `json:"packed_vertex_bytes"`
}
type Report struct {
	Version                        int
	Warmup                         float64 `json:"warmup_seconds"`
	Telemetry                      *Telemetry
	Slow1                          float64 `json:"slowest_1_percent_fps"`
	Slow01                         float64 `json:"slowest_0_1_percent_fps"`
	Build, Platform, Renderer, GPU string
	Shader                         string `json:"shader_pack"`
	Resolution                     []int
	Scale                          float64 `json:"render_scale"`
	Distance                       int     `json:"render_distance"`
	VSync                          bool
	MaxFPS                         int `json:"max_fps"`
	FrameGen                       int `json:"frame_generation"`
	Seed                           uint64
	Path                           string
	Frames                         int
	Seconds                        float64
	Avg                            float64 `json:"average_fps"`
	Low1                           float64 `json:"low_1_percent_fps"`
	Low01                          float64 `json:"low_0_1_percent_fps"`
	Generated                      int     `json:"generated_frames"`
	Shown                          float64 `json:"shown_fps"`
	FrameMS                        FrameMS `json:"frame_ms"`
	Hitches                        int
	FrameTimes                     []float64 `json:"frame_times_ms,omitempty"`
}
type Run struct {
	Build, Hash, Backend, Path, Status, Note, Actual, GPU string
	Round                                                 int
	Report                                                *Report `json:",omitempty"`
	PeakMiB, CPUSeconds, WallSeconds                      float64
	Chunks                                                int `json:",omitempty"`
}
type Aggregate struct {
	Build, Backend, Path, Actual, GPU, Note  string
	Valid, Total                             int
	Avg, Low1, Low01, P99, Peak, CPU, Spread float64
	Comparable                               bool
}
type Comparison struct {
	Backend, Path, Note string
	FPS, Low1           float64
}
type Recommendation struct {
	Scene, Fastest, Smoothest, Note string
	Avg, Low                        float64
}
type Results struct {
	Started                           string
	OS, Arch                          string
	LogicalCPUs                       int
	Seconds, Warmup, Rounds, Distance int
	Seed                              uint64
	Size, Shader, Profile             string
	Runs                              []Run
	Summary                           []Aggregate
	Comparisons                       []Comparison
	Recommendations                   []Recommendation
	MeshThreads, CacheMiB, UploadMiB  int
	ProfileStages                     bool
}

func prompt(in *bufio.Reader, label, def string) string {
	fmt.Printf("%s [%s]: ", label, def)
	s, _ := in.ReadString('\n')
	s = strings.TrimSpace(s)
	if s == "" {
		return def
	}
	return strings.Trim(strings.TrimSpace(s), "\"")
}
func defaultData() string {
	if runtime.GOOS == "windows" {
		return filepath.Join(os.Getenv("APPDATA"), "Perlin")
	}
	home, _ := os.UserHomeDir()
	if runtime.GOOS == "linux" && os.Getenv("XDG_DATA_HOME") != "" {
		return filepath.Join(os.Getenv("XDG_DATA_HOME"), "Perlin")
	}
	if runtime.GOOS == "darwin" {
		return filepath.Join(home, "Library", "Application Support", "Perlin")
	}
	return filepath.Join(home, ".local", "share", "Perlin")
}
func interactive(c *Config) {
	in := bufio.NewReader(os.Stdin)
	fmt.Println("PERLIN BENCHMARK SUITE\nUse a prebuilt executable with --benchmark support. Close other Perlin instances first.\nDrag the executable into this window, or paste its full path.")
	c.Candidate = prompt(in, "Perlin executable", "")
	c.Baseline = prompt(in, "Older executable for comparison (optional)", "")
	dataDefault := defaultData()
	if _, e := os.Stat(filepath.Join(filepath.Dir(c.Candidate), "portable.txt")); e == nil {
		dataDefault = filepath.Join(filepath.Dir(c.Candidate), "data")
	}
	c.Data = prompt(in, "Existing Perlin data folder", dataDefault)
	c.Backends = prompt(in, "Backends (comma separated)", c.Backends)
	c.Paths = prompt(in, "Scenes (still,flight)", c.Paths)
	rd := prompt(in, "Render distance", strconv.Itoa(c.RD))
	if n, e := strconv.Atoi(rd); e == nil {
		c.RD = n
	}
	mode := prompt(in, "Quick or thorough", "quick")
	if strings.EqualFold(mode, "thorough") {
		c.Seconds = 60
		c.Warmup = 45
		c.Rounds = 3
	} else {
		c.Seconds = 20
		c.Warmup = 25
		c.Rounds = 1
	}
	c.Accept = strings.EqualFold(prompt(in, "Do you accept the Perlin/Minecraft terms required by the game and permit offline benchmark launches? Type YES", "no"), "yes")
}
func fail(msg string) { fmt.Fprintln(os.Stderr, msg) }
func absExisting(p string, dir bool) (string, error) {
	if p == "" {
		return "", errors.New("empty path")
	}
	a, e := filepath.Abs(p)
	if e != nil {
		return "", e
	}
	s, e := os.Stat(a)
	if e != nil {
		return "", e
	}
	if s.IsDir() != dir {
		return "", fmt.Errorf("unexpected path type: %s", a)
	}
	return a, nil
}
func hashFile(p string) (string, error) {
	f, e := os.Open(p)
	if e != nil {
		return "", e
	}
	defer f.Close()
	h := sha256.New()
	if _, e = io.Copy(h, f); e != nil {
		return "", e
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}
func writeJSON(p string, v any) error {
	b, e := json.MarshalIndent(v, "", "  ")
	if e != nil {
		return e
	}
	return os.WriteFile(p, b, 0644)
}
func readJSON(p string, v any) error {
	b, e := os.ReadFile(p)
	if e != nil {
		return e
	}
	return json.Unmarshal(b, v)
}
func list(s string, allowed map[string]bool) ([]string, error) {
	var out []string
	seen := map[string]bool{}
	for _, x := range strings.Split(s, ",") {
		x = strings.ToLower(strings.TrimSpace(x))
		if !allowed[x] {
			return nil, fmt.Errorf("unsupported choice %q", x)
		}
		if !seen[x] {
			out = append(out, x)
			seen[x] = true
		}
	}
	return out, nil
}
func copyTree(src, dst string) error {
	if _, e := os.Stat(src); os.IsNotExist(e) {
		return nil
	}
	return filepath.WalkDir(src, func(path string, d fs.DirEntry, e error) error {
		if e != nil {
			return e
		}
		rel, e := filepath.Rel(src, path)
		if e != nil {
			return e
		}
		if d.Name() == ".git" || d.Type()&os.ModeSymlink != 0 {
			if d.IsDir() {
				return filepath.SkipDir
			}
			return nil
		}
		to := filepath.Join(dst, rel)
		if d.IsDir() {
			return os.MkdirAll(to, 0755)
		}
		if !d.Type().IsRegular() {
			return nil
		}
		if e = os.MkdirAll(filepath.Dir(to), 0755); e != nil {
			return e
		}
		f, e := os.Open(path)
		if e != nil {
			return e
		}
		defer f.Close()
		g, e := os.Create(to)
		if e != nil {
			return e
		}
		_, e = io.Copy(g, f)
		ce := g.Close()
		if e != nil {
			return e
		}
		return ce
	})
}
func actualBackend(s string) string {
	s = strings.ToLower(s)
	switch {
	case strings.Contains(s, "direct3d 12") || strings.Contains(s, "d3d12") || strings.Contains(s, "dx12"):
		return "d3d12"
	case strings.Contains(s, "direct3d 11") || strings.Contains(s, "d3d11") || strings.Contains(s, "dx11"):
		return "d3d11"
	case strings.Contains(s, "vulkan"):
		return "vulkan"
	case strings.Contains(s, "metal"):
		return "metal"
	case strings.Contains(s, "webgpu"):
		return "webgpu"
	case strings.Contains(s, "gles") || strings.Contains(s, "opengl"):
		return "gles"
	}
	return s
}
func valid(r *Report, c Config, b, p string) error {
	if r.Frames < 2 || r.Avg <= 0 || r.Low1 <= 0 || r.Low01 <= 0 || math.IsNaN(r.Avg) || math.IsInf(r.Avg, 0) || r.Seconds < float64(c.Seconds)*.95 || r.Seconds > float64(c.Seconds)*1.15+1 {
		return errors.New("missing or incomplete recording")
	}
	if r.Seed != c.Seed || r.Path != p || r.Distance != c.RD || math.Abs(r.Warmup-float64(c.Warmup)) > .1 {
		return errors.New("scene, seed, or render distance mismatch")
	}
	if r.VSync || r.MaxFPS != 0 || r.Generated != 0 || r.FrameGen > 1 {
		return errors.New("VSync, FPS cap, or frame generation active")
	}
	if r.Scale != 1 || r.Shader != c.Shader {
		return errors.New("render scale or shader mismatch")
	}
	if len(r.Resolution) != 2 || r.Resolution[0] <= 0 || r.Resolution[1] <= 0 {
		return errors.New("missing output resolution")
	}
	if r.Renderer == "" || r.GPU == "" {
		return errors.New("missing backend/GPU identity")
	}
	if r.Version >= 2 {
		t := r.Telemetry
		if t == nil || t.Samples < 2 || len(r.FrameTimes) != r.Frames || absInt(t.Samples-r.Frames) > 1 {
			return errors.New("incomplete per-frame telemetry")
		}
		if t.Unfocused > 0 || t.Resizes > 0 || t.ShaderNotReady > 0 {
			return errors.New("focus, resolution, or shader readiness changed during recording")
		}
		if t.Effective != c.RD || t.Granted < c.RD || t.MinScale != 1 || t.MaxScale != 1 {
			return errors.New("effective distance or internal resolution differed from requested workload")
		}
		var sum float64
		for _, ms := range r.FrameTimes {
			if !(ms > 0) || math.IsInf(ms, 0) || math.IsNaN(ms) {
				return errors.New("invalid raw frame interval")
			}
			sum += ms
		}
		if math.Abs(sum/1000-r.Seconds) > .05 {
			return errors.New("raw frame intervals disagree with measured duration")
		}
	}
	if r.Version >= 3 {
		t := r.Telemetry
		if t.SafeModeFrames != 0 {
			return errors.New("GPU safe mode active during recording")
		}
		for _, n := range []int{t.GPUCullFrames, t.OcclusionFrames, t.ReusedCullFrames, t.AsyncCullFrames, t.LocalIndexFrames, t.LateSkyFrames, t.BloomMaskedFrames} {
			if n < 0 || n > t.Samples {
				return errors.New("invalid GPU workload counters")
			}
		}
		if t.OcclusionFrames+t.ReusedCullFrames > t.GPUCullFrames || t.PackedVertexBytes > t.TerrainVertexBytes || t.LocalIndexFrames > t.GPUCullFrames || t.HizDispatches < 0 || int64(t.HizDispatches) > int64(t.OcclusionFrames)*4 {
			return errors.New("inconsistent terrain work counters")
		}
	}
	if b != "auto" && actualBackend(r.Renderer) != b {
		return fmt.Errorf("backend fallback: requested %s, got %s", b, r.Renderer)
	}
	return nil
}
func absInt(n int) int {
	if n < 0 {
		return -n
	}
	return n
}
func sameWork(a, b *Report) bool {
	return a != nil && b != nil && a.Seed == b.Seed && a.Path == b.Path && a.Distance == b.Distance && a.Scale == b.Scale && a.Shader == b.Shader && a.VSync == b.VSync && a.MaxFPS == b.MaxFPS && a.FrameGen == b.FrameGen && len(a.Resolution) == 2 && len(b.Resolution) == 2 && a.Resolution[0] == b.Resolution[0] && a.Resolution[1] == b.Resolution[1] && a.GPU == b.GPU
}
func cleanEnv(c Config, data string) []string {
	env := []string{}
	for _, x := range os.Environ() {
		key, _, _ := strings.Cut(x, "=")
		k := strings.ToUpper(key)
		if strings.HasPrefix(k, "PERLIN_") || strings.HasPrefix(k, "JSHADER_") {
			continue
		}
		env = append(env, x)
	}
	env = append(env, "PERLIN_DATA_DIR="+data, "PERLIN_NO_UPDATE=1", "PERLIN_WINDOW_SIZE="+c.Size, "PERLIN_GAME_PERFORMANCE="+c.Profile)
	if c.ProfileStages {
		env = append(env, "PERLIN_PROFILE=1", "PERLIN_FRAME_STATS=5")
	}
	for k, v := range map[string]int{"PERLIN_MESH_THREADS": c.MeshThreads, "PERLIN_MESH_CACHE_MIB": c.CacheMiB, "PERLIN_MESH_UPLOAD_MIB": c.UploadMiB} {
		if v >= 0 {
			env = append(env, k+"="+strconv.Itoa(v))
		}
	}
	return env
}
func runOne(ctx context.Context, c Config, exe, name, hash, backend, path string, round, index int, samples, assets string) Run {
	r := Run{Build: name, Hash: hash, Backend: backend, Path: path, Round: round, Status: "failed"}
	dir := filepath.Join(c.Out, fmt.Sprintf("run-%03d-%s-%s-%s", index, name, backend, path))
	data := filepath.Join(dir, "data")
	if e := os.MkdirAll(data, 0755); e != nil {
		r.Note = e.Error()
		return r
	}
	if !c.Keep {
		defer os.RemoveAll(data)
	}
	if e := copyTree(assets, filepath.Join(data, "assets")); e != nil {
		r.Note = e.Error()
		return r
	}
	if c.Shader != "" {
		if e := copyTree(filepath.Join(c.Data, "shaderpacks", c.Shader), filepath.Join(data, "shaderpacks", c.Shader)); e != nil {
			r.Note = e.Error()
			return r
		}
	}
	options := map[string]any{"version": 6, "maxFps": 0, "vsync": false, "eulaAccepted": true, "onlineLogin": false, "renderDistance": c.RD, "renderer": backend, "frameGen": "off", "upscaler": "off", "upscaleTargetFps": 0, "graphics": "fancy", "shaderPack": c.Shader, "texturePack": "", "texturePacks": []string{}, "resourcePackDir": filepath.ToSlash(filepath.Join(data, "resourcepacks")), "bedrockSamplesDir": filepath.ToSlash(samples), "language": "en_US", "hotReload": false, "skin": "", "cape": ""}
	if e := writeJSON(filepath.Join(data, "options.json"), options); e != nil {
		r.Note = e.Error()
		return r
	}
	_ = writeJSON(filepath.Join(dir, "requested-settings.json"), options)
	report := filepath.Join(dir, "game.json")
	log, e := os.Create(filepath.Join(dir, "console.log"))
	if e != nil {
		r.Note = e.Error()
		return r
	}
	defer log.Close()
	runCtx, cancel := context.WithTimeout(ctx, time.Duration(c.Timeout)*time.Second)
	defer cancel()
	cmd := exec.CommandContext(runCtx, exe, "--accept-eula", "--offline", "--name", "Benchmark", "--benchmark", strconv.Itoa(c.Seconds), "--benchmark-warmup", strconv.Itoa(c.Warmup), "--benchmark-seed", strconv.FormatUint(c.Seed, 10), "--benchmark-path", path, "--benchmark-out", report)
	cmd.Dir = filepath.Dir(exe)
	cmd.Env = cleanEnv(c, data)
	cmd.Stdout = log
	cmd.Stderr = log
	start := time.Now()
	if e = cmd.Start(); e != nil {
		r.Note = e.Error()
		return r
	}
	monitor := startMonitor(cmd.Process.Pid)
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	tick := time.NewTicker(500 * time.Millisecond)
	defer tick.Stop()
	running := true
	for running {
		select {
		case e = <-done:
			running = false
		case <-tick.C:
			monitor.sample()
		}
	}
	monitor.sample()
	r.PeakMiB, r.CPUSeconds = monitor.close()
	if cmd.ProcessState != nil {
		r.CPUSeconds = (cmd.ProcessState.UserTime() + cmd.ProcessState.SystemTime()).Seconds()
		if peak := processPeak(cmd.ProcessState); peak > r.PeakMiB {
			r.PeakMiB = peak
		}
	}
	r.WallSeconds = time.Since(start).Seconds()
	if b, err := os.ReadFile(filepath.Join(data, "perlin.log")); err == nil {
		_ = os.WriteFile(filepath.Join(dir, "perlin.log"), b, 0644)
		hits := regexp.MustCompile(`(?m)\[net\].*?chunks=(\d+)`).FindAllSubmatch(b, -1)
		if len(hits) > 0 {
			r.Chunks, _ = strconv.Atoi(string(hits[len(hits)-1][1]))
		}
	}
	if runCtx.Err() != nil {
		r.Note = runCtx.Err().Error()
		return r
	}
	if e != nil {
		r.Note = e.Error()
		return r
	}
	var g Report
	if e = readJSON(report, &g); e != nil {
		r.Note = "no valid game report: " + e.Error()
		return r
	}
	r.Report = &g
	r.Actual = actualBackend(g.Renderer)
	r.GPU = g.GPU
	if e = valid(&g, c, backend, path); e != nil {
		r.Status = "invalid"
		r.Note = e.Error()
		return r
	}
	r.Status = "ok"
	if g.Version < 2 {
		r.Note = "Legacy report: effective distance and focus not independently verified"
	}
	return r
}
func median(x []float64) float64 {
	if len(x) == 0 {
		return 0
	}
	sort.Float64s(x)
	n := len(x)
	if n%2 == 1 {
		return x[n/2]
	}
	return (x[n/2-1] + x[n/2]) / 2
}
func aggregate(runs []Run) []Aggregate {
	groups := map[string][]Run{}
	var keys []string
	for _, r := range runs {
		k := r.Build + "/" + r.Backend + "/" + r.Path
		if _, ok := groups[k]; !ok {
			keys = append(keys, k)
		}
		groups[k] = append(groups[k], r)
	}
	sort.Strings(keys)
	var out []Aggregate
	for _, k := range keys {
		rr := groups[k]
		a := Aggregate{Build: rr[0].Build, Backend: rr[0].Backend, Path: rr[0].Path, Total: len(rr), Comparable: true}
		var avg, lo, l01, p99, peak, cpu []float64
		var first *Report
		for _, r := range rr {
			if r.Status != "ok" || r.Report == nil {
				continue
			}
			if first == nil {
				first = r.Report
				a.Actual = r.Actual
				a.GPU = r.GPU
			} else if !sameWork(first, r.Report) || a.Actual != r.Actual {
				a.Comparable = false
			}
			a.Valid++
			avg = append(avg, r.Report.Avg)
			lo = append(lo, r.Report.Low1)
			l01 = append(l01, r.Report.Low01)
			p99 = append(p99, r.Report.FrameMS.P99)
			if r.PeakMiB > 0 {
				peak = append(peak, r.PeakMiB)
			}
			if r.CPUSeconds > 0 {
				cpu = append(cpu, r.CPUSeconds)
			}
		}
		a.Avg = median(avg)
		a.Low1 = median(lo)
		a.Low01 = median(l01)
		a.P99 = median(p99)
		a.Peak = median(peak)
		a.CPU = median(cpu)
		if len(avg) > 1 && a.Avg > 0 {
			a.Spread = 100 * (avg[len(avg)-1] - avg[0]) / a.Avg
		}
		if a.Valid == 0 {
			a.Comparable = false
			a.Note = "No valid recordings"
		} else if !a.Comparable {
			a.Note = "Inconsistent hardware, backend, or resolution"
		} else if a.Valid < a.Total {
			a.Note = "Incomplete repeats"
		} else if a.Valid < 3 {
			a.Note = "Exploratory: fewer than three repeats"
		} else if a.Spread > 10 {
			a.Note = "High run-to-run variation; retest"
		}
		if first != nil && first.Version < 2 {
			if a.Note != "" {
				a.Note += "; "
			}
			a.Note += "legacy verification"
		}
		out = append(out, a)
	}
	return out
}
func compare(s []Aggregate, runs []Run) []Comparison {
	var out []Comparison
	for _, a := range s {
		if a.Build != "candidate" {
			continue
		}
		for _, b := range s {
			if b.Build != "baseline" || a.Backend != b.Backend || a.Path != b.Path {
				continue
			}
			c := Comparison{Backend: a.Backend, Path: a.Path}
			if !a.Comparable || !b.Comparable || a.Valid != a.Total || b.Valid != b.Total || a.Actual != b.Actual || a.GPU != b.GPU || b.Avg <= 0 || b.Low1 <= 0 {
				c.Note = "Not comparable"
			} else {
				var x, y *Report
				for _, r := range runs {
					if r.Status == "ok" && r.Backend == a.Backend && r.Path == a.Path {
						if r.Build == "candidate" {
							x = r.Report
						} else if r.Build == "baseline" {
							y = r.Report
						}
					}
				}
				if !sameWork(x, y) {
					c.Note = "Workload mismatch"
				} else {
					c.FPS = 100 * (a.Avg/b.Avg - 1)
					c.Low1 = 100 * (a.Low1/b.Low1 - 1)
					c.Note = "Median of repeats; not a confidence interval"
					if x.Version < 2 || y.Version < 2 {
						c.Note += "; legacy report limits validation"
					}
				}
			}
			out = append(out, c)
		}
	}
	return out
}
func recommend(s []Aggregate, runs []Run) []Recommendation {
	var out []Recommendation
	for _, path := range []string{"still", "flight"} {
		var rr Recommendation
		rr.Scene = path
		var reference *Report
		var eligible int
		var partial bool
		for _, a := range s {
			if a.Build != "candidate" || a.Path != path || !a.Comparable || a.Valid != a.Total {
				continue
			}
			var r *Report
			for _, v := range runs {
				if v.Build == a.Build && v.Backend == a.Backend && v.Path == path && v.Status == "ok" {
					r = v.Report
					break
				}
			}
			if r == nil {
				continue
			}
			if reference == nil {
				reference = r
			} else if !sameWork(reference, r) {
				partial = true
				continue
			}
			eligible++
			if a.Valid < 3 || a.Spread > 10 || r.Version < 2 {
				partial = true
			}
			label := a.Backend + " (" + a.Actual + ")"
			if a.Avg > rr.Avg {
				rr.Avg = a.Avg
				rr.Fastest = label
			}
			if a.Low1 > rr.Low {
				rr.Low = a.Low1
				rr.Smoothest = label
			}
		}
		if eligible > 0 {
			rr.Note = "Highest measured median, among comparable completed groups"
			if eligible < 2 {
				rr.Note = "Only one comparable backend group; not a ranking"
			}
			if partial {
				rr.Note += "; exploratory or incomplete verification"
			}
			out = append(out, rr)
		}
	}
	return out
}
func save(res *Results, out string) error {
	res.Summary = aggregate(res.Runs)
	for i := range res.Summary {
		a := &res.Summary[i]
		if a.Total < res.Rounds {
			a.Total = res.Rounds
			a.Note = "Incomplete repeats"
		}
	}
	res.Comparisons = compare(res.Summary, res.Runs)
	res.Recommendations = recommend(res.Summary, res.Runs)
	if e := writeJSON(filepath.Join(out, "results.json"), res); e != nil {
		return e
	}
	f, e := os.Create(filepath.Join(out, "runs.csv"))
	if e != nil {
		return e
	}
	w := csv.NewWriter(f)
	_ = w.Write([]string{"build", "round", "requested_backend", "actual_backend", "scene", "status", "average_fps", "low_1_fps", "low_0_1_fps", "p99_ms", "peak_working_set_mib", "cpu_seconds_total", "chunks_received_log", "gpu_cull_frames", "occlusion_frames", "reused_cull_frames", "async_cull_frames", "safe_mode_frames", "local_index_frames", "late_sky_frames", "bloom_masked_frames", "hiz_dispatches", "near_first_frames", "terrain_vertex_bytes", "terrain_index_bytes", "packed_vertex_bytes", "note"})
	for _, r := range res.Runs {
		a, l, l01, p99 := 0., 0., 0., 0.
		if r.Report != nil {
			a = r.Report.Avg
			l = r.Report.Low1
			l01 = r.Report.Low01
			p99 = r.Report.FrameMS.P99
		}
		line := []string{r.Build, strconv.Itoa(r.Round), r.Backend, r.Actual, r.Path, r.Status, fmt.Sprintf("%.2f", a), fmt.Sprintf("%.2f", l), fmt.Sprintf("%.2f", l01), fmt.Sprintf("%.3f", p99), fmt.Sprintf("%.1f", r.PeakMiB), fmt.Sprintf("%.2f", r.CPUSeconds), strconv.Itoa(r.Chunks)}
		if r.Report != nil && r.Report.Version >= 3 && r.Report.Telemetry != nil {
			t := r.Report.Telemetry
			line = append(line, strconv.Itoa(t.GPUCullFrames), strconv.Itoa(t.OcclusionFrames), strconv.Itoa(t.ReusedCullFrames), strconv.Itoa(t.AsyncCullFrames), strconv.Itoa(t.SafeModeFrames), strconv.Itoa(t.LocalIndexFrames), strconv.Itoa(t.LateSkyFrames), strconv.Itoa(t.BloomMaskedFrames), strconv.Itoa(t.HizDispatches), strconv.Itoa(t.NearFirstFrames), strconv.FormatUint(t.TerrainVertexBytes, 10), strconv.FormatUint(t.TerrainIndexBytes, 10), strconv.FormatUint(t.PackedVertexBytes, 10))
		} else {
			line = append(line, make([]string, 13)...)
		}
		_ = w.Write(append(line, r.Note))
	}
	w.Flush()
	e = w.Error()
	ce := f.Close()
	if e != nil {
		return e
	}
	if ce != nil {
		return ce
	}
	return htmlReport(res, out)
}
func execute(c Config) error {
	if !c.Accept {
		return errors.New("Terms not accepted; nothing launched")
	}
	if c.MeshThreads < -1 || c.MeshThreads == 0 || c.MeshThreads > 64 || c.CacheMiB < -1 || c.CacheMiB > 512 || c.UploadMiB < -1 || c.UploadMiB == 0 || c.UploadMiB > 128 {
		return errors.New("worker/cache/upload override out of range")
	}
	if c.Rounds < 1 || c.Rounds > 20 || c.Seconds < 5 || c.Seconds > 3600 || c.Warmup < 0 || c.Warmup > 3600 || c.RD < 2 || c.RD > 128 {
		return errors.New("rounds, duration, warmup or render distance out of range")
	}
	var width, height int
	if n, _ := fmt.Sscanf(c.Size, "%dx%d", &width, &height); n != 2 || width < 64 || height < 64 || width > 16384 || height > 16384 {
		return errors.New("invalid window size")
	}
	if c.Profile != "auto" && c.Profile != "high" && c.Profile != "off" {
		return errors.New("profile must be auto, high, or off")
	}
	if c.Shader != "" && (filepath.Base(c.Shader) != c.Shader || c.Shader == "." || c.Shader == "..") {
		return errors.New("shader must be a filename in shaderpacks")
	}
	var e error
	if c.Candidate, e = absExisting(c.Candidate, false); e != nil {
		return e
	}
	if c.Data, e = absExisting(c.Data, true); e != nil {
		return e
	}
	if c.Baseline != "" {
		if c.Baseline, e = absExisting(c.Baseline, false); e != nil {
			return e
		}
	}
	backends, e := list(c.Backends, map[string]bool{"auto": true, "d3d12": true, "d3d11": true, "vulkan": true, "gles": true, "metal": true, "webgpu": true})
	if e != nil {
		return e
	}
	paths, e := list(c.Paths, map[string]bool{"still": true, "flight": true})
	if e != nil {
		return e
	}
	if c.Timeout == 0 {
		c.Timeout = c.Seconds + c.Warmup + 300
	}
	if c.Timeout < c.Seconds+c.Warmup {
		return errors.New("timeout shorter than test")
	}
	if c.Out == "" {
		c.Out = "Perlin-Benchmark-" + time.Now().Format("20060102-150405")
	}
	c.Out, e = filepath.Abs(c.Out)
	if e != nil {
		return e
	}

	sampleSource := filepath.Join(c.Data, "bedrock-samples")
	var old map[string]any
	if readJSON(filepath.Join(c.Data, "options.json"), &old) == nil {
		if v, ok := old["bedrockSamplesDir"].(string); ok && v != "" && filepath.IsAbs(v) {
			sampleSource = v
		}
	}
	if _, e = os.Stat(filepath.Join(sampleSource, "repo", "resource_pack", "blocks.json")); e != nil {
		return fmt.Errorf("prepare game assets by launching Perlin first: %w", e)
	}
	if c.Shader != "" {
		if _, e = os.Stat(filepath.Join(c.Data, "shaderpacks", c.Shader)); e != nil {
			return e
		}
	}
	// Do not allow an output folder nested inside a copied input tree.
	for _, source := range []string{sampleSource, filepath.Join(c.Data, "assets"), filepath.Join(c.Data, "shaderpacks")} {
		if rel, err := filepath.Rel(source, c.Out); err == nil && (rel == "." || (!strings.HasPrefix(rel, ".."+string(os.PathSeparator)) && rel != "..")) {
			return errors.New("output is inside an input asset directory")
		}
	}
	if e = os.Mkdir(c.Out, 0755); e != nil {
		return fmt.Errorf("output must be a new directory: %w", e)
	}
	snap := filepath.Join(c.Out, "asset-snapshot")
	if !c.Keep {
		defer os.RemoveAll(snap)
	}
	fmt.Println("Copying only game assets (no auth files, worlds, mods or personal settings)...")
	samples := filepath.Join(snap, "bedrock-samples")
	if e = copyTree(sampleSource, samples); e != nil {
		return e
	}
	assets := filepath.Join(snap, "assets")
	if e = copyTree(filepath.Join(c.Data, "assets"), assets); e != nil {
		return e
	}
	type build struct{ Name, Exe, Hash string }
	builds := []build{{"candidate", c.Candidate, ""}}
	if c.Baseline != "" {
		builds = append([]build{{"baseline", c.Baseline, ""}}, builds...)
	}
	for i := range builds {
		builds[i].Hash, e = hashFile(builds[i].Exe)
		if e != nil {
			return e
		}
	}
	type job struct {
		b             build
		backend, path string
	}
	var jobs []job
	for _, p := range paths {
		for _, b := range backends {
			for _, v := range builds {
				jobs = append(jobs, job{v, b, p})
			}
		}
	}
	res := Results{Started: time.Now().Format(time.RFC3339), OS: runtime.GOOS, Arch: runtime.GOARCH, LogicalCPUs: runtime.NumCPU(), Seconds: c.Seconds, Warmup: c.Warmup, Rounds: c.Rounds, Distance: c.RD, Seed: c.Seed, Size: c.Size, Shader: c.Shader, Profile: c.Profile, MeshThreads: c.MeshThreads, CacheMiB: c.CacheMiB, UploadMiB: c.UploadMiB, ProfileStages: c.ProfileStages}
	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt)
	defer cancel()
	idx := 0
	total := len(jobs) * c.Rounds
	for round := 0; round < c.Rounds; round++ {
		for j := 0; j < len(jobs); j++ {
			if ctx.Err() != nil {
				break
			}
			k := j
			if round%2 == 1 {
				k = len(jobs) - 1 - j
			}
			v := jobs[k]
			idx++
			fmt.Printf("[%d/%d] %s / %s / %s (repeat %d) - keep the game focused\n", idx, total, v.b.Name, v.backend, v.path, round+1)
			r := runOne(ctx, c, v.b.Exe, v.b.Name, v.b.Hash, v.backend, v.path, round+1, idx, samples, assets)
			res.Runs = append(res.Runs, r)
			if r.Status == "ok" {
				fmt.Printf("  %.1f FPS; 1%% low %.1f; %.0f MiB peak\n", r.Report.Avg, r.Report.Low1, r.PeakMiB)
			} else {
				fmt.Printf("  %s: %s\n", r.Status, r.Note)
			}
			if e = save(&res, c.Out); e != nil {
				return e
			}
			if idx < total && ctx.Err() == nil {
				time.Sleep(3 * time.Second)
			}
		}
	}
	fmt.Println("Report:", filepath.Join(c.Out, "report.html"))
	for _, a := range res.Summary {
		fmt.Printf("%-10s %-8s %-7s %d/%d  %8.1f FPS %8.1f low  %s\n", a.Build, a.Backend, a.Path, a.Valid, a.Total, a.Avg, a.Low1, a.Note)
	}
	if ctx.Err() != nil {
		return ctx.Err()
	}
	for _, r := range res.Runs {
		if r.Status == "ok" {
			return nil
		}
	}
	return errors.New("no valid benchmark recordings; see report and run logs")
}
func main() {
	c := Config{}
	flag.StringVar(&c.Candidate, "exe", "", "candidate Perlin executable")
	flag.StringVar(&c.Baseline, "baseline", "", "optional older executable")
	flag.StringVar(&c.Data, "data", defaultData(), "existing Perlin data folder")
	flag.StringVar(&c.Out, "out", "", "new output directory")
	def := "auto,vulkan,gles"
	if runtime.GOOS == "windows" {
		def = "auto,d3d12,d3d11,vulkan"
	} else if runtime.GOOS == "darwin" {
		def = "auto,metal"
	}
	flag.StringVar(&c.Backends, "backends", def, "comma-separated backends")
	flag.StringVar(&c.Paths, "scenes", "still,flight", "comma-separated scenes")
	flag.StringVar(&c.Size, "size", "1280x720", "logical window dimensions")
	flag.StringVar(&c.Shader, "shader", "", "optional shader-pack filename")
	flag.StringVar(&c.Profile, "performance", "auto", "auto/high/off process policy")
	flag.IntVar(&c.Seconds, "seconds", 60, "recording duration")
	flag.IntVar(&c.Warmup, "warmup", 45, "warmup duration")
	flag.IntVar(&c.Rounds, "rounds", 3, "repeat count")
	flag.IntVar(&c.RD, "distance", 8, "render distance")
	flag.IntVar(&c.Timeout, "timeout", 0, "per-run timeout (0 = automatic)")
	flag.Uint64Var(&c.Seed, "seed", 8675309, "world seed")
	flag.IntVar(&c.MeshThreads, "mesh-threads", -1, "override mesh worker count (-1=auto)")
	flag.IntVar(&c.CacheMiB, "cache-mib", -1, "override mesh cache MiB (-1=auto)")
	flag.IntVar(&c.UploadMiB, "upload-mib", -1, "override upload budget MiB (-1=auto)")
	flag.BoolVar(&c.ProfileStages, "profile-stages", false, "collect extra engine stage profiling (may affect timing)")
	flag.BoolVar(&c.Accept, "accept-terms", false, "confirm acceptance of game terms")
	flag.BoolVar(&c.Keep, "keep-data", false, "retain generated benchmark worlds and asset copies")
	flag.Parse()
	c.Interactive = c.Candidate == ""
	if c.Interactive {
		interactive(&c)
	}
	e := execute(c)
	if e != nil {
		fail(e.Error())
	}
	if c.Interactive {
		fmt.Print("Press Enter to close... ")
		_, _ = bufio.NewReader(os.Stdin).ReadString('\n')
	}
	if e != nil {
		os.Exit(1)
	}
}

package main

import (
	"fmt"
	"html/template"
	"math"
	"os"
	"path/filepath"
	"strings"
)

func htmlReport(res *Results, out string) error {
	t, e := template.New("report").Funcs(template.FuncMap{"spark": spark}).Parse(page)
	if e != nil {
		return e
	}
	f, e := os.Create(filepath.Join(out, "report.html"))
	if e != nil {
		return e
	}
	defer f.Close()
	return t.Execute(f, res)
}

// Peak-preserving downsample: each horizontal bucket represents the highest frame interval
// in that portion of elapsed time. Full source data stays in game.json and results.json.
func spark(ms []float64) string {
	if len(ms) == 0 {
		return ""
	}
	var total, max float64
	for _, v := range ms {
		if v > 0 && !math.IsNaN(v) && !math.IsInf(v, 0) {
			total += v
			max = math.Max(max, v)
		}
	}
	if total <= 0 || max <= 0 {
		return ""
	}
	const n = 480
	var bins [n]float64
	var elapsed float64
	for _, v := range ms {
		if !(v > 0) || math.IsNaN(v) || math.IsInf(v, 0) {
			continue
		}
		i := int(elapsed / total * n)
		if i >= n {
			i = n - 1
		}
		if v > bins[i] {
			bins[i] = v
		}
		elapsed += v
	}
	var b strings.Builder
	for i, v := range bins {
		if v > 0 {
			fmt.Fprintf(&b, "%.1f,%.1f ", float64(i)*600/(n-1), 95-v/max*90)
		}
	}
	return b.String()
}

const page = `<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Perlin Benchmark Report</title><style>body{font:15px system-ui,sans-serif;background:#10151e;color:#e8eef5;margin:32px;max-width:1500px}h1,h2{letter-spacing:-.03em}p{color:#b8c6d8;line-height:1.55}table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}th,td{padding:10px;text-align:left;border-bottom:1px solid #344154}th{background:#202d40}td{vertical-align:top}.card{background:#182233;padding:20px;border-radius:12px;margin:20px 0;overflow:auto}.muted{color:#9db0c7}.ok{color:#8edda8}.bad{color:#ffb080}code{color:#bdcde1}.num{text-align:right}</style><h1>Perlin Benchmark Report</h1><p>{{.Started}} · {{.OS}}/{{.Arch}} · {{.LogicalCPUs}} logical CPUs<br>Seed {{.Seed}} · {{.Distance}} chunks · {{.Size}} requested · {{.Seconds}} s measured / {{.Warmup}} s warm-up · {{.Rounds}} repeats · policy {{.Profile}} · shader {{if .Shader}}{{.Shader}}{{else}}vanilla{{end}}</p><p>Worker overrides: mesh {{.MeshThreads}}, cache {{.CacheMiB}} MiB, upload {{.UploadMiB}} MiB (-1 = auto). Stage profiling: {{.ProfileStages}}.</p><p>Lower frame time is better; higher FPS and 1% lows are better. Medians of successful repeats only. Compare identical actual GPU, backend, resolution and scene. Fresh isolated data directories; no mods, generated frames, VSync or upscaling. Zero memory/CPU means unavailable. Peak working set and process CPU time include startup, warm-up and shutdown; not VRAM, GPU busy time or presentation latency. Results are game-reported frame rates, not external present measurements.</p>{{if .Recommendations}}<section class="card"><h2>Measured backend recommendations</h2><table><tr><th>Scene</th><th>Highest average FPS</th><th>Highest legacy 1% low</th><th>Notes</th></tr>{{range .Recommendations}}<tr><td>{{.Scene}}</td><td>{{.Fastest}} · {{printf "%.2f" .Avg}}</td><td>{{.Smoothest}} · {{printf "%.2f" .Low}}</td><td>{{.Note}}</td></tr>{{end}}</table></section>{{end}}<section class="card"><h2>Backend and build results</h2><table><thead><tr><th>Build</th><th>Requested → actual</th><th>Scene</th><th>Valid</th><th>Avg FPS</th><th>1% low</th><th>0.1% low</th><th>P99 ms</th><th>Peak MiB</th><th>FPS spread %</th><th>Notes</th></tr></thead><tbody>{{range .Summary}}<tr><td>{{.Build}}</td><td>{{.Backend}} → {{.Actual}}</td><td>{{.Path}}</td><td>{{.Valid}}/{{.Total}}</td>{{if .Valid}}<td>{{printf "%.2f" .Avg}}</td><td>{{printf "%.2f" .Low1}}</td><td>{{printf "%.2f" .Low01}}</td><td>{{printf "%.3f" .P99}}</td><td>{{if .Peak}}{{printf "%.1f" .Peak}}{{else}}—{{end}}</td><td>{{printf "%.1f" .Spread}}</td>{{else}}<td colspan="6">—</td>{{end}}<td>{{.Note}}</td></tr>{{end}}</tbody></table></section>{{if .Comparisons}}<section class="card"><h2>Candidate vs baseline</h2><table><tr><th>Backend</th><th>Scene</th><th>Avg FPS change</th><th>1% low change</th><th>Interpretation</th></tr>{{range .Comparisons}}<tr><td>{{.Backend}}</td><td>{{.Path}}</td><td>{{printf "%+.2f%%" .FPS}}</td><td>{{printf "%+.2f%%" .Low1}}</td><td>{{.Note}}</td></tr>{{end}}</table></section>{{end}}<section class="card"><h2>Individual runs</h2><table><tr><th>Build / repeat</th><th>Backend / scene</th><th>GPU / actual resolution</th><th>Status</th><th>Avg / low FPS</th><th>Peak MiB / CPU s</th><th>Detail</th></tr>{{range .Runs}}<tr><td>{{.Build}} / {{.Round}}</td><td>{{.Backend}} / {{.Path}}</td><td>{{.GPU}}{{if .Report}} / {{.Report.Resolution}}{{end}}</td><td class="{{if eq .Status "ok"}}ok{{else}}bad{{end}}">{{.Status}}</td><td>{{if .Report}}{{printf "%.2f / %.2f" .Report.Avg .Report.Low1}}{{else}}—{{end}}</td><td>{{if .PeakMiB}}{{printf "%.1f" .PeakMiB}}{{else}}—{{end}} / {{if .CPUSeconds}}{{printf "%.2f" .CPUSeconds}}{{else}}—{{end}}</td><td>{{.Note}}</td></tr>{{end}}</table></section><section class="card"><h2>Frame-time traces (new reports)</h2><p>Peak frame interval per time bucket, individually scaled to each run's worst frame. The raw game JSON contains every original frame interval. Legacy reports have summary metrics only.</p>{{range .Runs}}{{if .Report}}{{if .Report.FrameTimes}}<h3>{{.Build}} / {{.Backend}} / {{.Path}} / repeat {{.Round}}</h3><p>Worst {{printf "%.2f" .Report.FrameMS.Worst}} ms · P99 {{printf "%.2f" .Report.FrameMS.P99}} ms · conventional slowest-1% FPS {{printf "%.2f" .Report.Slow1}} · chunks meshed {{if .Report.Telemetry}}{{.Report.Telemetry.MeshedStart}} → {{.Report.Telemetry.MeshedEnd}}{{end}}</p>{{if ge .Report.Version 3}}{{with .Report.Telemetry}}<p>GPU work: cull {{.GPUCullFrames}} / {{.Samples}} frames; occlusion {{.OcclusionFrames}}; reused {{.ReusedCullFrames}}; async cull {{.AsyncCullFrames}}; safe mode {{.SafeModeFrames}}. Local index frames {{.LocalIndexFrames}}; late sky frames {{.LateSkyFrames}}; bloom masked by menu blur {{.BloomMaskedFrames}}; depth pyramid dispatches {{.HizDispatches}} (zero can also mean an older build). Final allocated terrain vertex bytes {{.TerrainVertexBytes}} (packed-layout bytes {{.PackedVertexBytes}}); index bytes {{.TerrainIndexBytes}}.</p>{{end}}{{end}}<svg viewBox="0 0 600 100" width="100%" height="115" role="img" aria-label="Peak frame times across recording"><path d="M0 95H600" stroke="#8194aa"/><polyline points="{{spark .Report.FrameTimes}}" fill="none" stroke="#80b8ff" stroke-width="1.2"/></svg>{{end}}{{end}}{{end}}</section><p>1% low in the main table uses Perlin's historical arithmetic mean of instantaneous FPS in the slowest 1% of frames, for compatibility with older builds. The new report also includes conventional inverse-mean slowest-frame FPS.</p><p>Keep the game focused during runs. Retest high-variance or incomplete groups. Do not treat small changes as proven improvements. Raw game JSON and logs are in each run folder; inspect them before sharing because logs may contain local paths. results.json includes binary SHA-256 hashes. Newer builds may also include per-frame timings.</p></html>`

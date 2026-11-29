//go:build linux

package main

import (
	"fmt"
	"os"
	"strconv"
	"strings"
	"syscall"
)

type monitor struct {
	pid       int
	peak, cpu float64
}

func startMonitor(pid int) *monitor { return &monitor{pid: pid} }
func (m *monitor) sample() {
	b, e := os.ReadFile(fmt.Sprintf("/proc/%d/status", m.pid))
	if e != nil {
		return
	}
	for _, l := range strings.Split(string(b), "\n") {
		if strings.HasPrefix(l, "VmHWM:") {
			f := strings.Fields(l)
			if len(f) > 1 {
				n, _ := strconv.ParseFloat(f[1], 64)
				if n/1024 > m.peak {
					m.peak = n / 1024
				}
			}
		}
	}
}
func (m *monitor) close() (float64, float64) { return m.peak, m.cpu }
func processPeak(state *os.ProcessState) float64 {
	if r, ok := state.SysUsage().(*syscall.Rusage); ok {
		return float64(r.Maxrss) / 1024
	}
	return 0
}

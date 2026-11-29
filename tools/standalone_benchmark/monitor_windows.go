//go:build windows

package main

import (
	"os"
	"syscall"
	"unsafe"
)

var psapi = syscall.NewLazyDLL("psapi.dll").NewProc("GetProcessMemoryInfo")

type memCounters struct {
	CB, Faults                                                                                                 uint32
	PeakWorking, Working, QuotaPeakPaged, QuotaPaged, QuotaPeakNonPaged, QuotaNonPaged, Pagefile, PeakPagefile uintptr
}
type monitor struct {
	handle    syscall.Handle
	peak, cpu float64
}

func startMonitor(pid int) *monitor {
	h, _ := syscall.OpenProcess(0x0400|0x0010, false, uint32(pid))
	return &monitor{handle: h}
}
func (m *monitor) sample() {
	if m.handle == 0 {
		return
	}
	var mem memCounters
	mem.CB = uint32(unsafe.Sizeof(mem))
	if ret, _, _ := psapi.Call(uintptr(m.handle), uintptr(unsafe.Pointer(&mem)), uintptr(mem.CB)); ret != 0 {
		p := float64(mem.PeakWorking) / (1 << 20)
		if p > m.peak {
			m.peak = p
		}
	}
	var c, e, k, u syscall.Filetime
	if syscall.GetProcessTimes(m.handle, &c, &e, &k, &u) == nil {
		m.cpu = float64(uint64(k.HighDateTime)<<32|uint64(k.LowDateTime))/1e7 + float64(uint64(u.HighDateTime)<<32|uint64(u.LowDateTime))/1e7
	}
}
func (m *monitor) close() (float64, float64) {
	if m.handle != 0 {
		_ = syscall.CloseHandle(m.handle)
	}
	return m.peak, m.cpu
}
func processPeak(_ *os.ProcessState) float64 { return 0 }

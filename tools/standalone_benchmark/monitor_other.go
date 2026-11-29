//go:build !linux && !windows

package main

import "os"

type monitor struct{}

func startMonitor(pid int) *monitor          { return &monitor{} }
func (m *monitor) sample()                   {}
func (m *monitor) close() (float64, float64) { return 0, 0 }
func processPeak(_ *os.ProcessState) float64 { return 0 }

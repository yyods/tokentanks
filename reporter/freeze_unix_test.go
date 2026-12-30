//go:build unix

package main

import (
	"syscall"
	"testing"
)

// freeze stops a program for a while without its knowing, as a sleep of the computer does. Timers go on.
func freeze(t *testing.T, pid int) (thaw func()) {
	t.Helper()
	if err := syscall.Kill(pid, syscall.SIGSTOP); err != nil {
		t.Fatal(err)
	}
	return func() { syscall.Kill(pid, syscall.SIGCONT) }
}

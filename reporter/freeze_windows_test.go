package main

import (
	"syscall"
	"testing"
)

// freeze stops a program for a while without its knowing, as a sleep of the computer does. Timers go on.
func freeze(t *testing.T, pid int) (thaw func()) {
	t.Helper()
	const suspendResume = 0x0800
	h, err := syscall.OpenProcess(suspendResume, false, uint32(pid))
	if err != nil {
		t.Fatal(err)
	}
	ntdll := syscall.NewLazyDLL("ntdll.dll")
	if status, _, _ := ntdll.NewProc("NtSuspendProcess").Call(uintptr(h)); status != 0 {
		t.Fatalf("NtSuspendProcess: %#x", status)
	}
	return func() {
		ntdll.NewProc("NtResumeProcess").Call(uintptr(h))
		syscall.CloseHandle(h)
	}
}
